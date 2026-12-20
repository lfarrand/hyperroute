# Waffle and HyperRoute on the same KiCad boards

The follow-up covers all eight demos and all 21 KRT boards, with four controlled reruns of individual Waffle v2 passes. [Full comparison](all29/README.md)

27 November 2026. On the ten inputs with routing work, KiCad counted 607 of 610 connections for HyperRoute with zero new DRC errors, 598 for Waffle v1 with two, and 604 for Waffle v2 with four. On all seven boards where the three engines completed the same number of connections with zero new errors, HyperRoute used the least track. Waffle v2 used fewer vias than HyperRoute on two of those seven. The extra zero-demand fixture is shown below.

## Whole-board runs

Each engine cell gives **connected / new KiCad DRC errors / vias / track mm**. A connection on a board with errors still appears in the connected column. Clearance and connectivity are separate checks.

| Board | Requested | HyperRoute | Waffle v1 | Waffle v2 |
|---|---:|---:|---:|---:|
| cap_chain | 4 | 4 / 0 / 0 / 26.9 | 4 / 0 / 0 / 31.8 | 4 / 0 / 0 / 32.2 |
| ecc83-pp | 20 | 20 / 0 / 0 / 206.0 | 20 / 0 / 0 / 248.4 | 20 / 0 / 0 / 250.9 |
| esp_prog | 46 | 45 / 0 / 18 / 236.4 | 44 / 0 / 23 / 267.2 | 44 / 2 / 22 / 293.5 |
| flat_hierarchy | 127 | 127 / 0 / 10 / 1697.5 | 127 / 0 / 15 / 1970.6 | 127 / 0 / 8 / 1993.8 |
| lvds_converter_dualclk | 54 | 54 / 0 / 21 / 399.5 | 54 / 0 / 33 / 466.3 | 54 / 0 / 30 / 482.4 |
| pic_programmer | 125 | 125 / 0 / 7 / 1739.9 | 122 / 0 / 16 / 1901.4 | 122 / 0 / 7 / 1934.9 |
| qfn_csi_underpad_diff | 4 | 4 / 0 / 3 / 74.6 | 4 / 0 / 4 / 80.5 | 4 / 0 / 1 / 84.3 |
| qfn_diffpair_escape | 1 | 1 / 0 / 0 / 0.3 | 1 / 0 / 0 / 0.6 | 1 / 0 / 0 / 0.5 |
| qfn_interior_pads | 3 | 3 / 0 / 0 / 1.4 | 3 / 0 / 0 / 4.5 | 3 / 0 / 0 / 4.4 |
| qfn_underpad_coupling | 0 | 0 / 0 / 0 / 0.0 | 0 / 0 / 0 / 0.0 | 0 / 0 / 0 / 0.0 |
| StickHub | 226 | 224 / 0 / 65 / 472.2 | 219 / 2 / 90 / 714.0 | 225 / 2 / 93 / 677.5 |

StickHub shows why both checks matter. Waffle v2 connected one more than HyperRoute, with a new hole-clearance error and a copper-to-edge error. Its other two new errors were clearance violations on esp_prog. On flat_hierarchy Waffle v2 saved two vias at the cost of 296.3 mm more track. On the four-layer CSI fixture it saved two vias at the cost of 9.7 mm. Each of those last two comparisons has equal completion and zero new errors.

## What pair intent changed

The board imports gave Waffle zero declared pairs in the whole-board runs. We repeated Waffle v2 with explicit P/N definitions on qfn_csi_underpad_diff (CSI clock and data) and lvds_converter_dualclk (CLK+/− and DATA+/−). These are separate experiments with supplied intent.

Declaring the pairs alone selected Waffle’s 0.15 mm pair width. Native KiCad DRC required at least 0.20 mm and found 40 new width errors on the CSI board and 70 on the LVDS board. Setting the pair width and preferred edge gap explicitly to 0.20 mm gave 4/4 and 54/54 connections respectively, both with zero new errors. The gap was a geometric trial setting. Neither board was assigned an impedance target for this comparison.

On the CSI board each leg has two pads. We measured both legs from the final KiCad copper. A sample counts when the mate is on the same layer, parallel within 5°, the perpendicular projection falls on its segment, and the edge gap is 0.20 ± 0.05 mm. Samples are at most 0.05 mm apart and weighted by track length across both legs. Skew below is the absolute difference in planar copper length. Vias, package delays and dielectric properties do not enter these two metrics.

