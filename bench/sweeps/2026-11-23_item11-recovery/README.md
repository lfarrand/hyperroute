# Item 11 connection recovery, 2026-11-23

Lee chose to recover the connections lost under `--global-route` and keep the expansion targets in the plan. Main for this screen is `95574227d20cfbbda0810b9f8bbf12538c22bdce`. The item 9 reference stays fixed at `pc/0002` (`624332c`).

## Saved per-net results

[historical-net-differences.csv](historical-net-differences.csv) lists every net whose reported number of missing connections changed. The reasons are the router's labels for the remaining pads. They do not identify which earlier route occupied a pad's escape.

| Demo | Additional missing connections on nets that got worse | Fewer missing connections on nets that improved | Change in KiCad routed |
|---|---:|---:|---:|
| interf_u | 10 | 1 | −9 |
| kit-dev-coldfire-xilinx_5213 | 13 | 12 | −1 |
| video | 63 | 58 | −5 |
| ecc83-pp, pic_programmer, StickHub, multichannel_mixer-unrouted, complex_hierarchy | 0 | 0 | 0 |

On interf_u, eight nets got worse. Each had a missing U9 pad. /PC-A0 and /PC-A9 each also missed a BUS1 pad. /MA10 improved by one and /DONE was already missing in both runs. On video, 98 nets changed their missing count. This rules out treating the difference of five as five isolated pad failures.

The default input for this comparison was the saved underlying pc/0003 run on Lee's PC, `D:\hr-item10-2026-11-22\record4.json` (SHA-256 `e5d1f92f0d57ef4e2dad2f3bd4119360f0dbdcc653af788b38024a7410bd144b`). The guided input was [run_final.json](../2026-11-22_item11-global-routing/run_final.json) (SHA-256 `9835f3c375a2ea9ccd65dda21db03d22140e38ed094d91ed27e5f8d468ab3974`). The CSV compares missing counts by exact board and net name, includes gains and losses, and retains the original pad descriptions.

## First candidate and screen design

When every fine-grid terminal of the pad or connected pad group projects onto a congested coarse cell, try the ordinary detailed search sequence from the start. This tests whether guiding a legal route near a crowded pad can take away a neighbouring escape. A connection with even one uncongested access cell keeps the original guidance. The existing coarse planner, expansion accounting, replan and default path apply as before.

The CI screen compares default and guided runs on base and candidate, through KiCad 10.0.8, on the eight demos. Each artifact carries the full benchmark JSON, including per-net reasons, routed DRC, and the SES hashes. [compare.py](compare.py) checks both routed counts and eligible denominators against current default, all eight default session hashes and expansion counts, zero new DRC, and the original item 9 ceilings. The video ceiling is 429,019,122 expansions for at least 1347 KiCad connections. Interf_u, StickHub and pic_programmer must reach their item 9 counts within 57,178,706, 6,632,984 and 5,311,093 expansions respectively. The workflow used CI only for functional measurements. Existing C++ global-route tests check copper connectivity, clearance, fallback and thread determinism.

## Rejected congested-pad fallback

