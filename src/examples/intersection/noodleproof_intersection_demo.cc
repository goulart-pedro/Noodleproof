// Build: g++ -std=c++20 noodleproof_intersection_demo.cc -I$PREFIX/include -L$PREFIX/lib -lmata -o noodleproof_intersection_demo
// Run:   ./noodleproof_intersection_demo
// Check: carcara check empty_product.alethe empty_product.smt2
//        carcara check nonempty_product.alethe nonempty_product.smt2

// Demo of the intersection emitter with three cases:
//   Case 1: L(a+) ∩ L(b+) is empty. Emitter, empty branch (closure-checked).
//           Writes empty_product.smt2 and empty_product.alethe.
//   Case 2: L(a*b+) ∩ L(b+) is nonempty. Emitter, NON-EMPTY branch. This branch
//           trusts the caller's visited set and runs no closure check; it is a
//           demo of the witness proof, not part of the solver path.
//           Writes nonempty_product.smt2 and nonempty_product.alethe.
//   Case 3: even #a ∩ odd #a is empty, with more than one product state, so the
//           disjunction branch of the proof is exercised. Writes
//           multistate_empty_product.smt2 and multistate_empty_product.alethe.
// Each certificate is checked with Carcara (see the Check lines above).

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

#include "alethe_ground_emitter.hh"

using namespace mata::nfa;

// Helper to create minimal NFA for a*b+ (accepts strings with zero or more 'a's followed by one or more 'b's)
static Nfa make_a_star_b_plus() {
    Nfa aut(2);
    aut.initial.insert(0);
    aut.final.insert(1);
    aut.delta.add(0, 'a', 0);
    aut.delta.add(0, 'b', 1);
    aut.delta.add(1, 'b', 1);
    return aut;
}

// Helper to create minimal NFA for b+ (accepts strings with one or more 'b's)
static Nfa make_b_plus() {
    Nfa aut(2);
    aut.initial.insert(0);
    aut.final.insert(1);
    aut.delta.add(0, 'b', 1);
    aut.delta.add(1, 'b', 1);
    return aut;
}

// Helper to create minimal NFA for a+ (accepts strings with one or more 'a's)
static Nfa make_a_plus() {
    Nfa aut(2);
    aut.initial.insert(0);
    aut.final.insert(1);
    aut.delta.add(0, 'a', 1);
    aut.delta.add(1, 'a', 1);
    return aut;
}

// Tracks the parity of the number of 'a's seen so far ('b' is ignored/self-looped).
// Accepts when that count is even -- state 0 is "even", state 1 is "odd".
static Nfa make_even_a_count() {
    Nfa aut(2);
    aut.initial.insert(0);
    aut.final.insert(0);
    aut.delta.add(0, 'a', 1);
    aut.delta.add(1, 'a', 0);
    aut.delta.add(0, 'b', 0);
    aut.delta.add(1, 'b', 1);
    return aut;
}

// Same automaton shape, but accepts when the count of 'a's is ODD instead.
// Intersecting this with make_even_a_count() is empty (a count can't be both),
// but -- unlike a+ ∩ b+, whose disjoint alphabets kill every transition out of
// the single initial product state -- here BOTH reachable product states have
// real outgoing transitions, so this is the example that actually exercises the
// full BFS-invariant proof over more than one state.
static Nfa make_odd_a_count() {
    Nfa aut(2);
    aut.initial.insert(0);
    aut.final.insert(1);
    aut.delta.add(0, 'a', 1);
    aut.delta.add(1, 'a', 0);
    aut.delta.add(0, 'b', 0);
    aut.delta.add(1, 'b', 1);
    return aut;
}


// Proposal Section II.A.3: BFS Reachability Hook.
static std::unordered_set<State> collect_bfs_reachable(const Nfa& aut) {
    std::unordered_set<State> visited;
    std::queue<State> worklist;
    for (State init : aut.initial) {
        visited.insert(init);
        worklist.push(init);
    }
    while (!worklist.empty()) {
        State curr = worklist.front();
        worklist.pop();
        for (const auto& symbol_post : aut.delta[curr]) {
            for (State next : symbol_post.targets) {
                if (visited.insert(next).second) {
                    worklist.push(next);
                }
            }
        }
    }
    return visited;
}

