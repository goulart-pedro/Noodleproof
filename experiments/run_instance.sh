#!/usr/bin/env bash
# Runs ONE benchmark instance in ONE configuration and appends one row to the raw CSV.
#
# Usage: experiments/run_instance.sh <A|B|C> <instance path relative to benchmarks/>
#
# Raw logs go to results/raw/<config>/<instance id>/ :
#   stdout, stderr   the solver's output
#   time             GNU time output (wall seconds, peak memory in KB)
#   certs/           (config C only) the certificates the solver wrote
#
# CSV columns (see CSV_HEADER below):
#   answer      sat | unsat | unknown | timeout | oom | error
#   exit_code   exit code of the solver (124 or 137 mean it hit the time limit)
#   wall_s      wall-clock seconds (microsecond resolution)
#   max_rss_kb  peak resident memory in KB (GNU time %M)
#   n_certs     number of certificates written (config C, otherwise 0)
#   smt_bytes / alethe_bytes   total size of the .smt2 and .alethe certificate files
#
# The row is appended in one write, so a crash never leaves a half-written row.

set -uo pipefail
export LC_ALL=C

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$HERE/config.env"

CSV_HEADER="config,instance,family,answer,exit_code,wall_s,max_rss_kb,n_certs,smt_bytes,alethe_bytes"

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <A|B|C> <instance path relative to benchmarks/>" >&2
    exit 2
fi
CONFIG="$1"
REL="$2"

case "$CONFIG" in
    A) SOLVER="$SOLVER_A" ;;
    B) SOLVER="$SOLVER_B" ;;
    C) SOLVER="$SOLVER_C" ;;
    *) echo "Unknown configuration: $CONFIG (expected A, B or C)" >&2; exit 2 ;;
esac

INSTANCE="$BENCH_DIR/$REL"
if [[ ! -x "$SOLVER" ]]; then
    echo "Solver not found or not executable for config $CONFIG: $SOLVER" >&2
    exit 2
fi
if [[ ! -f "$INSTANCE" ]]; then
    echo "Instance not found: $INSTANCE" >&2
    exit 2
fi

# Instance id: path without the leading "non-incremental/" and the ".smt2" suffix,
# with "/" replaced by "__", so it is unique and safe as a directory name.
ID="${REL#non-incremental/}"
ID="${ID%.smt2}"
ID="${ID//\//__}"
# Family: the benchmark family directory, for example QF_S/20230329-automatark-lu.
FAMILY="$(dirname "${REL#non-incremental/}")"

OUT="$RAW_DIR/$CONFIG/$ID"
rm -rf "$OUT"
mkdir -p "$OUT"

# Only config C turns the hook on. A and B explicitly unset the variable, so a value
# inherited from the caller's environment cannot leak in.
if [[ "$CONFIG" == "C" ]]; then
    mkdir -p "$OUT/certs"
    HOOK_ENV=(env "NOODLEPROOF_CERT_DIR=$OUT/certs")
else
    HOOK_ENV=(env -u NOODLEPROOF_CERT_DIR)
fi

# Wall time is taken with bash's EPOCHREALTIME (microsecond resolution), because GNU time's
# %e only has 10 ms resolution and many instances finish in 10-100 ms. The same wrapper
# overhead (env, time, timeout start-up, about a millisecond) is present in every config.
# GNU time supplies the peak memory (%M, KB) of the whole process tree below it.
# "timeout" sends SIGTERM at the limit, then SIGKILL after the grace period.
# Z3_ARGS is deliberately unquoted so it splits into separate arguments.
# shellcheck disable=SC2086
T0="${EPOCHREALTIME/./}"
"${HOOK_ENV[@]}" /usr/bin/time -f "%e %M" -o "$OUT/time" \
    timeout -k "$KILL_AFTER_S" "$TIMEOUT_S" "$SOLVER" $Z3_ARGS "$INSTANCE" \
    > "$OUT/stdout" 2> "$OUT/stderr"
EXIT=$?
T1="${EPOCHREALTIME/./}"
US=$((T1 - T0))
WALL="$(printf '%d.%06d' $((US / 1000000)) $((US % 1000000)))"

# GNU time writes "Command exited with non-zero status N" on the first line when the
# command fails, so the numbers are always on the last line. Only the memory is used.
RSS="$(tail -n 1 "$OUT/time" | awk '{ print $2 }')"

# Classify the result. A time-limit kill is detected from the exit code.
FIRST="$(head -n 1 "$OUT/stdout" | tr -d '[:space:]')"
#   124            "timeout" sent SIGTERM at the limit.
#   137 (SIGKILL)  either "timeout" killed it after the grace period (wall time is then at
#                  least the limit), or the kernel's out-of-memory killer did (wall time is
#                  below the limit). The second case is reported as "oom", not "timeout".
if [[ "$EXIT" -eq 124 ]]; then
    ANSWER="timeout"
elif [[ "$EXIT" -eq 137 ]]; then
    if awk -v w="$WALL" -v t="$TIMEOUT_S" 'BEGIN { exit !(w + 0 >= t + 0) }'; then
        ANSWER="timeout"
    else
        ANSWER="oom"
    fi
else
    case "$FIRST" in
        sat|unsat|unknown) ANSWER="$FIRST" ;;
        *) ANSWER="error" ;;
    esac
fi

# Certificate statistics (config C only).
N_CERTS=0; SMT_BYTES=0; ALETHE_BYTES=0
if [[ "$CONFIG" == "C" ]]; then
    shopt -s nullglob
    for f in "$OUT"/certs/cert_*.smt2.alethe; do
        N_CERTS=$((N_CERTS + 1))
        ALETHE_BYTES=$((ALETHE_BYTES + $(stat -c %s "$f")))
        s="${f%.alethe}"
        [[ -f "$s" ]] && SMT_BYTES=$((SMT_BYTES + $(stat -c %s "$s")))
    done
fi

mkdir -p "$RESULTS_DIR"
[[ -s "$RAW_CSV" ]] || echo "$CSV_HEADER" >> "$RAW_CSV"
printf '%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n' \
    "$CONFIG" "$ID" "$FAMILY" "$ANSWER" "$EXIT" "$WALL" "$RSS" \
    "$N_CERTS" "$SMT_BYTES" "$ALETHE_BYTES" >> "$RAW_CSV"
