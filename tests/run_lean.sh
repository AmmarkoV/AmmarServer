#!/bin/bash
# Check the Lean proofs in tests/proofs/lean and that the models they are about behave like the C code.
#
#   ./tests/run_lean.sh
#
# 1. lake build checks every theorem, and none may rest on "sorry" or any axiom beyond Lean's standard ones.
# 2. compare.c, linked with the real library sources, answers every short input and Compare.lean checks that the
#    models give the same answers. The proofs say nothing about the C code without this step.
#
# Lean is installed with elan (https://lean-lang.org), found through PATH, ELAN_HOME or the paths below.
# Exit status: 0 when everything holds. Output of step 1: build/lean/build.log.

set -u

SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" && pwd )"
REPO_ROOT="$( cd "$SCRIPT_DIR/.." && pwd )"
PROOFS="$SCRIPT_DIR/proofs/lean"
OUT_DIR="$REPO_ROOT/build/lean"
LIBRARY="${AMMARSERVER_LIBRARY_SOURCE:-$REPO_ROOT/src/AmmServerlib}"

if ! command -v lake >/dev/null; then
  for home in "${ELAN_HOME:-}" "$HOME/.elan" /media/ammar/AmmarKriti/lean/elan; do
    if [ -n "$home" ] && [ -x "$home/bin/lake" ]; then export ELAN_HOME="$home" PATH="$home/bin:$PATH"; break; fi
  done
fi
command -v lake >/dev/null || { echo "Lean is not installed, see the top of this script" >&2; exit 1; }
export LEAN_NUM_THREADS="${LEAN_NUM_THREADS:-2}"

mkdir -p "$OUT_DIR"
cd "$PROOFS" || exit 1

echo "Checking the proofs..."
if ! lake build > "$OUT_DIR/build.log" 2>&1; then
  grep -A15 '^error' "$OUT_DIR/build.log" | head -60
  exit 1
fi
lake env lean Axioms.lean > "$OUT_DIR/axioms.log" 2>&1 || { cat "$OUT_DIR/axioms.log"; exit 1; }
if grep -qE 'sorryAx|ofReduceBool|trustCompiler' "$OUT_DIR/axioms.log"; then
  echo "  a theorem is not fully proven:"; grep -E 'sorryAx|ofReduceBool|trustCompiler' "$OUT_DIR/axioms.log"; exit 1
fi
echo "  $(grep -c "^'" "$OUT_DIR/axioms.log") main theorems hold"

echo "Comparing the C code with the models..."
gcc -O2 -w -D_GNU_SOURCE -ffunction-sections -Wl,--gc-sections -Wl,--unresolved-symbols=ignore-all \
    -I "$LIBRARY" compare.c -o "$OUT_DIR/compare_c" || exit 1
"$OUT_DIR/compare_c" 2>/dev/null | .lake/build/bin/compare
