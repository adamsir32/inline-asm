# Poseidon Q43 real bootstrap

For board acceptance use [System-test, `st09_02_ckks_q43`](https://github.com/adamsir32/System-test/tree/feature/ckks-bootstrap-real#q43-board). It fetches the [fixed inputs and program](https://github.com/adamsir32/System-test/releases/tag/q43-real-fixture-v1) and checks the HPU outputs against ciphertext Golden. [Measured results](RESULTS.md) cover the fixed waveform, the CPU input sweep and the limits of the available hardware evidence.

## Generate a new reference on the development host

Run the commands from the inline-asm repository root on Linux. Use a C++20 toolchain, CMake, Python 3, GMP and OpenMP. Create a fresh working directory on a filesystem with room for the reference limbs and all intermediate packages. The exporter samples new keys and encrypts the input again. Keep each run's packages and reference together.

Point `/path/to/poseidon-q43` at the separately supplied Poseidon Q43 source snapshot derived from `6157b3f6`, with its top-level `CMakeLists.txt` and `src/q43/`. The reference setup builds its C++ CPU library and imports its high-precision EvalMod planner into a local build directory. The adapter retains the planner's scalar values, Q prefixes and scales. No CUDA device is needed for this host reference. The third-party source and locally extracted planner stay on the development host.

The fixed profile is s2c-first-degree22-da3-q43-dnum4-real-only. N=65536, all 32768 slots, Q6 input and Q24 output at 2^40, K=12, all degree-22 coefficients and three double angles. Each run draws a balanced weight-32768 main secret and a weight-32 ephemeral secret. The exporter writes public evaluation keys, ciphertexts and oracle limbs. It measures the complex error against 0.3 sin(0.07i) + 0.2 cos(0.17i) for every slot and rejects errors above 0.001.

    WORK=$(mktemp -d "$PWD/../q43-XXXXXXXX")
    python3 experiments/q43/reference_setup.py /path/to/poseidon-q43 "$WORK/host-src"
    cmake -S "$WORK/host-src" -B "$WORK/host" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$WORK/host" --target export_switch_fixture -j4
    OMP_NUM_THREADS=4 "$WORK/host/export_switch_fixture" "$WORK/fixture"

## Generate and run the full instruction graph

The [Producer](../../examples/q43_switch_application.cpp) uses the vendored `third_party/modified-SEAL` by default. The two-argument command runs all 160 kernels. The optional `--through-raise` flag stops after the centered lift.

    cmake -S . -B "$WORK/producer" -DCMAKE_BUILD_TYPE=Release -DHPU_ENABLE_SEAL_INTEGRATION=ON
    cmake --build "$WORK/producer" --target hpu_q43_switch -j4
    "$WORK/producer/hpu_q43_switch" "$WORK/fixture" "$WORK/packages"

By default CMake fetches Microsoft GSL, zlib and zstd. For an offline build, append these arguments to the Producer configuration command using local source trees at the revisions pinned in [the vendored CMake files](../../third_party/modified-SEAL/cmake).

    -DFETCHCONTENT_SOURCE_DIR_MSGSL=/path/to/GSL \
    -DFETCHCONTENT_SOURCE_DIR_ZLIB=/path/to/zlib \
    -DFETCHCONTENT_SOURCE_DIR_ZSTD=/path/to/zstd

The emitted instructions apply the three StC matrices with Poseidon's rotation elements, rounded suffix rescales and final Q2 preparation multiplier. The dense-to-sparse switch uses Q2/P2, followed by centered CRT extension and Q43/P11 hybrid switching with digits 11/11/11/10. CtS uses three BSGS matrices, the real extraction uses Q39/P13, and the host-planned EvalMod graph uses the level-specific relinearization keys. The final projection multiplies both components by 16 before conjugation and addition. Intermediate ciphertexts come from the executed instruction words. The independent Poseidon output is only used for comparison.

Dense RNS objects stay in DDR. Each 32-bit polynomial occupies 256 KiB. Q and P are rebound per kernel. The full pool contains 65 primes but no operation needs all 65 active. Q28/P28 and Q42/P14 use 56 local entries. A single Q43/P11 switching key occupies 108 MiB before twiddles and workspace. The System-test tile importer stages live polynomial banks and DMA regions between smaller launches.

The CPU reference uses ordinary BSGS with canonical Galois keys. It implements the same diagonals and rotation semantics as the reference GPU's double-hoist optimization. Independently generated keys and switching-rounding differences permit different physical ciphertexts across implementations. Word comparisons refer to the host oracle generated for the same fixture. The supplied V100 smoke run reported maximum error 0.000860079516. Real HPU execution remains NOT RUN.

## Host-only input coverage

For host-only input coverage, append one of `wave`, `random`, `one`, `zero`, `impulse`, or `boundary` after a fresh output directory. This mode omits binary limb dumps and records the maximum complex error, RMSE and maximum imaginary part before and after adding 0.125 to the refreshed ciphertext. A run exceeding 0.001 exits nonzero. See [measured input ranges](RESULTS.md#input-range-on-the-pinned-profile).

## Repack and replay the board stream on Linux

The developer path below uses the [System-test CKKS checkout](https://github.com/adamsir32/System-test/tree/feature/ckks-bootstrap-real). Set `ST` to its absolute path. The packer takes the matching subprograms and fixture from the same run. It writes `data.bin`, `tiles.bin`, `objects.bin` and `issue.inc` to a new directory. To replay the published fixture instead, use an already populated `$ST/build/q43` as the last argument of `q43-replay`.

    ST=/path/to/System-test
    python3 "$ST/tools/pack_q43.py" "$WORK/packages" "$WORK/fixture" "$WORK/tiles"
    cc -O2 -c "$ST/src/q43_stream.c" -o "$WORK/q43_stream.o"
    c++ -O2 -std=c++17 -Iinclude -Iencode/include -I"$ST/src" \
      "$ST/tools/q43_model.cpp" "$WORK/q43_stream.o" \
      "$WORK/producer/libhpu_hardware_model.a" "$WORK/producer/libhpu_runtime_core.a" \
      "$WORK/producer/encode/libhpu_encode.a" -o "$WORK/q43-replay"
    "$WORK/q43-replay" "$WORK/tiles"

The Linux stream uses 2,100 tiles and 2,728,720 instruction words, including spill and reload at tile boundaries. The model checks 12 complete ciphertexts, ending with `real_projection checked 48 limbs` and exit status 0. For the [native single-hart target](https://github.com/adamsir32/nexus-am/tree/feature/ckks-bootstrap-real/tests/hputest/src/09_ckks), the debugger streams the same four files from the host.
