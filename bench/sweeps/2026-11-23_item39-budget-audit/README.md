# Item 39, shared expansion budget, 23 November 2026

**Status.** [Step 17 measured the phase and net admissions](step17.md) for all eight demos. The earlier runs below bound the budget charges using only the reports available at the time. [Step 18 rejected the 20M/16M reserve](step18.md): video gained five connections and retained seven clear misses at 5.2471% extra expansions, while the authenticated supplemental adjudication verified synthetic rule-board parity and 1-vs-8-worker determinism under an 8192 MiB scratch cap on coldfire and video with zero instrumentation defects. Item 39 stays open.

## What the saved runs establish

The default demo record on the PC (`pc/0006`, router `8873c92`) gives the following searches and phase expansions, in that order. All eight phase triples are present. A zero means the phase recorded no A* search. For example, a complete board has no eligible work, and repair can return from a cached attempt without searching. A phase missing because cleanup or repair was switched off would be a different case.

| Demo | Second chance | Repair | After cleanup |
|---|---:|---:|---:|
| ecc83-pp | 0 / 0 | 0 / 0 | 0 / 0 |
| interf_u | 155 / 10,897,051 | 1,342 / 17,325,470 | 20 / 906,698 |
| pic_programmer | 0 / 0 | 0 / 0 | 0 / 0 |
| StickHub | 20 / 9,433 | 114 / 260,432 | 11 / 6,635 |
| multichannel_mixer-unrouted | 0 / 0 | 0 / 0 | 0 / 0 |
| complex_hierarchy | 0 / 0 | 0 / 0 | 0 / 0 |
| kit-dev-coldfire-xilinx_5213 | 764 / 27,659,829 | 4,845 / 33,004,119 | 89 / 7,985,688 |
| video | 1,721 / 93,834,759 | 0 / 0 | 0 / 0 |

