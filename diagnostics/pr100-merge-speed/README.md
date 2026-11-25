# #100 merge cost-per-expansion screen

The merge base of `cbe3a56` and `fbb4031` is `5ea5196320f159e24920a493d7c4cb8a127a5313`. The commits added on the main side, in order, are `5b5fce3` (#106), `d9a879a` (#90), and `fbb4031` (#114).

| Explanation | Prediction recorded before dispatch |
| --- | --- |
| Slow or oversubscribed hosted runners | With the same inputs and rotating order on one runner, db0662f stays within 1.05× fbb4031 and cbe3a56 in CPU seconds per expansion. Absolute wall seconds can fluctuate without tracking a revision. |
| #100 interacts with one of the newer main commits | On one runner, db0662f reaches at least 1.15× fbb4031 every round on at least two Release demos. It should also exceed cbe3a56, and one newer commit applied alone on cbe3a56 should reproduce the extra cost. The coverage build may amplify it. #114 has no C++ or build-file changes, so the direct Linux binary cost is more likely in #106 or #90. |

Route pinned demo DSNs for interf_u and pic_programmer in Release, and pic_programmer in Debug with coverage. A is fbb4031, B is cbe3a56, C is db0662f. Use two threads on the same runner and rotate A B C, B C A, C A B on each input. Compare summed user and system CPU seconds per reported expansion. Record wall seconds as context and check session bytes and expansions across revisions. A comparable Release result is slower when the 1.15× threshold versus main holds in every round on both boards, and not slower when all Release ratios versus main are at most 1.05×. Otherwise the result is not settled. Debug is a separate single-board check. Only a slower Release result triggers the isolation builds on that runner.

This is a hosted screen. A speed claim requires a run on Lee's PC.

- interf_u normalized DSN SHA-256 `aa2d6165d9ae354f660fc7afb96de3d225e03f94e51ca8afab483862ef6c3537`.
- pic_programmer normalized DSN SHA-256 `843c269549374a5e1072eb3900fc1487ca2fde9a2c3cb0e656205e70f132c556`.

The DSNs come from the saved #100 Windows capture. Their contents after the board-name line match the earlier Windows capture. The experiment normalizes the first line to the board filename and line endings to LF.
