#!/usr/bin/env bash
# Reproduces the experiments end to end: build, benchmarks, runs A/B/C, certificate check,
# analysis. Results go to a NEW directory (default results-reproduced/), never over results/.
#
# Steps:
#   1. scripts/build.sh              build Mata, Z3-Noodler (unpatched and patched), Carcara
#   2. scripts/download_benchmarks.sh  fetch and filter the benchmarks (skipped if present)
#   3. experiments/env_report.sh     record machine, versions, commits and solver hashes
#   4. experiments/run_all.sh A, B, C  run the 5,202 instances in each configuration
#   5. experiments/check_certs.sh    check every certificate of configuration C with Carcara
#   6. experiments/analyze.py        tables, figures and summary in <results>/analysis/
#
# Usage: ./reproduce.sh [--results DIR] [--limit N] [--skip-build] [--skip-benchmarks] [--jobs N]
#   --results DIR      output directory (default: results-reproduced)
#   --limit N          run only the first N instances (a quick smoke test, about a minute for N=20)
#   --skip-build       use the solvers and Carcara that experiments/config.env finds
#                      (build-artifact/, else /usr/local/bin/z3, z3-noodler/build/z3, ~/.cargo/bin)
#   --skip-benchmarks  do not check for or download the benchmarks
#   --jobs N           compile jobs for scripts/build.sh (default 2)
#
# The full run takes about 30 minutes on the reference machine (A 435 s, B 407 s, C 527 s,
# Carcara 268 s), plus the build, which takes much longer. Run it on an idle machine and do
# not run anything else meanwhile: timings are measured one instance at a time.

set -euo pipefail
export LC_ALL=C

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RESULTS="$ROOT/results-reproduced"
LIMIT=0
BUILD=1
BENCH=1
JOBS="${JOBS:-2}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --results) RESULTS="$(realpath -m "$2")"; shift 2 ;;
        --limit) LIMIT="$2"; shift 2 ;;
        --skip-build) BUILD=0; shift ;;
        --skip-benchmarks) BENCH=0; shift ;;
        --jobs) JOBS="$2"; shift 2 ;;
        -h|--help) sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done

log() { printf '\n==> %s\n' "$*"; }
export RESULTS_DIR="$RESULTS"
START=$SECONDS

if [[ -e "$RESULTS/raw.csv" ]]; then
    echo "Note: $RESULTS/raw.csv already exists. Finished instances are skipped (the runs resume)."
fi

if [[ "$BUILD" -eq 1 ]]; then
    log "1. Build"
    "$ROOT/scripts/build.sh" --jobs "$JOBS"
fi

if [[ "$BENCH" -eq 1 ]]; then
    log "2. Benchmarks"
    MISSING=0
    while IFS= read -r REL; do
        [[ -f "$ROOT/benchmarks/$REL" ]] || { MISSING=1; break; }
    done < "$ROOT/benchmarks/fallback-set.txt"
    if [[ "$MISSING" -eq 1 ]]; then
        "$ROOT/scripts/download_benchmarks.sh"
    else
        echo "All $(wc -l < "$ROOT/benchmarks/fallback-set.txt") instances of fallback-set.txt are present."
    fi
fi

# The paths the experiments will use (config.env prefers build-artifact/).
source "$ROOT/experiments/config.env"
for f in "$SOLVER_A" "$SOLVER_B" "$CARCARA"; do
    [[ -x "$f" ]] || { echo "ERROR: not found or not executable: $f (run without --skip-build?)" >&2; exit 1; }
done
if [[ "$(sha256sum "$SOLVER_A" | cut -d' ' -f1)" == "$(sha256sum "$SOLVER_B" | cut -d' ' -f1)" ]]; then
    echo "ERROR: the baseline and the patched solver are the same file; the comparison would be empty." >&2
    exit 1
fi

log "3. Environment report"
"$ROOT/experiments/env_report.sh"

LIMIT_ARGS=()
[[ "$LIMIT" -gt 0 ]] && LIMIT_ARGS=(--limit "$LIMIT")
for CFG in A B C; do
    log "4. Configuration $CFG"
    "$ROOT/experiments/run_all.sh" "$CFG" "${LIMIT_ARGS[@]}"
done

log "5. Checking the certificates with Carcara"
"$ROOT/experiments/check_certs.sh"

log "6. Analysis"
python3 "$ROOT/experiments/analyze.py" --results "$RESULTS" > "$RESULTS/analysis-stdout.txt"
tail -n 12 "$RESULTS/analysis/summary.txt"

log "Finished in $((SECONDS - START)) s. Results: $RESULTS"
echo "  raw data:   $RESULTS/raw.csv, $RESULTS/certs.csv"
echo "  summary:    $RESULTS/analysis/summary.txt"
echo "  tables:     $RESULTS/analysis/tables.tex"
echo "  figures:    $RESULTS/analysis/*.pdf"
