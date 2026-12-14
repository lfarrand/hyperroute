# Step R3: Four cheap screens on saved runs (2026-12-14)

Evidence for **Step R3** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)), executing the four offline research screens from [docs/PCB_ROUTING_SPEED_RESEARCH.md](../../../docs/PCB_ROUTING_SPEED_RESEARCH.md) on saved HyperRoute runs without modifying default routing or `src/`:

1. **Repeated-channel route copy** — detect structurally isomorphic component/net channels (and standalone geometric net clones) under rigid 90-degree-step transforms, copy template copper, verify destination clearances, and count removable expansions.
2. **Pin-bank flow cut** — build an optimistic layered Dinic max-flow / min-cut escape network around every dense pin bank (`>= 16` pads), verify zero false positives on routable banks, and count doomed expansions on provably exit-starved banks.
3. **Contested-exit trunk check** — decompose routed multi-pin nets into trunks, detect early trunks intruding into foreign contested pin exits, and measure the removable expansion share of CRoute-style clean-trunk retention guarded by a contested-exit release check.
4. **Conflict-linked repair vs fixed rectangle at equal budget** — compare MAPF-LNS2-style conflict-linked net selection against a fixed 32-cell bounding-box repair rectangle at equal net and expansion budget across blocker recall, bystander waste, non-local blockers captured, and repair expansion savings.

> [!IMPORTANT]
> **No wall-clock speed claims and no routing changes.** Every metric here is an offline, deterministic count computed from saved `.dsn`, `.ses`, and `--report` JSON artifacts produced by current `main` (`a8a4548a`, identical routing to `pc/0015` and `krt-boards/0008`). Post-route `--explain-unrouted` searches run in the separate `explain` phase and are excluded from the routing-expansion denominator so every board matches its baseline record to the single expansion.

## Provenance and baseline parity

- **Commit:** `a8a4548a` (`origin/main`, 2026-12-14; identical routing phases to `pc/0015` and `krt-boards/0008`).
- **Build & oracle:** Release build outside the clone (`AMD clang 24.0.0git`, `Ninja`, `-O3 -DNDEBUG -ffp-contract=off`), KiCad `10.0.8` (`tools/bench.py` with per-project rules and `--profile-nets --profile-budget --profile-endgame --profile-residual --explain-unrouted`).
- **Analysis tool & tests:** [tools/cheap_screens.py](../../../tools/cheap_screens.py) (pure Python stdlib + `tools/session_copper.py`, zero KiCad required) and [tests/python/test_cheap_screens.py](../../../tests/python/test_cheap_screens.py) (14 unit tests, 89% line coverage).
- **Boards screened (16 boards, `2,648,596,424` routing expansions):**
  - **All 8 KiCad demos (`1,320,493,801` routing expansions):** exact match to `pc/0015` on routed connections (`2,792/2,835`, 40 off-board excluded), vias (`1,407`), 0 new DRC violations, and exact routing expansions on every demo.
  - **8 representative KRT boards (`1,328,102,623` routing expansions — 73.2% of all 21 KRT expansions, or 88.2% excluding duplicate `fb_t2q_*` variants):** `ulx3s`, `glasgow_revC`, `orangecrab_ext_pll`, `haasoscope_pro_max_test`, `fb_t2q_human`, `rp2350_fpga_eensy_prePlane`, `splitflap_driver`, `watchy` — exact match to `krt-boards/0008` (`2,714/3,676`, 0 new DRC violations, exact routing expansions on every board).

## Headline expansion shares and verdicts

