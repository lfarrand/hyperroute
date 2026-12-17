# Harder Open Hardware and PCB Routing Benchmarks

## Executive Summary

- **Best scale targets:** Antmicro’s Jetson AGX Thor carrier has **10 layers, 1,213 footprints and 5,061 pads**; its K410T board has **10 layers, 1,020 footprints and 4,823 pads**. Both have published routed KiCad files. Start with their pinned revisions, not a moving branch. [11] [1]
- **Best layer-depth targets:** The PolarFire SoM has **14 layers on 55 × 40 mm**, and the RDIMM DDR4 and DDR5 testers have **12 layers**. They add stackup and dense escape cases even if their net counts do not exceed your connection count. [4] [2] [3]
- **Do not confuse counts:** A net, a pad, and a ratsnest connection are different quantities. None of the figures below demonstrates more than **2,000 connections**; recompute connections using your own convention before claiming a scale increase. [1] [11]
- **A useful fine-pitch case:** The LPDDR4 testbed uses a **200-ball BGA footprint described as 0.8 × 0.65 mm pitch**. It is a focused escape test, not a large-board benchmark. [15] [15]
- **2026 benchmark options:** PCBWorld-Bench has **679 real-board instances**, plus two synthetic families; CADET publishes measured baselines on its own D3 splits. Its largest boards still require checking against your scale target. [19] [22]
- **A distinct practical corpus:** pcb-corpus contains **235 boards**, each with the designer’s board and an unrouted copy. All are **1–4 layers**, and **158** have reference DRC errors: excellent for realism, not a substitute for your high-layer stress set. [20]
- **Terms travel with the board:** PCBench’s repository licence, PCBWorld’s generator licence, and an upstream hardware design’s licence are not interchangeable. RealPCB likewise distinguishes public examples from the **53 private boards** underlying its leaderboard. [25] [19] [21] [21]
- **Shortfall:** I can substantiate **15 distinct KiCad 6-or-later board files** below, plus one licensed converted KiCad design. The requested 25 fully qualified boards were not verified; nine additional leads are explicitly conditional rather than padded into the verified set. [24] [10] [17] [18]

## Scope and selection

The selection rule is the question’s **OR**, not a claim that every design beats every existing board: six or more copper layers, over 2,000 connections, fine-pitch BGA, relevant DDR, high-speed pairs, FPGA or application processor can make a candidate relevant. A six-layer connector board is therefore a useful *feature* case but not automatically a harder *scale* case. No physical fabrication is needed for the first routing experiment; hardware build cost is **$0 for file-based tests**, excluding engineering and compute time. Physical build prices and component availability were not established and should not be inferred from board area.

The board-size figures are PCBKit’s computed inventory figures, not measurements independently reproduced for this report. The linked source repositories are primary design sources; the linked directory figures provide a convenient, but secondary, extraction of each pinned file. **Parts** are the inventory’s placed-part/footprint count and may include non-BOM items such as test points; **pads** are not the same as electrical terminals to route. A user’s 1,458 connections could be KiCad airwires, two-terminal demands, or another graph construction. Compute both baseline and candidates with exactly the same definition, including treatment of zones, net ties, through-hole pads and unconnected pins. [1] [12]

A labelled routed file means the inventory found tracks and vias in the published board file. It is a **designer-repository reference layout**, not proof that every net is finished, the reference passes present-day DRC, or that it has been fabricated. The Lopez tester is explicitly a modification of the Antmicro tester, so its published copper should not be described as wholly independent original design work. Keep the original immutable and strip copper only on a separate working copy. [16] [20]

This report distinguishes the file’s reported KiCad format from the original design tool. In particular the Jetson Nano README says its design was **converted into KiCad**; its present KiCad 9 file is useful, but it does not satisfy a strict native-origin reading. [10]

## Native KiCad boards

