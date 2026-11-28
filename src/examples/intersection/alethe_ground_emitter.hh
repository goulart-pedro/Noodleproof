#include <algorithm>
#include <fstream>
#include <iostream>
#include <queue>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <mata/nfa/nfa.hh>

using namespace mata::nfa;

// Alethe Proof Emitter implementing the ground-encoding approach for NoodleProof.
// Bridges Mata's procedural C++ graph data structures (Section II.A) into declarative
// SMT-LIB2 problems and Alethe refutation proofs verifiable by unmodified Carcara.
class AletheGroundEmitter {
public:
    AletheGroundEmitter(const std::string& smt_filename, const std::string& alethe_filename)
        : smt_out_(smt_filename), alethe_out_(alethe_filename), step_counter_(0), assume_counter_(0) {}

    // Emits the ground QF_UF encoding and Alethe UNSAT proof for a product automaton.
    void emit_product_certificate(
        const Nfa& aut_a,
        const Nfa& aut_b,
        const Nfa& prod,
        const std::unordered_map<std::pair<State, State>, State>& prod_map,
        const std::unordered_set<State>& bfs_visited,
        bool is_empty_case)
    {
        // Invert prod_map so we can look up parent pair (q_i, p_j) for any product state s_k
        std::unordered_map<State, std::pair<State, State>> rev_prod_map;
        for (const auto& [pair, s] : prod_map) {
            rev_prod_map[s] = pair;
        }

        // Write SMT-LIB2 header and uninterpreted declarations (QF_UF ground encoding)
        smt_out_ << "(set-logic QF_UF)\n";
        smt_out_ << "(declare-sort State 0)\n";
        smt_out_ << "(declare-sort Sym 0)\n\n";


        // Creation of constants for every Nfa's states
        for (State q = 0; q < aut_a.num_of_states(); ++q) {
            smt_out_ << "(declare-const q" << q << " State)\n";
        }
        for (State p = 0; p < aut_b.num_of_states(); ++p) {
            smt_out_ << "(declare-const p" << p << " State)\n";
        }
        for (State s = 0; s < prod.num_of_states(); ++s) {
            smt_out_ << "(declare-const s" << s << " State)\n";
        }
        smt_out_ << "(declare-const sym_a Sym)\n";
        smt_out_ << "(declare-const sym_b Sym)\n\n";

        smt_out_ << "(declare-fun pair (State State) State)\n";
        smt_out_ << "(declare-fun final_A (State) Bool)\n";
        smt_out_ << "(declare-fun final_B (State) Bool)\n";
        smt_out_ << "(declare-fun final_P (State) Bool)\n";
        smt_out_ << "(declare-fun Reach (State) Bool)\n\n";

        // Proposal Section II.A.1 & II.A.2: Tracking Lineage & Intercepting Cartesian Products.
        std::unordered_map<State, std::string> h_map_id;
        std::unordered_map<State, std::string> h_final_axiom_id;
        std::unordered_map<State, std::string> h_not_final_a_id;
        std::unordered_map<State, std::string> h_not_final_b_id;
        std::unordered_map<State, std::string> h_final_a_id;
        std::unordered_map<State, std::string> h_final_b_id;

        // Declares which states are final
        for (State q = 0; q < aut_a.num_of_states(); ++q) {
            if (aut_a.final.contains(q)) {
                h_final_a_id[q] = emit_assertion("(final_A q" + std::to_string(q) + ")");
            } else {
                h_not_final_a_id[q] = emit_assertion("(not (final_A q" + std::to_string(q) + "))");
            }
        }
        for (State p = 0; p < aut_b.num_of_states(); ++p) {
            if (aut_b.final.contains(p)) {
                h_final_b_id[p] = emit_assertion("(final_B p" + std::to_string(p) + ")");
            } else {
                h_not_final_b_id[p] = emit_assertion("(not (final_B p" + std::to_string(p) + "))");
            }
        }


        // Declares which product Nfa states are final per axiom
        for (State s = 0; s < prod.num_of_states(); ++s) {
            auto [q, p] = rev_prod_map.at(s);
            std::string s_name = "s" + std::to_string(s);
            std::string pair_term = "(pair q" + std::to_string(q) + " p" + std::to_string(p) + ")";

            h_map_id[s] = emit_assertion("(= " + s_name + " " + pair_term + ")");

            std::string axiom = "(= (final_P " + pair_term + ") (and (final_A q" + std::to_string(q) + ") (final_B p" + std::to_string(p) + ")))";
            h_final_axiom_id[s] = emit_assertion(axiom);
        }

        // Proposal Section II.A.3: Extracting Inductive Invariants from BFS Reachability.
        std::unordered_map<State, std::string> h_reach_id;
        for (State s : bfs_visited) {
            h_reach_id[s] = emit_assertion("(Reach s" + std::to_string(s) + ")");
        }

        if (is_empty_case) {
            // Proves that every reachable state is non-final
            std::vector<State> reach_states(bfs_visited.begin(), bfs_visited.end());
            std::sort(reach_states.begin(), reach_states.end());

            // Goal: "some reachable state is accepting" -- the negation of what we're
            // about to refute. With >1 reachable state this is a disjunction; with
            // exactly 1, the lone conjunction term itself already serves as the clause's
            // one literal (no 'or' step needed, since Carcara's rules read an assumed
            // term directly as a singleton clause).
            std::ostringstream disj;
            if (reach_states.size() == 1) {
                State s = reach_states[0];
                disj << "(and (Reach s" << s << ") (final_P s" << s << "))";
            } else {
                disj << "(or";
                for (State s : reach_states) {
                    disj << " (and (Reach s" << s << ") (final_P s" << s << "))";
                }
                disj << ")";
            }
            std::string h_goal_nonempty = emit_assertion(disj.str());
            smt_out_ << "(check-sat)\n";

            // Rule or: unfolds the disjunction into a clause with one literal per
            // reachable state, so each can be refuted independently and then resolved
            // together. Skipped when there's only one disjunct -- nothing to split.
            std::string t_or;
            if (reach_states.size() > 1) {
                t_or = next_step();
                alethe_out_ << "(step " << t_or << " (cl";
                for (State s : reach_states) {
                    alethe_out_ << " (and (Reach s" << s << ") (final_P s" << s << "))";
                }
                alethe_out_ << ") :rule or :premises (" << h_goal_nonempty << "))\n";
            } else {
                t_or = h_goal_nonempty;
            }

            // For every reachable state s, derive (not (final_P s)) from its parent
            // automata's facts (same per-state argument as before, now run once per
            // reachable state instead of once total), then use and_pos to turn that
            // into a refutation of the (Reach s)/(final_P s) disjunct naming s.
            std::vector<std::string> neg_ids;
            for (State s : reach_states) {
                auto [q, p] = rev_prod_map.at(s);
                bool q_is_non_final = !aut_a.final.contains(q);
                std::string h_not_final_comp =
                    q_is_non_final ? h_not_final_a_id.at(q) : h_not_final_b_id.at(p);

                std::string t_not_final_p = emit_prove_not_final_p(
                    s, q, p, h_map_id.at(s), h_final_axiom_id.at(s),
                    q_is_non_final, h_not_final_comp);

                std::string s_name = "s" + std::to_string(s);
                // Rule and_pos: (cl (not (and (Reach s) (final_P s))) (final_P s)) :args (1) --
                // projects the disjunct's conjunction down to its final_P half.
                std::string t_proj = next_step();
                alethe_out_ << "(step " << t_proj << " (cl (not (and (Reach " << s_name
                            << ") (final_P " << s_name << "))) (final_P " << s_name << ")) "
                            << ":rule and_pos :args (1))\n";

                // Rule resolution: cancels (final_P s) against the derived (not (final_P s)),
                // leaving (not (and (Reach s) (final_P s))) -- this disjunct is refuted.
                std::string t_neg = next_step();
                alethe_out_ << "(step " << t_neg << " (cl (not (and (Reach " << s_name
                            << ") (final_P " << s_name << ")))) "
                            << ":rule resolution :premises (" << t_proj << " " << t_not_final_p << "))\n";
                neg_ids.push_back(t_neg);
            }

            // Rule resolution: the disjunction clause (or its lone literal) against every
            // per-state refutation, cancelling every literal at once -- (cl), QED.
            std::string t_empty = next_step();
            alethe_out_ << "(step " << t_empty << " (cl) :rule resolution :premises (" << t_or;
            for (const auto& id : neg_ids) alethe_out_ << " " << id;
            alethe_out_ << "))\n";

        } else {
            // NON-EMPTY INTERSECTION PROOF (L(A) ∩ L(B) ≠ ∅)
            State s_acc = 0;
            for (State s : prod.final) {
                if (bfs_visited.contains(s)) {
                    s_acc = s;
                    break;
                }
            }
            auto [q, p] = rev_prod_map.at(s_acc);
            std::string s_name = "s" + std::to_string(s_acc);

            std::string h_goal_no_witness = emit_assertion("(not (and (Reach " + s_name + ") (final_P " + s_name + ")))");
            smt_out_ << "(check-sat)\n";

            std::string t_final_p = emit_prove_final_p(
                s_acc, q, p,
                h_map_id.at(s_acc),
                h_final_axiom_id.at(s_acc),
                h_final_a_id.at(q),
                h_final_b_id.at(p)
            );

            // Rule and_neg: produces (cl (and Reach final_P) (not Reach) (not final_P)),
            // which resolves directly with the negated witness goal, (Reach s_acc), and (final_P s_acc).
            std::string t_and_neg = next_step();
            alethe_out_ << "(step " << t_and_neg
                        << " (cl (and (Reach " << s_name << ") (final_P " << s_name << ")) "
                        << "(not (Reach " << s_name << ")) (not (final_P " << s_name << "))) "
                        << ":rule and_neg)\n";

            std::string t_empty = next_step();
            alethe_out_ << "(step " << t_empty << " (cl) :rule resolution :premises ("
                        << h_goal_no_witness << " " << t_and_neg << " "
                        << h_reach_id.at(s_acc) << " " << t_final_p << "))\n";
        }
    }

private:
    std::ofstream smt_out_;
    std::ofstream alethe_out_;
    int step_counter_;
    int assume_counter_;