| Screen | Combined share (16 boards, `2.65B` exp) | 8 Demos (`1.32B` exp) | 8 KRT (`1.33B` exp) | Verdict |
|---|---:|---:|---:|---|
| **1. Repeated-channel route copy** (drop-in chan / +clones; pre-boundary static) | `0.00%` / `0.01%` (`0.02%` / `0.63%` static) | `0.01%` / `0.01%` (`0.04%` / `1.23%` static) | `0.00%` / `0.00%` (`0.00%` / `0.03%` static) | **no-go** (whole-board speed) |
| **2. Pin-bank flow cut** (doomed retries / provable-shortage total) | `1.63%` / `2.90%` (`3.50%` full cut total) | `0.00%` / `0.00%` | `3.26%` / `5.79%` (`6.99%` full cut total) | **hold** (0 FP; BGA diagnostic) |
| **3. Contested-exit trunk check** (guarded / naive) | **`7.69%`** / `15.93%` (`9.83%` of neg) | **`13.30%`** / `27.93%` (`17.04%` of neg) | `2.12%` / `3.99%` (`2.70%` of neg) | **prototype** |
| **4. Conflict-linked repair vs fixed rect** (repair / +2nd chance upper bound) | `3.08%` / `6.86%` | `0.30%` / `5.89%` | `5.84%` / `7.83%` | **hold** (speed) / **prototype if C4 funded** |

**Which screens earn a prototype?**