The first table has **15** distinct native KiCad 6-or-later candidates; row 16 is a useful conversion control, not counted among them. Rankings favor scale and layer depth first and targeted interfaces second. Each board name links to its source repository; commit IDs are the revisions identified with the inventory snapshot. File versions below are the inventory’s format labels, not a promise that every tool version can safely rewrite them. `F/N/P` means footprints, nets, pads; dimensions are millimetres. All rows report **Apache-2.0**. [1] [2] [3] [4] [11]

|Rank|Board and pinned commit|KiCad file|Layers; footprint; F/N/P|Distinguishing workload|
|---:|---|---|---|---|
|1|Jetson AGX Thor carrier `507847a`|10 / 20260206|10; 180 × 100; 1,213 / 1,423 / 5,061|Large SoM carrier, SFP, M.2 and USB; 2026 snapshot [11] [11]|
|2|Kintex K410T `aeacd84`|9 / 20241229|10; 120 × 120; 1,020 / 1,413 / 4,823|Kintex-7, DDR3L, Ethernet, HDMI and FMC+ [1] [26]|
|3|RDIMM DDR4 tester `e7c85eb`|7 / 20221018|12; 152.9 × 90; 691 / 919 / 3,419|Kintex-7, DDR4 RDIMM and server-memory buses [2]|
|4|RDIMM DDR5 tester `6bd4857`|9 / 20241229|12; 165 × 102.7; 797 / 827 / 3,422|FPGA and DDR5 RDIMM; 2026 snapshot [3]|
|5|PolarFire SoM `1c787f6`|9 / 20241229|14; 55 × 40; 473 / 771 / 2,495|Compact RISC-V/FPGA system module; deep layer stack [4]|
|6|Kria K26 carrier `9ead4df`|7 / 20221018|8; 118 × 100; 660 / 804 / 2,728|FPGA SoM carrier; DisplayPort, Ethernet, camera and M.2 [8] [8]|
|7|DDR5 SO-DIMM tester variant `e71c2b6`|10 / 20260206|12; 138 × 102.7; 730 / 766 / 2,760|2026 Antmicro-derived tester with current sensing; correlated with parent [16]|
|8|Jetson Orin carrier `34f0e7f`|8 / 20240108|8; 120 × 60; 681 / 799 / 2,827|CSI, HDMI, Ethernet, M.2 and USB 3 [9] [9]|
|9|ECP5 DC-SCM `0019313`|7 / 20221018|8; 90 × 120.4; 506 / 785 / 2,662|ECP5 FPGA, DDR3, data-center management [7] [27]|
|10|Artix DC-SCM `b9856f7`|9 / 20241229|8; 90 × 120.4; 546 / 701 / 2,468|Related Artix-7/DDR3 management design; paired comparison with row 9 [6] [28]|
|11|LPDDR4 FPGA test board `5c8b5d3`|9 / 20241229|8; 110 × 90; 497 / 670 / 2,105|Kintex-7 and SO-DIMM-format LPDDR4 test module [5] [29]|
|12|Snapdragon 845 carrier `66b884d`|6 / 20211014|6; 100 × 70; 616 / 667 / 2,213|Application-module carrier; M.2 and USB-C; not a deeper stack [12] [12]|
|13|CM4/CM5 carrier `d248c29`|9 / 20241229|6; 107 × 68; 516 / 506 / 2,014|Compute-module carrier with Ethernet, NVMe and USB [13] [13]|
|14|Thunderbolt–PCIe adapter `0ae5bbe`|7 / 20221018|6; 70 × 50; 272 / 268 / 1,127|Four-lane PCIe Gen 3 and Thunderbolt 3; pair-routing feature test [14]|
|15|LPDDR4 testbed `93e67cf`|9 / 20241229|6; 69.6 × 30; 68 / 261 / 677|200-ball LPDDR4 BGA; focused escape rather than scale [15] [15]|
|16|Jetson Nano carrier `d8d0b2d`|9 / 20241229|8; 100.2 × 55; 391 / 488 / 1,528|**Converted** source; Nano/TX2 NX/Xavier NX carrier, useful importer control [10] [10]|