    std::string next_step() { return "t" + std::to_string(++step_counter_); }
    std::string next_assume() { return "h" + std::to_string(++assume_counter_); }

    std::string emit_assertion(const std::string& formula) {
        std::string id = next_assume();
        smt_out_ << "(assert " << formula << ")\n";
        alethe_out_ << "(assume " << id << " " << formula << ")\n";
        return id;
    }

    // Proves (not (final_P s)) when either q is not final in A or p is not final in B.
    std::string emit_prove_not_final_p(
        State s, State q, State p,
        const std::string& h_map,
        const std::string& h_axiom,
        bool q_is_non_final,
        const std::string& h_not_final_comp)
    {
        std::string s_name = "s" + std::to_string(s);
        std::string q_name = "q" + std::to_string(q);
        std::string p_name = "p" + std::to_string(p);
        std::string pair_term = "(pair " + q_name + " " + p_name + ")";
        std::string conj_term = "(and (final_A " + q_name + ") (final_B " + p_name + "))";

        // Rule and_pos: a no-premise tautology (cl (not (and p0..pn)) pi) :args (i).
        // Carcara has no "and_elim" rule; and_pos is the real rule with this exact
        // shape, so taking i = 0 for final_A or i = 1 for final_B gives us a tautological
        // clause that already IS "(not conj_term) OR (that one conjunct)" -- which is what
        // lets us refute the conjunction from a single non-accepting parent state in t2.
        int arg_idx = q_is_non_final ? 0 : 1;
        std::string comp_atom = q_is_non_final ? ("(final_A " + q_name + ")") : ("(final_B " + p_name + ")");
        std::string t1 = next_step();
        alethe_out_ << "(step " << t1 << " (cl (not " << conj_term << ") " << comp_atom << ") "
                    << ":rule and_pos :args (" << arg_idx << "))\n";

        // Rule resolution: resolves the failing parent atom against h_not_final_comp to prove (not conj_term).
        std::string t2 = next_step();
        alethe_out_ << "(step " << t2 << " (cl (not " << conj_term << ")) "
                    << ":rule resolution :premises (" << h_not_final_comp << " " << t1 << "))\n";

        // Rule equiv_pos2: converts (= X Y) into (cl (not (= X Y)) (not X) Y) so that
        // proving (not Y) forces (not X). Applied to h_axiom to deduce (not (final_P (pair q p))).
        std::string t3 = next_step();
        alethe_out_ << "(step " << t3 << " (cl (not (= (final_P " << pair_term << ") " << conj_term << ")) "
                    << "(not (final_P " << pair_term << ")) " << conj_term << ") "
                    << ":rule equiv_pos2)\n";

        std::string t4 = next_step();
        alethe_out_ << "(step " << t4 << " (cl (not (final_P " << pair_term << "))) "
                    << ":rule resolution :premises (" << h_axiom << " " << t2 << " " << t3 << "))\n";

        // Rule eq_congruent_pred: Carcara requires a 3-literal clausal form:
        // (cl (not (= s (pair q p))) (not (final_P s)) (final_P (pair q p))).
        // Resolving this directly with h_map and (not (final_P (pair q p))) yields (not (final_P s)).
        std::string t5 = next_step();
        alethe_out_ << "(step " << t5 << " (cl (not (= " << s_name << " " << pair_term << ")) "
                    << "(not (final_P " << s_name << ")) (final_P " << pair_term << ")) "
                    << ":rule eq_congruent_pred)\n";

        std::string t6 = next_step();
        alethe_out_ << "(step " << t6 << " (cl (not (final_P " << s_name << "))) "
                    << ":rule resolution :premises (" << h_map << " " << t4 << " " << t5 << "))\n";

        return t6;
    }

