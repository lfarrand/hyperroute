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

## Candidate and screen

When every fine-grid terminal of the pad or connected pad group projects onto a congested coarse cell, try the ordinary detailed search sequence from the start. This tests whether guiding a legal route near a crowded pad can take away a neighbouring escape. A connection with even one uncongested access cell keeps the original guidance. The existing coarse planner, expansion accounting, replan and default path apply as before.

The CI screen compares default and guided runs on base and candidate, through KiCad 10.0.8, on the eight demos. Each artifact carries the full benchmark JSON, including per-net reasons, routed DRC, and the SES hashes. [compare.py](compare.py) checks both routed counts and eligible denominators against current default, all eight default session hashes and expansion counts, zero new DRC, and the original item 9 ceilings. The video ceiling is 429,019,122 expansions for at least 1347 KiCad connections. Interf_u, StickHub and pic_programmer must reach their item 9 counts within 57,178,706, 6,632,984 and 5,311,093 expansions respectively. The workflow uses CI only for functional measurements. Existing C++ global-route tests check copper connectivity, clearance, fallback and thread determinism.

## Remaining 29-board validation

After the independent PC baseline releases the machine, synchronize with the landing base. On Lee's PC compare the default control, existing guidance and the recovery candidate on the same eight demo and 21 KRT inputs and rules. Record each board's KiCad and router counts and denominators, new DRC identities, expansions, and SES hash. Compare default hashes and repeat the guided session at one and multiple threads. Investigate new DRC on every board; on esp_prog, watchy and ulx3s compare against the contemporaneous main violations individually. Record results for boards that time out or fail import as incomplete.

For timing, use the same compiler, KiCad, DSNs, thread count and `--large-pages`, interleave at least three runs per variant on the PC, and report each median and range with machine state. File records for both suites after synchronizing main and rerunning the checks. This screen does not supply PC timings or a KRT verdict.
