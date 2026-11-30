# NoodleProof

NoodleProof adds proof logging to the regex-membership reasoning of [Z3-Noodler](https://github.com/VeriFIT/z3-noodler), an SMT solver for strings that uses finite automata (through the [Mata](https://github.com/VeriFIT/mata) library). When Z3-Noodler intersects the regular expressions that constrain a string variable and finds the intersection empty, it answers `unsat` and does not say why. With NoodleProof enabled, the solver also writes a certificate for each empty intersection: an SMT-LIB file that encodes the product automaton, and an [Alethe](https://verit.loria.fr/documentation/alethe-spec.pdf) proof of its emptiness. The independent checker [Carcara](https://github.com/ufmg-smite/carcara) validates the proof.

The scope is the fallback scope of the project proposal (`NoodleProof.pdf`): `str.in_re` constraints on one variable, intersection and emptiness. Equations, quotients and length constraints are not covered.

## What is trusted

A valid certificate does not make the solver's `unsat` fully trustworthy. Read this before relying on the results.

- **Checked by Carcara:** that no state of the product automaton is accepting, given the facts the certificate states about the two parent automata (which of their states are final) and about how product states pair parent states.
- **Checked in C++, not by Carcara:** that the set of product states contains every initial pair of parent states and is closed under the parents' transitions (`check_closure` in the emitter). If this check were wrong, a certificate could still be accepted. Removing the closure clauses from a certificate does not make Carcara reject it, because the proof does not use them.
- **Assumed by the certificate:** the facts `s = pair(q, p)` that name product states, and the parent automata themselves (the conversion from regular expressions to automata).
- **Trusted:** Mata's product construction (only through the C++ checks above) and the emitter code itself.

Only the first empty intersection in a chain of intersections is certified. Certificates grow with the number of pairs of parent states (about 600 bytes per pair).

## Layout

| Path | Contents |
|---|---|
| `src/examples/intersection/alethe_ground_emitter.hh` | The certificate emitter (`AletheGroundEmitter`): turns two Mata automata and their product into an `.smt2` problem and an Alethe proof. |
| `src/examples/intersection/noodleproof_intersection_demo.cc` | Standalone demo with three hand-made automata pairs. |
| `src/examples/carcara/` | A valid and an invalid proof, to check that Carcara runs. |
| `patches/z3/0001-noodleproof-membership-hook.patch` | The change to Z3-Noodler: the hook in the membership procedure, `noodleproof_cert.h` (hook and `CertSession`) and a copy of the emitter. |
| `patches/mata/noodleproof-banner.patch` | Optional startup banner for Mata. Not used. |
| `tests/` | `alethe_emitter_v2_test.cc` (empty, non-empty and inconsistent products) and `chained_lineage_test.cc` (lineage ids across a chain). |
| `benchmarks/` | The benchmark list (`fallback-set.txt`) and instructions. The instance files are not stored. |
| `scripts/` | `build.sh`, `download_benchmarks.sh`, `filter_benchmarks.sh`. |
| `experiments/` | `run_instance.sh`, `run_all.sh`, `check_certs.sh`, `env_report.sh`, `analyze.py`, `config.env`. |
| `results/` | Raw data and analysis of the reported run (`raw.csv`, `certs.csv`, `env_*.txt`, `analysis/`). |
| `reproduce.sh` | Runs the whole pipeline. |
| `mata/`, `z3-noodler/`, `carcara/` | Git submodules, pinned to the versions used (Mata v1.32.37, Z3-Noodler commit `06e5c132a`, Carcara 1.1.0). |

## Requirements

Linux. The reported results were produced on Ubuntu 26.04 under WSL2, on an Intel i5-10210U with 3.8 GB of RAM. At least 4 GB of RAM and 6 GB of free disk space are recommended (the benchmarks take 2.5 GB, and about 2 GB more are needed for the certificates of a full run).

| Tool | Version used | Needed for |
|---|---|---|
| git | 2.53.0 | submodules, patch |
| GCC (C++20) | 15.2.0 (13 or newer is required) | Mata, Z3-Noodler |
| CMake | 4.2.3 (3.16 or newer) | Mata, Z3-Noodler |
| GNU make | 4.4.1 | build |
| Python 3 | 3.14.4 | Z3 build, `analyze.py` |
| Rust and Cargo | rustc 1.100.1 (1.72 or newer) | Carcara |
| curl, zstd, tar, md5sum | curl 8.18.0, zstd 1.5.7, tar 1.35 | benchmark download |
| GNU time (`/usr/bin/time`) | any | peak memory in the runs |
| matplotlib | 3.10.7 | figures (optional; tables and CSVs do not need it) |
| Network access | | submodules, Rust crates, benchmark download |

## Build

```bash
git clone --recurse-submodules <this repository> noodleproof
cd noodleproof
scripts/build.sh --jobs 2
```

This builds Mata, two copies of Z3-Noodler (unpatched, and with the patch applied), and Carcara, all inside `build-artifact/`. It does not install anything and needs no `sudo`. The submodule `z3-noodler` is not modified: its pinned sources are exported with `git archive`, and the patch is applied to the copy. Expect the two Z3-Noodler builds to take an hour or more each on a laptop. Use `--only baseline`, `--only patched`, `--only mata` or `--only carcara` to build one part. `scripts/build.sh --help` lists all options.

Outputs:

- `build-artifact/z3-baseline/z3`: unpatched solver (configuration A)
- `build-artifact/z3-patched/z3`: solver with the NoodleProof hook (configurations B and C)
- `build-artifact/carcara/bin/carcara`: the proof checker

`experiments/config.env` uses these binaries when they exist. Every path can be overridden with the environment variables `SOLVER_A`, `SOLVER_B`, `SOLVER_C` and `CARCARA`.

## Benchmarks

```bash
scripts/download_benchmarks.sh
```

Downloads the QF_S and QF_SLIA archives of the [SMT-LIB 2025 non-incremental release](https://zenodo.org/records/16740866), verifies their MD5 checksums, unpacks them into `benchmarks/non-incremental/` and runs `scripts/filter_benchmarks.sh`. The filter keeps the 5,202 instances that are labelled `unsat` and use only `str.in_re` over String constants, deletes all other files, and rewrites `benchmarks/fallback-set.txt`. The script then checks that the rewritten list is identical to the committed one. All 5,202 kept instances come from `QF_S/20230329-automatark-lu`. See `benchmarks/README.md` for the filter rules.

## Running the experiments

The full pipeline (build, benchmarks, runs, checks, analysis):

```bash
./reproduce.sh --jobs 2
```

It writes to `results-reproduced/`, not over `results/`. A quick smoke test, once the build exists:

```bash
./reproduce.sh --skip-build --limit 20
```

Run the full experiment on an idle machine: instances are run one at a time and timed, so other load changes the numbers. The individual steps are:

```bash
experiments/env_report.sh          # machine, versions, commits, solver hashes
experiments/run_all.sh A           # unpatched solver
experiments/run_all.sh B           # patched solver, hook off
experiments/run_all.sh C           # patched solver, hook on (writes certificates)
experiments/check_certs.sh         # Carcara on every certificate from C
python3 experiments/analyze.py     # summary, tables, figures in results/analysis/
```

`run_all.sh` takes `--limit N` and `--list FILE`, and resumes where it stopped. Set `RESULTS_DIR` to write somewhere other than `results/`. The timeout is 60 s per instance (`TIMEOUT_S`).

The three configurations are:

- **A**: the unmodified Z3-Noodler.
- **B**: the patched solver with `NOODLEPROOF_CERT_DIR` unset. The hook is present but does nothing, so B measures the cost of the patch alone, and its answers must equal A's.
- **C**: the patched solver with `NOODLEPROOF_CERT_DIR` set to a per-instance directory. Each empty intersection is written there as `cert_<n>.smt2` and `cert_<n>.smt2.alethe`.

### Output files

| File | Contents |
|---|---|
| `raw.csv` | One row per configuration and instance: answer (`unsat`, `sat`, `unknown`, `timeout`, `oom`, `error`), exit code, wall time, peak memory, number and size of certificates. |
| `certs.csv` | One row per certificate: Carcara result (`valid`, `invalid`, `error`, `timeout`, `oom`), check time, memory, sizes. |
| `env.txt` | Machine, tool versions, submodule commits, solver hashes. |
| `raw/<config>/<instance>/` | Solver output, time, and (config C) the certificates. Several GB, not stored in git. |
| `analysis/summary.txt` | Every number of the analysis, with its definition. |
| `analysis/tables.tex` | LaTeX tables. |
| `analysis/*.pdf`, `*.png`, `*.csv` | Figures and their plot data. |

In `results/`, the environment reports are stored as `env_A.txt`, `env_B.txt` and `env_C.txt` (one per stage of the run).

## Checking one certificate by hand

```bash
mkdir -p /tmp/cert && NOODLEPROOF_CERT_DIR=/tmp/cert build-artifact/z3-patched/z3 smt.string_solver=noodler \
    benchmarks/non-incremental/QF_S/20230329-automatark-lu/instance06000.smt2
build-artifact/carcara/bin/carcara check /tmp/cert/cert_0.smt2.alethe /tmp/cert/cert_0.smt2
```

The solver prints `unsat` and a `[NoodleProof] ... wrote certificate` line on stderr, and Carcara prints `valid`. To see Carcara reject a proof: `carcara check src/examples/carcara/bad.smt2.alethe src/examples/carcara/unsat.smt2`.

## Tests and the demo

The emitter is a header that depends on Mata. With the Mata installed by `scripts/build.sh`:

```bash
M=build-artifact/mata-install
g++ -std=c++20 -I$M/include tests/alethe_emitter_v2_test.cc $(find $M -name libmata.a) -o /tmp/emitter_test
(cd /tmp && ./emitter_test)      # writes v2_*.smt2 and v2_*.smt2.alethe in the current directory
```

Expected: `v2_a_plus_b_plus` and `v2_aa_a` are emitted (check them with Carcara: `valid`), and `v2_aa_aa`, `v2_aplus_aplus` and `v2_lie` are refused, because their products are non-empty or inconsistent. The refused cases leave partial files behind. The same compile line works for `tests/chained_lineage_test.cc` and for `src/examples/intersection/noodleproof_intersection_demo.cc`. The demo writes `empty_product`, `nonempty_product` and `multistate_empty_product` as `<name>.smt2` and `<name>.alethe` in the current directory; `carcara check <name>.alethe <name>.smt2` reports `valid` for all three.

## Reported results

The run in `results/` (5,202 instances, one run per configuration, 60 s timeout) gave the following. `results/analysis/summary.txt` has the full list.

- A, B and C answer `unsat` on the same 5,200 instances. On the other two (`instance09108`, `instance11169`) every configuration hits the time or memory limit, using about 3 GB.
- C wrote 3,547 certificates, one for each of 3,547 instances (68.2% of 5,200). Carcara accepted all 3,547. The 1,653 other instances got no certificate. 1,635 of them contain a positive membership in a plain literal string, and the solver answers them without reaching the hook. The solver path for these has not been traced. The other 18 are unexplained.
- Total time over the 5,200 common instances: A 179.6 s, B 181.4 s, C 229.1 s. Most instances take about 20 ms, so single-instance ratios are noisy. Peak memory is unchanged (median 37 MB).
- Certificates: median 320 KB, maximum 51 MB, 2.1 GB in total. Carcara checks them in a median of 26 ms (maximum 4.8 s).
- One data point was corrected by hand: `instance11169` in configuration A was first labelled `timeout`, and `dmesg` showed the kernel's out-of-memory killer ended it. It is labelled `oom`. `run_instance.sh` now labels such kills `oom` by itself.

## Known limitations

- One benchmark family (AutomataArk regular-expression queries), regex only.
- Closure of the state set is checked in C++, not in the proof (see "What is trusted").
- Only the first empty intersection of a chain is certified, and certificates of a chain are not linked to each other or to the `str.in_re` terms.
- Whether the closure check is correct for automata with epsilon transitions has not been tested.
- Timings are single runs on a laptop.
- The full build from scratch (`scripts/build.sh`) has not been run end to end by the authors: the configuration step was checked for both Z3-Noodler variants, but the Mata build, the compilation of the two solvers and the Carcara installation were not repeated through the script. The reported results used a Z3-Noodler with the same patch built in place, and Mata and Carcara installed by hand from the same submodule commits.
