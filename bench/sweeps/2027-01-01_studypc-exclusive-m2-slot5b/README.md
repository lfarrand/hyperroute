# StudyPC Slot 5B, 1 January 2027

Item 867 passed. The dense shove gate detected the seeded delay, but item 745 still
needs checks around each probe. The combined item 853 options lost a connection
on each of two demos. Item 998 stopped after 19 boards. There is no suite speed claim.

## Timing windows and recovery

StudyPC ran local `merge-train-32` at `4141a714cf023b840fb1fc183899895f51f54650`.
The existing Ninja Release build used MSVC 14.52.37025, x64, `/O2 /Ob2 /DNDEBUG`.
The probe linked the Release core and used `/fp:precise`. The processor was an AMD
Ryzen 9 9950X3D2 (16 cores, 32 threads), with 125.615 GiB visible on Windows 11 Pro
10.0.26300. All blocks used ordinary pages. The [initial](env_before.json) and
[final](env_after.json) snapshots agree on boot time, all four binary hashes, the
Git revision, KiCad CLI and pcbnew 10.0.9 and High performance. Standby and
hibernate on AC were both zero. Neither snapshot found a competing executable.
`tools/bench.py --check-env` returned 0 and reported AC and an exclusive slot at
both checks. The first output is in [block 0](block0_video_calibration.json).
These are point samples. Thermal state was unknown.

The harness requested continuous system wakefulness during each timed block.
The interruption broke continuity between windows. Group records retain their
own power and process checks. All times below are UTC.

| Block | Start | End | Evidence used |
|---|---|---|---|
| 0, video | 10:59:29 | 11:06:48 | Original calibration only |
| 4, item 867 | 11:07:06 | 11:07:18 | Five measured runs with individual checks |
| 1, item 745 | 11:07:31 | 11:11:44 | Functional replay and gate observations only |
| 2, item 853 | 11:12:19 | 12:27:57 | 29 functional results. Exclude groups 2 and 3 from timing |
| 3, item 998 | 12:28:21 | 12:38:18 | Group 1 functional results only |

The last group finished writing at 12:38:20. The coordinator's 12:44:41 SSH
check came after every recorded run. No router or group driver was running on
recovery. [Recovery checks](recovery.json) confirmed unchanged binaries, boot,
power and revision. A fresh calibration stopped at 12:51:58 during warm-up.
Codex PID 81316, the local automation host, used 0.422 CPU seconds in a
one-second sample. During another 60 seconds with no interactive commands,
one-second peaks reached 0.484 CPU seconds for Codex and 1.000 for Git.
The guard stopped only the new calibration process tree. No resumed timing
sample qualified. The final environment check at 12:59:25 was taken after
functional KiCad checks. It cannot certify the interval retrospectively.

The original video warm-up took 107.991388 s. Three measured runs gave
**108.139369 s median [107.608341..108.912448], 1.206% spread**, within 5%.
All four runs had 1,003,230,893 expansions and the same session digest
`5e52180394bc67de021d06a6c9975354c356375927e3bf643f283c9cde9f2dd4`.
Maximum absolute clock drift was 0.001021 s. Recalibrate before resuming.

## Item 867. Incremental 3D collision, done

The [drag test](block4_item867_3d_drag_collision.json) loaded STEP geometry
for an enclosure, heatsink and busbar alongside 1,024 parts. Each process
discarded 240 motions, then measured 720 translations with rotation and
alternating views. The harness also discarded one whole process. Each timed
process had a power and competitor check before and after it.

Across [five measured processes](block4_item867_3d_drag_collision.csv) the
minimum was **0.0537 ms**, the median of the five medians was **0.1150 ms**
and the maximum was **1.0134 ms**. The medians ranged from 0.0804 to
0.11725 ms (32.04% spread). Every one of the 3,600 measured updates passed
the strict 16 ms limit. The timer covered the live drag call. It excluded
screen presentation and file import. The test checked the expected obstacle,
negative gap, positive intersection volume and repeated gap for each motion.
The original core and GUI checks passed 5,572 and 89 assertions respectively,
including camera and selection, view switching, fold scrubbing and local IDX
review with explicit commit and rollback. This closes Phase CT (7 of 7).

## Item 745. Dense shove, in progress

The ten-layer replay used 1,128 components and eight gestures. It compared
frame and marker latency with an extra full clearance pass before frame
publication. Five baseline samples per dispatch fixed the threshold before
the candidate. A regression requires both a minimum above the baseline
maximum and a p95 above the baseline p95 plus its range. Each dispatch then
ran three alternating pairs after warm-up.

| Dispatch and arm | Median ms | Range ms | Spread | Frozen p95 limit ms |
|---|---:|---:|---:|---:|
| Sequential baseline arm | 7108.42 | 7037.60..7186.95 | 2.10% | 7973.55 |
| Sequential seeded | 12192.13 | 11459.39..12198.89 | 6.07% | 7973.55 |
| Burst baseline arm | 7030.09 | 6916.68..7203.48 | 4.08% | 7769.00 |
| Burst seeded | 12285.03 | 12151.76..12544.86 | 3.20% | 7769.00 |