int main() {
    Nfa aut_ab = make_a_star_b_plus();
    Nfa aut_b  = make_b_plus();
    Nfa aut_a  = make_a_plus();

    // -------------------------------------------------------------------------
    // CASE 1: EMPTY PRODUCT AUTOMATON -> L(a+) ∩ L(b+) = ∅
    // -------------------------------------------------------------------------
    std::unordered_map<std::pair<State, State>, State> empty_prod_map;
    Nfa empty_prod = intersection(aut_a, aut_b, EPSILON, &empty_prod_map);
    std::unordered_set<State> empty_visited = collect_bfs_reachable(empty_prod);

    std::cout << "=== Case 1: Empty Product L(a+) ∩ L(b+) ===\n";
    std::cout << "States: " << empty_prod.num_of_states()
              << ", Final states: " << empty_prod.final.size() << "\n";

    AletheGroundEmitter empty_emitter("empty_product.smt2", "empty_product.alethe");
    empty_emitter.emit_product_certificate(
        aut_a, aut_b, empty_prod, empty_prod_map, empty_visited, /*is_empty_case=*/true);
    std::cout << "Emitted empty_product.smt2 and empty_product.alethe\n\n";

    // -------------------------------------------------------------------------
    // CASE 2: NON-EMPTY PRODUCT AUTOMATON -> L(a*b+) ∩ L(b+) = L(b+) ≠ ∅
    // -------------------------------------------------------------------------
    std::unordered_map<std::pair<State, State>, State> nonempty_prod_map;
    Nfa nonempty_prod = intersection(aut_ab, aut_b, EPSILON, &nonempty_prod_map);
    std::unordered_set<State> nonempty_visited = collect_bfs_reachable(nonempty_prod);

    std::cout << "=== Case 2: Non-Empty Product L(a*b+) ∩ L(b+) ===\n";
    std::cout << "States: " << nonempty_prod.num_of_states()
              << ", Final states: " << nonempty_prod.final.size() << "\n";

    AletheGroundEmitter nonempty_emitter("nonempty_product.smt2", "nonempty_product.alethe");
    nonempty_emitter.emit_product_certificate(
        aut_ab, aut_b, nonempty_prod, nonempty_prod_map, nonempty_visited, /*is_empty_case=*/false);
    std::cout << "Emitted nonempty_product.smt2 and nonempty_product.alethe\n";

    // -------------------------------------------------------------------------
    // CASE 3: EMPTY PRODUCT, MULTIPLE REACHABLE STATES -> "even #a's" ∩ "odd #a's" = ∅
    // Exercises the N > 1 branch of the BFS-invariant proof (Case 1 only ever has
    // one reachable state, so it never actually tests the 'or'-split).
    // -------------------------------------------------------------------------
    Nfa aut_even = make_even_a_count();
    Nfa aut_odd  = make_odd_a_count();

    std::unordered_map<std::pair<State, State>, State> multi_prod_map;
    Nfa multi_prod = intersection(aut_even, aut_odd, EPSILON, &multi_prod_map);
    std::unordered_set<State> multi_visited = collect_bfs_reachable(multi_prod);

    std::cout << "\n=== Case 3: Empty Product, multi-state invariant (even #a's) ∩ (odd #a's) ===\n";
    std::cout << "States: " << multi_prod.num_of_states()
              << ", Reachable: " << multi_visited.size()
              << ", Final states: " << multi_prod.final.size() << "\n";

    AletheGroundEmitter multi_emitter("multistate_empty_product.smt2", "multistate_empty_product.alethe");
    multi_emitter.emit_product_certificate(
        aut_even, aut_odd, multi_prod, multi_prod_map, multi_visited, /*is_empty_case=*/true);
    std::cout << "Emitted multistate_empty_product.smt2 and multistate_empty_product.alethe\n";

    return 0;
}
