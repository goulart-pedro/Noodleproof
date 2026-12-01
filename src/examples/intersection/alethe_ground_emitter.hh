// ============================================================================
// alethe_ground_emitter.hh
//
// Purpose: for an empty product automaton P = A ∩ B (A, B are Mata NFAs), write
// an SMT-LIB2 problem and an Alethe refutation of it, so that an independent
// checker (Carcara) can validate that the product accepts no word.
//
// Outputs (per call of emit_product_certificate): two files named by the caller,
// the ground problem (.smt2) and the Alethe proof (.smt2.alethe).
//
// Encoding vocabulary (QF_UF, sorts State and Sym):
//   q_<idA>_<i>, p_<idB>_<j>, s_<idP>_<k>  constants for states of A, B and P
//   pair(q, p)                             the product state of parent pair (q, p)
//   final_A, final_B, final_P              finality predicates
//   Reach(x)                               x is a reachable product/parent pair
//   sym_a, sym_b                           declared but NOT used in any assertion
// Proof names: hN are assumptions (one per assert), tN are derived steps.
//
// Lineage: the ids (LineageIds) are part of the constant names, so the product
// mapping (= s pair(q, p)) links a product state to the parent states it came from.
//
// Trusted (not checked by the proof): the parent automata themselves, Mata's
// product construction, and the C++ checks in check_closure / can_certify_empty.
// The proof checks only the final-state reasoning and the use of the exclusion facts.
// ============================================================================

#include <algorithm>
#include <stdexcept>
#include <fstream>
#include <iostream>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <mata/nfa/nfa.hh>

using namespace mata::nfa;

// Lineage identifiers: the ids used to name state constants in the proof.
// Each automaton taking part in a product gets an id (e.g. "t1"),
// and every state constant is named after the id of the automaton it belongs to:
// q_<idA>_<i>, p_<idB>_<j>, and product states s_<idP>_<k>. The product mapping fact
// (= s_<idP>_<k> (pair q_<idA>_<i> p_<idB>_<j>)) is therefore the lineage link; Carcara
// checks it wherever the proof uses it.
struct LineageIds {
    std::string a = "t1";  // automaton A
    std::string b = "t2";  // automaton B
    std::string p = "t3";  // product P = A ∩ B
};

// Alethe Proof Emitter implementing the ground-encoding approach for NoodleProof.
// Bridges Mata's procedural C++ graph data structures (Section II.A) into declarative
// SMT-LIB2 problems and Alethe refutation proofs verifiable by unmodified Carcara.
// Writes one certificate (a pair of files). The output files are opened in the
// constructor, so a refused case (exception) can leave partial files behind; the
// caller must delete them. Use one emitter per certificate.
class AletheGroundEmitter {
public:
    AletheGroundEmitter(const std::string& smt_filename, const std::string& alethe_filename)
        : smt_out_(smt_filename), alethe_out_(alethe_filename), step_counter_(0), assume_counter_(0) {}

    // Closure check over the parent automata (run in C++, not in the proof).
    // Epsilon transitions: this check compares symbols of transitions only, so it
    // assumes NFAs without epsilon transitions. It has not been tested on epsilon
    // transitions of Z3-Noodler's regex automata.
    //   (1) every pair (q0, p0) of initial states is a product state, and
    //   (2) for every product state (q, p) and every pair of parent transitions
    //       q -a-> q' in A and p -a-> p' in B, the pair (q', p') is a product state.
    // Together these say the product's state set is closed and contains the initial pairs,
    // so it contains every reachable pair of the parents.
    static bool check_closure(
        const Nfa& aut_a,
        const Nfa& aut_b,
        const std::unordered_map<std::pair<State, State>, State>& prod_map)
    {
        for (State q0 : aut_a.initial) {
            for (State p0 : aut_b.initial) {
                if (!prod_map.contains(std::make_pair(q0, p0))) return false;
            }
        }
        for (const auto& entry : prod_map) {
            State q = entry.first.first;
            State p = entry.first.second;
            for (const auto& spa : aut_a.delta[q]) {
                for (const auto& spb : aut_b.delta[p]) {
                    if (spa.symbol != spb.symbol) continue;
                    for (State qt : spa.targets) {
                        for (State pt : spb.targets) {
                            if (!prod_map.contains(std::make_pair(qt, pt))) return false;
                        }
                    }
                }
            }
        }
        return true;
    }

