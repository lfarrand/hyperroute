# Fine-search via destination prefilter

In the whole-route video profile, the destination node's generation load in the via prefilter received 576 of 8,645 independent CPU samples. The candidate specializes the first destination scan for two- and four-layer stacks. It visits the other layers directly, forms the same candidate mask and checks hard single-cell occupancy before loading the destination node. The original scan handles other layer counts. Via clearance, cost arithmetic and the ascending order of relaxations stay the same.

The audit compares every specialized mask with the original scan and hashes each accepted fine-search heap key in the same order as the recorded scalar trace. It also verifies live GPU pricing and checks the final session and work against the saved scalar route.

To reproduce the StudyPC screen, put `instrument.py` from this directory and `run-study.ps1` and `screen.py` from [octile-cache](../octile-cache) in a fresh sibling directory under the experiment root. Use an isolated archive of `0c39bb0` named `octile-base.zip`. Save the existing video row from [the finite-pop audit](../finite-pop-metal-audit.jsonl) as `video-trace-reference.json`. Its ordered trace already matched the independent scalar trace. Run `run-study.ps1 -ViaPrefilter` on StudyPC after the previous screen finishes. The experiment holds the benchmark options and HIP module fixed across its control, candidate and audit executables.

The M5 Max smoke test on ecc83-pp compared 51,736 destination masks, matched the ordered fingerprint of all 51,968 accepted pops and retained the exact scalar session. StudyPC began its interleaved timing screen after all 36 octile trials had been checked.

The complete four-layer video route on the M5 Max also matched its scalar session and work. The audit checked 624,642,704 masks, matched the ordered trace of 642,483,206 accepted fine-search pops and checked 38,474,451 consumed Metal prices. These runs qualify the diagnostic on two- and four-layer inputs. [Reports, sessions, audit logs and checks](mac-correctness.zip)

The StudyPC Radeon audit also matched all 624,642,704 via masks and the ordered fingerprint of the 642,483,206 accepted pops. It checked 35,480,016 consumed HIP prices. [StudyPC route, trace, pins and audit](studypc-audit.zip)

## Whole-route StudyPC screen

All 36 interleaved trials reproduced their scalar reference session, searches, expansions and via checks. The Ryzen 9 9950X3D2 used one routing worker and large pages. GPU trials used staged pricing on the Radeon RX 9070 XT. The PC was available for ordinary use. Each cell gives median process seconds [minimum–maximum] across three rounds. [Every session, report, trial, phase summary and binary pin](studypc-timings.zip) · [Plot](studypc-timings.svg)

| Board | CPU | CPU with prefilter | HIP | HIP with prefilter |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.050 [0.047–0.070] | 0.053 [0.047–0.087] | 0.408 [0.399–0.425] | 0.404 [0.392–0.429] |
| StickHub | 1.313 [1.287–1.338] | 1.256 [1.243–1.343] | 1.752 [1.708–1.795] | 1.630 [1.594–1.689] |
| video | 124.953 [119.478–128.905] | 124.654 [123.224–125.636] | 127.890 [126.418–128.027] | 125.149 [117.244–127.677] |

On video the CPU median decreased by 0.24% and the HIP median by 2.14%. Both comparisons have overlapping ranges. The three StickHub HIP candidate times fell below all three HIP controls, a 7.0% decrease in the median, while all three scalar control times were shorter. The screen leaves the video speedup unresolved. The next field experiment changes what the router can prepare once for all nets.

| Video variant | Static build, s | Negotiation, s |
|---|---:|---:|
| CPU | 0.436 [0.430–0.436] | 81.525 [78.547–83.938] |
| CPU with prefilter | 0.442 [0.431–0.447] | 80.384 [79.999–81.818] |
| HIP | 0.729 [0.728–0.800] | 82.128 [81.384–82.459] |
| HIP with prefilter | 0.758 [0.752–0.766] | 80.394 [75.827–82.041] |
