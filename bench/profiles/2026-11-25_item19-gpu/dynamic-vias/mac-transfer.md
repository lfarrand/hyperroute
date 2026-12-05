# MacBook Pro and StudyPC on the same transfer screen

Both machines ran the exact archived inputs, project rules, shader bytes, and 51-trial order of the StudyPC transfer screen. There were six verification runs and three interleaved timed trials per board and mode. Each timed interval includes process launch, host and device work, synchronization, session writing and process exit. Each entry gives median seconds [minimum–maximum].

| Board | Routing mode | MacBook Pro M5 Max | StudyPC Ryzen / Radeon | StudyPC median ÷ Mac median |
|---|---|---:|---:|---:|
| video | Scalar CPU | 109.625 [109.275–109.981] | 124.380 [119.684–140.786] | 1.13× |
| video | CPU memoization | 108.695 [108.585–109.407] | 124.117 [120.409–125.530] | 1.14× |
| video | GPU, original buffers | 120.823 [120.626–121.947] | 143.206 [137.312–151.906] | 1.19× |
| video | GPU, persistent buffers | 120.147 [119.891–120.479] | 132.365 [132.139–139.071] | 1.10× |
| video | GPU, asynchronous | 108.151 [107.710–108.562] | 131.772 [131.614–136.857] | 1.22× |
| StickHub | Scalar CPU | 1.027 [1.027–1.032] | 1.329 [1.292–1.331] | 1.29× |
| StickHub | CPU memoization | 1.027 [1.023–1.031] | 1.315 [1.253–1.349] | 1.28× |
| StickHub | GPU, original buffers | 1.175 [1.171–1.176] | 1.685 [1.637–1.705] | 1.43× |
| StickHub | GPU, persistent buffers | 1.175 [1.174–1.196] | 1.593 [1.567–1.668] | 1.36× |
| StickHub | GPU, asynchronous | 1.051 [1.048–1.055] | 1.550 [1.516–1.593] | 1.47× |
| ecc83-pp | Scalar CPU | 0.014 [0.014–0.015] | 0.135 [0.040–0.137] | 9.63× |
| ecc83-pp | CPU memoization | 0.014 [0.013–0.014] | 0.130 [0.046–0.132] | 9.62× |
| ecc83-pp | GPU, original buffers | 0.030 [0.028–0.031] | 0.255 [0.167–0.257] | 8.47× |
| ecc83-pp | GPU, persistent buffers | 0.029 [0.028–0.029] | 0.252 [0.162–0.258] | 8.69× |
| ecc83-pp | GPU, asynchronous | 0.029 [0.028–0.029] | 0.253 [0.165–0.257] | 8.88× |

All 51 Mac sessions and JSON reports were reopened and verified. Their canonical session hashes, routed/total connections, expansion counts, search counts, DSN hashes and execution order matched all 51 corresponding StudyPC rows. Verification rows are excluded from the time summaries.

The MacBook Pro used its 40-core M5 Max GPU, 18-core CPU, 128 GB unified memory, macOS 27.2.1, Apple Clang 21.0.0 Release, and Vulkan through MoltenVK. It was connected to AC power, with one benchmark router running at a time. StudyPC used its Ryzen 9 9950X3D2, Radeon RX 9070 XT 16 GB (driver 32.0.32029.2010), Windows 11 Pro build 26300, and Clang 23.1.6 Release. Both used one routing worker with large pages requested. The router supports that request on Windows and reports unsupported on macOS. Both machines were available for normal use. These are complete-platform measurements on three saved boards.

Compared directly, all 47 files in the PC and Mac build inputs under src, include and the root CMakeLists.txt matched after line-ending normalization. The generated Vulkan helper selects the integrated GPU and enables Vulkan portability on Apple builds. The routing base is `cf53e5e`. The SPIR-V SHA-256 on both machines is `eec9abbddd242f71ae498270582bfc7ec06ef4c2fa6de97c13b691eb6144c167`.

[Mac trials](mac-transfer-routes.jsonl) · [StudyPC trials](transfer-routes.jsonl) · [Input provenance](../neighbour-packets/README.md#which-inputs-the-29-board-comparison-qualifies)