**Pitch and routing provenance.** The LPDDR4 footprint name explicitly specifies **0.8 × 0.65 mm**, so its finer grid dimension is **0.65 mm**; do not describe it as a uniformly 0.8 mm array. The smallest BGA pitch on the *other* boards was not established. A SoM carrier may not contain the processor or its memory BGA on the carrier PCB itself. PCBKit reports routed copper in all 16 files; it does not establish independent authorship of every track, nor production validation. For the Lopez variant, treat the route as a derivative reference. [15] [16]

The sources support **25 named leads in total**, but the next nine are not equivalent to the 15 verified-format files. Their dimensions or parts are shown when known; “unknown” is a missing verification, not zero. The KiCad file version, complete licensing scope and copper status must be checked at the specific source revision before promoting any of them. The first two have source file links and reported licences; the remaining seven are lower-confidence discovery leads. [17] [18] [21]

|Lead|Source; stated licence|Size and known workload|Promotion gate|
|---:|---|---|---|
|17|Quasar SDR, `eaea1ff`, CERN-OHL-W-2.0|6 layers, 71 × 126, 395 parts; Artix FPGA SDR|Check board header/version, pitch and reference copper. [17]|
|18|MurPhySDR, `2fa5055`, source reports GPL-3.0|8 layers, 89 × 65, 216 parts; Artix SDR|Check exact `-only`/`-or-later` expression, file version and copper. [18]|
|19|OSUSat CubeSat EPS, MIT|6 layers, 393 parts in RealPCB|Identify exact original commit and file version; RealPCB task is modified. [21]|
|20|OSRF OVC5, Apache-2.0|6 layers, 201 parts in RealPCB|Identify original version, dimensions and copper. [21]|
|21|Zynq SoM, reported CERN-OHL-S-2.0|Zynq-7020 SoM; dimensions/layers not established here|Verify exact board and KiCad file version. [30]|
|22|ZynqPCB, MIT|8-layer Zynq/DDR3 design|Native file may be older than KiCad 6; inspect header. [31]|
|23|Allwinner H616 development board, licence to verify at board revision|Application processor; board dimensions and layers not established here|Verify licence, board revision and file header. [32]|
|24|CIAA-ACC, repository and licence not verified|12-layer Zynq and DDR3, per project description|Find source and exact hardware licence; do not redistribute yet. [33]|
|25|ArvSoM, Apache-2.0|12 layers, 55 × 40, 452 / 660 / 3,025|The inspected file is **KiCad 5**, not a qualifying 6+ native file; use only as an explicitly upgraded/converted case unless a newer source is confirmed. [34]|

These leads preserve useful diversity—SDR, RISC-V and application processors—but are not a substitute for ten further verified entries. They also demonstrate why collecting a repository name and an attractive layer count is not enough to establish licence, native format or a usable reference solution.

## Other formats and conversion

KiCad’s official import matrix lists PCB import support for **Altium, Eagle and gEDA**. “Supported” is a starting point, not a guarantee of equivalent zones, layer mapping, differential-pair constraints, connectivity or design rules. Preserve the original format and compare imported versus source layer count, pad/net connectivity, tracks, vias, keepouts and DRC. Run an original-copper import before making an unrouted test. [35]

Two licensed repositories worth a **conversion feasibility** check are Luxonis OAK hardware, described as open-source Altium designs with stated MIT/KiCad-library terms, and Ubo Pod PCB, which states CERN-OHL-S-2.0 and contains Eagle and KiCad material. The evidence does **not** establish that a particular high-density Altium or Eagle file in those repositories meets all the board-size and version requirements, or that its embedded libraries are covered identically. Inspect the selected file, release and licence before distribution. These are not counted as additional verified native boards. [36] [37]

