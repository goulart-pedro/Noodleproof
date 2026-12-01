// alethe_emitter_v2_test.cc
//
// Emitter cases for the closure-checked empty certificate:
//   - a+ ∩ b+ and aa ∩ a are empty: a certificate is written (checked with Carcara
//     by the test runner);
//   - aa ∩ aa and a+ ∩ a+ are nonempty: the emitter must refuse (throws);
//   - a "lying" product (a parent edge leaves the product state set) must be refused
//     by the closure check.
// Helpers: word_chain(w) builds an NFA accepting exactly the word w; a_plus(c) builds
// an NFA accepting c+; run(name, a, b) builds the product, calls the emitter and
// prints "emitted" or "refused".
// Build/run: see tests/run_tests.sh in the test bundle.

#include "../src/examples/intersection/alethe_ground_emitter.hh"
#include <iostream>
static Nfa word_chain(const std::vector<mata::Symbol>& w) { // accepts exactly w
    Nfa a(w.size() + 1); a.initial.insert(0); a.final.insert(w.size());
    for (size_t i = 0; i < w.size(); ++i) a.delta.add(i, w[i], i + 1);
    return a; }
static Nfa a_plus(mata::Symbol c) { Nfa a(2); a.initial.insert(0); a.final.insert(1); a.delta.add(0,c,1); a.delta.add(1,c,1); return a; }
static void run(const char* name, const Nfa& a, const Nfa& b) {
    std::unordered_map<std::pair<State,State>, State> pm;
    Nfa prod = intersection(a, b, EPSILON, &pm);
    try {
        AletheGroundEmitter e(std::string(name)+".smt2", std::string(name)+".smt2.alethe");
        e.emit_product_certificate(a, b, prod, pm, {}, true);
        std::cout << name << ": emitted (empty=" << prod.is_lang_empty() << ")\n";
    } catch (const std::exception& ex) { std::cout << name << ": refused: " << ex.what() << "\n"; }
}
int main() {
    run("v2_a_plus_b_plus", a_plus('a'), a_plus('b'));           // empty
    run("v2_aa_a", word_chain({'a','a'}), word_chain({'a'}));    // empty, 3 product-ish states
    run("v2_aa_aa", word_chain({'a','a'}), word_chain({'a','a'}));// nonempty -> must refuse
    run("v2_aplus_aplus", a_plus('a'), a_plus('a'));             // nonempty -> must refuse
    // Lying product: one state (0,0) only, but the parent edge (0,0)-a->(1,1) leaves it.
    Nfa a = word_chain({'a','a'}), b = word_chain({'a','a'});
    std::unordered_map<std::pair<State,State>, State> pm{{{0,0},0}};
    Nfa lie(1, {0}, {}); lie.delta.add(0,'x',0);                 // empty language, but claimed as product

    try {
        AletheGroundEmitter e("v2_lie.smt2", "v2_lie.smt2.alethe");
        e.emit_product_certificate(a, b, lie, pm, {}, true);
        std::cout << "v2_lie: emitted (BAD)\n";
    } catch (const std::exception& ex) { std::cout << "v2_lie: refused: " << ex.what() << "\n"; }
}
