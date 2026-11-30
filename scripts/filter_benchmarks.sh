#!/usr/bin/env bash
# Filters the downloaded SMT-LIB benchmarks down to the NoodleProof fallback set:
# instances that are labelled UNSAT and that use only `str.in_re` constraints
# over String variables (no concatenation, length, Int, etc.).
#
# What it does:
#   1. Scans every .smt2 file under benchmarks/non-incremental.
#   2. Writes the paths of the files to keep to benchmarks/fallback-set.txt
#      (sorted, relative to benchmarks/, committed to git).
#   3. Deletes every other .smt2 file, then removes directories left empty.
#
# Re-running it is safe: on an already-filtered tree it keeps every file and
# regenerates the same list.
#
# Usage: scripts/filter_benchmarks.sh [--dry-run]
#   --dry-run  Write the list and print counts, but delete nothing.

set -euo pipefail
export LC_ALL=C

DRY_RUN=0
case "${1:-}" in
    "") ;;
    --dry-run) DRY_RUN=1 ;;
    -h|--help) sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "Unknown argument: $1 (try --dry-run)" >&2; exit 1 ;;
esac

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BENCH="${BENCH_DIR:-$ROOT/benchmarks}"   # override with BENCH_DIR to work on another copy
SRC="$BENCH/non-incremental"
LIST="$BENCH/fallback-set.txt"

if [[ ! -d "$SRC" ]]; then
    echo "Directory not found: $SRC" >&2
    echo "Download the SMT-LIB 2025 non-incremental QF_S and QF_SLIA benchmarks first (see benchmarks/README.md)." >&2
    exit 1
fi

# A file is excluded if it uses any of these string/integer operators, or
# declares anything other than a String constant. What remains is a pure
# conjunction of str.in_re memberships (the fallback scope in PLAN.md).
EXCLUDE_OPS='str\.\+\+|str\.len|str\.at|str\.substr|str\.prefixof|str\.suffixof|str\.contains|str\.indexof|str\.replace|str\.to_int|str\.from_int|str\.to\.int|int\.to\.str|str\.<|str\.is_digit|str\.to_code|str\.from_code'
EXCLUDE_DECLS='\(declare-(const|fun) [^ ]+ (\(.*\) )?(Int|Bool|Real|RegLan)|\(declare-fun [^ ]+ \([^)]+\)|\(define-fun|\(declare-datatype'

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "Scanning $SRC ..."
find "$SRC" -type f -name '*.smt2' -print0 | sort -z > "$TMP/all.z"
TOTAL=$(tr -cd '\0' < "$TMP/all.z" | wc -c)

# Each stage reads NUL-separated paths and passes on the ones that match.
xargs -0 -r grep -lZ -E '^[[:space:]]*\(set-info :status unsat\)' < "$TMP/all.z" \
    | xargs -0 -r grep -lZ -F '(str.in_re' \
    | xargs -0 -r grep -LZ -E "$EXCLUDE_OPS" \
    | xargs -0 -r grep -LZ -E "$EXCLUDE_DECLS" \
    | sort -z > "$TMP/keep.z" || true

KEEP=$(tr -cd '\0' < "$TMP/keep.z" | wc -c)

if [[ "$KEEP" -eq 0 ]]; then
    echo "No instance matched the filter. Refusing to delete anything." >&2
    exit 1
fi

# The list: paths relative to benchmarks/, one per line, sorted.
tr '\0' '\n' < "$TMP/keep.z" | sed "s|^$BENCH/||" > "$LIST"

# Files to delete = all .smt2 files that are not in the keep set.
comm -z -23 "$TMP/all.z" "$TMP/keep.z" > "$TMP/delete.z"
DELETE=$(tr -cd '\0' < "$TMP/delete.z" | wc -c)

echo "Total .smt2 files : $TOTAL"
echo "Kept              : $KEEP"
echo "To delete         : $DELETE"
echo "List written to   : $LIST"
echo "Kept, per family:"
sed -E 's|^non-incremental/([^/]+/[^/]+)/.*|\1|' "$LIST" | sort | uniq -c | sed 's/^/  /'

if [[ "$DRY_RUN" -eq 1 ]]; then
    echo "Dry run: nothing deleted."
    exit 0
fi

xargs -0 -r rm -f -- < "$TMP/delete.z"
find "$SRC" -mindepth 1 -type d -empty -delete
echo "Deleted $DELETE files and removed empty directories."
