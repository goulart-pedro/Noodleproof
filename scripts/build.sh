#!/usr/bin/env bash
# Builds everything the experiments need, from the pinned submodule commits, without
# touching /usr/local and without sudo. Everything goes to build-artifact/ :
#
#   build-artifact/mata-install/      Mata (static library and headers), version pinned by the submodule
#   build-artifact/z3-baseline/z3     Z3-Noodler, unpatched            (configuration A)
#   build-artifact/z3-patched/z3      Z3-Noodler + NoodleProof hook    (configurations B and C)
#   build-artifact/carcara/bin/carcara  the proof checker
#
# experiments/config.env picks these binaries up automatically when they exist.
#
# Steps:
#   1. Check the tools (git, cmake, a C++20 compiler, python3, make, cargo).
#   2. Fetch the submodules at the commits recorded in this repository.
#   3. Build and install Mata (skipped if MATA_PREFIX points at an existing install).
#   4. Export the pinned Z3-Noodler sources twice (git archive, so local edits in the
#      submodule are ignored), apply patches/z3/0001-noodleproof-membership-hook.patch to
#      the second copy, and build the `shell` target (the z3 executable) of each.
#   5. Build and install Carcara with the `release-lto` profile.
#
# Usage: scripts/build.sh [--jobs N] [--only baseline|patched|carcara] [--configure-only]
#   --jobs N          parallel compile jobs (default 2; each Z3 job can need several hundred MB)
#   --only STEP       run only one of: mata, baseline, patched, carcara
#   --configure-only  for the Z3 builds, stop after `cmake` configure (no compilation); used to
#                     check the setup quickly
# Environment:
#   JOBS, ARTIFACT_DIR (default <repo>/build-artifact), MATA_PREFIX (use an installed Mata,
#   for example /usr/local, instead of building one)
#
# Time and memory: a full Z3-Noodler build is long (expect an hour or more per variant on a
# laptop with -j2) and needs about 4 GB of RAM. The two variants are built one after the other.
# Network access is needed for the submodules and for the Rust crates.

set -euo pipefail
export LC_ALL=C

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARTIFACT_DIR="${ARTIFACT_DIR:-$ROOT/build-artifact}"
JOBS="${JOBS:-2}"
ONLY=""
CONFIGURE_ONLY=0
PATCH="$ROOT/patches/z3/0001-noodleproof-membership-hook.patch"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --jobs) JOBS="$2"; shift 2 ;;
        --only) ONLY="$2"; shift 2 ;;
        --configure-only) CONFIGURE_ONLY=1; shift ;;
        -h|--help) sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown argument: $1" >&2; exit 2 ;;
    esac
done
case "$ONLY" in ""|mata|baseline|patched|carcara) ;; *) echo "--only expects mata, baseline, patched or carcara" >&2; exit 2 ;; esac
want() { [[ -z "$ONLY" || "$ONLY" == "$1" ]]; }

log() { printf '\n==> %s\n' "$*"; }
die() { echo "ERROR: $*" >&2; exit 1; }

# ---------------------------------------------------------------------------------------
# 1. Tools
# ---------------------------------------------------------------------------------------
log "Checking tools"
for tool in git cmake make python3 tar; do
    command -v "$tool" > /dev/null || die "missing tool: $tool"
done
CXX="${CXX:-c++}"
command -v "$CXX" > /dev/null || die "missing C++ compiler ($CXX)"
CXX_MAJOR="$("$CXX" -dumpversion | cut -d. -f1)"
[[ "$CXX_MAJOR" =~ ^[0-9]+$ && "$CXX_MAJOR" -ge 13 ]] || die "a C++20 compiler is required (GCC 13 or newer); $CXX reports version $("$CXX" -dumpversion)"
CMAKE_VER="$(cmake --version | head -n 1 | awk '{print $3}')"
[[ "$(printf '%s\n3.16\n' "$CMAKE_VER" | sort -V | head -n 1)" == "3.16" ]] || die "CMake 3.16 or newer is required (found $CMAKE_VER)"
if want carcara; then
    command -v cargo > /dev/null || die "missing tool: cargo (Rust 1.72 or newer)"
fi
echo "c++ $("$CXX" -dumpversion), cmake $CMAKE_VER, python3 $(python3 --version | awk '{print $2}')"

