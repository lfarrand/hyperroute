# Fine-search via destination prefilter

In the whole-route video profile, the destination node's generation load in the via prefilter received 576 of 8,645 independent CPU samples. The candidate specializes the first destination scan for two- and four-layer stacks. It visits the other layers directly, forms the same candidate mask and checks hard single-cell occupancy before loading the destination node. The original scan handles other layer counts. Via clearance, cost arithmetic and the ascending order of relaxations stay the same.

The audit compares every specialized mask with the original scan and hashes each accepted fine-search heap key in the same order as the recorded scalar trace. It also verifies live GPU pricing and checks the final session and work against the saved scalar route.

To reproduce the StudyPC screen, put `instrument.py` from this directory and `run-study.ps1` and `screen.py` from [octile-cache](../octile-cache) in a fresh sibling directory under the experiment root. Use an isolated archive of `0c39bb0` named `octile-base.zip`. Save the existing video row from [the finite-pop audit](../finite-pop-metal-audit.jsonl) as `video-trace-reference.json`. Its ordered trace already matched the independent scalar trace. Run `run-study.ps1 -ViaPrefilter` on StudyPC after the previous screen finishes. The experiment holds the benchmark options and HIP module fixed across its control, candidate and audit executables.

The M5 Max smoke test on ecc83-pp compared 51,736 destination masks, matched the ordered fingerprint of all 51,968 accepted pops and retained the exact scalar session. StudyPC began its interleaved timing screen after all 36 octile trials had been checked.

The complete four-layer video route on the M5 Max also matched its scalar session and work. The audit checked 624,642,704 masks, matched the ordered trace of 642,483,206 accepted fine-search pops and checked 38,474,451 consumed Metal prices. These runs qualify the diagnostic on two- and four-layer inputs. [Reports, sessions, audit logs and checks](mac-correctness.zip)

The StudyPC Radeon audit also matched all 624,642,704 via masks and the ordered fingerprint of the 642,483,206 accepted pops. It checked 35,480,016 consumed HIP prices. [StudyPC route, trace, pins and audit](studypc-audit.zip)
