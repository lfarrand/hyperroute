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

The CI screen compares default and guided runs on base and candidate, through KiCad 10.0.8, on the eight demos. Each artifact carries the full benchmark JSON, including per-net reasons, routed DRC, and the SES hashes. [compare.py](compare.py) checks both routed counts and eligible denominators against current default, all eight default session hashes and expansion counts, zero new DRC, and the original item 9 ceilings. The video ceiling is 429,019,122 expansions for at least 1347 KiCad connections. Interf_u, StickHub and pic_programmer must reach their item 9 counts within 57,178,706, 6,632,984 and 5,311,093 expansions respectively. The workflow uses CI only for functional measurements. Existing C++ global-route tests check copper connectivity, clearance, fallback and thread determinism.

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

The repaired control requires matching phase order, identical expansions, coarse expansions and searches in every non-export phase, an empty ordinary export search budget, and reconciled total searches and expansions for both reports. The acceptance comparison continues to use all expansions of the **unprofiled** router. Two [artifact replay tests](test_profile_accounting.py) cover the original failure and a one-expansion shift from export into negotiation. The workflow reports acceptance separately when downloaded artifacts are available.

### What the matched seed shows

On interf_u the candidate exactly reproduced the ordinary first pass's net records, conflict vertices and cell hashes. Of those same 94 conflicting nets, the ordinary second pass retained 63 and the guided second pass retained 82. Neither introduced a newly conflicting net on that pass. Twenty-two nets were in conflict only with guidance and three only without it. The [per-net conflict evidence](screen-45243961347/interf_u-early-conflicts.csv) identifies them. At handoff the candidate still had 69 conflicts against 41 ordinary and 70 incumbent guided. A matched first pass alone did not repair the subsequent negotiations.

The [next CI-only experiment](ordinary-second-pass.patch) preserves the incumbent guided seed, uses ordinary windows and detailed search on **pass two only**, and resumes the incumbent guide on pass three. This tests guidance on the first reroute with a positive occupancy penalty while retaining the cheaper guided seed. The fixture requires an incumbent-identical first-pass trace, positive cumulative global corridor attempts in pass one, an unchanged count through pass two and an increase in pass three. The four-arm comparison retains all eight boards and the original item 9 thresholds. Neither rejected variant receives a PC slot. The 21 KRT boards remain outside these two screens.

## Remaining 29-board validation

After the independent PC baseline releases the machine, synchronize with the landing base. On Lee's PC compare the default control, existing guidance and the recovery candidate on the same eight demo and 21 KRT inputs and rules. Record each board's KiCad and router counts and denominators, new DRC identities, expansions, and SES hash. Compare default hashes and repeat the guided session at one and multiple threads. Investigate new DRC on every board; on esp_prog, watchy and ulx3s compare against the contemporaneous main violations individually. Record results for boards that time out or fail import as incomplete.

For timing, use the same compiler, KiCad, DSNs, thread count and `--large-pages`, interleave at least three runs per variant on the PC, and report each median and range with machine state. File records for both suites after synchronizing main and rerunning the checks. This screen does not supply PC timings or a KRT verdict.
