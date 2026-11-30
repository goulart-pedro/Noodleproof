#!/usr/bin/env bash
# Rebuilds the benchmark set used in the experiments, exactly.
#
# Steps:
#   1. Downloads the QF_S and QF_SLIA archives of the SMT-LIB 2025 non-incremental release
#      (Zenodo record 16740866, DOI 10.5281/zenodo.16740866) into benchmarks/.download/.
#   2. Verifies the MD5 checksum of each archive against the value published by Zenodo.
#   3. Unpacks them into benchmarks/non-incremental/ (about 2.5 GB).
#   4. Runs scripts/filter_benchmarks.sh, which keeps only the UNSAT instances that use
#      nothing but `str.in_re` over String constants, deletes the rest, and rewrites
#      benchmarks/fallback-set.txt.
#   5. Checks that the rewritten fallback-set.txt is identical to the one in git, i.e. that
#      the set is exactly the one used for the results.
#
# Usage: scripts/download_benchmarks.sh [--no-filter]
#   --no-filter  stop after unpacking (steps 1-3); keeps all 106k files
#
# Environment: BENCH_DIR (default: <repo>/benchmarks) is where everything is placed.
# Requires: curl, zstd, tar, md5sum.

set -euo pipefail
export LC_ALL=C

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BENCH="${BENCH_DIR:-$ROOT/benchmarks}"
RECORD="16740866"
BASE_URL="https://zenodo.org/api/records/$RECORD/files"

# Archive name and the MD5 published by Zenodo for record 16740866.
ARCHIVES=(
    "QF_S.tar.zst   22c3c79ddd6bbcb2be5a9cae8b3ffdcf"
    "QF_SLIA.tar.zst faa6d8dd5ba361b0429429e0e19306ea"
)

FILTER=1
case "${1:-}" in
    "") ;;
    --no-filter) FILTER=0 ;;
    -h|--help) sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "Unknown argument: $1" >&2; exit 2 ;;
esac

for tool in curl zstd tar md5sum; do
    command -v "$tool" > /dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
done

mkdir -p "$BENCH/.download"
cd "$BENCH"

# The unpacked QF_S and QF_SLIA sets take about 2.5 GB. Check the free space first, because
# a full disk (for example a small tmpfs) would otherwise leave a partly unpacked tree.
NEED_KB=$((4 * 1024 * 1024))
FREE_KB="$(df -Pk "$BENCH" | awk 'NR == 2 { print $4 }')"
if [[ "$FREE_KB" -lt "$NEED_KB" ]]; then
    echo "Not enough free space in $BENCH: need about 4 GB, have $((FREE_KB / 1024)) MB." >&2
    exit 1
fi

for entry in "${ARCHIVES[@]}"; do
    read -r NAME MD5 <<< "$entry"
    FILE=".download/$NAME"
    if [[ -f "$FILE" ]] && [[ "$(md5sum "$FILE" | cut -d' ' -f1)" == "$MD5" ]]; then
        echo "$NAME: already downloaded, checksum OK"
    else
        echo "$NAME: downloading ..."
        curl -fSL --progress-bar --retry 3 -o "$FILE" "$BASE_URL/$NAME/content"
        GOT="$(md5sum "$FILE" | cut -d' ' -f1)"
        if [[ "$GOT" != "$MD5" ]]; then
            echo "$NAME: checksum mismatch (expected $MD5, got $GOT)" >&2
            exit 1
        fi
        echo "$NAME: checksum OK"
    fi
    echo "$NAME: unpacking ..."
    # The archives contain paths of the form non-incremental/<LOGIC>/...
    tar --zstd -xf "$FILE" -C "$BENCH"
done

echo "Unpacked $(find "$BENCH/non-incremental" -name '*.smt2' | wc -l) .smt2 files."

if [[ "$FILTER" -eq 0 ]]; then
    echo "Skipping the filter (--no-filter)."
    exit 0
fi

# The filter rewrites fallback-set.txt, so keep the committed version for the comparison.
LIST="$BENCH/fallback-set.txt"
EXPECTED="$(mktemp)"
trap 'rm -f "$EXPECTED"' EXIT
if [[ -f "$LIST" ]]; then cp "$LIST" "$EXPECTED"; else : > "$EXPECTED"; fi

BENCH_DIR="$BENCH" "$ROOT/scripts/filter_benchmarks.sh"

if [[ ! -s "$EXPECTED" ]]; then
    echo "No previous fallback-set.txt to compare with."
elif cmp -s "$EXPECTED" "$LIST"; then
    echo "OK: fallback-set.txt is identical to the previous list ($(wc -l < "$LIST") instances)."
else
    echo "WARNING: the new fallback-set.txt differs from the previous one." >&2
    diff "$EXPECTED" "$LIST" | head -10 >&2
    exit 1
fi