| Engine and supplied intent | Clock length within gap | Clock skew (mm) | Data length within gap | Data skew (mm) |
|---|---:|---:|---:|---:|
| HyperRoute, ordinary nets | 0.0% | 1.44 | 0.0% | 2.07 |
| Waffle v2, ordinary nets | 0.0% | 4.15 | 0.0% | 1.04 |
| Waffle v2, declared pairs and explicit rule | 69.9% | 1.05 | 71.1% | 0.50 |

The LVDS clock includes a multi-pad leg. Total copper on a branched net would give a misleading source-to-load skew, so only its whole-board results are reported. For item 56 this illustrates the value of named endpoints, polarity and rule precedence. Item 58 can distinguish endpoint skew, local gap excursions and reference-plane continuity. Electrical performance needs a stackup and a delay model.

## How the engines routed

Both engines use a multilayer grid, negotiated congestion and rip-up. In Waffle a pair has a lead and a follower. It routes P first, marks a band at the requested pitch, and guides N along that band. Rerouting either member revisits both. The engine’s reported coupling fraction samples how near N lies to P on the same layer. The table above uses an independent parallelism and gap check on final copper. [Waffle search and verification](https://github.com/YutingXu/waffle-eda/blob/802b78717001aceebf57bb218be16cc035b008c9/app/pcb/autorouter.js#L441)

Waffle v2 adds package fanout, critical-net ordering, alternate grid and via-cost settings, and a final shove attempt limited to the proposal’s own tracks. For eligible connections it tries to remove layer changes with a single-layer reroute or a higher via penalty. Alternate search results rank by connections, then vias, then length. HyperRoute uses deterministic expansion budgets, settles conflicts, then tries incomplete nets again and repairs blocked connections. Its explicit coupled-pair work is scheduled under item 57. [Waffle v2](https://github.com/YutingXu/waffle-eda/blob/802b78717001aceebf57bb218be16cc035b008c9/app/pcb/autorouter-v2.js#L456) · [HyperRoute architecture](../../../docs/ARCHITECTURE.md)

## Inputs and checks

- This quality screen used three of the eight KiCad demos and eight of the 21 KRT boards. It covers ten boards with routing demand and one empty control. It measures each candidate once with a common native checker. Board selection includes small pad escapes, a four-layer fixture, dense StickHub and two designs with multiple routing classes. The full corpus includes larger designs.
- HyperRoute source was `e53a43c` with a Release build from LLVM-MinGW 20251118. Waffle was `802b787` under Node 22.16.0. The run used KiCad 10.0.8 on Windows with a Ryzen 9 5950X. The comparison covers geometry and electrical rules checked by KiCad. There are no speed figures.
- For each board, HyperRoute’s round-trip harness stripped tracks, vias and pours, preserved routing keepouts, exported DSN and copied the project rules. Waffle imported that same stripped board and available project files. Waffle’s importer warns that KiCad 10 is newer than its supported format. We supplied the copper layers, base dimensions and edge clearance and used imported class rules where applicable. Waffle’s clearance resolver can apply its largest foreign-net clearance more widely than KiCad. These results include the effects of import and rule translation.
- Waffle ran the shipped headless v1 and v2 routing APIs with the fixed-placement harness’s logical clock and reproducible UUID generation. Each full proposal’s track vertices and via dimensions were transferred to a fresh copy of the stripped KiCad board. HyperRoute’s session went onto its own copy. Both paths preserved the original KiCad footprints, net assignments and rules. KiCad counted native on-board connectivity, vias, planar track length and new error-severity DRC identities against the stripped baseline using the same HyperRoute scoring functions. The screen scores the returned proposals directly, without the optional net-withholding guard from Waffle’s research benchmark. [Scoring code](../../../tools/kicad_roundtrip.py) · [Waffle benchmark protocol](https://github.com/YutingXu/waffle-eda/blob/802b78717001aceebf57bb218be16cc035b008c9/tests/fixed-placement-routing/README.md)
- The machine-readable record includes source hashes, stripped-board hashes, effective Waffle sizes, results by engine, violation types, separate pair-rule trials and the native pair geometry measurements. [Results](results.json)
