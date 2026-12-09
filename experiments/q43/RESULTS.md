# Q43 real-only bootstrap results

The fixed delivery fixture uses a fresh symmetric Q6 ciphertext and independently sampled main and ephemeral secrets. The input, public evaluation keys, diagonal plaintexts and Golden were generated on the development server. Neither secret was serialized. The reference uses the supplied Q43 snapshot derived from Poseidon 6157b3f6. Its V100 smoke log reported 0.000860079516 maximum absolute slot error for real-only mode. No V100 execution was performed here.

| Software check | Observed result |
|---|---|
| Poseidon host reference, fixed delivery input | 32,768 complex slot differences checked, max 0.000861259 |
| Clean-built reference with newly sampled keys and encryption | 32,768 complex slot differences checked, max 0.000861313 |
| End point in both runs | Q24, scale 2^40, maximum error threshold 0.001 |
| StC Q prefixes | 6 → 5 → 4 → 2, 63/63/32 encoded diagonals, preparation multiplier 3969 |
| ModRaise interval | Q2/P2 dense to sparse, exact signed Q2 → Q43, Q43/P11 sparse to dense |
| CtS Q prefixes | 43 → 42 → 41 → 39, 32/63/63 encoded diagonals; real extraction at Q39/P13 |
| EvalMod | Full degree 22, K=12, 3 double angles; native output log2 scale 49.154350347898713; pinned output fold applied |
| Native instruction model | 160 kernels, 2,704,476 encoded instructions, 764,018,688 output words matched against the host oracle across all kernels |
| Linux delivery stream replay | 2,100 tiles, 2,728,720 instructions including tile boundaries, 12 complete ciphertext Golden checkpoints, final 48 limbs exact |
| Memory | Largest unpartitioned image 757,798,656 bytes; peak tile with guard 28,365,568 bytes; reusable backing store 374,865,920 bytes per lane |
| Nexus-AM | Two stage ELFs reproduced all 778 and 5,578 fixed instruction words. The full native ELF linked all 1,303 distinct words needed by the 2,100 tiles; its debugger transport awaits a board |
| Linux System-test | Fresh cross-build using original Runtime, static RV64GC ELF; five objects passed no-V check; 12 existing software tests passed |
| Real HPU timing, IRQ, hart routing, memory coherence and accuracy | NOT RUN |

Each model stage consumes the preceding model output. The final hardware-model output matches the host ciphertext that produced the reported fixed-fixture error, coefficient for coefficient. The on-board ST compares recovered ciphertexts and exports the final Q24 DDR words for each lane. It carries no secret and performs no decryption.

## Input range on the pinned profile

Additional CPU reference runs each used a fresh encryption and keys over 32,768 slots. An encrypted addition of 0.125 after refresh produced the same errors to the reported precision. The slot metric includes both the real and imaginary parts. Only the wave fixture in the preceding table was replayed through all HPU instructions.

| Slot input | Maximum complex error | RMSE | Maximum absolute imaginary part | At 0.001 |
|---|---:|---:|---:|---|
| Validation waveform | 0.00086118559006 | 0.000277613336244 | 0.000108891959161 | PASS |
| Seeded uniform [−0.5, 0.5) | 0.000865165554487 | 0.000330495288466 | 7.85898221768e-06 | PASS |
| Constant 1 | 0.00672534527808 | 0.00671501957672 | 3.98324547249e-05 | FAIL |
| Zero | 9.72891989397e-05 | 1.20601832885e-06 | 9.72349463827e-05 | PASS |
| Unit impulse | 0.00673444371561 | 3.72214471336e-05 | 2.14610245598e-05 | FAIL |
| Alternating −1 and +1 | 0.00673690479614 | 0.00671503816649 | 2.68948951545e-05 | FAIL |

The required 0.001 bound holds for the published waveform. Inputs reaching unit magnitude exceeded that bound in the host reference with the original Q43 parameters. The input amplitude of the fixed V100 profile and the precision threshold were preserved.
