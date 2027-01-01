# Item 819 on ub-5, 2027-01-01

## Test conditions

- Native Ubuntu 26.04.1 LTS, x86-64, Ryzen 9 7940HS, 16 logical CPUs,
  26.7 GiB RAM. The working volume was NVMe partition `/dev/nvme0n1p2`.
- Vulkan reported a Radeon 780M and an RX 7900 XTX (RADV NAVI31,
  Mesa 26.2.4-1ubuntu1~26.04.1, 25,753,026,560 device bytes).
  The worker selected Vulkan1, the RX 7900 XTX, for both models.
  The first model load reported 12,916 MiB free. Other jobs used this host.
- GCC 14 Release, `-O3 -ffp-contract=off`, `KR_WERROR=ON`.
  The Vulkan build used `lfarrand/llama.cpp` at
  `17b3658aaf7df0821b551bedb5a940e4df0a51c5`.
- Local Qwen3 v6 Q4_K_M GGUF files supplied the test pair.
  The 8B target SHA-256 was
  `d2bdc94842358e0e4552d568bc19ca79b4ca6b4cf386e265abb720fd736be7ff`.
  The 4B draft SHA-256 was
  `2cb2f08fd68f2d2820ec2b5b3401cb182be554dfc8ccee49228ae83464b16152`.
  The production Lite 1.7B file was unavailable.
- The sandboxed chat worker used one 1024-token slot, FP16 KV, temperature
  and seed zero, and a limit of 24 output tokens. The synthetic board prefix
  used 59 tokens. The encrypted payload was 17,403,308 bytes. The test used
  normal OS file caching. It did not flush the NVMe page cache.

## Slot 0

The live Catch2 test measured wall time from the prewarm request through
the first token. It used the native client and the Release worker. The
first request built a new prefix in 3293.233 ms including the first token.
The five disk hits took **151.044, 195.247, 121.152, 118.046 and 125.037 ms**.
All five met 200 ms.

A separate protocol run used both visible devices. Model load took 322.198 s.
The grounding and refusal self-tests passed in 6.011 s. The table excludes
these steps. The restore column includes authentication, decryption and KV
load. TTFT starts when the client sends the question after restore. The last
column adds the two RPC times. All times are in ms.

| Question | Draft width | Restore | TTFT | Combined |
| --- | ---: | ---: | ---: | ---: |
| U1 | 0 | 94.561 | 112.267 | 206.828 |
| U1 | 4 | 79.324 | 45.954 | 125.278 |
| R1 | 0 | 75.883 | 125.748 | 201.631 |
| R1 | 4 | 96.831 | 50.104 | 146.935 |
| Design | 0 | 136.772 | 51.625 | 188.397 |
| Design | 4 | 67.075 | 70.131 | 137.206 |
| U1 after KV release | 4, fallback | 239.150 | 58.621 | 297.771 |

Four of six combined times before release met 200 ms. An earlier run with
only the XTX visible took 1153.628 ms on the first restored request before
shader warm-up. Its next five combined times were 131.606, 143.039, 122.931,
124.998 and 100.301 ms. The data do not establish a 200 ms upper bound on
cold start, after device release, or under shared load.

## Token checks

Compare the text and the SHA-256 of the emitted 32-bit little-endian token
IDs with a separate 8B target-only process. Each of the three questions
gave the same output at widths 0 and 4. The corrected worker matched all
49 tokens. The design question exposed a target batch difference. The
worker stopped speculation before it sent the different ID. It used the
greedy reference for the rest of the answer. The next turn proposed zero
tokens. A model reload clears this condition.

| Question | IDs | Accepted / proposed | ID SHA-256 |
| --- | ---: | ---: | --- |
| Which net is U1 pin 1 on? | 1 | 0 / 1 | `574fb2be772fc5d273a5c157de8ddf895dbfc87b7f6bc90c99ef4c4e429d1fb1` |
| Explain the purpose of R1. | 24 | 19 / 29 | `e88b8e28a3ef378006c44216f760926ce4529a1b8580fa459e62ce8563aa9718` |
| List three ways to check this design. | 24 | 14 / 24 | `8ad34c1611a51a06c25849c980f17e04a2330466733a1ccd4a34a9a551d45fad` |

Acceptance was 33 of 54 proposals (61.1 percent). The two 24-token answers
ran at 61.84 and 78.82 tokens/s at width 0. At width 4 they ran at 38.11
and 36.93 tokens/s. The independent greedy pass adds work. This test shows
no speed increase.

## Foreground access

The GUI worker test used a fixture child. The first interval ends when the
UI returns from revocation. The second ends after the job thread receives
the KV release reply. Both start at the foreground request.

| Job | UI time in microseconds | Total in microseconds |
| --- | ---: | ---: |
| Autoroute | 31 | 154 |
| Studio | 17 | 1143 |
| EM3D | 14 | 578 |
| SPICE | 19 | 747 |

On the live GPU, a resident KV release took 45.139 ms. The client also
cancelled a longer prefill 5 ms after submission. The cancellation reply
took 108.275 ms. KV release then took 20.611 ms. The UI does not wait for
these calls. A running Vulkan dispatch can delay the foreground launch.
Weights stay resident. No test reported an allocation failure or deadlock.
The fixture checks nested claims and automatic resume. It does not measure
frame times in the full renderer or solver.

## Repeat the test

Build the pinned SDK with Vulkan. Set `KR_ENABLE_LLAMACPP=ON`,
`KR_LLAMA_CPP_ROOT` to the SDK installation, and `KR_BUILD_TESTS=ON`.
Build `kr_tests` and `hyperroute-ai-worker`. Set `KR_SLOT_TARGET` and
`KR_SLOT_DRAFT` to the absolute paths of the verified files. Set
`KR_SLOT_TARGET_SHA256` and `KR_SLOT_DRAFT_SHA256` to the trusted digests.
Use a private test home. Run `kr_tests '[.live819]' -s --rng-seed 819`.
The test reports the combined time in microseconds. Use
`kr_tests '[slot819]' --rng-seed 819` for the offline controls.

Repeat with the approved Pro 8B and Lite 1.7B files on an exclusive
StudyPC or ub-5. Include production boards, foreground frame times and
peak device memory. Metal and XDNA2 used test profiles on this Ubuntu host.

## Regression checks

- The complete offline Release build used `KR_AI_RUNTIME_AUTO_DETECT=OFF`.
  All 149 selected Catch2 cases passed, including golden sessions, GUI option
  parity, snapshot invalidation and greedy fallback.
- Clang 21 ASan and UBSan covered 102 focused cases and 25 GUI cases.
  The test build instrumented the changed code. It reused the other core
  objects from the Release build. The live Vulkan SDK had no sanitizers.
- LLVM line coverage was 548 of 575 changed executable production lines
  (95.30 percent). Count each file and line once across the offline tests,
  GUI, worker and instrumented live decoder. Exclude inactive platform code.
- The fixture replay ran three times with one caller and three times with
  four concurrent callers on GCC 14 and Clang 21. Remove only
  `tokens_per_sec` and use sorted JSON keys. All 30 response sequences
  had SHA-256 `83b9c9c728590de8bd6d52f66df508a199b1f32f32c20f0faf2fb9c5f19250d0`.
  This checks client concurrency. The live decoder used one CPU thread.