[CI run 45231121920](https://github.com/lfarrand/hyperroute/actions/runs/45231121920) compared `9557422` and `dc38568` on KiCad 10.0.8. The four arms finished. All eight default sessions, expansion counts and both connectivity counts matched. Every arm had zero new KiCad DRC violations on every demo. The comparison rejected the fallback; it has been removed from the router.

| Demo | Main default, KiCad | Main guided, KiCad | Fallback guided, KiCad | Main guided expansions | Fallback guided expansions |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 20/20 | 20/20 | 20/20 | 51,968 | 51,968 |
| interf_u | 198/200 | 189/200 | 189/200 | 62,259,943 | 62,259,943 |
| pic_programmer | 125/125 | 125/125 | 125/125 | 3,208,813 | 3,208,813 |
| StickHub | 224/226 | 224/226 | 224/226 | 6,632,984 | 6,632,984 |
| multichannel_mixer-unrouted | 160/160 | 160/160 | 160/160 | 3,104,958 | 3,104,958 |
| complex_hierarchy | 112/112 | 112/112 | 112/112 | 1,363,103 | 1,363,103 |
| kit-dev-coldfire-xilinx_5213 | 517/534 | 516/534 | 507/534 | 171,606,000 | 188,031,340 |
| video | 1347/1458 | 1342/1458 | 1337/1458 | 422,821,560 | 439,698,527 |

[All 32 board rows](screen-45231121920/boards.csv) include router counts, eligible denominators, phase counters and session hashes. [The per-net differences](screen-45231121920/nets.csv) include changes in the reported pad reasons even when missing counts match. Both default arms gave the same results. Relative to the incumbent guide, coldfire lost 14 and regained 5 across nets, video lost 66 and regained 61. Interf_u's two guided sessions were byte-identical. The raw archives below were downloaded intact and their SHA-256 hashes matched GitHub's artifact digests.

| Original ZIP | GitHub artifact ID | SHA-256 |
|---|---:|---|
| [Reference default](screen-45231121920/item11-reference-default.zip) | 14848823427 | `296f7e5b7b0b3820f5e06420c230f55c9e879fbd40d25dc3efea478dde05f93e` |
| [Reference guided](screen-45231121920/item11-reference-guided.zip) | 14846418947 | `f9551e0bcf8f87a392c6c35840cb3a6849d0fc0115801d0e424e79b55bc06a6c` |
| [Candidate default](screen-45231121920/item11-candidate-default.zip) | 14850566554 | `1274b0ace48984ada59d48b63a3ed765028aa38eb681f87e6515084fbd42b85b` |
| [Candidate guided](screen-45231121920/item11-candidate-guided.zip) | 14849790088 | `1ee913e0e00484e17b0e07af69ec850a5408a09378af2dabb4c27fb700057045` |

## Ordinary first-pass experiment

On interf_u, 3,013 of 3,083 incumbent global-corridor searches found a path. The ordinary first pass ended with 94 conflicting nets and the guided first pass with 100. By pass three those counts were 57 and 78. The difference already exists before the occupancy replan. At handoff the counts were 41 and 70. Coldfire also handed off more conflicts (68 ordinary, 86 guided) as did video (227 ordinary, 256 guided). The reports show where the counts diverge; they do not identify which early route took an individual pad's remaining exit.

[The second CI-only patch](ordinary-first-pass.patch) applies to the incumbent router. It uses ordinary batch windows and ordinary detailed search for exactly the first negotiation pass. Coarse planning is still charged, corridor guidance begins on pass two, and the existing pass-three replan stays in place. No board names or new tuning parameters enter the router. Video's ordinary first pass cost 9,700,277 additional expansions in this screen, exceeding the incumbent's 6,197,562 expansions of headroom. The hypothesis needs downstream savings as well as copper recovery.

CI repeats the four arms. It checks fresh reference counts and sessions against the archived controls, compares exported DSNs across arms, and checks first-pass expansions, searches, batching and residual conflicts for each board. A separate profiled interf_u run must reproduce its ordinary unprofiled result within each arm, including the SES hash. Candidate guided must match the default first-pass per-net work, windows, conflict vertices and cell hashes, and show later corridor use. CI also runs the global-router copper connectivity, clearance and determinism fixtures against the patched binary. The original acceptance comparison runs after these controls. No PC slot is assigned to the rejected fallback.

## Ordinary first pass rejected on the eight demos

All four routing jobs succeeded in [run 45243961347](https://github.com/lfarrand/hyperroute/actions/runs/45243961347). The patched C++ global-router fixtures passed. The hosted comparison failed in the profile control and skipped acceptance. With the four original ZIPs, the repaired control passes and the unchanged acceptance script rejects the candidate on interf_u, coldfire and video. The [archive manifest](screen-45243961347/manifest.json) records the source commits, failed step and GitHub digests. [All 32 board rows](screen-45243961347/boards.csv) retain both connection counts, denominators, expansions, conflicts, new DRC and session hashes. [Per-net changes](screen-45243961347/nets.csv) include gains and losses.

| Demo | Main default / guided / candidate KiCad routed | Main guided expansions | Candidate expansions |
|---|---|---:|---:|
| ecc83-pp | 20 / 20 / 20 of 20 | 51,968 | 51,968 |
| interf_u | 198 / 189 / 192 of 200 | 62,259,943 | 81,552,064 |
| pic_programmer | 125 / 125 / 125 of 125 | 3,208,813 | 3,597,834 |
| StickHub | 224 / 224 / 224 of 226 | 6,632,984 | 6,632,984 |
| multichannel_mixer-unrouted | 160 / 160 / 160 of 160 | 3,104,958 | 2,782,071 |
| complex_hierarchy | 112 / 112 / 112 of 112 | 1,363,103 | 1,259,905 |
| kit-dev-coldfire-xilinx_5213 | 517 / 516 / 515 of 534 | 171,606,000 | 174,031,147 |
| video | 1347 / 1342 / 1333 of 1458 | 422,821,560 | 510,697,993 |

All default sessions and work counts matched. Every round trip had zero new DRC. Relative to incumbent guidance, interf_u recovered eight connections on improving nets and lost five elsewhere. Coldfire recovered eight and lost nine. Video recovered 50 and lost 59. No PC routing or timing was used.

### Why the fixture failed

The traced arm enabled both `--profile-nets` and `--explain-unrouted`. The latter searches for diagnostic paths during `export_result` in `src/router.cpp`. Its work is counted in the export phase. Both default arms spent an extra 1,082,182 expansions there, incumbent guided spent 5,162,813, and candidate guided spent 3,082,057. Every arm's interf_u SES hash, counts and routing-phase work matched its unprofiled partner. The original fixture incorrectly expected the diagnostic and ordinary totals to match.

The repaired control requires matching phase order, identical expansions, coarse expansions and searches in every non-export phase, an empty ordinary export search budget, and reconciled total searches and expansions for both reports. The acceptance comparison continues to use all expansions of the **unprofiled** router. Two [artifact replay tests](test_profile_accounting.py) cover the original failure and a one-expansion shift from export into negotiation. The workflow reported acceptance separately when downloaded artifacts were available.

### What the matched seed shows

On interf_u the candidate exactly reproduced the ordinary first pass's net records, conflict vertices and cell hashes. Of those same 94 conflicting nets, the ordinary second pass retained 63 and the guided second pass retained 82. Neither introduced a newly conflicting net on that pass. Twenty-two nets were in conflict only with guidance and three only without it. The [per-net conflict evidence](screen-45243961347/interf_u-early-conflicts.csv) identifies them. At handoff the candidate still had 69 conflicts against 41 ordinary and 70 incumbent guided. A matched first pass alone did not repair the subsequent negotiations.

The [next CI-only experiment](ordinary-second-pass.patch) preserves the incumbent guided seed, uses ordinary windows and detailed search on **pass two only**, and resumes the incumbent guide on pass three. This tests guidance on the first reroute with a positive occupancy penalty while retaining the cheaper guided seed. The fixture requires an incumbent-identical first-pass trace, positive cumulative global corridor attempts in pass one, an unchanged count through pass two and an increase in pass three. The four-arm comparison retains all eight boards and the original item 9 thresholds. Neither rejected variant receives a PC slot. The 21 KRT boards remain outside these two screens.

## Ordinary second pass rejected on the eight demos

[Run 45264515461](https://github.com/lfarrand/hyperroute/actions/runs/45264515461) at `026205a` (candidate patch [ordinary-second-pass.patch](ordinary-second-pass.patch); reference `9557422`; KiCad 10.0.8) was not an infrastructure or fixture failure. All four routing jobs succeeded, the patch applied, and the patched `kr_tests "[global]"` passed (85 assertions in 6 test cases). The archived accounting replay passed. The pinned-control step also passed: both reference arms reproduced the archived counts, expansions and SES hashes from run 45231121920, all four arms routed byte-identical DSNs, and candidate pass one matched incumbent guidance on all eight demos and the interf_u per-net trace. The interf_u notes show corridor attempts of 198 through pass one, 198 through pass two and 350 through pass three. Guidance was off for exactly pass two. Only the unchanged acceptance comparison failed. It rejected the candidate on interf_u, coldfire and video. The [manifest](screen-45264515461/manifest.json) records the commits, job URLs, step outcomes and artifact digests.

The four ZIPs below were downloaded through the GitHub API. Their SHA-256 hashes match GitHub's digests. Offline, `first_pass_controls.py` and `compare.py` give the hosted verdicts on these files. [tabulate.py](tabulate.py) wrote [all 32 board rows](screen-45264515461/boards.csv), [per-net differences](screen-45264515461/nets.csv) and [interf_u conflicts for passes one to three](screen-45264515461/interf_u-early-conflicts.csv). Run on the 45243961347 ZIPs, it reproduces that screen's `nets.csv` and conflict CSV byte for byte, and its `boards.csv` in every shared column.

| Demo | Main default / guided / candidate KiCad routed | Main default / guided / candidate expansions | Item 9 floor and ceiling | Verdict |
|---|---|---:|---|---|
| ecc83-pp | 20 / 20 / 20 of 20 | 51,968 / 51,968 / 51,968 | — | pass |
| interf_u | 198 / 189 / 191 of 200 | 57,178,706 / 62,259,943 / 65,640,510 | 198 within 57,178,706 | **fail**: 7 short and 8,461,804 over |
| pic_programmer | 125 / 125 / 125 of 125 | 5,311,093 / 3,208,813 / 3,898,669 | 125 within 5,311,093 | pass |
| StickHub | 224 / 224 / 224 of 226 | 6,632,984 / 6,632,984 / 6,632,984 | 224 within 6,632,984 | pass (unchanged) |
| multichannel_mixer-unrouted | 160 / 160 / 160 of 160 | 4,414,300 / 3,104,958 / 3,594,031 | — | pass |
| complex_hierarchy | 112 / 112 / 112 of 112 | 1,020,459 / 1,363,103 / 1,529,991 | — | pass |
| kit-dev-coldfire-xilinx_5213 | 517 / 516 / 507 of 534 | 192,475,837 / 171,606,000 / 146,124,460 | at least main default | **fail**: 10 below default, 9 below guided |
| video | 1347 / 1342 / 1341 of 1458 | 715,031,871 / 422,821,560 / 614,832,195 | 1347 within 429,019,122 | **fail**: 6 short and 185,813,073 over |

Eligible denominators matched in every arm. Router counts moved with KiCad counts on every board. All 32 round trips had zero new DRC violations. Both default arms produced identical sessions, counts, expansions and conflict traces. Relative to incumbent guidance, the candidate lost 7 connections and regained 9 on interf_u, lost 17 and regained 8 on coldfire, and lost 59 and regained 58 on video (12, 25 and 101 nets changed).

### Where the hypothesis failed

Pass two did what the experiment asked. Interf_u's conflicts after pass two fell from 86 (incumbent guidance) to 67, near ordinary routing's 63. Sixty of those 67 nets were also conflicts in the ordinary route, and 7 had cells identical to it. When guidance resumed on pass three, conflicts rose to 75, against 57 ordinary. Negotiation then stopped without progress after 8 passes with 67 conflicts. Incumbent guidance hands off 70 after 19 passes; ordinary routing hands off 41.

The conflict counts per negotiation pass ("R" is the pass-three replan) show the same convergence on all three rejected boards. The ordinary-first-pass rows are from run 45243961347:

| Demo | Ordinary (default) | Incumbent guidance | Ordinary pass one | Ordinary pass two |
|---|---|---|---|---|
| interf_u | 94 63 57 … 41 (19 passes) | 100 86 78 R … 70 (19) | 94 82 74 R … 69 (15) | 100 **67** 75 R 72 67 67 67 67 (8) |
| coldfire | 177 126 100 … 68 (16) | 183 135 123 R … 86 (21) | 177 133 122 R … 84 (25) | 183 **118** 119 R … 86 (14) |
| video | 344 306 282 … 227 (15) | 348 311 302 R … 256 (17) | 344 315 305 R … 258 (24) | 348 314 303 R … 255 (29) |

Both rejected early-pass variants returned to the incumbent's plateau within a few guided passes, whichever pass they changed. That points at guided passes three onward for the lost connections. They are also where the expansion gain is. Of video's negotiation expansions, passes three onward cost 448,518,576 ordinary, 190,161,449 under incumbent guidance and 341,851,147 here. Work after negotiation costs about 204–220 million in every arm, which leaves negotiation about 210 million under the 429,019,122 ceiling. On interf_u, stopping early moved work into repair (45,896,243 against 31,361,129 for incumbent guidance), so the candidate exceeded the ceiling that ordinary routing exactly meets.

**Conclusion.** Restoring ordinary search on one early pass, the first or the second, does not recover item 11's connections. The guided plateau re-forms after the pass-three replan. Another early-pass variant is not justified. A change to guided passes three onward would trade directly against video's expansion target. It is a different hypothesis, not a narrow recovery, and is not screened here. No PC slot is requested for this variant.

## Selective release rejected on the eight demos

The archived patch applies at `08b9dbd`, the last pre-merge head. Its router source and patch match `ef12dcf`, the head used for the recorded screen. On `main` at `54018ae`, the patch fails to apply at `src/router_negotiate.cpp:719` and `src/router_search.cpp:716`. On merged head `169923e`, all three candidate jobs (default, guided and guided-1t) therefore failed before routing. The recorded screens and their figures are unchanged. At Lee’s request, the screen workflow was removed from this branch before merge. The recorded run IDs remain in this README. A new item 11 trial needs a port of the patch and a new workflow. [Screen run 45602801393](https://github.com/lfarrand/hyperroute/actions/runs/45602801393)

[Run 45357847830](https://github.com/lfarrand/hyperroute/actions/runs/45357847830) attempt 2, at head `ef12dcf` with [selective-release.patch](selective-release.patch), is a measured no-go. The rule and the 65,536-by-16 allowance in [selective-release.md](selective-release.md) were not changed after the results. Reference routing is `9557422`. KiCad is 10.0.8. Attempt 1 failed in seconds with no runner and no artifacts. Attempt 2 assigned runners: all five routing jobs succeeded, the patch applied, and `kr_tests "[global]"` passed on the candidate guided build. The archived accounting replay passed. The selective-release controls passed: default arms issued no grants, the first two guided passes matched the reference on every board, each retry reconciled with its phase, and the one-thread guided replay matched the two-thread candidate on sessions, both connectivity counts, expansions and new DRC (workers 1 and 2). The acceptance comparison then rejected interf_u, coldfire and video. This was not a workflow fault. The [manifest](screen-45357847830/manifest.json) records the jobs and the GitHub digests. The five ZIPs below match those digests. [All 32 board rows](screen-45357847830/boards.csv) hold both counts, denominators, expansions, conflicts, new DRC and session hashes. [Per-net changes](screen-45357847830/nets.csv) include gains and losses. The one-thread arm is not a sixth row: it repeats the candidate guided counts and session hashes.

| Demo | Default / guided / candidate KiCad routed | Default / guided / candidate expansions | Item 9 bar | Grants (kept, charged) | Verdict |
|---|---|---|---|---|---|
| ecc83-pp | 20 / 20 / 20 of 20 | 51,968 / 51,968 / 51,968 | — | 0 (0, 0) | pass, unchanged |
| interf_u | 198 / 189 / 192 of 200 | 57,178,706 / 62,259,943 / 69,176,686 | 198 within 57,178,706 | 16 (4, 820,976) | **fail**: 6 short and 11,997,980 over |
| pic_programmer | 125 / 125 / 125 of 125 | 5,311,093 / 3,208,813 / 4,116,745 | 125 within 5,311,093 | 8 (4, 359,623) | pass |
| StickHub | 224 / 224 / 224 of 226 | 6,632,984 / 6,632,984 / 6,632,984 | 224 within 6,632,984 | 0 (0, 0) | pass, unchanged |
| multichannel_mixer-unrouted | 160 / 160 / 160 of 160 | 4,414,300 / 3,104,958 / 3,673,084 | — | 4 (3, 133,679) | pass |
| complex_hierarchy | 112 / 112 / 112 of 112 | 1,020,459 / 1,363,103 / 1,928,999 | — | 13 (9, 176,552) | pass |
| kit-dev-coldfire-xilinx_5213 | 517 / 516 / 516 of 534 | 192,475,837 / 171,606,000 / 172,297,457 | at least the default 517 | 16 (2, 1,002,358) | **fail**: 1 below default, same as guided |
| video | 1347 / 1342 / 1342 of 1458 | 715,031,871 / 422,821,560 / 423,804,600 | 1347 within 429,019,122 | 15 (0, 983,040) | **fail**: 5 short |

Router counts moved with the KiCad counts: interf_u 198 / 189 / 192 of 200, coldfire 526 / 525 / 525 of 543, video 1360 / 1355 / 1355 of 1471. Eligible denominators matched in every arm. All 32 round trips, and the one-thread replay, had zero new DRC violations. Both default arms were identical, including session hashes. Video's candidate session hash equals the guided reference (`3eca77320713e873c7df7f6cbc59803c717d74ddbdde89609ce72d0947f94082`): every retry rolled back, and the 983,040 charged expansions are exactly fifteen full grants. Relative to incumbent guidance, interf_u regained 7 missing connections and lost 4 across 9 nets (KiCad +3). Coldfire regained 10 and lost 10 across 20 nets (KiCad unchanged at 516). Video's missing counts did not change. Pass-two expansions match the guided reference on every board, so the first two guided passes were preserved.

**Conclusion.** One ordinary retry per pass, from pass three, for a net that stayed in conflict under guidance, does not meet the item 9 floors. Interf_u gains three connections against guidance and still finishes 6 short, 11,997,980 expansions over 57,178,706. Video keeps 1342 and spends the discarded-search budget with nothing kept. Coldfire stays one connection below default. Guidance stays opt-in. No 29-board qualification and no PC timing are requested for this candidate.

| Original ZIP | GitHub artifact ID | SHA-256 |
|---|---:|---|
| [Reference default](screen-45357847830/item11-reference-default.zip) | 14950557497 | `e1c5f5eab61713087350adc28f9092b0cebe069ddf2d4effb0bce8002b3cea90` |
| [Reference guided](screen-45357847830/item11-reference-guided.zip) | 14947554806 | `c5bdac05704f770021b8655c3ee2b2f7026fd87bc5bdf8b6891219a17ae8f857` |
| [Candidate default](screen-45357847830/item11-candidate-default.zip) | 14951095686 | `27475726796cd7dfff7c0c6069d89680323013c8f744ca57780d6eade75e6291` |
| [Candidate guided](screen-45357847830/item11-candidate-guided.zip) | 14948849938 | `3c656fbf5efc2de7a41236e80f67cd6a08f53b1dc8488d3e1208a3485f06eaec` |
| [Candidate guided, 1 thread](screen-45357847830/item11-candidate-guided-1t.zip) | 14949307390 | `b9050e0d6950146ab92b65dc1b8ffa1127d14ec491cabd3c419487957eed1f6f` |

| Original ZIP | GitHub artifact ID | SHA-256 |
|---|---:|---|
| [Reference default](screen-45264515461/item11-reference-default.zip) | 14868000371 | `39dc28ca1bc0a7bff997d9fd541ebbd80d1247b24b20015c53661f161adf8b11` |
| [Reference guided](screen-45264515461/item11-reference-guided.zip) | 14868336046 | `9a7b9b594f9c7c984330fe263c04a8a7b61e806dfd430dd680549361d309f73b` |
| [Candidate default](screen-45264515461/item11-candidate-default.zip) | 14868225600 | `ac3ca69d2ab036b20d942720331054f535c5f79991d607ba3b7e727df6229092` |
| [Candidate guided](screen-45264515461/item11-candidate-guided.zip) | 14868365533 | `d2e2a9a4bc453c520419688f839acb3060e316d36ec0a00ed6c1f0c0d7cb739d` |

## Remaining 29-board validation

No recovery candidate has passed the eight-demo screen, including the selective-release trial above, so nothing below has been run. It applies to a future candidate that passes. After the independent PC baseline releases the machine, synchronize with the landing base. On Lee's PC compare the default control, existing guidance and the recovery candidate on the same eight demo and 21 KRT inputs and rules. Record each board's KiCad and router counts and denominators, new DRC identities, expansions, and SES hash. Compare default hashes and repeat the guided session at one and multiple threads. Investigate new DRC on every board; on esp_prog, watchy and ulx3s compare against the contemporaneous main violations individually. Record results for boards that time out or fail import as incomplete.

For timing, use the same compiler, KiCad, DSNs, thread count and `--large-pages`, interleave at least three runs per variant on the PC, and report each median and range with machine state. File records for both suites after synchronizing main and rerunning the checks. This screen does not supply PC timings or a KRT verdict.