For a cheap experiment, import one licensed board into a pinned KiCad version, save it under a new filename, and use the same connectivity extractor before and after conversion. Report changed footprint pads, layer names, reference DRC and any lost custom rules. If the reference imports with new shorts or missing connections, it is an **import test**, not a fair routing-ground-truth benchmark. Do not score a router for constraints the conversion silently discarded.

## Research benchmarks and generators

The names are unusually easy to confuse: **PCBench**, **PCBWorld-Bench**, **PCB-Bench**, and **PCBBench** are different projects and sometimes different tasks. The table separates router inputs from schematic or language-reasoning evaluations. Dates are publication/release context rather than a claim that every underlying board was created in that year.

|Suite and period|Public size and format|Terms and published results / metrics|
|---|---|---|
|PCBench, 2024|164 PCB designs; KiCad files, processed routing data and environment|Repository reports MIT; check each board’s upstream rights before mirroring. He and colleagues publish the dataset and routing framework; establish the exact split and metric before comparisons. [25] [25]|
|PCBWorld-Bench, 2026|D1 grid, D2 gridless synthetic, D3 **679** real KiCad-9 conversions, with original reference traces|Paper says synthetic data BSD-3-Clause and real designs retain their original terms. Project code and separately shipped routing engine have different licences. Clean pass, completion, DRC, wirelength, vias, time and potential gain; authors publish baselines. [19] [19] [38]|
|CADET / RouteDemos, 2026|Generator and executable demonstrations; paper defaults **100,000** training boards and 128 validation/test boards; evaluates PCBWorld real-board subsets|Inspect repository and engine licences separately. LG AI Research reports D3-B test **141 boards**, CADET **67.2% clean pass @1** versus FreeRouting **65.6% @1**, under its protocol. Best-of-three is not a single-attempt comparison. [22] [22]|
|tscircuit BGA dataset, 2026|**200** generated BGA breakout problems, deterministic opposite-layer passive keepouts; routing-problem data|Repository reports MIT. Good targeted escape tests; do not treat their small synthetic cases as evidence of whole-board routing performance. Published comparable router results for this exact pinned set were not established. [39]|
|tscircuit autorouting datasets, earlier project and later datasets|Generated JSON routing problems in several problem families; the generator documents a default of 100 cases|Check each repository and dataset’s licence and version; completeness, runtime and routing quality are natural metrics. No independently verified common result for the same version is claimed here. [40]|
|pcb-corpus, 2026|**235** real KiCad boards from **170** repositories, designer and unrouted copies, project rules; 1–4 layers|Each board retains upstream licence and pinned `SOURCE.json`; metadata/splits have separate terms. Report connectivity and DRC relative to the source baseline; 158 reference designs have DRC errors. No shared published router leaderboard was established. [20] [20]|
|RealPCB, 2026|**20 public** KiCad/Harbor tasks, versus **53 private** production boards used for reported results|Apache-2.0 framework; each task provides its own source notice. Deterministic pass requires completeness, DRC and reference-relative quality. The published leaderboard concerns the private set, not the 20 public examples. [21] [21] [21]|
|PCB-Bench, ICLR 2026|About **3,700 text** and **500 multimodal** questions from **174 projects**|Placement/routing **reasoning**, not a physical copper-routing test. Authors evaluate choice accuracy, text similarity and other reasoning measures; board-by-board redistribution terms are not sufficiently clear here. [41] [42]|
|PCBSchemaGen benchmarks, 2026|62 `pcbbench` and 165 `open_schematics` schematic-synthesis tasks, structured task fields and SKiDL output|Authors evaluate pin/topology structural correctness. Dataset card’s licence section is blank in the inspected rendering: confirm rights before redistribution. These are **not PCB routing instances**. [23] [23]|
|PCBBench.org, 2026|Public evaluation and some downloadable model-generated KiCad boards|Reports design checks and task costs; it is a broader AI-design evaluation, not a verified open, fixed router-only dataset. Terms for reusing all tasks and outputs were not established. [43] [43]|

