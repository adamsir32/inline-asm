# Poseidon Q43 real bootstrap

This experiment consumes the recipient-supplied Poseidon snapshot derived from 6157b3f6. The reference setup builds its C++ CPU library and imports its high-precision EvalMod planner into a local build directory. The adapter retains the planner's scalar values, Q prefixes and scales. No CUDA device is needed for this host reference. Keep the third-party source and generated host adapter private.

The fixed profile is s2c-first-degree22-da3-q43-dnum4-real-only. N=65536, all 32768 slots, Q6 input and Q24 output at 2^40, K=12, all degree-22 coefficients and three double angles. Each run draws a balanced weight-32768 main secret and a weight-32 ephemeral secret. The exporter writes public evaluation keys, ciphertexts and oracle limbs. It measures the complex error against 0.3 sin(0.07i) + 0.2 cos(0.17i) for every slot and rejects errors above 0.001.

    python3 experiments/q43/reference_setup.py /path/to/poseidon-q43 /tmp/q43-host-src
    cmake -S /tmp/q43-host-src -B /tmp/q43-host -DCMAKE_BUILD_TYPE=Release
    cmake --build /tmp/q43-host --target export_switch_fixture -j4
    OMP_NUM_THREADS=4 /tmp/q43-host/export_switch_fixture /data/new-fixture

Configure the Producer with HPU_ENABLE_SEAL_INTEGRATION=ON and HPU_SEAL_SOURCE_DIR pointing at its modified-SEAL checkout. Run the graph in an empty output location on a machine with sufficient storage for unpacked stage packages.

    cmake --build build --target hpu_q43_switch -j4
    build/hpu_q43_switch /data/new-fixture /data/new-packages

The emitted instructions apply the three StC matrices with Poseidon's rotation elements, rounded suffix rescales and final Q2 preparation multiplier. The dense-to-sparse switch uses Q2/P2, followed by centered CRT extension and Q43/P11 hybrid switching with digits 11/11/11/10. CtS uses three BSGS matrices, the real extraction uses Q39/P13, and the host-planned EvalMod graph uses the level-specific relinearization keys. The final projection multiplies both components by 16 before conjugation and addition. Intermediate ciphertexts come from the executed instruction words. The independent Poseidon output is only used for comparison.

Dense RNS objects stay in DDR. Each 32-bit polynomial occupies 256 KiB. Q and P are rebound per kernel. The full pool contains 65 primes but no operation needs all 65 active. Q28/P28 and Q42/P14 use 56 local entries. A single Q43/P11 switching key occupies 108 MiB before twiddles and workspace. The System-test tile importer stages live polynomial banks and DMA regions between smaller launches.

The CPU reference uses ordinary BSGS with canonical Galois keys. It implements the same diagonals and rotation semantics as the reference GPU's double-hoist optimization. Independently generated keys and switching-rounding differences permit different physical ciphertexts across implementations. Word comparisons refer to the host oracle generated for the same fixture. The supplied V100 smoke run reported maximum error 0.000860079516. Real HPU execution remains NOT RUN.

For host-only input coverage, append one of `wave`, `random`, `one`, `zero`, `impulse`, or `boundary` after a fresh output directory. This mode omits binary limb dumps and records the maximum complex error, RMSE and maximum imaginary part before and after adding 0.125 to the refreshed ciphertext. A run exceeding 0.001 exits nonzero. See [measured input ranges](RESULTS.md#input-range-on-the-pinned-profile).
