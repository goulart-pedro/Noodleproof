// chained_lineage_test.cc
//
// What it runs: the chain  a+ ∩ Σ*  then  ∩ b+  (the accumulator starts as the
// universal automaton over {a,b,c}). The first intersection is nonempty, so it
// writes no certificate. The second is empty, so it writes one certificate with
// lineage ids; the c+ step is skipped because the chain is already empty. (The
// earlier description of a+ ∩ b+ ∩ c+ does not match this program.)
//
// What it checks: the lineage ids are used in the certificate names, and the
// manifest records the chain. Carcara is NOT run by this program; check the
// certificate with: carcara check cert_<n>.smt2.alethe cert_<n>.smt2
//
// The session class here (TestCertSession) is a standalone copy of CertSession
// from noodleproof_cert.h, not that class itself; the test does not exercise the
// Z3-Noodler hook.
//
// Build: g++ -std=c++20 chained_lineage_test.cc -I$PREFIX/include -L$PREFIX/lib -lmata -o chained_lineage_test
// Run:   mkdir -p /tmp/noodleproof_chain_test && NOODLEPROOF_CERT_DIR=/tmp/noodleproof_chain_test ./chained_lineage_test

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>
#include <mata/nfa/nfa.hh>

// Use the standalone emitter (outside Z3-Noodler namespace).
#include "../src/examples/intersection/alethe_ground_emitter.hh"

using namespace mata::nfa;

// ---- Minimal CertSession reimplementation for standalone testing ----
// (The real one lives in noodleproof_cert.h under smt::noodler::noodleproof.)

static std::string test_cert_dir() {
    const char* dir = std::getenv("NOODLEPROOF_CERT_DIR");
    return dir ? std::string(dir) : std::string();
}

static unsigned& global_cert_counter() { static unsigned c = 0; return c; }
static unsigned& global_aut_counter()  { static unsigned c = 0; return c; }

struct TestCertSession {
    std::string accumulator_id;

    struct Entry {
        std::string cert_file, id_a, id_b, id_product;
    };
    std::vector<Entry> entries;

    Nfa intersect_and_certify(const Nfa& a, const Nfa& b) {
        std::string id_a = "r" + std::to_string(global_aut_counter()++);
        if (accumulator_id.empty()) {
            accumulator_id = "r" + std::to_string(global_aut_counter()++);
        }
        std::string id_b = accumulator_id;
        std::string id_product = "r" + std::to_string(global_aut_counter()++);

        std::unordered_map<std::pair<State, State>, State> prod_map;
        Nfa prod = intersection(a, b, EPSILON, &prod_map);

        if (!prod.is_lang_empty()) {
            accumulator_id = id_product;
            return prod;
        }

        if (!AletheGroundEmitter::can_certify_empty(a, b, prod, prod_map)) {
            std::cout << "  [skip] not certifiable\n";
            accumulator_id = id_product;
            return prod;
        }

        unsigned cert_id = global_cert_counter()++;
        std::string dir = test_cert_dir();
        std::string base = dir + "/cert_" + std::to_string(cert_id);

        LineageIds ids;
        ids.a = id_a;
        ids.b = id_b;
        ids.p = id_product;
        {
            AletheGroundEmitter emitter(base + ".smt2", base + ".smt2.alethe");
            emitter.emit_product_certificate(a, b, prod, prod_map, {}, true, ids);
        }
        std::cout << "  wrote cert_" << cert_id << ".smt2(.alethe)  ["
                  << id_a << " ∩ " << id_b << " → " << id_product << "]\n";
        entries.push_back({"cert_" + std::to_string(cert_id), id_a, id_b, id_product});
        accumulator_id = id_product;
        return prod;
    }

    void write_manifest(const std::string& path) {
        std::ofstream out(path);
        out << "{\n  \"certificates\": [\n";
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            out << "    { \"file\": \"" << e.cert_file << "\", "
                << "\"a\": \"" << e.id_a << "\", "
                << "\"b\": \"" << e.id_b << "\", "
                << "\"product\": \"" << e.id_product << "\" }"
                << (i + 1 < entries.size() ? "," : "") << "\n";
        }
        out << "  ]\n}\n";
    }
};

// ---- Automaton helpers ----
static Nfa make_x_plus(mata::Symbol c) {
    Nfa a(2); a.initial.insert(0); a.final.insert(1);
    a.delta.add(0, c, 1); a.delta.add(1, c, 1);
    return a;
}

int main() {
    std::string dir = test_cert_dir();
    if (dir.empty()) {
        std::cerr << "Set NOODLEPROOF_CERT_DIR to an existing directory.\n";
        return 1;
    }

    Nfa aut_a = make_x_plus('a');
    Nfa aut_b = make_x_plus('b');
    Nfa aut_c = make_x_plus('c');

    // Universal automaton over {a, b, c}
    Nfa universal(1, {0}, {0});
    universal.delta.add(0, 'a', 0);
    universal.delta.add(0, 'b', 0);
    universal.delta.add(0, 'c', 0);

    TestCertSession session;

    std::cout << "=== Chain: a+ ∩ Σ* (accumulator starts universal) ===\n";
    Nfa acc = session.intersect_and_certify(aut_a, universal);
    std::cout << "  empty=" << acc.is_lang_empty() << "\n";

    std::cout << "=== Chain: (a+ ∩ Σ*) ∩ b+ ===\n";
    acc = session.intersect_and_certify(aut_b, acc);
    std::cout << "  empty=" << acc.is_lang_empty() << "\n";

    if (acc.is_lang_empty()) {
        std::cout << "=== Intersection is empty after step 2 — skipping c+ ===\n";
    } else {
        std::cout << "=== Chain: ((a+ ∩ Σ*) ∩ b+) ∩ c+ ===\n";
        acc = session.intersect_and_certify(aut_c, acc);
        std::cout << "  empty=" << acc.is_lang_empty() << "\n";
    }

    std::string manifest_path = dir + "/test_session.manifest.json";
    session.write_manifest(manifest_path);
    std::cout << "\nManifest: " << manifest_path << "\n";

    // Print manifest
    std::ifstream mf(manifest_path);
    std::cout << mf.rdbuf() << "\n";

    // Print the cert files
    for (const auto& e : session.entries) {
        std::string smt_path = dir + "/" + e.cert_file + ".smt2";
        std::cout << "--- " << e.cert_file << ".smt2 (first 5 lines) ---\n";
        std::ifstream sf(smt_path);
        std::string line;
        for (int i = 0; i < 5 && std::getline(sf, line); ++i)
            std::cout << line << "\n";
    }

    return 0;
}