**Interpreting published numbers.** PCBWorld defines clean pass as all target connections completed with zero design-rule violations; it also reports routability and physical cost. Its paper’s default selection can be **best of five**, whereas deterministic methods run once. CADET’s **@1** and **@3** numbers are explicitly different budgets. Vendor results, including DeepPCB’s self-reported PCBWorld comparison, are useful leads but should not be treated as independently replicated or merged with a differently sampled split. Publish seeds, time limits, hardware, tools, baseline DRC and attempt count alongside scores. [19] [22] [44]

**Generators.** PCBWorld D1 uses grid sizes **10, 50, 100, 200 and 500**; D2 directly controls nets and pads per net, allowing systematic difficulty sweeps. CADET’s RouteDemos additionally calibrates pad density and replays demonstrations in a fresh engine; its published default generation had a **1,500-second per-board cap** and a **106.5-second median per accepted board**. These are author-reported generation costs, not expected performance on your hardware. Vary one parameter at a time, hold a seed set fixed, and record attempted as well as accepted instances: filtering for solvability can conceal the hardest cases. [19] [22]

Synthetic tests isolate a phenomenon but are not independent real designs. Keep the generator’s licence with generated outputs and audit any imported reference-board statistics. Add obstacle density, layer count and pair geometry only when the specific generator actually exposes those knobs; the cited D2 description directly establishes nets and pads per net, not every conceivable control. A simple first experiment is a small density ladder with 10 fixed seeds per setting and a timeout, then compare success, runtime and memory against the same seeds after each router change.

## Licensing and reproducible scoring

**Repository visibility is not a licence.** An absent licence does not grant general permission to redistribute or adapt a board. Do not place the unlicensed Artix development-board or Reform Kintex SoM leads into a public fixture archive merely because a directory can render them. A code licence also does not automatically resolve separately licensed footprints, third-party models, board artwork or component data. Record a licence expression and a path-specific notice for every shipped file. [45] [46]

CERN-OHL v2 has **strongly reciprocal, weakly reciprocal and permissive** variants, respectively `CERN-OHL-S-2.0`, `CERN-OHL-W-2.0` and `CERN-OHL-P-2.0`. They are not synonyms. Determine whether modifications and distribution trigger source and notice obligations for the actual design and product; the distinction is particularly important when combining a board with other hardware. Consult the CERN licence materials and counsel for distribution decisions. [47]

`CC-BY-SA` designs likewise need the **exact version**, attribution, licence link, change notice and an assessment of share-alike obligations for the adaptation. Do not silently relabel them Apache or MIT because a wrapper script is permissive. `GPL-3.0` without a verified `-only` or `-or-later` suffix is not an exact SPDX expression; retain the original notice and resolve it rather than guessing. The MurPhySDR row remains conditional for this reason. Similarly, the PCBench MIT repository label is not a substitute for verifying rights in each upstream board. [18] [25]

For a reproducible reroute, freeze the source commit and file hash, KiCad version, `.kicad_pro`, `.kicad_dru`, libraries and stackup. Save the reference DRC and unrouted connection count before mutation. Run at least two modes: **fixed-placement full reroute** and **local rip-up/reroute**, preserving the same net classes and fixed copper in each method. Compare completion, new and total DRC violations, wirelength, via count, wall time, peak memory and failure mode. Explicitly report any routed zones and plane connectivity excluded from the task.

For high-speed work, passing geometric DRC is necessary but not a sign-off for impedance, return path, skew, DDR timing or signal integrity. Where available, retain constraints for differential pairs, length and skew, and assess them separately. For baseline designs with pre-existing DRC errors, report both absolute errors and changes from baseline; do not award a clean pass merely because the router added no new violations. RealPCB’s grader demonstrates a reference-relative approach, while PCBWorld’s clean pass is absolute; those scores answer different questions. [21] [19]

## Synthesis