- **Screen 3 (Contested-exit trunk check) is the clear prototype winner for whole-board speed:** it removes **`13.30%`** of all routing expansions across the 8 KiCad demos (**`151.79M`** on `video`, **`20.20M`** on `kit-dev-coldfire-xilinx_5213`, **`13.72%`** on `StickHub`, **`19.76%`** on `multichannel_mixer-unrouted`, **`25.63%`** on `complex_hierarchy`) while explicitly catching the contested-exit collisions that caused naive `--partial-negotiation` to lose completion on `StickHub` (`2/2` of StickHub's open-pad blockers and `4,042/4,793` multi-pin reroutes on `video` trigger the guard).
- **Screen 4 (Conflict-linked repair) earns a conditional prototype inside Step C4 (regional repair), NOT as a standalone whole-board speed play:** across `116` open targets it raises direct 1-hop blocker recall from **`78.2% -> 99.5%`** and 1+2-hop cascade recall from **`33.7% -> 71.9%`** (`2.13×`) at equal expansion budget, captures **`1,925`** non-local blockers outside the 32-cell rectangle, and saves **`10.8%–13.3%`** on repair-heavy boards (`StickHub`, `rp2350`, `orangecrab`, `glasgow_revC`). However, on the 8 demos combined it saves only **`0.30%`** today because `video`'s repair phase runs `0` expansions (budget-starved by `second chance`).
- **Screen 2 (Pin-bank flow cut) stays on `hold`:** with **0 false positives across 81 inspected pin banks**, it proves 5 exit-starved banks (`166` exit shortage) on KRT (`orangecrab_ext_pll` `U3` alone wastes **`23.52%`** in retries / **`32.41%`** provable total; `haasoscope` `U1`/`U2` waste **`10.25%`** provable total in pass-1 flooding), but delivers **`0.00%`** on all 8 demos and **`0.00%`** on `ulx3s` (where 0.6 mm vias optimistically fit via-in-pad on 0.8 mm pitch, making `ulx3s` a Step K2 pad-access problem rather than a cut-capacity impossibility).
- **Screen 1 (Repeated-channel route copy) is a `no-go` for whole-board speed on today's corpus:** combined removable share is **`0.01%`** drop-in (`0.63%` static with standalone clones) because `video` has no rigid multi-net channels, `complex_hierarchy`'s schematic subsheets are not rigidly placed, and on `multichannel_mixer-unrouted` global power/bias rails (`GND`, `+12V`, `vbias`) account for `47.4%` of all expansions while unconstrained channel routes collide with neighboring channel pads.

---

## Per-board overview (all 16 boards)

| Suite | Board | Routed | Routing exp | S1 chan / +clones (static) | S2 flow-cut retry (provable tot) | S3 guarded (naive) | S4 conflict repair (+2nd ch.) |
|---|---|---:|---:|---:|---:|---:|---:|
| demos | `ecc83-pp` | 20/20 | 51,955 | 0.00% / 0.00% (0.00%) | 0.00% (0.00%) | 16.64% (16.64%) | 0.00% (0.00%) |
| demos | `complex_hierarchy` | 112/112 | 1,022,729 | 0.00% / 0.00% (0.36%) | 0.00% (0.00%) | 25.63% (30.99%) | 0.00% (0.00%) |
| demos | `multichannel_mixer-unrouted` | 160/160 | 3,183,005 | 1.74% / 1.74% (8.91%) | 0.00% (0.00%) | 19.76% (23.42%) | 0.00% (0.00%) |
| demos | `StickHub` | 224/226 | 3,252,462 | 0.00% / 0.00% (0.00%) | 0.00% (0.00%) | 13.72% (26.44%) | 13.29% (13.38%) |
| demos | `pic_programmer` | 125/125 | 6,497,388 | 0.00% / 0.00% (0.00%) | 0.00% (0.00%) | 17.87% (51.89%) | 0.00% (0.00%) |
| demos | `interf_u` | 197/200 | 28,295,293 | 0.00% / 0.09% (0.10%) | 0.00% (0.00%) | 4.04% (9.32%) | 2.94% (4.94%) |
| demos | `kit-dev-coldfire-xilinx_5213` | 530/534 | 116,027,594 | 0.04% / 0.07% (0.20%) | 0.00% (0.00%) | 17.41% (30.05%) | 2.33% (3.32%) |
| demos | `video` | 1424/1458 | 1,162,163,375 | 0.00% / 0.00% (1.35%) | 0.00% (0.00%) | 13.06% (28.05%) | 0.00% (6.19%) |
| **demos** | **8 demos total** | **2792/2835** | **1,320,493,801** | **0.01% / 0.01% (1.23%)** | **0.00% (0.00%)** | **13.30% (27.93%)** | **0.30% (5.89%)** |
| krt | `watchy` | 157/192 | 5,277,681 | 0.00% / 0.00% (0.00%) | 3.21% (4.05%) | 3.52% (4.60%) | 0.00% (0.00%) |
| krt | `splitflap_driver` | 201/201 | 8,826,666 | 0.00% / 0.00% (4.53%) | 0.00% (0.00%) | 15.72% (23.24%) | 0.00% (0.00%) |
| krt | `rp2350_fpga_eensy_prePlane` | 148/227 | 48,158,071 | 0.00% / 0.00% (0.00%) | 0.00% (0.00%) | 5.95% (11.92%) | 12.11% (14.47%) |
| krt | `fb_t2q_human` | 115/139 | 134,491,893 | 0.00% / 0.00% (0.00%) | 0.00% (0.00%) | 0.73% (1.25%) | 5.64% (9.69%) |
| krt | `haasoscope_pro_max_test` | 258/544 | 171,484,923 | 0.00% / 0.00% (0.00%) | 0.10% (10.25%) | 3.36% (4.38%) | 2.61% (4.02%) |
| krt | `orangecrab_ext_pll` | 521/735 | 182,433,253 | 0.00% / 0.00% (0.00%) | 23.52% (32.41%) | 2.04% (4.15%) | 11.61% (15.65%) |
| krt | `glasgow_revC` | 701/811 | 345,891,501 | 0.00% / 0.00% (0.00%) | 0.00% (0.00%) | 3.00% (5.86%) | 10.83% (12.90%) |
| krt | `ulx3s` | 613/827 | 431,538,635 | 0.00% / 0.00% (0.00%) | 0.00% (0.00%) | 0.66% (1.84%) | 0.23% (0.70%) |
| **krt** | **8 KRT total** | **2714/3676** | **1,328,102,623** | **0.00% / 0.00% (0.03%)** | **3.26% (5.79%)** | **2.12% (3.99%)** | **5.84% (7.83%)** |
| **all** | **16 boards total** | **5506/6511** | **2,648,596,424** | **0.00% / 0.01% (0.63%)** | **1.63% (2.90%)** | **7.69% (15.93%)** | **3.08% (6.86%)** |

---

## Detailed screen-by-screen findings

### Screen 1: Repeated-channel route copy

- **Method:** Groups components by suffix-stripped `(base_image, side)` (stripping KiCad's `::N` DSN image suffixes) and runs BFS across internal nets whose pad sets match 1-to-1 in layer set, pad dimensions, net rules, and world coordinates within `55 µm` under a rigid 90-degree-step transform (`0°/90°/180°/270°`). Also detects standalone geometric net clones (`2–12` pads) outside multi-net channels. Each copied route is verified twice:
  1. **Pre-boundary static check:** clears destination board outline, foreign pads (`+10 µm` static margin), and keepouts (valid if internal channel nets are copied before routing boundary/global nets).
  2. **Strict drop-in check:** additionally clears all already-routed foreign copper (`+1 µm` routed margin).
- **What we found:**
  - `multichannel_mixer-unrouted` has `1` rigid channel group (`4` channels anchored on `SOIC-8` `IC2..IC5`, `18` template internal nets, `40` candidate copy nets): `4` copy nets on `IC3` fail `outline` (KiCad's off-board channel), `7` fail `foreign_pad` (unconstrained `IC2` routes spill into neighboring channel footprints), `4` pass static check (`29/40`, **`8.91%`** of `mixer` expansions) but collide with baseline boundary copper, and `25/40` pass strict drop-in verification (**`1.74%`**). Nearly half (`47.4%`) of `mixer`'s expansions are global rails (`GND` `28.9%`, `+12V` `10.1%`, `vbias` `8.4%`) that cannot be copied as channel-internal nets.
  - `complex_hierarchy` has **`0`** rigid channels: its two schematic subsheets (`2xx` and `3xx`) have `0.76–2.8 mm` manual placement drift between parts (`U301` vs `U201` `dy = 27.94 mm`, `Q301` vs `Q201` `dy = 26.67 mm`, `Q302` vs `Q202` `dx = +1.27 mm`).
  - `video` has `0` rigid multi-net channels and `1.35%` static standalone bus-pair clones (`0.00%` drop-in); `splitflap_driver` has `4.53%` static standalone clones (`0.00%` drop-in); `coldfire` has `2` tiny channel groups (`9` candidate nets, `0.04%` drop-in / `0.16%` static).
- **Scale & verdict (`no-go`):** Do not build for today's corpus. Re-evaluate only when HyperRoute targets large repeated-channel boards (16–64 identical channels, LED matrices, or multi-channel DAQ/power backplanes with explicit channel bounding boxes and `>= 100M` expansions).

### Screen 2: Pin-bank flow cut

- **Method:** Inspects every component with `>= 16` pads (`81` banks across 16 boards: `43` on demos, `38` on KRT). For area arrays (BGAs/PGAs/WLCSPs), peels concentric shells `R_0, R_1, ...` and builds an optimistic Dinic max-flow network for each interior core `I_d`:
  - Demand counts **independent crossing nets** (branches of one net count as `1`, and nets already owning a pad in an outer ring `R_0..R_{d-1}` are exempt since they escape through their own outer-ring pad).
  - Capacity sums optimistic planar inter-pad gap tracks (`floor((gap - c_min) / (w_min + c_min))`) plus optimistic interior legal via sites (both inter-ball centers and via-in-pad sites clearing foreign balls by `via_dia/2 + c_min`, plus direct escape for PTH pads inside SMD rings like QFN thermal vias), capped by inner-layer perimeter capacity and hexagonal via packing.
  - For perimeter banks (QFPs/QFNs/connectors), tests whether any anchor on each pad (center, 4 edge midpoints, 4 corners) has an outward 8-direction exit clearing foreign pads by `w_min/2 + c_min`.
- **Zero false positives (`0 / 81` banks):** Every single provably starved bank has `shortage <= actual_unrouted_nets_in_cut`:

| Board | Component | Package / type | Pitch / pad | Req. exits | Opt. cap | Shortage | Actual open | Retry exp (%) | Provable tot (%) |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|
| `orangecrab_ext_pll` | `U3` | `csBGA_132` (285-ball BGA) | 500 / 230 µm | 72 | 6 | **66** | 71 | **42.90M (23.52%)** | **59.12M (32.41%)** |
| `haasoscope_pro_max_test` | `U1` | 200-ball LPDDR4 BGA | 650 / 350 µm | 58 | 41 | **17** | 55 | 0.17M (0.10%) | 17.58M (10.25%) |
| `haasoscope_pro_max_test` | `U2` | 77-pin QFN-76 | 400 / 898 µm | 48 | 4 | **44** | 47 | *(combined above)* | *(combined above)* |
| `watchy` | `U4` | 57-pin QFN-56 | 400 / 898 µm | 31 | 5 | **26** | 26 | 0.17M (3.21%) | 0.21M (4.05%) |
| `rp2350_fpga_eensy_prePlane` | `U2` | 49-ball WLCSP | 400 / 200 µm | 13 | 0 | **13** | 13 | 0.00M (0.00%) | 0.00M (0.00%) |

- **Key engineering insight (`ulx3s` vs `orangecrab` vs `haasoscope`):**
  - On `orangecrab_ext_pll` `U3` (0.5 mm pitch under 0.2/0.2/0.6 mm rules), `20` starved interior nets are dynamically retried across negotiation/repair (`23.52%` of the board).
  - On `haasoscope_pro_max_test`, `U1`/`U2` only spend `0.10%` in retries because HyperRoute marks them statically `boxed-in` after pass 1 — yet pass 1 itself burns **`10.25%` provable (`16.90%` full cut)** flooding full-board searches before marking them boxed-in!
  - On `ulx3s` `U1` (0.8 mm pitch, 0.4 mm balls, 0.6 mm vias, 0.2 mm clearance), `ball_r (200) + via_r (300) + clearance (200) = 700 <= 800 µm`, so our strictly optimistic flow cut correctly reports **`shortage = 0`** (via-in-pad is geometrically legal; `ulx3s`'s `390.4M` pass-1 flooding is a Step K2 pad-access gap, not an unroutable cut!).
- **Scale & verdict (`hold`):** `0.00%` on all 8 demos and `1.63%` retries (`2.90%` provable total) combined. Hold as a whole-board speed optimization; reconsider as a fast pre-routing BGA escape diagnostic / escape-planner gate for 400–1,000+ ball HDI BGAs.

### Screen 3: Contested-exit trunk check

- **Method:** Identifies contested pin exits from `--explain-unrouted` open pads plus pads within `2 mm` of any net's repeated conflict boxes (`>= 2` passes in conflict), calibrated to the router's exact cell grid origin from `--profile-nets` `route_new` boxes. Decomposes every routed net's copper into maximal non-branching trunks (chains between pads, junctions, and vias). For every multi-pin net (`>= 3` pads) rerouted in negotiation passes `p >= 2`, partitions its trunks by length into:
  - **Conflicting:** overlaps pass `p - 1`'s conflict box (must reroute).
  - **Guard-released:** clean in pass `p - 1`, but passes within `R_exit` of a foreign contested pin exit (released so contested exits are not starved — preventing `StickHub`'s naive-partial-negotiation regression).
  - **Safe-retainable:** clean in pass `p - 1` AND clears every foreign contested pin exit (work removable by guarded trunk retention).
- **What we found:**
  - Across all 16 boards, **`3,937 / 8,703` (`45.2%`)** of routed trunks pass through at least one foreign contested pin exit, and **`226 / 349` (`64.8%`)** of `--explain-unrouted` blockers have a routed trunk sitting directly across the open pad's exit (`StickHub` `2/2`, `video` `37/88`, `orangecrab` `94/129`, `glasgow_revC` `53/77`, `rp2350` `19/21`, `fb_t2q_human` `8/9`, `haasoscope` `5/5`, `ulx3s` `1/1`).
  - On `video`, `84.3%` (`4,042 / 4,793`) of multi-pin reroute instances trigger the contested-exit guard, releasing `174.20M` expansions while STILL leaving **`151.79M` expansions (`13.06%` of `video`, `16.61%` of `video` negotiation)** safely retainable!
  - Across all 8 KiCad demos, guarded trunk retention targets **`175.64M` expansions (`13.30%` of total routing expansions, `17.04%` of negotiation)** vs `368.79M` (`27.93%`) unguarded.
  - Across the 8 KRT boards, guarded retention targets **`2.12%`** (`28.12M`) because `ulx3s` (`90.5%` pass-1) and `fb_t2q_human` (mostly 2-pin DDR3 nets) have little multi-pin late negotiation; on multi-pin KRT boards it rises to `15.72%` (`splitflap_driver`) and `5.95%` (`rp2350`).
- **Scale & verdict (`prototype`):** Earns a prototype. Benefits grow with net fan-out and multi-pass negotiation depth on large multi-pin boards. Prototype must run through the full 29-board completeness, DRC, and M2 PC timing gates, with `StickHub` (`224/226`) and `video` (`1424/1458`) as primary completion sentinels.

### Screen 4: Conflict-linked repair vs fixed rectangle at equal budget

- **Method:** Builds the exact observed conflict graph `G_conflict` from `--explain-unrouted` blocker edges (`B1`) and localized late-pass negotiation co-conflict overlaps (`B2`, last 5 passes, boxes `<= 15%` of grid area so whole-board power rails do not link unrelated board corners). For every open target net (`116` total: `27` demos, `89` KRT), compares:
  - **Fixed rectangle `R_box`:** all nets whose copper/pads intersect the `±32`-cell bounding box around the open pad(s), costing expansion budget `E_rect`.
  - **Conflict-linked group `C_linked`:** deterministic hop-1 (`B1` by `conflict_cells`) + hop-2 (`B2` by co-conflict passes) traversal truncated to the **exact same expansion budget `E_rect`**.

| Board | Targets | `B1` recall (rect -> linked) | `B1+B2` recall (rect -> linked) | Rect unrelated exp | Non-local blockers | Repair exp share | Repair saved (% total) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `StickHub` | 1 | 100% -> 100% | 100% -> 100% | 99.1% | 0 | 13.41% | **13.29%** |
| `interf_u` | 2 | 67% -> 100% | 24% -> 52% | 13.9% | 10 | 21.07% | 2.94% |
| `kit-dev-coldfire-xilinx_5213` | 2 | 80% -> 100% | 80% -> 100% | 69.0% | 4 | 3.37% | 2.33% |
| `video` | 22 | 60% -> 99% | 17% -> 41% | 65.2% | 386 | 0.00% *(starved)* | 0.00% *(6.19% w/ 2nd ch.)* |
| `fb_t2q_human` | 8 | 89% -> 89% | 26% -> 41% | 17.7% | 54 | 31.85% | 5.64% |
| `glasgow_revC` | 25 | 83% -> 100% | 45% -> 84% | 67.1% | 263 | 16.14% | **10.83%** |
| `haasoscope_pro_max_test` | 2 | 100% -> 100% | 50% -> 100% | 99.0% | 2 | 2.64% | 2.61% |
| `orangecrab_ext_pll` | 44 | 83% -> 100% | 39% -> 89% | 43.0% | 1,195 | 26.99% | **11.61%** |
| `rp2350_fpga_eensy_prePlane` | 9 | 100% -> 100% | 86% -> 96% | 34.3% | 11 | 35.33% | **12.11%** |
| `ulx3s` | 1 | 100% -> 100% | 100% -> 100% | 99.9% | 0 | 0.23% | 0.23% |
| **All 16 boards** | **116** | **78.2% -> 99.5%** | **33.7% -> 71.9%** | — | **1,925** | **6.82%** | **3.08%** *(6.86% w/ 2nd ch.)* |

- **Scale & verdict (`hold` for whole-board speed; `prototype` if Step C4 regional repair is funded):** On today's demos, repair itself is too small (`0.78%` of demo expansions, `0%` on `video`) for repair selection alone to move whole-board speed. On KRT boards where repair is active (`16%–35%` of work), conflict-linked selection saves `5.84%` of all expansions (`10.8%–12.1%` on `glasgow_revC`, `orangecrab_ext_pll`, `rp2350`). Most importantly, it doubles 1+2-hop blocker recall (`33.7% -> 71.9%`) and captures `1,925` non-local blockers missed by fixed 32-cell boxes — directly answering Step C4's selection question if Lee funds regional repair.

## Files in this folder

| File | Contents |
|---|---|
| `README.md` | This report, per-board tables, methodology, and prototype/hold/no-go verdicts. |
| `summary.json` | Machine-readable output of `tools/cheap_screens.py` across all 16 boards (zero local paths). |
