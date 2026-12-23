#!/bin/bash
# Prove memory safety and the properties written in tests/proofs/cbmc/*.c with CBMC, for every input up to the
# size (-DN) given in the first line of each harness.
#
#   ./tests/run_cbmc.sh                # every harness
#   ./tests/run_cbmc.sh header_block   # only some of them
#
# One harness runs at a time and each is limited to 6 GB of memory (CBMC_MEMORY_KB) and 3 minutes
# (CBMC_TIMEOUT). Full output: build/cbmc/<harness>.log. Exit status: 1 unless every proof succeeds.

set -u

SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" && pwd )"
REPO_ROOT="$( cd "$SCRIPT_DIR/.." && pwd )"
PROOFS="$SCRIPT_DIR/proofs/cbmc"
OUT_DIR="$REPO_ROOT/build/cbmc"

command -v cbmc >/dev/null || { echo "cbmc is not installed (apt-get install cbmc)" >&2; exit 1; }
mkdir -p "$OUT_DIR"
ulimit -v "${CBMC_MEMORY_KB:-6000000}"

if [ $# -eq 0 ]; then set -- $(cd "$PROOFS" && ls *.c | sed 's/\.c$//'); fi

FAILED=0
for name in "$@"; do
  options="$(sed -n '1s,^// cbmc: ,,p' "$PROOFS/$name.c")"
  start=$SECONDS
  timeout "${CBMC_TIMEOUT:-180}" cbmc "$PROOFS/$name.c" $options \
      -I "$REPO_ROOT/src/AmmServerlib" -I "$REPO_ROOT/src" -D_GNU_SOURCE --drop-unused-functions \
      --bounds-check --pointer-check --pointer-overflow-check --signed-overflow-check --div-by-zero-check \
      --unwinding-assertions --slice-formula > "$OUT_DIR/$name.log" 2>&1
  status=$?
  if [ $status -eq 0 ] && grep -q '^VERIFICATION SUCCESSFUL' "$OUT_DIR/$name.log"; then
    echo "  ok   $name ($((SECONDS-start))s)"
  else
    FAILED=1
    [ $status -eq 124 ] && echo "  TIME $name (no result)" || echo "  FAIL $name (exit $status, $OUT_DIR/$name.log)"
    grep ': FAILURE$' "$OUT_DIR/$name.log" | head -8 | sed 's/^/       /'
  fi
done
exit $FAILED
