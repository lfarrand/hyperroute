# Late-phase qualification on the Windows PC, 2026-11-24

**Step 23 missed the threefold target.** The primary metric is the sum of endgame, repair and clean-up from one run. Divide its one-thread median by its eight-thread median. Requested thread count changes the whole router, including negotiation. The separate five-phase sum also includes the two second chances that use the existing replica crew.

- **coldfire.** The three target phases took 16.454 [14.504–23.541] s at one thread and 13.022 [11.896–23.817] s at eight, a ratio of 1.264×. The paired round ratios span 0.988–1.264×. The eight-thread median needed to be at most 5.485 s. Including both second chances gives 1.242×.
- **video.** The three target phases took 27.182 [22.266–37.950] s at one thread and 31.367 [22.156–38.043] s at eight, a ratio of 0.867×. The paired round ratios span 0.867–1.005×. The eight-thread median needed to be at most 9.061 s. Including both second chances gives 0.956×.

**Step 26 can proceed.** Step 23 supplies the requested measurement dependency for item 16. Keep the late-phase implementation opt-in. Changes to layer use need their own comparison at a common routing configuration: aim for at most 48 vias on interf_u, at least 10% fewer across the eight demos, no lost connections, copper connectivity after each pass and at most 5% extra PC time. This thread-count comparison provides no evidence of via reduction.

## Evidence and conditions

- All 174 runs completed. The eight KiCad demos and all 21 named KRT boards had identical session digests, routed counts, total searches and expansions, and ordered per-phase logical work across widths and repeats. The 87 eight-thread sessions also matched their step 21 controls. Physical work by the speculation crew can differ. The archive retains accepted units and discarded expansions. The PC experiment used DSN/SES comparisons. It did not run a new native DRC or connectivity import.
- Same executable built from `1962cab5c92e4c61e093983d782da4834d1f986d` (SHA-256 `efdaa4df1ca84759e309322ee474f00a2f1def2241b8f188ab0714ab6961203a`), Clang 23.1.6 Release, KiCad 10.0.8 and Windows on an AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors). Every run used `--large-pages --speculate 0`; the only option varied was `--threads 1` or `--threads 8`. Both arms used the default report without per-attempt tracing.
- One router ran at a time. The PC was in use. Each board ran both widths consecutively in every round. Rounds one and three used 1 then 8; round two reversed both board order and widths. Ranges are minimum–maximum of three runs; differences inside overlapping ranges are unresolved. A ratio of medians is descriptive, particularly for sub-millisecond phases. The CSV also gives the three paired ratios and their range.
- The binary, all 29 exported DSNs, their hashes and source project-rule arguments came from the [qualified residual capture](../../profiles/2026-11-24_item13-residual-pc/README.md). Its eight-thread trace/off trials had no one-thread arm. The [earlier item 13 thread pairs](../2026-11-23_item13-pc-threads/README.md) used older binaries. Neither provides a rotated width pair at this binary and with these options. No earlier timings were pooled. The earlier per-replica scratch observations below are identified separately.

## Combined phase times

Seconds are median [minimum–maximum]. The ratio columns divide one-thread by eight-thread medians. Compare 3× against the three-phase column on coldfire and video.

