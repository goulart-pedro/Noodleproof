#!/usr/bin/env bash
# Runs every instance of the list in ONE configuration, sequentially (one at a time, so
# timings are not distorted by load). Resumable: instances that already have a row for
# this configuration in results/raw.csv are skipped, so an interrupted run can be restarted.
#
# Usage: experiments/run_all.sh <A|B|C> [--list FILE] [--limit N]
#   --list FILE   instance list (default: benchmarks/fallback-set.txt)
#   --limit N     run only the first N instances of the list (for small batches)
#
# Examples:
#   experiments/run_all.sh A --limit 20      # small batch of the baseline
#   experiments/run_all.sh A                 # full baseline

set -uo pipefail
export LC_ALL=C

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$HERE/config.env"

if [[ $# -lt 1 ]]; then
    sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
fi
CONFIG="$1"; shift
LIST="$INSTANCE_LIST"
LIMIT=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --list)  LIST="$2"; shift 2 ;;
        --limit) LIMIT="$2"; shift 2 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done
case "$CONFIG" in A|B|C) ;; *) echo "Unknown configuration: $CONFIG (expected A, B or C)" >&2; exit 2 ;; esac
[[ -f "$LIST" ]] || { echo "Instance list not found: $LIST" >&2; exit 2; }

# Instances already done in this configuration (column 1 = config, column 2 = instance id).
DONE="$(mktemp)"
trap 'rm -f "$DONE"' EXIT
if [[ -s "$RAW_CSV" ]]; then
    awk -F, -v c="$CONFIG" 'NR > 1 && $1 == c { print $2 }' "$RAW_CSV" | sort -u > "$DONE"
fi

if [[ "$LIMIT" -gt 0 ]]; then
    mapfile -t INSTANCES < <(head -n "$LIMIT" "$LIST")
else
    mapfile -t INSTANCES < "$LIST"
fi
TOTAL=${#INSTANCES[@]}

echo "Config $CONFIG: $TOTAL instances, timeout ${TIMEOUT_S}s, results in ${RAW_CSV#$NP_ROOT/}"
START=$SECONDS
COUNT=0; SKIPPED=0; FAILED=0
for REL in "${INSTANCES[@]}"; do
    COUNT=$((COUNT + 1))
    ID="${REL#non-incremental/}"; ID="${ID%.smt2}"; ID="${ID//\//__}"
    if grep -qxF -- "$ID" "$DONE"; then
        SKIPPED=$((SKIPPED + 1))
        continue
    fi
    if ! "$HERE/run_instance.sh" "$CONFIG" "$REL"; then
        echo "run_instance.sh failed for $REL" >&2
        FAILED=$((FAILED + 1))
    fi
    if (( COUNT % 50 == 0 )); then
        echo "  $COUNT/$TOTAL done ($((SECONDS - START)) s elapsed)"
    fi
done

echo "Finished config $CONFIG: $TOTAL listed, $SKIPPED skipped (already done), $FAILED failed to run, $((SECONDS - START)) s."