The [phase ledger](saved-phases.csv) includes all 21 KRT boards in [PR #87's saved PC record](https://github.com/lfarrand/hyperroute/blob/9045b26ad5e60a448d626f3a8becc5dd782389c6/bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json), all eight rows of the [PC demo record](../../history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json), and three earlier captures. The KRT router was `9557422`; its `src/`, `include/` and CMakeLists.txt match `5e8046b`. Five KRT rows have repair searches and zero final searches (the four fb_t2q entries and orangecrab_ext_pll). Their compact records omit the budget note. Other causes of zero searches are visible on glasgow_revC and watchy, where the final pass still searched after repair reported zero searches. The four fb_t2q rows remain separate benchmark entries.

For the [22 November default and 400M sweep](../2026-11-22_completeness-gaps/README.md) the CSV uses the embedded router reports, including the successful video rerun in place of the terminated first attempt. For the [PR #78 gate](../2026-11-22_item37-quoted-pin/closeout/README.md) it uses `full-gate/bench-full.json` from the archived zip at router head `2bc6921`. The cloud default sweep ran `a29d38c` with explanations. Its coldfire had 516/534. The reader fix brought that to 517/534. The off-board fix later removed multichannel's earlier 138 second-chance and 69 final searches. Each row retains its capture identity.

- **Video.** At the 65M floor, the historical repair-exit note and zero repair expansions establish that second chance exhausted the pool. Its 1,721 searches include 498 failed fine searches and work in uncharged passes. The charge is bounded by 65,000,000 to 93,834,759. At the experimental 400M floor, second chance performed 2,588 searches and repair 17,207. Repair exhausted the pool by its exit, and the final pass again did zero work. KiCad gained 12 connections with zero new DRC violations. The whole explained run rose from 805,686,202 to 1,117,027,468 expansions. This changes more than one phase's opportunities.
- **Coldfire.** In the same experiment the first two phases had identical search and expansion counts across the two floors. The final pass went from 89 searches / 7,985,700 expansions to 133 / 14,882,148 and GND C115-2 was recovered. The difference of 44 searches measures the two observed runs. It cannot be used as a count of rejected A* requests in the lower-budget run. Whole-run expansions were 199,886,997 and 206,747,152, including explanations.
- **Clear pads.** The historical video explanations identify U10-57 and U10-91 on +5V, U23-19 on /PTRDY-, U23-97 on /DQ8, C7-1 and R27-2 on Net-(U10-CLEVEL), U22-17 on /TVRAM0, U22-43 on /TVRAM16, U22-19 on /TVRAM1, and U22-18 on /TVRAM3. The coldfire explanation identifies GND C115-2. [Item 38's saved inputs at 3383e1f](https://github.com/lfarrand/hyperroute/blob/3383e1f5ed03a15ef194aa41cfeedc61770a5619/bench/sweeps/2026-11-23_item38-gap-report/README.md) independently retain 10 and 1 in the explained item 24 capture. Its separate 8 + 21 baseline capture omitted pad explanations.

To reproduce all 147 CSV rows, fetch the pinned #87 commit (`git fetch origin 9045b26ad5e60a448d626f3a8becc5dd782389c6`) and run `python bench/sweeps/2026-11-23_item39-budget-audit/check_saved.py`. This reads the KRT record directly from its Git object and compares the computed CSV with the filed copy.

## How to read the bounds

All of these captures have less than 650M reported expansions through negotiation. The pool therefore starts at the stated floor. Admission tests whether a positive balance remains. There is no numeric expansion request or per-phase reservation. A granted unit can spend more than its available balance before the next check. The 40M repair figure in the older AGENTS trap predates the current 65M shared floor.

Phase expansions count fine and coarse work. Budget charges count fine expansions and the heuristic backward pass, but exclude coarse corridor search. The saved phase coarse field combines the latter two. For repair and the final pass the charge lies between phase expansions less coarse and all phase expansions. For second chance, passes 0 and 1 also contribute uncharged work, so its lower bound begins at zero. Propagate these bounds through the shared balance, floored at zero. When the raw repair-exit note records exhaustion, cumulative spending through repair is at least the limit. This tightens the individual lower bounds using the other phase's maximum. Compact records omit zero counters and notes. The CSV restores omitted zero counters in present phases and labels the note unavailable. Bounds can be loose. Its search counts are observed calls, and none of the old records enumerates the units granted, denied, or left unvisited.

## Pinned capture and dependency handoff

[Hosted workflow and artifacts](https://github.com/lfarrand/hyperroute/actions/runs/45242682214). Both jobs use KiCad 10.0.8, the eight demos, the same KiCad project rules, and `--explain-unrouted`. Control builds `5e8046b`. Profile builds `eb5553b` and adds `--profile-budget`. Both score their own routed boards with the classifier from #101 at `3383e1f`. These are functional captures on hosted runners. The serial PC slot and timing records belong to the existing benchmark work.

- In each entered budgeted phase, `budget.limit`, `used_before` and `used_after` are the shared limit and cumulative committed charges. Their difference gives the phase charge. Every unit names the actual net and pass or zero-based repair round. A recorded request is an admitted or denied outer unit. A grant is one admitted unit. `spent` is its actual charge. The available expansions at admission are `max(0, limit - used_before)`, with no reservation.
- Second chance records the first budget rejection for each affected net. A pass requiring a nonexistent seed never asks. Repair tests the budget before checking the current net. When it stops, the trace lists only incomplete non-fanout nets remaining in that round. The current net is marked denied if it meets those criteria, and the rest are marked unvisited. A cached repair can be admitted and spend zero. `inner_denials` counts failed budget checks inside an admitted repair unit. A nested check or a denied unit does not predict the number or cost of A* searches it would have invoked.
- [PR #90 at aafa38b](https://github.com/lfarrand/hyperroute/pull/90) measures the serial conflict-settlement attempts and possible fallback overlap. This trace uses the existing master-thread budget at the two second chances and repair. Replica preprocessing and discarded speculative work carry no charge here. The JSON adds an opt-in object to the existing phase records.
- Join a uniquely matched `no-blocker` endpoint from #101 to its net's units in that same report. Leave ambiguous, unmatched, off-board and net-only indeterminate edges unassigned. This identifies which phases granted, denied or never visited the **net**. A net can have several open pads, and cleanup can change the available path. Establishing that a particular denial caused one pad to remain open requires the pad's tree and copper state at that boundary and a controlled replay that admits the unit and checks that pad and KiCad DRC. That experiment and allocation changes belong to the later decision.

Extract the two artifacts to separate directories and run:

```text
python bench/sweeps/2026-11-23_item39-budget-audit/check_capture.py CONTROL PROFILE > joined.json
```

The checker requires successful benchmark completion on both sides for each board (router exit 0 or 2, no timeout or error). A saved session can still be scored after a timeout. It also verifies both source pins, classifier pin, full suite, DSN bodies, SES digests, phase counts, charge reconciliation, agreement with the repair-exhaustion note, legal phase decisions, identical explanations and matched clear pads, and the KiCad scores and new violations. The resulting JSON retains each matched pad's net decisions. A failed or missing board prevents a complete comparison.