The near-term portfolio should combine **large real boards**, **deep compact stacks** and **small controlled generators** rather than searching for a single universal “hardest” case. Thor and K410T are strongest by reported footprint and pad scale; PolarFire and RDIMM target layer depth and compactness; LPDDR4 and Thunderbolt isolate escape and pair geometry. The Kria board also connects a real reference design to a published public task, but the RealPCB task is modified and uses a different placement objective. [11] [1] [4] [21]

The table below ranks **experiments**, not 25 more boards. Cost means file-only experiment and excludes maintainers’ time and compute; physical manufacturing is optional and unpriced. Benefits are expected, not measured performance improvements. Preserve your existing 29-board suite and compare under a shared connection-count definition before calling any candidate larger.

|Rank|What and cheapest first experiment|Expected benefit and size|Needs / cost / main risk|
|---:|---|---|---|
|1|Pin Thor; load and count original connectivity, then one fixed-placement reroute|10 layers, 5,061 pads; largest listed footprint count|KiCad 10; $0 files; high compute, carrier does not expose SoM internals. [11]|
|2|Pin K410T; run baseline DRC and reroute a memory/FPGA region first|10 layers, 4,823 pads; dense FPGA and DDR3L|KiCad 9; $0 files; original DRC and exact BGA pitch unknown. [1]|
|3|Run RDIMM DDR4, first on a bounded memory channel|12 layers, 3,419 pads; memory and stackup stress|KiCad 7; $0 files; geometric success alone does not prove timing. [2]|
|4|Run PolarFire with a short timeout and preserve planes|14 layers, 2,495 pads in 55 × 40 mm; compact layer-depth stress|KiCad 9; $0 files; stackup/via assumptions can invalidate comparison. [4]|
|5|Run Kria original and separately its RealPCB public task|8 layers, 2,728 pads in the pinned original; shared external task|KiCad 7 original, KiCad 10 task; $0 files; different revisions and objectives. [8] [21]|
|6|Pair ECP5 and Artix DC-SCM, beginning with identical rule extraction|Two related 8-layer server-management boards; family sensitivity|KiCad 7/9; $0 files; designs are correlated, not independent random samples. [7] [6]|
|7|Run LPDDR4 testbed BGA escape with original placement|6 layers, 677 pads; 0.8 × 0.65 mm grid geometry|KiCad 9; $0 files; small instance is not a scalability result. [15] [15]|
|8|Sweep PCBWorld D2 nets and pads per net on fixed seeds|Controlled density versus success/runtime|Generator and engine licences; $0 files; synthetic distribution bias. [19]|
|9|Reproduce a small published CADET/FreeRouting D3 split|External reference metrics on real converted boards|Pinned environment and board licences; $0 data; compare identical @k and time budgets. [22]|
|10|Add pcb-corpus as a separate robustness cohort|235 real 1–4-layer projects with project rules|Per-board source notices; $0 data; 158 reference DRC-error boards must not be silently called clean. [20]|
|11|Test the Thunderbolt adapter’s differential-pair region|6 layers, 1,127 pads; high-speed geometry feature case|KiCad 7; $0 files; DRC does not validate SI. [14]|
|12|Trial one licensed Altium or Eagle import and compare original connectivity|Conversion coverage beyond native KiCad|Licence and exact file audit; $0 software import; conversion may alter constraints. [35] [36]|

**Searched for, not established:**

- Ten additional boards meeting *all* requested provenance, exact licence, native KiCad 6+ and size fields; the conditional leads above should be verified, not represented as completed recommendations.
- A verified native **16-or-more-layer** public candidate or a board independently shown to exceed **2,000 connections** under the user’s counting convention.
- The smallest BGA pitch for every listed board, complete interface constraints, a clean baseline DRC, fabrication cost, and proof that every published route was fabricated or independently authored.
- A clearly licensed, version-pinned high-density **gEDA**, Altium or Eagle board that has been successfully round-tripped to KiCad with preserved constraints.
- Publicly downloadable, clearly licensed routing instances and reproducible results for every named paper or vendor dataset, including OmniRouting and PCBRouteNet; a paper or an announced future release alone is not a licence to redistribute a dataset. [48] [49]
- Exact redistribution terms for the inspected PCB-Bench reasoning data and PCBSchemaGen dataset card, or an independently verified common benchmark result for every tscircuit dataset version.