The [raw distributions and hashes](block1_item745_dense_shove_gate.json) and
[gesture results](block1_item745_dense_shove_gate.csv) show 8/8 seeded frame
and marker detections in each dispatch and 0/8 on each control. All 22 retained
replays agreed on copper and markers, with zero stale frames or violations.
The harness checked round boundaries, leaving gaps between individual probes.
Git consumed 0.484 CPU seconds in the following 1.5-second sample. That sample
alone cannot establish overlap. Repeat with per-probe checks before accepting
the timing gate.

## Item 853. Combined strict search, open

The comparison enabled **both** `--crowded-source` and `--reachability-abort`
against defaults. It does not isolate reversal or exercise a memory cap.
Each board used [its project flags](rules_29.json), one discarded warm-up per
arm, then AB, BA, AB through `tools/ab_bench.py --idle`. The [group runs](block2_item853_runs.json)
retain raw times, actual flags, power and CPU samples. Git PID 85960 used
1.344 CPU seconds after group 2 and 1.406 before group 3, each in 1.5 seconds.
Exclude both groups. The [original harness comparisons](block2_item853_29boards_ab.json)
precede that review. The [reviewed CSV](block2_item853_29boards.csv) and
[summary](block2_item853_29boards_summary.json) supersede their timing verdicts.
Overlapping ranges are not resolved. Spread is range width divided by median.

KiCad imported both first-round sessions for all 29 boards, refilled zones and
counted connections. The [physical DRC comparisons](block2_item853_kicad.json)
found no additional findings against the routed control on any board.
Against stripped inputs, 23 boards were clean on both arms and six were
indeterminate because KiCad capped its input reports. The table marks those
six as unknown. A blank new-DRC count means unknown. The algorithm's internal
counts differ from KiCad's connectivity score.

KiCad counted **6,729 to 6,737 of 7,523**. The aggregate masks two losses.
`interf_u` fell from 198 to 197 and `kit-dev-coldfire-xilinx_5213` from 534
to 533. The kill criterion applies even though failed strict expansions fell
from 162,549,109 to 97,980,708 (39.72%). Keep the options off. Isolate
the losses before further timing. The six large boards remain unmeasured here.

Each timing cell gives median seconds, [minimum..maximum] and spread. A is
the default and B is the combined arm. Times in excluded rows are retained
for audit only. The CSV gives per-board expansions, counters and both session
digests. Five boards matched across arms on both digest and expansions.