| Board | Three phases, 1 thread (s) | Three phases, 8 threads (s) | Three-phase ratio | Five-phase ratio |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.0000 [0.0000–0.0001] | 0.0000 [0.0000–0.0025] | 1.559× | 1.507× |
| interf_u | 4.2900 [4.1675–7.8822] | 3.9387 [3.8371–9.3067] | 1.089× | 1.246× |
| pic_programmer | 0.0492 [0.0438–0.1214] | 0.0447 [0.0418–0.0759] | 1.101× | 1.101× |
| StickHub | 0.1319 [0.1161–0.3309] | 0.1224 [0.1213–0.3028] | 1.077× | 1.075× |
| multichannel_mixer-unrouted | 0.1157 [0.0866–0.2422] | 0.1228 [0.1037–0.1247] | 0.942× | 0.942× |
| complex_hierarchy | 0.0242 [0.0236–0.0707] | 0.0382 [0.0268–0.0744] | 0.633× | 0.633× |
| kit-dev-coldfire-xilinx_5213 | 16.4536 [14.5040–23.5413] | 13.0217 [11.8964–23.8172] | 1.264× | 1.242× |
| video | 27.1824 [22.2663–37.9499] | 31.3668 [22.1562–38.0432] | 0.867× | 0.956× |
| cap_chain | 0.0000 [0.0000–0.0000] | 0.0000 [0.0000–0.0001] | 0.909× | 0.895× |
| esp_prog | 0.0154 [0.0134–0.0274] | 0.0130 [0.0129–0.0203] | 1.188× | 1.188× |
| fb_t2q_fresh | 15.7968 [11.7707–20.3636] | 15.1998 [8.9493–15.8406] | 1.039× | 1.142× |
| fb_t2q_human | 15.0661 [9.7705–16.8383] | 11.8833 [7.2644–12.1838] | 1.268× | 1.350× |
| fb_t2q_pairs | 19.6224 [13.2485–20.0068] | 15.4917 [8.9884–17.1820] | 1.267× | 1.331× |
| fb_t2q_pairs2 | 20.4084 [13.8664–23.3316] | 17.9538 [9.1957–20.1523] | 1.137× | 1.201× |
| flat_hierarchy | 0.3259 [0.1752–0.3384] | 0.2905 [0.1861–0.3270] | 1.122× | 1.122× |
| glasgow_revC | 0.0120 [0.0100–0.0137] | 0.0144 [0.0065–0.0207] | 0.833× | 0.995× |
| haasoscope_pro_max_test | 14.5155 [7.6913–15.8685] | 15.9540 [7.7599–16.0521] | 0.910× | 0.754× |
| lvds_converter_dualclk | 0.0638 [0.0292–0.0888] | 0.0509 [0.0328–0.0573] | 1.253× | 1.253× |
| orangecrab_ext_pll | 17.0018 [8.4905–19.7449] | 18.1753 [10.2571–18.7860] | 0.935× | 0.995× |
| qfn_csi_underpad_diff | 0.1343 [0.0826–0.1398] | 0.1173 [0.0787–0.2649] | 1.145× | 1.145× |
| qfn_diffpair_escape | 0.0000 [0.0000–0.0000] | 0.0000 [0.0000–0.0000] | 1.576× | 1.592× |
| qfn_interior_pads | 0.0000 [0.0000–0.0000] | 0.0000 [0.0000–0.0000] | 0.774× | 0.750× |
| qfn_underpad_coupling | 0.0000 [0.0000–0.0001] | 0.0000 [0.0000–0.0000] | 0.920× | 0.928× |
| rp2350_fpga_eensy_prePlane | 8.0893 [5.1227–15.3271] | 3.3184 [2.3319–4.3141] | 2.438× | 1.912× |
| sonde_u | 0.0151 [0.0088–0.0173] | 0.0141 [0.0091–0.0164] | 1.071× | 1.071× |
| splitflap_driver | 0.3621 [0.2212–0.3863] | 0.4360 [0.2097–0.4545] | 0.831× | 0.831× |
| tigard | 3.5981 [2.0133–3.6903] | 3.0234 [1.5779–3.6807] | 1.190× | 0.773× |
| ulx3s | 16.5094 [9.4702–17.7723] | 11.9696 [8.6459–12.3065] | 1.379× | 1.228× |
| watchy | 0.3886 [0.2958–0.4360] | 0.4766 [0.3390–0.5216] | 0.815× | 0.879× |

## Workers, scratch and memory

At the requested width of eight, 13 boards built at least one speculation replica. The router’s worker count is its configured width after automatic caps. A replica belongs to the separate serial-phase speculation crew. The main router’s node-block count, busy-pool counters and tracked `nodes + sites + forbid` bytes appear in the CSV. They describe different observations. Busy-pool counters cover scheduled pool tasks; they do not measure simultaneous CPU use by the replica crew.

The two commit columns report Windows job-accounted peak process memory, in MiB, for each measured router invocation, median [minimum–maximum]. A fresh job with no limits was attached immediately after launch and queried after exit. This measures process commit under Windows job accounting. It does not attribute all private allocations to workers or measure resident physical memory. The final column reuses page-pool request peaks for individual replicas from the earlier instrumented eight-thread sweep (range over slots and rounds). Independent slot and array peaks need not coincide.

