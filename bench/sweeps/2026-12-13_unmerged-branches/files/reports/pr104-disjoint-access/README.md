# PR 104 pad access and hosted qualification

The production branch advanced from `5df8d9ef6beae6c048fd394410f9947337cdee1d` to `de3d2ebc9156439a3924ea75a00c68e841f0705f`. The draft remains held on native connectivity and expansion floors. Measurements below are hosted functional results. The Windows benchmark slot belongs to PR #90.

## Pad access

At the 100 µm grid and 200 µm track width, the mask ends at x = 5490 µm and the pad spans x = 5500–5680 µm. The raw bounds are 10 µm apart. Both pad grid lines, 5500 and 5600, fail the required 160 µm centreline distance. A tip at 5662.5 is 17.5 µm inside the pad and a straight approach from 5700 clears the aperture. Shortening the pad to 5645 removes all legal landings. The test-only commit `7941b88` failed the disjoint positive, 0/1. [Hosted reproduction](https://github.com/lfarrand/hyperroute/actions/runs/45353904714/job/138306839290)

At `b725f8c`, the spatial query includes the prospective terminal width and clearance. A same-face graphic must be close enough under its own rule and exact shape distance to trigger the terminal search. Both a legal on-grid terminal and an existing escape spare the stub search. Admission still requires the inset for DSN/SES rounding and the full-width capsule to clear all fixed geometry. The live copper-graphic fixture covered overlapping, disjoint and fully blocked pad landings. The 21-test graphics suite, the determinism step and incremental check passed. All eight session SHA-256 digests matched the handoff head. The eight small-demo/rule rows matched the handoff head in router count, KiCad count, expansions and new DRC count. The protected gate remained red. [KiCad 10.0.8 job](https://github.com/lfarrand/hyperroute/actions/runs/45354409930/job/138308540752)

At `de3d2eb`, the claim verifier also counts fixed one-point copper paths and physical contact at zero mask clearance and zero margin. The macOS build passed all 313 cases including both focused C++ regressions. The Windows CI build was in progress when recorded. Four offline graphic-export tests passed on Windows. The final Linux CI, planner, full gate and changed-arm corpus jobs failed before runner allocation. The full gate repeated the same failure on its second attempt. No latest-head board scores came from those jobs. [Final CI](https://github.com/lfarrand/hyperroute/actions/runs/45354901772) · [Planner](https://github.com/lfarrand/hyperroute/actions/runs/45354901769) · [Full gate](https://github.com/lfarrand/hyperroute/actions/runs/45354922965) · [Native adjudicator](https://github.com/lfarrand/hyperroute/actions/runs/45355016306)

## Handoff head on the seven-board comparison

The workflow `f508b50` pinned base `5e8046b`, graphics `5df8d9e` and combined `ce25e6b` (including the separate pad floors). All seven jobs finished. Success of the measurement workflow meant it collected results. The protected regression and full gate at `5df8d9e` failed. [Matched matrix](https://github.com/lfarrand/hyperroute/actions/runs/45351018933) · [Required CI](https://github.com/lfarrand/hyperroute/actions/runs/45350833778) · [Eight-demo full gate](https://github.com/lfarrand/hyperroute/actions/runs/45353841315)

| Board | KiCad base / graphics / combined | Graphics router | Graphics expansions | New DRC base / graphics / combined |
|---|---|---:|---:|---|
| StickHub | 224 / 221 / 221 | 228/233 | 14,842,791 | 0 / 0 / 0 |
| StickHub-rules | 197 / 220 / 220 | 227/233 | 21,335,654 | 0 / 0 / 0 |
| pic_programmer | 125 / 125 / 125 | 125/125 | 5,759,315 | 0 / 0 / 0 |
| pic_programmer-rules | 125 / 125 / 125 | 125/125 | 5,795,618 | 0 / 0 / 0 |
| esp_prog | 46 / 45 / 45 | 51/52 | 1,822,042 | 6 / 0 / 0 |
| watchy | 159 / 156 / 156 | 164/200 | 8,626,184 | 6 / 0 / 0 |
| ulx3s | 609 / 594 / 608 | 630/867 | 536,128,521 | 20 / 5 / 0 |

StickHub's first pass used 7,486,355 expansions, above the 6,632,984 baseline plus 5%. Locking one contested aperture and rerouting the board took another 7,356,436 expansions and raised the router score from 226 to 228. The remaining incomplete nets were +1V8, /U1D+, /U4D- and /U7D+. The protected router and KiCad floors are 231 and 224. On synthetic StickHub-rules the two passes used 11,685,778 and 9,649,876 expansions and routed 201 and 227 respectively. Its first pass alone exceeds its 10,401,143 baseline plus 5%. Avoiding a second full route cannot by itself recover the protected envelopes on either board.

On both pic_programmer variants, all connections were made in one pass. Their new exports contain 149 board copper graphic polygon entries and zero mask graphics. Running the older graphics binary on the base DSN exactly reproduced the base expansion counts. Omitting the copper graphics produced seven new violations on each. The evidence isolates the export geometry on these examples. It does not establish a general search improvement that preserves native legality. [Earlier matched DSN and graphic-removal controls](https://github.com/lfarrand/hyperroute/actions/runs/45344645741)

The eight-demo full gate on `5df8d9e` measured zero new DRC on each board. It failed the pic_programmer expansion limit (+8.4%), both StickHub routed floors (228/221 versus 231/224) and the StickHub expansion limit (+123.8%). Required CI also failed the pic_programmer-rules and StickHub-rules expansion checks (+14.6% and +105.1%). The `b725f8c` run additionally crossed CI's loose wall-time guard on StickHub-rules. No PC timings were taken.

## Relation to the older review

At `5e353a2` the native scores for StickHub, esp_prog, watchy and ulx3s were 218, 45, 157 and 594. At `5df8d9e` they were 221, 45, 156 and 594. The five ulx3s BAT1 witnesses at the handoff head comprise GND via/track copper clearance, GND via hole clearance and BTN_D via copper/hole clearance. The combined handoff arm measured 608 native connections and no new DRC, compared with the matched base at 609. Its local pad and drill floors belong to PR #100. The older independent review's signed profiles and reimports refer to its own commits. [Older native adjudication](https://github.com/lfarrand/hyperroute/actions/runs/45291994979)

The accompanying JSON preserves the per-arm seven-board summaries, DSN and SES SHA-256 digests, BAT1 physical witnesses, eight full-gate rows and exact gate failures. The 29-board Windows qualification, an exact-head KiCad gate, and exact-head corpus adjudication remain open. The protected baselines and default clearance rules remain in force.