| Board | KiCad A to B | A seconds | B seconds | Timing | DRC vs input |
|---|---:|---:|---:|---|---|
| `StickHub` | 222 to 222 | 2.5039 [2.4868..2.5302] 1.73% | 2.5350 [2.4018..2.6493] 9.76% | not resolved | clean |
| `cap_chain` | 4 to 4 | 0.1208 [0.1076..0.1306] 19.04% | 0.1247 [0.1207..0.1303] 7.70% | not resolved | clean |
| `complex_hierarchy` | 112 to 112 | 0.6072 [0.6053..0.6074] 0.35% | 0.6103 [0.6039..0.6311] 4.46% | not resolved | clean |
| `ecc83-pp` | 20 to 20 | 0.1546 [0.1459..0.1782] 20.89% | 0.1613 [0.1467..0.1680] 13.21% | not resolved | clean |
| `esp_prog` | 45 to 45 | 0.2960 [0.2917..0.3133] 7.30% | 0.3069 [0.3006..0.3159] 4.99% | not resolved | clean |
| `fb_t2q_fresh` | 115 to 116 | 23.1149 [22.7599..23.2263] 2.02% | 18.4641 [18.2988..18.5270] 1.24% | excluded | clean |
| `fb_t2q_human` | 118 to 119 | 17.7703 [17.5615..18.0483] 2.74% | 19.5317 [19.3332..19.8822] 2.81% | excluded | clean |
| `fb_t2q_pairs` | 115 to 116 | 22.6694 [22.3291..23.3916] 4.69% | 18.1910 [17.9957..18.1998] 1.12% | excluded | clean |
| `fb_t2q_pairs2` | 118 to 119 | 14.1484 [13.6970..14.5259] 5.86% | 15.5593 [15.0969..15.6899] 3.81% | excluded | clean |
| `flat_hierarchy` | 127 to 127 | 3.0104 [2.8683..3.0923] 7.44% | 3.0664 [2.9963..3.0843] 2.87% | not resolved | clean |
| `glasgow_revC` | 739 to 742 | 34.1586 [33.7102..34.4738] 2.24% | 36.8474 [36.6243..37.1404] 1.40% | excluded | unknown |
| `haasoscope_pro_max_test` | 336 to 336 | 131.8274 [131.0589..133.1382] 1.58% | 133.5281 [133.0005..134.1867] 0.89% | not resolved | unknown |
| `interf_u` | 198 to 197 | 4.3028 [4.1255..4.4082] 6.57% | 4.7083 [4.6736..4.9105] 5.03% | slower | clean |
| `kit-dev-coldfire-xilinx_5213` | 534 to 533 | 38.9246 [38.3141..39.1985] 2.27% | 46.0602 [45.0945..47.0533] 4.25% | excluded | unknown |
| `lvds_converter_dualclk` | 54 to 54 | 0.4103 [0.4086..0.4408] 7.85% | 0.4093 [0.4078..0.4163] 2.08% | not resolved | clean |
| `multichannel_mixer-unrouted` | 160 to 160 | 1.0266 [1.0195..1.1063] 8.46% | 1.0489 [0.9906..1.0619] 6.80% | not resolved | clean |
| `orangecrab_ext_pll` | 542 to 543 | 20.7250 [20.7008..20.9971] 1.43% | 24.9106 [24.5198..24.9783] 1.84% | excluded | unknown |
| `pic_programmer` | 125 to 125 | 1.4802 [1.4368..1.5049] 4.60% | 1.4921 [1.4667..1.5053] 2.59% | not resolved | clean |
| `qfn_csi_underpad_diff` | 4 to 4 | 0.3379 [0.2958..0.3488] 15.69% | 0.2522 [0.2400..0.2656] 10.15% | faster | clean |
| `qfn_diffpair_escape` | 1 to 1 | 0.1319 [0.1274..0.1510] 17.89% | 0.1468 [0.1312..0.1480] 11.44% | not resolved | clean |
| `qfn_interior_pads` | 3 to 3 | 0.1456 [0.1318..0.1494] 12.09% | 0.1520 [0.1293..0.1559] 17.50% | not resolved | clean |
| `qfn_underpad_coupling` | 0 to 0 | 0.1476 [0.1355..0.1512] 10.64% | 0.1385 [0.1306..0.1551] 17.69% | not resolved | clean |
| `rp2350_fpga_eensy_prePlane` | 179 to 179 | 8.1255 [7.8613..8.1900] 4.05% | 8.1906 [8.1797..8.3140] 1.64% | not resolved | clean |
| `sonde_u` | 66 to 66 | 0.5789 [0.5701..0.5917] 3.73% | 0.6295 [0.6002..0.6432] 6.83% | slower | clean |
| `splitflap_driver` | 201 to 201 | 1.8172 [1.8015..1.9561] 8.51% | 1.7707 [1.7318..1.7954] 3.59% | faster | clean |
| `tigard` | 290 to 290 | 2.0073 [1.9999..2.1941] 9.67% | 1.9065 [1.8866..1.9998] 5.94% | faster | clean |
| `ulx3s` | 689 to 689 | 23.5811 [23.5623..23.9508] 1.65% | 27.1130 [26.8074..27.3978] 2.18% | excluded | unknown |
| `video` | 1434 to 1436 | 107.7270 [107.5951..108.0681] 0.44% | 117.3137 [117.2875..119.7434] 2.09% | slower | unknown |
| `watchy` | 178 to 178 | 1.1880 [1.1618..1.2742] 9.46% | 1.1999 [1.1346..1.2267] 7.68% | not resolved | clean |

## Item 998. Learned potential, open

[Group 1](block3_item998_g1.json) compared `--search-contract straight`
with the same contract plus `--learned-potential`, using `--require-identical`.
[All 19 boards](block3_item998_g1.csv) matched on full session bytes and
expansions (87,830,287 per arm). The first learned pass recorded 36,718
verified searches and 368,639,529 evaluations with zero fallbacks.
`qfn_underpad_coupling` ran zero searches. Git used 1.438 CPU seconds in
the 1.5-second post-group sample. Retain parity only. End-to-end inference
cost and speed remain unverified.

Ten boards have no runs in this comparison. Group 2 covers the four
`fb_t2q` boards and `orangecrab_ext_pll`. Group 3 covers
`kit-dev-coldfire-xilinx_5213`, `glasgow_revC` and `ulx3s`. Groups 4 and 5
cover `video` and `haasoscope_pro_max_test`. Start in a new quiet window
with fresh calibration and repeat group 1 for timing.

## Independent checks

The [session audit](session_audit.json) records DSN digests, whole-file
SHA-256 values, expansions and worker counts. All 384 sessions across warm-ups
and measured rounds were byte-identical within each board and arm. Every
measured digest also matched the harness after omitting the two filename
headers. Every measured expansion count matched its route report. Functional
rechecks on the same binaries passed 24 core cases (11,211 assertions) and
two GUI cases (89 assertions). Their times were excluded.