| Board | Workers at 8 requested | Replicas built at 8 | Peak commit, 1 thread (MiB) | Peak commit, 8 threads (MiB) | Earlier replica pool peak (MiB) |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 8 | 0 | 23.2 [23.2–23.2] | 23.3 [23.3–23.3] | — |
| interf_u | 8 | 7 | 124.3 [124.2–124.5] | 1055.3 [1025.2–1056.1] | 72.3–72.3 |
| pic_programmer | 8 | 0 | 129.1 [129.0–129.1] | 263.5 [263.4–263.6] | — |
| StickHub | 8 | 0 | 38.0 [37.9–38.1] | 52.7 [45.8–52.8] | — |
| multichannel_mixer-unrouted | 8 | 0 | 147.6 [147.5–147.6] | 491.8 [491.6–492.1] | — |
| complex_hierarchy | 8 | 0 | 77.5 [77.4–77.5] | 176.8 [176.7–177.1] | — |
| kit-dev-coldfire-xilinx_5213 | 8 | 7 | 741.1 [741.1–741.2] | 6738.2 [6675.4–6759.4] | 491.5–553.2 |
| video | 4 | 3 | 1431.2 [1430.7–1431.5] | 6506.7 [6448.4–6587.8] | 1019.6–1019.6 |
| cap_chain | 4 | 0 | 22.2 [22.2–22.2] | 22.2 [22.2–22.2] | — |
| esp_prog | 8 | 0 | 23.3 [23.2–23.3] | 25.5 [25.5–25.5] | — |
| fb_t2q_fresh | 8 | 7 | 110.3 [110.2–110.4] | 829.0 [822.3–838.2] | 59.3–59.3 |
| fb_t2q_human | 8 | 7 | 116.2 [116.0–116.8] | 863.9 [857.1–864.4] | 57.9–57.9 |
| fb_t2q_pairs | 8 | 7 | 110.4 [110.0–110.4] | 837.4 [837.1–837.5] | 59.3–59.3 |
| fb_t2q_pairs2 | 8 | 7 | 117.1 [114.8–117.4] | 846.1 [843.9–848.3] | 59.4–59.4 |
| flat_hierarchy | 8 | 0 | 320.7 [320.5–320.8] | 782.0 [777.4–783.7] | — |
| glasgow_revC | 8 | 0 | 132.6 [132.5–132.6] | 337.5 [315.3–346.2] | — |
| haasoscope_pro_max_test | 8 | 7 | 412.3 [411.9–412.5] | 3308.1 [3297.6–3345.6] | 243.6–243.6 |
| lvds_converter_dualclk | 8 | 0 | 35.8 [35.8–35.8] | 43.5 [43.5–43.5] | — |
| orangecrab_ext_pll | 8 | 7 | 87.0 [86.9–87.0] | 692.7 [660.7–698.4] | 35.3–35.3 |
| qfn_csi_underpad_diff | 4 | 0 | 36.6 [36.6–36.7] | 36.6 [36.6–36.7] | — |
| qfn_diffpair_escape | 1 | 0 | 21.1 [21.1–21.1] | 21.1 [21.0–21.1] | — |
| qfn_interior_pads | 2 | 0 | 21.1 [21.1–21.1] | 21.1 [21.1–21.1] | — |
| qfn_underpad_coupling | 1 | 0 | 20.9 [20.9–20.9] | 20.9 [20.9–20.9] | — |
| rp2350_fpga_eensy_prePlane | 8 | 7 | 56.1 [56.0–56.3] | 440.7 [422.2–440.9] | 20.5–20.5 |
| sonde_u | 8 | 0 | 61.1 [61.0–61.1] | 94.5 [94.4–94.7] | — |
| splitflap_driver | 8 | 0 | 104.3 [104.1–104.3] | 292.3 [286.0–322.8] | — |
| tigard | 8 | 7 | 87.6 [87.3–87.6] | 693.8 [689.5–702.2] | 40.5–40.5 |
| ulx3s | 8 | 7 | 179.3 [179.2–179.4] | 1450.8 [1447.3–1464.8] | 92.3–92.3 |
| watchy | 8 | 7 | 62.1 [62.1–62.3] | 514.3 [513.9–514.3] | 30.3–30.3 |

## Files and replay

- [boards.csv](boards.csv) contains both widths’ medians and ranges for the primary and five-phase sums, each constituent phase, wall/CPU/in-executable time, observed worker and replica counts, tracked scratch, discarded speculative work and peak memory.
- [reports.zip](reports.zip) (SHA-256 `d3bc3b1e64e5e0789a4128860e6a43aed4f6013b186f015a16eeed19c8ea34da`) contains the 174 JSON reports, journal, summary, command driver, input manifest, compiler and machine records, identity result and attributed earlier replica scratch peaks. Extract to an empty folder and run `python check_capture.py <folder> --csv boards-recomputed.csv`. The recomputed CSV must match the filed one byte for byte.
- Full PC archive `D:/hr-step23-1962cab5-20261124-080225/pc-evidence.zip` (SHA-256 `af1c76f88c32f38b9ee280ff590d2da1cc7317f59e9747c1f3add78ffc2a30d8`) also holds the exact executable, build metadata, exported inputs and all 174 SES files. Add `--sessions` to the replay command to rehash them. The digest ignores only the session-name and base-design header lines, following `ab_bench.session_hash`.
