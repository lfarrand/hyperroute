# Step 17 result: the shared expansion budget

[Hosted run 45242682214](https://github.com/lfarrand/hyperroute/actions/runs/45242682214) completed both eight-demo KiCad 10.0.8 jobs. The repaired checker at `3878d25` accepted all eight pairs. Baseline `5e8046b` and instrumented router `eb5553b` had equal DSN bodies, session digests, search and expansion counts in every phase, pad explanations, KiCad scores, and zero new DRC violations. Both used #101's classifier at `3383e1f`. The [separate eight-demo PC capture](https://github.com/lfarrand/hyperroute/blob/82652698ef3de20f305a33601e5c50fbe71f4289/bench/sweeps/2026-11-23_item38-gap-report/README.md) confirms the same clear pads. Current main `07d9e03` and `5e8046b` have identical router sources and benchmark tools.

## What was admitted and spent

Each table cell gives **grants / observed outer requests · charged expansions**. A late repair-round gate can break before it tests any eligible net. The 85 remaining video candidates then appear as unvisited. Their hypothetical number of searches and expansion cost are unknown. Every board started with 65,000,000 expansions available. No admitted repair unit encountered an inner budget rejection on these eight runs.

| Board | Second chance | Repair | After cleanup | Balance after final pass |
|---|---:|---:|---:|---:|
| StickHub | 2/2 · 6,635 | 1/1 · 260,432 | 2/2 · 6,635 | 64,726,298 |
| complex_hierarchy | 0/0 · 0 | 0/0 · 0 | 0/0 · 0 | 65,000,000 |
| ecc83-pp | 0/0 · 0 | 0/0 · 0 | 0/0 · 0 | 65,000,000 |
| interf_u | 14/14 · 7,572,339 | 16/16 · 17,092,263 | 5/5 · 898,514 | 39,436,884 |
| kit-dev-coldfire-xilinx_5213 | 33/33 · 25,155,011 | 37/37 · 32,078,749 | 15/19 · 7,960,345 | 0 |
| multichannel_mixer-unrouted | 0/0 · 0 | 0/0 · 0 | 0/0 · 0 | 65,000,000 |
| pic_programmer | 0/0 · 0 | 0/0 · 0 | 0/0 · 0 | 65,000,000 |
| video | 61/109 · 69,621,487 | 0/0 · 0 (85 unvisited) | 0/85 · 0 | 0 |

Video's second chance consumed **69,621,487** of its 93,834,759 phase expansions against the pool, an overrun of 4,621,487. The last two phases searched zero times. Coldfire opened repair with 39,844,989 available and the final pass with 7,766,240. Its last admitted final unit carried the cumulative charge 194,105 past the limit. Four subsequent final units were denied. The [machine-readable ledger](step17-joined.json) includes every opening balance and the observed search totals.

## Which nets held the eleven clear pads?

Each row joins a uniquely matched, post-route DRC endpoint to its net's recorded admission events. Repair left all eight video nets unvisited. The final pass denied all eight. Before repair, some of those nets had already received their requested second-chance work.

| Board | Net | Clear pad(s) | Initial budgeted second chance | Repair | Final pass |
|---|---|---|---|---|---|
| video | +5V | U10-57, U10-91 | pass 2 denied | unvisited | pass 2 denied |
| video | /DQ8 | U23-97 | pass 2 denied | unvisited | pass 2 denied |
| video | /PTRDY- | U23-19 | passes 2 and 3 granted, 469,967 and 306,742 expansions | unvisited | pass 2 denied |
| video | Net-(U10-CLEVEL) | C7-1, R27-2 | pass 3 granted, 195,907 expansions | unvisited | pass 3 denied |
| video | /TVRAM0 | U22-17 | pass 2 denied | unvisited | pass 2 denied |
| video | /TVRAM1 | U22-19 | pass 2 denied | unvisited | pass 2 denied |
| video | /TVRAM16 | U22-43 | pass 2 denied | unvisited | pass 2 denied |
| video | /TVRAM3 | U22-18 | pass 2 denied | unvisited | pass 2 denied |
| coldfire | GND | C115-2 | no budgeted unit recorded | rounds 0 and 1 granted, 4,147,455 and 0 expansions | pass 2 denied |

Pass 2 tries a seeded penalised route and pass 3 starts afresh. Each award or denial applies to the whole net. These observations establish step 17's phase and net attribution for all eleven pads. Determining which specific denial lost a pad requires its state at that boundary and an admission replay under otherwise identical copper. A policy experiment that recovers the pad after several decisions change establishes an outcome for that policy.

## Reproduce the join

[step17-inputs.zip](step17-inputs.zip) preserves the two benchmark files, classifier output, source pins, DSNs, SES files and route reports used by [check_capture.py](check_capture.py). Extract it to a new folder and pass the extracted `control` and `profile` directories, in that order. Its output reproduces [step17-joined.json](step17-joined.json). The original Actions archives also contain KiCad routed boards and DRC JSON. Both downloads were verified against GitHub's SHA-256 digests before extraction.

| Original artifact | ID | SHA-256 |
|---|---:|---|
| item39-control | 14853874960 | `d0541beb4e511d93e5da31c4dc00c4c4213548924109b52398d495277d1bd9a8` |
| item39-profile | 14856205811 | `f8bf614cedc1276e324884e1d678183f435981b3340ee3f634ceefb0186b34d2` |

## Step 18 experiment

The [experimental router](https://github.com/lfarrand/hyperroute/commit/5e86ae68698afc1c728f1e332c0022ca59ccb0a2) keeps the original limit through second chance. At repair entry it sets the cumulative limit to the greater of the original limit and work already charged plus 20M. After cleanup it applies the same rule with 16M. This preserves unused shared credit and gives already-starved phases a finite opening balance. The existing admission check still lets the last admitted unit overrun. The 16M reserve covers the historical 14.9M coldfire final pass; 20M gives video a first repair trial while leaving room under the plan's +10% whole-run expansion allowance. No board name or known missed pad enters the policy.

The [hosted experiment](https://github.com/lfarrand/hyperroute/actions/runs/45264939280) compares plain runs of current main and the candidate on all eight demos and classifies a separate explained candidate run. Judge expansions only on the two plain runs. Keep the existing small and full gates, including their stricter 5% expansion guard, and determinism on the five small demos and three synthetic rule-fidelity boards. A superseded dispatch was cancelled in the queue to include the three synthetic fixtures. The plan additionally requires zero clear misses, at least 1357/1458 on video and 518/534 on coldfire, at most +10% expansions on those two, no increase on the other six, and zero new DRC everywhere. The [supplement and strict evaluation](https://github.com/lfarrand/hyperroute/actions/runs/45271718707) reuse those three arms and recover both sets of missing synthetic rule-board DSNs and sessions. Each target board is scored again at eight workers with an 8192 MiB scratch cap, then replayed at one worker and twice at eight with that same executable, DSN, project options and cap. The original default-scratch reserve remains the primary score. The separate larger cap is necessary because the default scratch cap can limit the actual number of workers on video. Each observation records the workers actually allocated, full SES digest, work and router exit. The strict verdict is written to `result.json` in the `step18-adjudication` artifact even for a rejected policy.

[The primary step 18 result](step18.md) rejects these reserve sizes. The candidate stays on its evidence branch. PC timing, both benchmark series and any default change remain separate decisions.