mkdir -p "$ARTIFACT_DIR"

# ---------------------------------------------------------------------------------------
# 2. Submodules at the recorded commits
# ---------------------------------------------------------------------------------------
log "Checking the submodules"
# Fetch them only if some are missing (status prefix "-"). Already populated submodules are not
# touched, so local work in them is never overwritten.
if git -C "$ROOT" submodule status | grep -q '^-'; then
    git -C "$ROOT" submodule update --init --recursive
fi
git -C "$ROOT" submodule status
if git -C "$ROOT" submodule status | grep -q '^+'; then
    echo "NOTE: a submodule is checked out at a commit other than the recorded one (prefix +)." >&2
    echo "      The Z3-Noodler build below still uses the recorded commit." >&2
fi

# ---------------------------------------------------------------------------------------
# 3. Mata
# ---------------------------------------------------------------------------------------
if [[ -n "${MATA_PREFIX:-}" ]]; then
    MATA_INSTALL="$MATA_PREFIX"
    log "Using the installed Mata in $MATA_INSTALL (MATA_PREFIX is set)"
else
    MATA_INSTALL="$ARTIFACT_DIR/mata-install"
    if want mata; then
        log "Building Mata ($(git -C "$ROOT/mata" describe --tags 2>/dev/null || git -C "$ROOT/mata" rev-parse --short HEAD))"
        cmake -S "$ROOT/mata" -B "$ARTIFACT_DIR/mata-build" -DCMAKE_BUILD_TYPE=Release \
              -DCMAKE_INSTALL_PREFIX="$MATA_INSTALL" -DBUILD_TESTING=OFF -DMATA_BUILD_EXAMPLES=OFF
        cmake --build "$ARTIFACT_DIR/mata-build" --parallel "$JOBS"
        cmake --install "$ARTIFACT_DIR/mata-build"
    fi
fi

# ---------------------------------------------------------------------------------------
# 4. Z3-Noodler: baseline and patched
# ---------------------------------------------------------------------------------------
# The commit pinned by this repository (not whatever the submodule has checked out).
Z3_COMMIT="$(git -C "$ROOT" ls-tree HEAD z3-noodler | awk '{print $3}')"
[[ -n "$Z3_COMMIT" ]] || die "cannot find the z3-noodler commit recorded in this repository"

# build_z3 <name> <apply patch: 0|1>
build_z3() {
    local name="$1" patched="$2"
    local src="$ARTIFACT_DIR/src/$name" bld="$ARTIFACT_DIR/$name"
    log "Z3-Noodler ($name) at commit ${Z3_COMMIT:0:9}"
    rm -rf "$src"; mkdir -p "$src"
    git -C "$ROOT/z3-noodler" archive "$Z3_COMMIT" | tar -x -C "$src"
    if [[ "$patched" -eq 1 ]]; then
        [[ -f "$PATCH" ]] || die "patch not found: $PATCH"
        (cd "$src" && git apply "$PATCH")
        echo "applied $(basename "$PATCH")"
    fi
    cmake -S "$src" -B "$bld" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$MATA_INSTALL"
    if [[ "$CONFIGURE_ONLY" -eq 1 ]]; then
        echo "configured $name (--configure-only: not compiling)"
        return
    fi
    # `shell` is the CMake target of the z3 executable (there is no target called "z3").
    cmake --build "$bld" --target shell --parallel "$JOBS"
    [[ -x "$bld/z3" ]] || die "build finished but $bld/z3 does not exist"
    echo "built $bld/z3: $("$bld/z3" --version)"
}

want baseline && build_z3 z3-baseline 0
want patched  && build_z3 z3-patched 1

# ---------------------------------------------------------------------------------------
# 5. Carcara
# ---------------------------------------------------------------------------------------
if want carcara; then
    log "Building Carcara ($(git -C "$ROOT/carcara" describe --tags 2>/dev/null || git -C "$ROOT/carcara" rev-parse --short HEAD))"
    cargo install --locked --profile release-lto --path "$ROOT/carcara/cli" --root "$ARTIFACT_DIR/carcara"
    echo "built $ARTIFACT_DIR/carcara/bin/carcara: $("$ARTIFACT_DIR/carcara/bin/carcara" --version)"
fi

log "Done. Binaries are in $ARTIFACT_DIR"
