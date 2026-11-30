#!/usr/bin/env bash
# Records the environment of an experiment run: machine, tool versions, solver binaries,
# and the exact commits of the submodules. Written to results/env.txt.
#
# Usage: experiments/env_report.sh

set -uo pipefail
export LC_ALL=C

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$HERE/config.env"

mkdir -p "$RESULTS_DIR"
OUT="$RESULTS_DIR/env.txt"

{
    echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "host: $(uname -srvm)"
    echo "cpu: $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | sed 's/^ //') ($(nproc) cores)"
    echo "memory: $(free -m | awk '/^Mem:/ {print $2 " MB"}')"
    echo
    echo "timeout_s: $TIMEOUT_S"
    echo "z3_args: $Z3_ARGS"
    echo
    echo "project commit: $(git -C "$NP_ROOT" rev-parse HEAD 2>/dev/null)"
    for m in z3-noodler mata carcara; do
        echo "$m commit: $(git -C "$NP_ROOT/$m" rev-parse HEAD 2>/dev/null)  (local changes: $(git -C "$NP_ROOT/$m" status --short 2>/dev/null | wc -l) files)"
    done
    echo
    for c in A B C; do
        v="SOLVER_$c"; bin="${!v}"
        if [[ -x "$bin" ]]; then
            echo "solver $c: $bin"
            echo "  sha256: $(sha256sum "$bin" | cut -d' ' -f1)"
            echo "  version: $("$bin" --version 2>&1 | head -n 1)"
        else
            echo "solver $c: $bin (not found)"
        fi
    done
    echo
    echo "carcara: $CARCARA"
    [[ -x "$CARCARA" ]] && echo "  version: $("$CARCARA" --version 2>&1 | head -n 1)"
    echo "g++: $(g++ --version 2>&1 | head -n 1)"
    echo "cmake: $(cmake --version 2>&1 | head -n 1)"
    echo "rustc: $(rustc --version 2>&1 | head -n 1)"
    echo "python3: $(python3 --version 2>&1)"
    echo "bash: ${BASH_VERSION}"
    echo "GNU time: $(/usr/bin/time --version 2>&1 | head -n 1)"
} > "$OUT"

echo "Wrote ${OUT#$NP_ROOT/}"
