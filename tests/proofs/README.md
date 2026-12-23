# Proofs

Two kinds, both about the C code in `src/AmmServerlib`:

- `cbmc/` : each harness includes the real C source and CBMC checks memory safety and the `PROVE()` lines for
  **every** input up to the size in its first line (`-DN`). Longer inputs are not covered. Run `tests/run_cbmc.sh`
  (one at a time, 6 GB limit each).
- `lean/` : models of the header block, decimal, chunked framing and path containment logic, with theorems for
  inputs of any length. The theorems are about the models, so `compare.c` and `Compare.lean` also check that the C code
  and the models agree on every short input. Run `tests/run_lean.sh`.

When one of these C functions changes, run both scripts. JSON parsing and API request framing are too large for CBMC
within the memory limit and have no proof here.
