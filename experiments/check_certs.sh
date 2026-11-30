#!/usr/bin/env bash
# Checks every certificate written by config C with Carcara, one at a time, and writes one
# row per certificate to results/certs.csv. Resumable: certificates that already have a row
# are skipped, so an interrupted run can be restarted.
#
# Usage: experiments/check_certs.sh [--limit N] [--timeout SECONDS]
#   --limit N          check only the first N certificates (for a small trial)
#   --timeout SECONDS  limit for one Carcara run (default: CARCARA_TIMEOUT_S, 60)
#
# For each certificate cert_<n>.smt2.alethe in results/raw/C/<instance>/certs/ it runs
#   carcara check <cert>.smt2.alethe <cert>.smt2
# and records:
#   result       valid    Carcara accepted the proof
#                invalid  Carcara rejected the proof (a failed proof step)
#                error    Carcara could not run or read the files (I/O or parse error)
#                timeout  the time limit was reached
#                oom      the process was killed by the kernel before the time limit
#   check_s      wall-clock seconds of the Carcara run (microsecond resolution)
#   max_rss_kb   peak memory of the Carcara run (GNU time %M)
#   smt_bytes, alethe_bytes   sizes of the two certificate files
# Carcara's own output for each certificate is saved next to it as <cert>.carcara.log.
#
# Carcara prints "invalid" even when it cannot read a file, so the output is parsed:
# "valid" on its own line is the only accepted result, and a line starting with
# "[ERROR] checking failed" is a real rejection.

set -uo pipefail
export LC_ALL=C

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$HERE/config.env"

LIMIT=0
CARCARA_TIMEOUT_S="${CARCARA_TIMEOUT_S:-60}"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --limit)   LIMIT="$2"; shift 2 ;;
        --timeout) CARCARA_TIMEOUT_S="$2"; shift 2 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done

[[ -x "$CARCARA" ]] || { echo "Carcara not found or not executable: $CARCARA" >&2; exit 2; }

CERTS_CSV="${CERTS_CSV:-$RESULTS_DIR/certs.csv}"
HEADER="instance,cert,result,check_s,max_rss_kb,smt_bytes,alethe_bytes"
[[ -s "$CERTS_CSV" ]] || { mkdir -p "$RESULTS_DIR"; echo "$HEADER" > "$CERTS_CSV"; }

# Certificates already checked, keyed "instance/cert".
DONE="$(mktemp)"; LIST="$(mktemp)"
trap 'rm -f "$DONE" "$LIST"' EXIT
awk -F, 'NR > 1 { print $1 "/" $2 }' "$CERTS_CSV" | sort -u > "$DONE"

# All certificates of config C, in a stable order.
find "$RAW_DIR/C" -type f -name 'cert_*.smt2.alethe' | sort > "$LIST"
TOTAL=$(wc -l < "$LIST")
[[ "$LIMIT" -gt 0 ]] && { head -n "$LIMIT" "$LIST" > "$LIST.tmp" && mv "$LIST.tmp" "$LIST"; TOTAL=$(wc -l < "$LIST"); }

echo "Checking $TOTAL certificates, timeout ${CARCARA_TIMEOUT_S}s, results in ${CERTS_CSV#$NP_ROOT/}"
START=$SECONDS; N=0; SKIPPED=0
while IFS= read -r PROOF; do
    N=$((N + 1))
    PROBLEM="${PROOF%.alethe}"
    CERT="$(basename "$PROBLEM" .smt2)"                       # cert_<n>
    INSTANCE="$(basename "$(dirname "$(dirname "$PROOF")")")" # instance id
    if grep -qxF -- "$INSTANCE/$CERT" "$DONE"; then SKIPPED=$((SKIPPED + 1)); continue; fi

    LOG="${PROOF%.smt2.alethe}.carcara.log"
    TIMEF="$(mktemp)"
    T0="${EPOCHREALTIME/./}"
    /usr/bin/time -f "%M" -o "$TIMEF" \
        timeout -k 5 "$CARCARA_TIMEOUT_S" "$CARCARA" check "$PROOF" "$PROBLEM" > "$LOG" 2>&1
    EXIT=$?
    T1="${EPOCHREALTIME/./}"
    US=$((T1 - T0))
    CHECK_S="$(printf '%d.%06d' $((US / 1000000)) $((US % 1000000)))"
    RSS="$(tail -n 1 "$TIMEF")"; rm -f "$TIMEF"

    if [[ "$EXIT" -eq 124 ]]; then
        RESULT="timeout"
    elif [[ "$EXIT" -eq 137 ]]; then
        if awk -v w="$CHECK_S" -v t="$CARCARA_TIMEOUT_S" 'BEGIN { exit !(w + 0 >= t + 0) }'; then
            RESULT="timeout"; else RESULT="oom"; fi
    elif [[ "$EXIT" -eq 0 ]] && grep -qx 'valid' "$LOG"; then
        RESULT="valid"
    elif grep -q '^\[ERROR\] checking failed' "$LOG"; then
        RESULT="invalid"
    else
        RESULT="error"
    fi

    SMT_BYTES=$(stat -c %s "$PROBLEM"); ALETHE_BYTES=$(stat -c %s "$PROOF")
    printf '%s,%s,%s,%s,%s,%s,%s\n' "$INSTANCE" "$CERT" "$RESULT" "$CHECK_S" "$RSS" \
        "$SMT_BYTES" "$ALETHE_BYTES" >> "$CERTS_CSV"

    if (( N % 100 == 0 )); then echo "  $N/$TOTAL checked ($((SECONDS - START)) s elapsed)"; fi
done < "$LIST"

echo "Finished: $TOTAL certificates listed, $SKIPPED skipped (already checked), $((SECONDS - START)) s."
echo "Results by outcome:"
awk -F, 'NR > 1 { c[$3]++ } END { for (k in c) printf "  %s %d\n", k, c[k] }' "$CERTS_CSV" | sort
