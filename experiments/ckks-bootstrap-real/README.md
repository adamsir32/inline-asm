# Real CKKS bootstrap experiments

The full CPU reference is Poseidon gs/feat-hoist at 3fb4f17fe83c6b396b800cd7c136a36ca33f1070. Build its test_ckks_bootstrap_cf_real target and run:

    test_ckks_bootstrap_cf_real --log-n 16 --h 5 --single-only --full-coefficients
    test_ckks_bootstrap_cf_real --log-n 16 --h 5 --single-only --full-coefficients --distribution random --rounds 2 --square-between

For word-prime experiments, apply word-primes.patch to that Poseidon checkout (git apply --ignore-space-change if using CRLF) and rebuild the same target. Add --work-bits 32 --special-bits 32 --input-bits 25 --ratio-log 7. To try an extended special basis, also pass --special-count 2. These are functional tests with H=5. See results.tsv for observed errors across all slots. The threshold is 0.001.

## Fixed ModRaise stage

Build export_modraise.cpp against the same Poseidon build (use the include and library flags of its example). Run export_modraise NEW_FIXTURE to encrypt constant one and export the coefficients of the public low ciphertext and its CPU-raised result. Fresh encryption produces a new fixture on each run. The HPU uses the same ciphertext as the CPU oracle. No secret keys are exported.

    cmake -S . -B build -DHPU_ENABLE_SEAL_INTEGRATION=ON
    cmake --build build --target hpu_ckks_modraise_example hpu_validate_package
    build/hpu_ckks_modraise_example NEW_FIXTURE NEW_PACKAGE
    build/hpu_validate_package NEW_PACKAGE

The host translates Poseidon's coefficient arrays to the HPU NTT convention at fixture creation. At execution, the HPU inverse-transforms the two q0 limbs. Since q0 is the least target prime, lifting the canonical residue into each target basis needs no modular reduction. The fixed program forward-transforms and stores both components in all 20 moduli. The independent CPU oracle calls Poseidon's raise_modulus. The stage starts after scale alignment and the drop to q0 and ends before CtS. It has no evaluation keys.

Original reference levels are 1 → 0 → 19 → 16 → 8 → 5. The single real path evaluates the full degree-22 cosine once (K=12, R=128, three double angles) and uses half weight on the first StC coefficient before conjugate addition. The direct Q20×32/P32 test consumes 16 levels instead of 14 and exceeds the error limit. Exact 51/60-bit arithmetic needs additional lowering on the uint32 HPU. Grouping primes also changes the rescale and basis-conversion schedule and has not been validated. No end-to-end hardware bootstrap or maximum working N for it has been established.

The model supports N=65536 in one 1024-line polynomial bank. A top-level two-component Q20 ciphertext is 10 MiB. The current one-special-prime evaluation-key layout holds 20 digits × two components × 21 basis primes × 65536 uint32 words = 210 MiB for one key. A single ST lane has a 64 MiB stride. A full implementation with this layout would require sub-key streaming or an alternative proven key representation even if each transform is issued separately. The ModRaise stage uses 43,724 DDR lines (11,193,344 bytes) plus the ST guard, 757 DMA instructions, 2,266 total instructions, and at most three regular banks. Real HPU execution is pending.

The fixed stage package and board instructions are in the System-test branch feature/ckks-bootstrap-real.