## References

1. *K410t devboard by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/kintex-410t-devboard
2. *Data center rdimm ddr4-tester: KiCad PCB · PCBKit*. https://pcbkit.io/boards/antmicro/rdimm-ddr4-tester
3. *Data center rdimm ddr5-tester: KiCad PCB · PCBKit*. https://pcbkit.io/boards/antmicro/rdimm-ddr5-tester
4. *Polarfire som by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/polarfire-som
5. *Lpddr4-test board by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/lpddr4-test-board
6. *Artix dc scm by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/artix-dc-scm
7. *Ecp5-dc scm by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/ecp5-dc-scm
8. *Kria k26-devboard by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/kria-k26-devboard
9. *Jetson orin baseboard by antmicro: KiCad PCB · PCBKit*. https://pcbkit.io/boards/antmicro/jetson-orin-baseboard
10. *Jetson nano baseboard by antmicro: KiCad PCB · PCBKit*. https://pcbkit.io/boards/antmicro/jetson-nano-baseboard
11. *Jetson agx thor baseboard by antmicro: KiCad PCB · PCBKit*. https://pcbkit.io/boards/antmicro/jetson-agx-thor-baseboard
12. *Sa800u baseboard hw by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/snapdragon-845-baseboard
13. *Cm4-baseboard by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/cm4-baseboard
14. *Thunderbolt pcie adapter by antmicro: KiCad PCB · PCBKit*. https://pcbkit.io/boards/antmicro/thunderbolt-pcie-adapter
15. *Lpddr4-testbed by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/lpddr4-testbed
16. *Sodimm ddr5-tester by ryanlopez26: KiCad PCB · PCBKit*. https://pcbkit.io/boards/ryanlopez26/ddr5_tester
17. *Quasar SDR by petrinm: open source FPGA PCB, KiCad files and BOM · HardLabs*. https://www.hardlabs.io/boards/petrinm--quasarsdr-hardware--quasarsdr
18. *MurPhySDR by MillePoels: open source FPGA PCB, KiCad files and BOM · HardLabs*. https://www.hardlabs.io/boards/millepoels--murphysdr
19. *PCBWorld: A Benchmark Environmentfor Engine-Grounded PCB Design Automation*. https://arxiv.org/html/2607.05915v4
20. *GitHub - punkfab/pcb-corpus: 235 real KiCad boards from open-source hardware repositories, prepared as a placement and routing benchmark · GitHub*. https://github.com/punkfab/pcb-corpus
21. *GitHub - esunalabs/realpcb: RealPCB: a benchmark for AI agents laying out real production circuit boards. Public tasks (Harbor format) and grader. · GitHub*. https://github.com/esunalabs/realpcb
22. *GitHub - LGAI-Research/CADET: CADET: Construction of PCB Routing Instances with Executable Demonstrations · GitHub*. https://github.com/LGAI-Research/CADET
23. *Hzou9/PCBSchemaGen-Benchmarks · Datasets at Hugging Face*. https://huggingface.co/datasets/Hzou9/PCBSchemaGen-Benchmarks
24. *antmicro: 47 public KiCad boards · PCBKit*. https://pcbkit.io/boards/antmicro
25. *GitHub - PCBench/PCBench · GitHub*. https://github.com/PCBench/PCBench
26. *GitHub - antmicro/kintex-410t-devboard · GitHub*. https://github.com/antmicro/kintex-410t-devboard
27. *GitHub - antmicro/ecp5-dc-scm: Experimental Lattice ECP5-driven Data Center Security Communication Module · GitHub*. https://github.com/antmicro/ecp5-dc-scm
28. *GitHub - antmicro/artix-dc-scm: Experimental Xilinx Artix-7 driven Data Center Security Communication Module · GitHub*. https://github.com/antmicro/artix-dc-scm
29. *GitHub - antmicro/lpddr4-test-board: Experimental development board interfacing Xilinx Kintex-7 FPGA with LPDDR4 SDRAM · GitHub*. https://github.com/antmicro/lpddr4-test-board
30. *GitHub - pinguz97/Zynq-SoM: Kicad design files for a Zynq 7020 SoM · GitHub*. https://github.com/pinguz97/Zynq-SoM
31. *GitHub - juliancoy/zynqPCB: An 8-layer board in Kicad built upon Xilinx Zynq Chip. Includes sound output, HDMI, DDR3, and Arduino Uno style header for screen connection · GitHub*. https://github.com/julianfl0w/zynqPCB
32. *GitHub - Kononenko-K/Allwinner_H616_Devboard: A minimalistic development board designed for the Cortex-A53 Allwinner H616 SoC using KiCad · GitHub*. https://github.com/Kononenko-K/Allwinner_H616_Devboard
33. *CIAA-ACC (HPC)*. https://www.kicad.org/made-with-kicad/ciaa-project-acc
34. *Arvsom by antmicro: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/antmicro/arvsom
35. *Import Formats | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/import-formats
36. *GitHub - luxonis/oak-hardware: Open Source OAK Hardware designs in Altium · GitHub*. https://github.com/luxonis/oak-hardware
37. *GitHub - ubopod/ubo-pcb: This repo contains open source PCB designs used in conjunction with Ubo Pod other open source system components. · GitHub*. https://github.com/ubopod/ubo-pcb
38. *GitHub - LGAI-Research/PCBWorld: A reinforcement learning environment for PCB autorouting, built on KiCad's push-and-shove router. Includes a decoder-only PPO/GRPO agent, LLM tool-calling and rule-based baselines, and a uniform 3-stage evaluation pipeline. The routing engine ships separately as the PCBWorld-Engine submodule (GPLv3). · GitHub*. https://github.com/LGAI-Research/PCBWorld
39. *GitHub - tscircuit/dataset-srj19: 200 BGA breakout problems with deterministic opposite-layer passive keepouts · GitHub*. https://github.com/tscircuit/dataset-srj19
40. *GitHub - tscircuit/autorouting: Algorithms and dataset of autorouting problems for developing and benchmarking autorouters · GitHub*. https://github.com/tscircuit/autorouting
41. *PCB-Bench (ICLR 2026)*. https://digailab.github.io/PCB-Bench
42. *GitHub - digailab/PCB-Bench: Official implementation of PCB-Bench (ICLR 2026): A benchmark for evaluating LLMs on printed circuit board placement and routing reasoning. · GitHub*. https://github.com/digailab/PCB-Bench
43. *PCBBench: the AI benchmark for PCB design*. https://pcbbench.org/
44. *PCBWorld-Bench: Top One-Attempt Score on Both Sets | DeepPCB*. https://deeppcb.com/benchmark/pcbworld-bench-deeppcb-results/
45. *FPGA dev board by LZajmi: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/LZajmi/Artix-7-FPGA-Dev-Board
46. *Reform kintex by kitspace-forks: KiCad PCB and BOM · PCBKit*. https://pcbkit.io/boards/kitspace-forks/reform-kintex-som
47. *cern-ohl.web.cern.ch*. https://cern-ohl.web.cern.ch/
48. [[2608.04434] OmniRouting: A Semantic-Coupled Multimodal Benchmark for Constraint-Aware Spatial Reasoning in PCB Routing](https://arxiv.org/abs/2608.04434)
49. *PCBRouteNet: Dynamic Quadrilateral-Flow Dataset and Benchmarks for Machine-Learning PCB Routing*. https://www.computer.org/csdl/journal/si/2026/01/11142741/29wEg4TEODm