    // Proves (final_P s) when both q is final in A and p is final in B.
    std::string emit_prove_final_p(
        State s, State q, State p,
        const std::string& h_map,
        const std::string& h_axiom,
        const std::string& h_final_a,
        const std::string& h_final_b)
    {
        std::string s_name = "s" + std::to_string(s);
        std::string q_name = "q" + std::to_string(q);
        std::string p_name = "p" + std::to_string(p);
        std::string pair_term = "(pair " + q_name + " " + p_name + ")";
        std::string conj_term = "(and (final_A " + q_name + ") (final_B " + p_name + "))";

        // Rule and_neg: introduces (cl (and A B) (not A) (not B)), allowing us to
        // deduce the conjunction (and (final_A q) (final_B p)) from the two individual assertions.
        std::string t1 = next_step();
        alethe_out_ << "(step " << t1 << " (cl " << conj_term
                    << " (not (final_A " << q_name << ")) (not (final_B " << p_name << "))) "
                    << ":rule and_neg)\n";

        std::string t2 = next_step();
        alethe_out_ << "(step " << t2 << " (cl " << conj_term << ") "
                    << ":rule resolution :premises (" << h_final_a << " " << h_final_b << " " << t1 << "))\n";

        // Rule equiv_pos1: converts (= X Y) into (cl (not (= X Y)) X (not Y)) so that
        // knowing Y (the conjunction) proves X (final_P at (pair q p)).
        std::string t3 = next_step();
        alethe_out_ << "(step " << t3 << " (cl (not (= (final_P " << pair_term << ") " << conj_term << ")) "
                    << "(final_P " << pair_term << ") (not " << conj_term << ")) "
                    << ":rule equiv_pos1)\n";

        std::string t4 = next_step();
        alethe_out_ << "(step " << t4 << " (cl (final_P " << pair_term << ")) "
                    << ":rule resolution :premises (" << h_axiom << " " << t2 << " " << t3 << "))\n";

        // Rule eq_congruent_pred: 3-literal clausal form transferring truth from (pair q p) to s:
        // (cl (not (= s (pair q p))) (final_P s) (not (final_P (pair q p)))).
        std::string t5 = next_step();
        alethe_out_ << "(step " << t5 << " (cl (not (= " << s_name << " " << pair_term << ")) "
                    << "(final_P " << s_name << ") (not (final_P " << pair_term << "))) "
                    << ":rule eq_congruent_pred)\n";

        std::string t6 = next_step();
        alethe_out_ << "(step " << t6 << " (cl (final_P " << s_name << ")) "
                    << ":rule resolution :premises (" << h_map << " " << t4 << " " << t5 << "))\n";

        return t6;
    }
};