    // True when an empty-case certificate can be built: the product has no final
    // states, its states are exactly the mapped pairs, no mapped pair has both
    // parents final, and the closure check passes.
    static bool can_certify_empty(
        const Nfa& aut_a,
        const Nfa& aut_b,
        const Nfa& prod,
        const std::unordered_map<std::pair<State, State>, State>& prod_map)
    {
        if (!prod.final.empty()) return false;
        if (prod_map.size() != prod.num_of_states()) return false;
        std::unordered_map<State, std::pair<State, State>> rev;
        for (const auto& [pair, s] : prod_map) rev[s] = pair;
        for (State s = 0; s < prod.num_of_states(); ++s) {
            auto it = rev.find(s);
            if (it == rev.end()) return false;
            if (aut_a.final.contains(it->second.first) && aut_b.final.contains(it->second.second)) return false;
        }
        return check_closure(aut_a, aut_b, prod_map);
    }

    // Emits the ground QF_UF encoding (smt_out_) and the Alethe proof (alethe_out_)
    // for the product automaton prod = A ∩ B, whose state map is prod_map.
    //   is_empty_case = true : the product must be empty. The proof refutes
    //       "some reachable parent pair is accepting". bfs_visited is IGNORED here.
    //       Throws std::runtime_error if the closure/emptiness checks fail.
    //   is_empty_case = false: the non-empty branch. It trusts the caller's
    //       bfs_visited (a reachable set that must contain an accepting pair) and
    //       runs NO closure check; it is used only by the demo, not by the solver.
    //   ids: lineage identifiers that name the constants of A, B and P.
    void emit_product_certificate(
        const Nfa& aut_a,
        const Nfa& aut_b,
        const Nfa& prod,
        const std::unordered_map<std::pair<State, State>, State>& prod_map,
        const std::unordered_set<State>& bfs_visited,
        bool is_empty_case,
        const LineageIds& ids = LineageIds{})
    {
        ids_ = ids;

        // Invert prod_map so we can look up parent pair (q_i, p_j) for any product state s_k
        std::unordered_map<State, std::pair<State, State>> rev_prod_map;
        for (const auto& [pair, s] : prod_map) {
            rev_prod_map[s] = pair;
        }

        // Write SMT-LIB2 header and uninterpreted declarations (QF_UF ground encoding)
        smt_out_ << "(set-logic QF_UF)\n";
        smt_out_ << "(declare-sort State 0)\n";
        smt_out_ << "(declare-sort Sym 0)\n\n";


        // Creation of constants for every Nfa's states, named by lineage id
        for (State q = 0; q < aut_a.num_of_states(); ++q) {
            smt_out_ << "(declare-const " << qn(q) << " State)\n";
        }
        for (State p = 0; p < aut_b.num_of_states(); ++p) {
            smt_out_ << "(declare-const " << pn(p) << " State)\n";
        }
        for (State s = 0; s < prod.num_of_states(); ++s) {
            smt_out_ << "(declare-const " << sn(s) << " State)\n";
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

        // Per parent state: the assumption id of its finality fact, either
        // (final_A q) or (not (final_A q)). The maps are read later by the proof steps.
        // Declares which states are final
        for (State q = 0; q < aut_a.num_of_states(); ++q) {
            if (aut_a.final.contains(q)) {
                h_final_a_id[q] = emit_assertion("(final_A " + qn(q) + ")");
            } else {
                h_not_final_a_id[q] = emit_assertion("(not (final_A " + qn(q) + "))");
            }
        }
        for (State p = 0; p < aut_b.num_of_states(); ++p) {
            if (aut_b.final.contains(p)) {
                h_final_b_id[p] = emit_assertion("(final_B " + pn(p) + ")");
            } else {
                h_not_final_b_id[p] = emit_assertion("(not (final_B " + pn(p) + "))");
            }
        }


        // Lineage facts, per product state s: (= s pair(q,p)) (h_map_id) and the
        // final-state axiom for pair(q,p) (h_final_axiom_id). These are the links
        // that the proof uses to relate a product state to its parents.
        for (State s = 0; s < prod.num_of_states(); ++s) {
            auto [q, p] = rev_prod_map.at(s);
            std::string pair_term = "(pair " + qn(q) + " " + pn(p) + ")";

            h_map_id[s] = emit_assertion("(= " + sn(s) + " " + pair_term + ")");

            std::string axiom = "(= (final_P " + pair_term + ") (and (final_A " + qn(q) + ") (final_B " + pn(p) + ")))";
            h_final_axiom_id[s] = emit_assertion(axiom);
        }

        // Reach facts for the caller's visited set. Used only by the non-empty branch;
        // in the empty branch the set is not asserted (the emptiness proof uses exclusion facts).
        std::unordered_map<State, std::string> h_reach_id;
        if (!is_empty_case) {
            for (State s : bfs_visited) {
                h_reach_id[s] = emit_assertion("(Reach " + sn(s) + ")");
            }
        }

        if (is_empty_case) {
            // EMPTY PRODUCT, WITH CLOSURE FACTS.
            // Reach is the set of parent pairs reachable from the initial pairs.
            //  - Initiation: Reach holds at every initial product state.
            //  - Closure: Reach is preserved along every product edge (as ground clauses).
            //  - Exclusion: every parent pair that is NOT a product state is asserted unreachable.
            // The closure and exclusion facts are checked in C++ by check_closure, not in the
            // proof. The proof then refutes "some reachable pair is accepting" over all parent
            // pairs: product pairs via their non-final derivations, other pairs via exclusion.
            if (!can_certify_empty(aut_a, aut_b, prod, prod_map)) {
                throw std::runtime_error("emit_product_certificate: the product is not closed, has final states, "
                                         "or has a pair with both parents final; no empty-case certificate exists");
            }

            // Initiation facts.
            for (State q0 : aut_a.initial) {
                for (State p0 : aut_b.initial) {
                    State s0 = prod_map.at(std::make_pair(q0, p0));
                    emit_assertion("(Reach " + sn(s0) + ")");
                }
            }

            // Closure facts, one clause per product edge (deduplicated).
            std::set<std::pair<State, State>> closure_edges;
            for (State s = 0; s < prod.num_of_states(); ++s) {
                auto [q, p] = rev_prod_map.at(s);
                for (const auto& spa : aut_a.delta[q]) {
                    for (const auto& spb : aut_b.delta[p]) {
                        if (spa.symbol != spb.symbol) continue;
                        for (State qt : spa.targets) {
                            for (State pt : spb.targets) {
                                State t = prod_map.at(std::make_pair(qt, pt));
                                closure_edges.insert({s, t});
                            }
                        }
                    }
                }
            }
            for (const auto& [s, t] : closure_edges) {
                emit_assertion("(or (not (Reach " + sn(s) + ")) (Reach " + sn(t) + "))");
            }

            // Exclusion facts: parent pairs outside the product are unreachable.
            std::unordered_map<std::string, std::string> h_unreach_id; // keyed by "q,p"
            for (State q = 0; q < aut_a.num_of_states(); ++q) {
                for (State p = 0; p < aut_b.num_of_states(); ++p) {
                    if (prod_map.contains(std::make_pair(q, p))) continue;
                    std::string pair_term = "(pair " + qn(q) + " " + pn(p) + ")";
                    h_unreach_id[std::to_string(q) + "," + std::to_string(p)] =
                        emit_assertion("(not (Reach " + pair_term + "))");
                }
            }

            // Goal: some parent pair is reachable and accepting. One disjunct per parent pair:
            // product pairs use their state id, other pairs use the pair term.
            // One disjunct of the goal, i.e. one candidate accepting pair:
            //   term       the SMT text of the disjunct
            //   s, is_product  for product pairs, the product state id; otherwise unused
            //   q, p       the parent pair (state of A, state of B)
            struct Disjunct { std::string term; State s; bool is_product; State q; State p; };
            std::vector<Disjunct> disjuncts;
            for (State s = 0; s < prod.num_of_states(); ++s) {
                auto [q, p] = rev_prod_map.at(s);
                disjuncts.push_back({"(and (Reach " + sn(s) + ") (final_P " + sn(s) + "))", s, true, q, p});
            }
            for (State q = 0; q < aut_a.num_of_states(); ++q) {
                for (State p = 0; p < aut_b.num_of_states(); ++p) {
                    if (prod_map.contains(std::make_pair(q, p))) continue;
                    std::string pair_term = "(pair " + qn(q) + " " + pn(p) + ")";
                    disjuncts.push_back({"(and (Reach " + pair_term + ") (final_P " + pair_term + "))", 0, false, q, p});
                }
            }

            std::ostringstream disj;
            if (disjuncts.size() == 1) {
                disj << disjuncts[0].term;
            } else {
                disj << "(or";
                for (const auto& d : disjuncts) disj << " " << d.term;
                disj << ")";
            }
            std::string h_goal_accepting = emit_assertion(disj.str());
            smt_out_ << "(check-sat)\n";

            // Rule or: one literal per disjunct, so each can be refuted on its own.
            // Skipped when there is one disjunct.
            std::string t_or = h_goal_accepting;
            if (disjuncts.size() > 1) {
                t_or = next_step();
                alethe_out_ << "(step " << t_or << " (cl";
                for (const auto& d : disjuncts) alethe_out_ << " " << d.term;
                alethe_out_ << ") :rule or :premises (" << h_goal_accepting << "))\n";
            }

            // Refute each disjunct.
            std::vector<std::string> neg_ids;
            for (const auto& d : disjuncts) {
                if (d.is_product) {
                    State s = d.s;
                    bool q_is_non_final = !aut_a.final.contains(d.q);
                    std::string h_not_final_comp =
                        q_is_non_final ? h_not_final_a_id.at(d.q) : h_not_final_b_id.at(d.p);
                    std::string t_not_final_p = emit_prove_not_final_p(
                        s, d.q, d.p, h_map_id.at(s), h_final_axiom_id.at(s), q_is_non_final, h_not_final_comp);

                    // and_pos :args (1) projects the conjunction to its final_P half.
                    std::string t_proj = next_step();
                    alethe_out_ << "(step " << t_proj << " (cl (not (and (Reach " << sn(s)
                                << ") (final_P " << sn(s) << "))) (final_P " << sn(s) << ")) "
                                << ":rule and_pos :args (1))\n";
                    std::string t_neg = next_step();
                    alethe_out_ << "(step " << t_neg << " (cl (not (and (Reach " << sn(s)
                                << ") (final_P " << sn(s) << ")))) "
                                << ":rule resolution :premises (" << t_proj << " " << t_not_final_p << "))\n";
                    neg_ids.push_back(t_neg);
                } else {
                    std::string pair_term = "(pair " + qn(d.q) + " " + pn(d.p) + ")";
                    std::string conj = "(and (Reach " + pair_term + ") (final_P " + pair_term + "))";
                    // and_pos :args (0) projects the conjunction to its Reach half.
                    std::string t_proj = next_step();
                    alethe_out_ << "(step " << t_proj << " (cl (not " << conj << ") (Reach " << pair_term
                                << ")) :rule and_pos :args (0))\n";
                    std::string t_neg = next_step();
                    std::string h_unreach = h_unreach_id.at(std::to_string(d.q) + "," + std::to_string(d.p));
                    alethe_out_ << "(step " << t_neg << " (cl (not " << conj << ")) "
                                << ":rule resolution :premises (" << t_proj << " " << h_unreach << "))\n";
                    neg_ids.push_back(t_neg);
                }
            }

            // Rule resolution: the or-clause against every per-disjunct refutation -> (cl).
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

            std::string h_goal_no_witness = emit_assertion("(not (and (Reach " + sn(s_acc) + ") (final_P " + sn(s_acc) + ")))");
            smt_out_ << "(check-sat)\n";

            std::string h_final_a_q = h_final_a_id.at(q);
            std::string h_final_b_p = h_final_b_id.at(p);
            std::string t_final_p = emit_prove_final_p(
                s_acc, q, p,
                h_map_id.at(s_acc),
                h_final_axiom_id.at(s_acc),
                h_final_a_q,
                h_final_b_p
            );

            // Rule and_neg: produces (cl (and Reach final_P) (not Reach) (not final_P)),
            // which resolves directly with the negated witness goal, (Reach s_acc), and (final_P s_acc).
            std::string t_and_neg = next_step();
            alethe_out_ << "(step " << t_and_neg
                        << " (cl (and (Reach " << sn(s_acc) << ") (final_P " << sn(s_acc) << ")) "
                        << "(not (Reach " << sn(s_acc) << ")) (not (final_P " << sn(s_acc) << "))) "
                        << ":rule and_neg)\n";

            std::string t_empty = next_step();
            alethe_out_ << "(step " << t_empty << " (cl) :rule resolution :premises ("
                        << h_goal_no_witness << " " << t_and_neg << " "
                        << h_reach_id.at(s_acc) << " " << t_final_p << "))\n";
        }
    }

private:
    // Output streams for the SMT problem and the Alethe proof.
    std::ofstream smt_out_;
    std::ofstream alethe_out_;
    // Counters for the proof step names (tN) and assumption names (hN).
    int step_counter_;
    int assume_counter_;
    // Lineage ids used by the naming functions below.
    LineageIds ids_;

    // Lineage-tagged names: qn(i), pn(j), sn(k) give the constant names for states
    // i of A, j of B and k of P, using the ids in ids_.
    std::string qn(State q) const { return "q_" + ids_.a + "_" + std::to_string(q); }
    std::string pn(State p) const { return "p_" + ids_.b + "_" + std::to_string(p); }
    std::string sn(State s) const { return "s_" + ids_.p + "_" + std::to_string(s); }

    // Fresh names for a proof step (tN) and for an assumption (hN).
    std::string next_step() { return "t" + std::to_string(++step_counter_); }
    std::string next_assume() { return "h" + std::to_string(++assume_counter_); }

    // Writes (assert formula) to the SMT problem and (assume hN formula) to the proof,
    // so that the assumption is the same in both. Returns its name hN.
    std::string emit_assertion(const std::string& formula) {
        std::string id = next_assume();
        smt_out_ << "(assert " << formula << ")\n";
        alethe_out_ << "(assume " << id << " " << formula << ")\n";
        return id;
    }

    // Proves (cl (not (final_P s))) for the product state s = pair(q, p), where at
    // least one parent is non-final. Parameters:
    //   h_map          the assumption (= s pair(q,p))
    //   h_axiom        the assumption (= final_P(pair) (and final_A final_B))
    //   q_is_non_final true if q is non-final in A (otherwise p is non-final in B)
    //   h_not_final_comp the assumption that the non-final parent is not final
    // Returns the name of the final clause.
    std::string emit_prove_not_final_p(
        State s, State q, State p,
        const std::string& h_map,
        const std::string& h_axiom,
        bool q_is_non_final,
        const std::string& h_not_final_comp)
    {
        std::string s_name = sn(s);
        std::string q_name = qn(q);
        std::string p_name = pn(p);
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

    // Proves (cl (final_P s)) when q is final in A and p is final in B. Used by the
    // non-empty branch. Parameters are the assumptions named h_final_a, h_final_b
    // (the finality of q and p), plus h_map and h_axiom as in emit_prove_not_final_p.
    // Returns the name of the final clause.
    std::string emit_prove_final_p(
        State s, State q, State p,
        const std::string& h_map,
        const std::string& h_axiom,
        const std::string& h_final_a,
        const std::string& h_final_b)
    {
        std::string s_name = sn(s);
        std::string q_name = qn(q);
        std::string p_name = pn(p);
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
