# Plan item 24: Differential study against `pcb-routing` and `fastroute` (2026-11-23)

Route-by-route, via-by-via, and legality comparison of HyperRoute (`main` `e5ae357`, after items 9 and 37) against `pcb-routing` and `fastroute` across the six KiCad 10.0.8 demo boards with open connections or via/speed gaps: `interf_u`, `StickHub`, `kit-dev-coldfire-xilinx_5213`, `pic_programmer`, `video`, and `multichannel_mixer-unrouted`.

## Provenance and environment

- **Machine:** Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, Windows 11 Pro, KiCad 10.0.8). Not a timing benchmark (`AGENTS.md`: single-run study for routes, vias, and legality; do not compare wall seconds across routers here).
- **HyperRoute:** `main` `e5ae357` (Clang 23.1.6 `-O3 -ffp-contract=off`, default settings with `--explain-unrouted --large-pages`).
- **`pcb-routing`:** commit `21650e7ac40a59227f61a3bc490ce5bcfe2b0678` (`v0.1.0-74-g21650e7`, built in WSL2 Ubuntu with `cargo 1.89.0`, invoked via `tools/kicad_route.py` under KiCad 10.0.8 Python; defaults on `interf_u`, `StickHub`, `pic_programmer`, `multichannel_mixer-unrouted`; `--coarse-first --max-states 60000000` on `coldfire`). Run on Lee's PC with explicit approval under plan decision 28.
- **`fastroute`:** commit `368a815bf15d6422f95521b661b408de8fbbaa86` (`v0.1.14-1-g368a815`, built in WSL2 Ubuntu with `cargo 1.89.0`, `--max-time=1200`).
- **Comparison tool:** `tools/compare_routes.py` (adopted from prior branch `item-24-differential-study` `8904128` and refined with deterministic footprint/pad ordering, blind/buried via width lookup, `reverse only` sub-classification in `explain_groups`, junction-trimmed track geometry and split-at-contacts shortest-path search, curved `PCB_ARC` midpoint geometry, and per-layer length diff filtering).
- **Prior scratch branch `wip/item-24-study-data` (`0688e30`):** Fetched and reviewed (`wip-runs/item-24/`). Not merged or cited because all runs were from 2026-11-19 against `main` `f8c6c7b` (predating item 9's `+4` on `interf_u`, item 37's `+1` on `coldfire`, and `#76`'s completeness-gaps classification) and omitted `fastroute`, `StickHub`, `pic_programmer`, and `multichannel_mixer`. Its `T1` / `E` / `+10 µm` margin methodology was reused, improved by locking `--grid-um` to each full board's grid in `T1`, and re-derived fresh here against `main` `e5ae357`.

## Overview of the 16 routing runs (KiCad 10.0.8 counts, pours stripped)

| board | HyperRoute (`e5ae357`) | `pcb-routing` (`21650e7`) | `fastroute` (`368a815`) |
|---|---|---|---|
| `interf_u` | 198/200, 77 vias, 4863 mm, 0 DRC | **200/200**, 84 vias, 5120 mm, 0 DRC | **200/200**, **45 vias**, 4961 mm, 0 DRC |
| `StickHub` | 224/226, 65 vias, 472 mm, 0 DRC | **225/226**, 64 vias, 1241 mm, 0 DRC | 225/226, 56 vias, 730 mm, 109 `track_width` |
| `pic_programmer` | 125/125, 9 vias, 1699 mm, 0 DRC | 125/125, 3 vias, 1911 mm, 0 DRC | 125/125, **0 vias**, 2103 mm, 0 DRC |
| `kit-dev-coldfire-xilinx_5213` | 517/534, 297 vias, 7105 mm, 0 DRC | **527/534**, **146 vias**, 8921 mm, 0 DRC | 524/534, 226 vias, 9390 mm, 199+ `track_width` |
| `video` | 1347/1458, 707 vias, 27337 mm, 0 DRC | *(refuses board)* | 1458/1458, 729 vias, 35587 mm, 199+ `track_width` + 1 `clearance` |
| `multichannel_mixer-unrouted` | 160/200, 34 vias, 1612 mm, 0 DRC | 160/200, **16 vias**, 1939 mm, 0 DRC | *(not needed; exact same 40 off-board misses)* |

Raw comparisons: [compare/](compare/). Compact legality & margin data: [legality/](legality/).

## Legality methodology: `+10 µm` margin DRC, fixed-grid `T1`, and `E`

- **`+10 µm` margin DRC:** adds `0.01 mm` to every netclass clearance and `min_clearance` in `.kicad_pro`, then runs `kicad-cli pcb drc`. Note that HyperRoute enforces `+10 µm` against **pads, keepouts, edge, holes, and existing copper**, and only `+1 µm` between its own routed tracks and vias (`AGENTS.md`). We therefore split `+10 µm` clearance hits into **pad-involved** vs **track/via-only**.
- **Fixed-grid `T1` (`--only-nets`):** deletes the missed net(s) from the other router's routed board and asks HyperRoute to re-route them on its **exact full-board grid** (`--grid-um`: `158.75` `interf_u`, `71.4286` `StickHub`, `84.6667` `coldfire`). Because the other router's remaining tracks are imported as *existing copper*, `T1` applies the stricter `+10 µm` margin against them (a pass proves legality on our grid and margin; a `boxed in` failure where `+10 µm` pad hits are 0 can reflect track-to-track spacing between `1` and `10 µm` over the rule).
- **`E` (`--reroute-nets` on HyperRoute's own board):** rips up a missed net plus specific blocking nets on HyperRoute's own `e5ae357` routed board, re-routes them together, imports back into KiCad, and checks connectivity + DRC.

---

## 1. `interf_u`: 2 missing connections (both 100% legal on our grid + margin) and 77 vs 45 vias

Full tables: [interf_u vs pcb-routing](compare/interf_u__hyperroute_vs_pcb-routing.md), [interf_u vs fastroute](compare/interf_u__hyperroute_vs_fastroute.md).

Item 9 already closed 4 of the original 6 misses on `interf_u`. Both remaining misses are routed cleanly by both `pcb-routing` and `fastroute`:

| net | pads | `pcb-routing` path | `fastroute` path | legal on our `158.75 µm` grid + margin? | cause | plan item |
|---|---|---|---|---|---|---|
| `/DONE` | `U8-20`–`U9-L11` (36.5 mm) | 130.4 mm, 6 vias (`B 93 / T 37`) | 54.0 mm, **0 vias** (`T 54`) | **Yes** (`T1` 1/1 in both boards, `ex_v=0`; `0` pad hits at `+10 µm` in `pcb-routing`) | Multi-net PGA congestion (`--explain-unrouted`: 7 cells on `/SEL_LPT` 5, `/PC-A2` 2; our `/PC-AEN` takes 327 mm vs 106–109 mm in both others) | **14** |
| `/MA10` | `U5-23`–`U9-C9` (54.6 mm) | 60.1 mm, **0 vias** (`T 60`) | 71.2 mm, **0 vias** (`T 71`) | **Yes** (`T1` 1/1 in both boards, `ex_v=0`; **0 hits total** at `+10 µm` in `pcb-routing`) | Top-layer bus jam between `U5` and `U9`: HyperRoute runs `/OE-` (59 mm), `/MA0` (57 mm), and `/CS1-` (54 mm) all on `top_copper`; both other routers move `/OE-` and `/MA0` to `bottom_copper`, leaving `top_copper` clear for `/MA10` | **14** |

- **`T1` together (both nets at once):** `2/2`, `ex_v=0` in both `pcb-routing`'s and `fastroute`'s boards.
- **`E` tests on HyperRoute's own routed board (`e_tests.json`):**
  - Ripping up just `/DONE` + its 2 explain blockers (`/SEL_LPT`, `/PC-A2`) completes `/DONE` cleanly: **199/200, 0 new DRC** in `1.89M` exp (`0.34 s`).
  - Ripping up `/MA10` + `/OE-`, `GND`, `/MA0` (4 nets) or 12 nets across both misses in our single default net order still leaves `/MA10` (or `/CS1-`) unrouted (`198–199/200`), because default-order re-negotiation puts `/OE-`/`/MA0` back onto `top_copper`. This directly confirms item 14's need for **multiple fixed net orders / LNS** and region growth beyond the immediate explain blockers.
- **Vias (`77` HyperRoute vs `45` `fastroute`, `84` `pcb-routing`):**
  - `signal | mid_route`: `35` (HR) vs `36` (`fastroute`) — identical.
  - **`signal | th_only`: `42` (HR) vs `9` (`fastroute`)** — **33 of the 32-via gap is on all-through-hole nets** where every pad is already reachable on both layers (`VCC` 7 vs 1, `/MA2` 4 vs 0, `/MA15` 3 vs 0, `/MD0` 3 vs 0, `/PROG-` 3 vs 0, plus 11 other TH nets at 2 vs 0). Directly sharpens **Item 16**.

---

## 2. `StickHub`: every router leaves a different net at 224–225/226

Full tables: [StickHub vs pcb-routing](compare/StickHub__hyperroute_vs_pcb-routing.md), [StickHub vs fastroute](compare/StickHub__hyperroute_vs_fastroute.md).

This settles the open question in items 14 and 41 about which connection each `225/226` router leaves:

| router | routed | new DRC | open connection(s) | routed by the others? |
|---|---|---|---|---|
| HyperRoute | 224/226 | 0 | `+1V8`: `U1-25`–`U1-28`, `U1-28`–`C13-1` | Both routed cleanly by `pcb-routing` (and by `fastroute` with sub-min track widths) |
| `pcb-routing` | 225/226 | 0 | `/U1D+`: `J2-3`–`U1-19` (2.9 mm) | Routed cleanly by HyperRoute (and `fastroute`) |
| `fastroute` | 225/226 | 109 `track_width` | `/U5D-`: `J6-2`–`U1-32` (3.2 mm) | Routed cleanly by HyperRoute (and `pcb-routing`) |

- **Every one of StickHub's 226 connections is routed cleanly by at least one clean router.**
- **How `pcb-routing` routes `+1V8` cleanly:** `U1-28`–`C13-1` in `1.3 mm` (`B.Cu`, 0 vias — zero HyperRoute copper lies on it) and `U1-25`–`U1-28` in `10.3 mm` (`2` vias via `U1-21`). In our board, `+3.3V` (6 cells), `/U1D+`, `+5V`, and `/U1D-` sit across that route.
- **How `fastroute` routes `+1V8`:** `4.6 mm + 1.3 mm` on `B.Cu`, `0` vias, wrapping round `C5` via `C4-1` and `C13-1` (the designer's topology), **but illegally necking down to `0.1124 mm`** (`9` segments `< 0.15 mm` on `+1V8` and `11` on `+3.3V`), so its path does not count as legal under `StickHub`'s `0.15 mm` rule.
- **Legality on our `71.4286 µm` grid + `+10 µm` margin:**
  - In fixed-grid `T1` (`--grid-um 71.4286`) inside `pcb-routing`'s board, HyperRoute routes `+1V8` **`5/7`** — including **both missed corner connections `U1-25`–`U1-28` and `U1-28`–`C13-1`!** Only `U1-21` and `C12-1` are boxed in because `pcb-routing`'s tracks pass `3.7–9.3 µm` above the `0.15 mm` clearance (`0.1537–0.1593 mm` vs `0.1600 mm` at `+10 µm`, 4 pad hits on `+1V8`).
  - `E` tests on HyperRoute's own board (`+1V8` + `+3.3V`, and 5 corner nets) regressed to `223/226` under our single default net order, confirming **Item 14** needs multi-order region re-negotiation on the QFP corner (and **Item 41** should verify whether `+10 µm` pad margin prevents fitting all 226 simultaneously if Item 14 stops at 225).

---

## 3. `kit-dev-coldfire-xilinx_5213`: all 17 open connections and the 297 vs 146 via breakdown

Full tables: [coldfire vs pcb-routing](compare/kit-dev-coldfire-xilinx_5213__hyperroute_vs_pcb-routing.md), [coldfire vs fastroute](compare/kit-dev-coldfire-xilinx_5213__hyperroute_vs_fastroute.md).

On `main` `e5ae357` (item 37 fixed `"TA-101"-1`), HyperRoute routes `517/534` (17 open). `pcb-routing --coarse-first --max-states 60000000` routes `527/534` cleanly (**16 of our 17 misses**, leaving 7 power connections open on `GND`/`+3.3V`, 6 of which HyperRoute routes cleanly).

### 3a. Per-connection cause, legality, and plan item (all 17 misses)

| # | net | pads | HR explain cause (`#76` / `e5ae357`) | `pcb-routing` route | `pcb` `+10 µm` pad hits | fixed-grid `84.67 µm` `T1` (`pcb` / `fr`) | plan item |
|---:|---|---|---|---|---:|---|---|
| 1 | `GND` | `U102-56`–`C115-2` | no blocker (budget cut) | left open too (`fr`: 3.2 mm, 0 vias) | — | — | **39** |
| 2 | `/QSPI_CLK` | `PULUPEN201-1`–`U102-18` | fine-pitch, reverse only | 44.8 mm, 1 via (`In2 44, T 1`) | 1 (`0.1540`) | box / box (`0.154` pad) | **40**, **15** |
| 3 | `/UTXD2` | `UART_EN203-2`–`U102-29` | fine-pitch, reverse only | 30.5 mm, 1 via (`In2 28, T 3`) | 0 | **2/2** / **2/2** | **40**, **15** |
| 4 | `/AN1` | `MCU_PORT201-12`–`U102-44` | fine-pitch, reverse only | 60.4 mm, 1 via (`In2 53, T 8`) | 1 (`0.1536`) | box / **1/1** | **40**, **15** |
| 5 | `/AN2` | `MCU_PORT201-14`–`U102-45` | fine-pitch, reverse only | 56.7 mm, 1 via (`In2 54, T 3`) | 1 (`0.1536`) | box / **1/1** | **40**, **15** |
| 6 | `/AN3` | `MCU_PORT201-16`–`U102-46` | fine-pitch, reverse only | 54.0 mm, 1 via (`In2 52, T 2`) | 0 | box / box (`ex-10µm` track) | **40**, **15** |
| 7 | `/AN4` | `MCU_PORT201-18`–`U102-54` | fine-pitch, reverse only | 47.4 mm, 1 via (`In2 46, T 1`) | 0 | box / box (`ex-10µm` track) | **40**, **15** |
| 8 | `/QSPI_DIN` | `MCU_PORT201-19`–`U102-16` | fine-pitch, copper | 53.5 mm, 1 via (`B 43, T 10`) | 0 | box / **2/2** | **15** |
| 9 | `/QSPI_DIN` | `MCU_PORT201-19`–`U301-46` | fine-pitch, copper | 46.2 mm, 2 vias (`In1 41, In2 3, T 3`) | 0 | **1/2** (`U301-46` ok) / **2/2** | **15** |
| 10 | `/DTIN0` | `U201-2`–`U102-36` | fine-pitch, copper | 52.2 mm, 2 vias (`In1 42, T 10`) | 0 | **2/2** / box | **15** |
| 11 | `/PWM1` | `MCU_PORT201-13`–`U102-38` | fine-pitch, copper | 58.1 mm, 1 via (`B 44, T 14`) | 0 | **1/1** / box | **15** |
| 12 | `/GPT2` | `MCU_PORT201-51`–`U102-61` | fine-pitch, copper | 38.0 mm, 1 via (`In2 21, T 17`) | 1 (`0.1540`) | **1/1** / box | **15** |
| 13 | `/GPT3` | `MCU_PORT201-52`–`U102-62` | fine-pitch, copper | 40.9 mm, 1 via (`In1 38, T 3`) | 0 | box / **1/1** | **15** |
| 14 | `/PST3` | `BDM_PORT101-12`–`U102-70` | fine-pitch, copper | 67.9 mm, 1 via (`In1 57, T 11`) | 0 | box / **1/1** | **15** |
| 15 | `/DDAT1` | `BDM_PORT101-18`–`U102-78` | fine-pitch, copper | 75.9 mm, 1 via (`In1 75, T 1`) | 0 | **1/1** / **1/1** | **15** |
| 16 | `/DDAT3` | `BDM_PORT101-16`–`U102-84` | fine-pitch, copper | 72.4 mm, 1 via (`In1 67, T 5`) | 0 | **1/1** / **1/1** | **15** |
| 17 | `/IRQ-7` | `R124-1`–`U102-95` | fine-pitch, copper | 9.9 mm, **0 vias** (`T 10`) | 0 | **3/3** / **3/3** | **15** |

- **Legality summary:** 11 of the 15 missed signal nets in `pcb-routing` have **zero** `+10 µm` pad hits (the other 4 have 1 hit each at `0.1536–0.1540 mm` vs `0.1600 mm`), and 13 of the 16 fine-pitch connections pass fixed-grid `84.6667 µm` `T1` directly in at least one reference board even under the stricter `+10 µm` existing-copper margin. With `--escape-planner`, HyperRoute itself already routes 15 of these 16 cleanly (`533/534`, 0 new DRC; leaving only `/DDAT2` `U102-83` reverse-only).
- **Structural insight from `pcb-routing`'s paths:** **14 of 16 fine-pitch nets use at most 1 via** (`13` use 1 via to drop straight onto a single inner layer `In1.Cu`/`In2.Cu`/`B.Cu` all the way to the through-hole header; `/IRQ-7` uses **0 vias** on `Top_layer`). In HyperRoute, neighbouring signals bounce across 3–4 layers (`3–6` vias each) and congest `U102`'s escape perimeter.

### 3b. Via breakdown on `coldfire` (`297` HyperRoute vs `146` `pcb-routing`, `226` `fastroute`)

| kind of net | cause | HyperRoute | `pcb-routing` | diff (`HR - pcb`) | share of `+151` | `fastroute` |
|---|---|---:|---:|---:|---:|---:|
| `plane` (`GND`, `+3.3V`) | `escape` | 59 | 20 | **+39** | 25.8% | 25 |
| `plane` (`GND`, `+3.3V`) | `mid_route` | 22 | 12 | **+10** | 6.6% | 5 |
| `signal` | `escape` | 48 | 43 | +5 | 3.3% | 105 |
| `signal` | `mid_route` | **167** | **71** | **+96** | **63.6%** | 91 |
| `signal` | `th_only` | 1 | 0 | +1 | 0.7% | 0 |
| **all** | | **297** | **146** | **+151** | **100%** | **226** |

1. **`signal | mid_route` is 63.6% (`+96` vias) of the entire gap.** Top signal offenders: `/UTXD0` (`6` vs `1`), `/RSTI-` (`6` vs `1`), `/CLKIN/EXTAL` (`6` vs `1`), `/IRQ-1` (`6` vs `2`), `/DSO` (`5` vs `1`), `/UCTS0` (`5` vs `1`), `/UCTS1` (`5` vs `1`), `/PWM7` (`5` vs `2`), `/CANTX` (`4` vs `1`), `/URXD0–2` (`4` vs `1` each).
2. **`plane` nets (`GND` `41` vs `16`, `+3.3V` `40` vs `16`) are 32.5% (`+49` vias).** With pours stripped, `pcb-routing` daisy-chains same-layer power pads (`+543 mm` more track on `Top_layer`/`B.Cu`: `1772 mm` vs our `1229 mm`), though it leaves 7 power pads open.
3. **`signal | escape` is almost identical (`48` vs `43`, only `3.3%`).**
4. **Track-length trade-off:** HyperRoute uses 20% less total track (`7105 mm` vs `8921 mm` `pcb-routing`, `9390 mm` `fastroute`), because HyperRoute's via cost is low relative to detouring on one layer.

---

## 4. `pic_programmer` (for Item 28 and Item 16)

Full tables: [pic_programmer vs fastroute](compare/pic_programmer__hyperroute_vs_fastroute.md), [pic_programmer vs pcb-routing](compare/pic_programmer__hyperroute_vs_pcb-routing.md).

- **Vias (`9` HR vs `0` `fastroute`, `3` `pcb-routing`):** **`8` of our `9` vias are `th_only`** (`/CLOCK-RB6` 3, `/DATA-RB7` 1, `/VPP/MCLR` 1, `Net-(D2-A)` 1, `Net-(D6-A)` 1, `Net-(R13-Pad1)` 1), and `1` is `mid_route` (`/pic_sockets/VCC_PIC`). `fastroute` avoids every via by placing 65% of copper on `bottom_layer` (`1364 / 739 mm`) and switching layers only at through-hole component pins, trading `+24%` track length (`2103 mm` vs our `1699 mm`).
- **Why HyperRoute takes `5.31M` expansions (`~1.0 s`) where `fastroute` finishes in `~0.5 s`:** `93.2%` of HyperRoute's expansions (`4,948,442` of `5,311,093`) are spent oscillating across **17 negotiation passes** (`negotiate 1..17`, still expanding `145k–212k` per pass on passes 12–17), followed by only `46.7k` (`3` searches) in `endgame` and `315.9k` in `cleanup` (`0` in `second chance`/`repair`). Feeding Item 28: faster negotiation convergence (and discouraging mid-route vias on 2-layer through-hole nets) targets both the 17-pass tail and the 8 `th_only` vias simultaneously.

---

## 5. `video`: reconciling `#76`'s 111 causes with `fastroute`'s 1458/1458 routes

Full table: [video vs fastroute](compare/video__hyperroute_vs_fastroute.md). Audit: [legality/video_fastroute_width_audit.json](legality/video_fastroute_width_audit.json).

`#76` (`bench/sweeps/2026-11-22_completeness-gaps/`) already grouped `video`'s 111 open connections by cause: `10` no-blocker (Item 39), `29` reverse-only (Item 40), `71` fine-pitch copper (Item 15), `1` congestion (Item 14); 101 of 111 sit on the five QFPs (`U24` 29, `U22` 27, `U11` 17, `U23` 15, `U10` 13).

`fastroute` routes all `1458/1458`, but leaves `199+` `track_width` violations (`697` segments at `0.1500 mm`, `13` at `0.1200 mm`, `4` at `0.1874 mm`, `2` at `0.1250 mm`, `2` at `0.1000 mm`, all below `video`'s `0.2000 mm` minimum track width) plus `1` real `clearance` violation (`Via [Net-(U11-MODE_16/32)]` vs `Track [/BLUE_IN]` on `In2.Cu`: `0.1470 mm` vs `0.2000 mm`). Auditing `fastroute`'s exact copper path for each of our 111 missed connections:

| `#76` cause sub-class (matched on `compare_routes` MST edges*) | edges | `fastroute` path uses illegal `< 0.20 mm` track | `fastroute` path uses ONLY legal `>= 0.20 mm` track |
|---|---:|---:|---:|
| `fine-pitch` — copper on path | 72 | 22 | 50 |
| `fine-pitch` — reverse only | 22 | 10 | 12 |
| `no-blocker` (budget cut, Item 39) | 10 | 5 | 5 |
| `congestion` (PLCC/SOIC) — reverse only | 6 | 3 | 3 |
| `congestion` (PLCC/SOIC) — copper on path | 1 | 0 | 1 |
| **all 111 missed connections** | **111** | **40 (36%)** | **71 (64%)** |

*\*`#76` classifies 111 individual open pads (`71` fine-pitch copper, `22` fine-pitch reverse-only, `10` no-blocker, `7` congestion reverse-only, `1` congestion copper). One multi-pad net has an open fine-pitch pad paired by `compare_routes`'s MST with an open congestion pad, shifting 1 edge from `congestion — reverse only` to `fine-pitch — copper` (`94 / 7 / 10` edges vs `93 / 8 / 10` pads).*

- **What this proves for Items 15 and 41:** Checking `fastroute`'s connectivity after excluding all `< 0.20 mm` tracks (`audit_width_legality` in `scripts/run_study.py`) confirms `fastroute`'s `1458/1458` is **not** proof that all 111 are legal at `0.20 mm` track width — **40 of 111 (`36%`) have no legal-width (`>= 0.20 mm`) path in `fastroute`'s copper** (matching the 40 whose shortest path uses `< 0.20 mm` track, zero cases with a longer legal-width alternate). At the same time, **71 of 111 (`64%`, including 62 fine-pitch QFP connections)** have completely legal `>= 0.20 mm` paths in `fastroute` (only 15 of those 71 nets appear in the 499-capped `+10 µm` pad-clearance list).
- **Vias on `video` (`707` HR vs `729` `fastroute`):** `signal | mid_route` is **`462` vs `355` (`+107`)**, `plane` is `157` (`82` esc, `75` mid) vs `95` (`63`, `32`) (`+62`), while `signal | escape` is **`87` vs `279` (`-192`)** — `fastroute` drops 279 fine-pitch QFP pins cleanly onto inner layers immediately and then uses 107 fewer mid-route vias.

---

## 6. `multichannel_mixer-unrouted`: exact 40-connection agreement and 34 vs 16 vias

Full table: [multichannel_mixer vs pcb-routing](compare/multichannel_mixer-unrouted__hyperroute_vs_pcb-routing.md).

- HyperRoute (`160/200`, 0 DRC) and `pcb-routing` (`160/200`, 0 DRC) leave the **exact same 40 connections open** (`0` routed by the other in either direction), confirming `#76`'s pad-by-pad proof (`44` pads wholly outside the outline on 19 parts, `0` straddling; `160/160` on-board complete by decision 30, Item 36).
- On the exact same 160 routed connections, HyperRoute uses **`34` vias** vs `pcb-routing`'s **`16` vias** (`+18` vias, >2x): `signal | mid_route` is **`16` vs `4`** (`+12`, two-thirds of the gap; e.g. `Net-(IC4A-OUT)` `4` vs `0`, `vbias` `8` vs `3`), `signal | escape` `17` vs `12` (`+5`), `th_only` `1` vs `0`.

---

## Summary of lessons feeding Items 14, 15, 16, 28, and 41

- **Item 14 (Region rip-up & re-negotiation):** Both `interf_u` misses are 100% legal on our `158.75 µm` grid + margin (`T1` 2/2). `/DONE` already routes cleanly (`199/200`, 0 DRC) by ripping up only its 3 explain nets; `/MA10` and `StickHub`'s `+1V8` corner require **multiple fixed net orders** (and on `/MA10`, growing the region to include `/OE-`, `/MA0`, `/WR-`, `/CS1-`, `GND` so bus nets can flip layers). StickHub's three routers each leave a different net (`+1V8`, `/U1D+`, `/U5D-`), proving all 226 connections are individually routable cleanly.
- **Item 15 (Escape planner by default; video):** On `coldfire`, `pcb-routing` routes 16 of our 17 misses cleanly with **146 vias total** (only 43 signal escape vias; 14 of 16 missed nets use `<= 1` via onto a single inner layer). Pre-planning escape vias on pins that can stay on `Top_layer` (like `/IRQ-7` `R124-1`–`U102-95`, 0 vias in both references) and our baseline's 167 mid-route signal vias are why `--escape-planner` hits 416 vias (`+40%` vs decision 4's `+15%`). Pair selective escape planning with mid-route via reduction (Item 16). On `video`, 62 of 94 fine-pitch misses have legal `>= 0.20 mm` paths in `fastroute`, while 32 use illegal `< 0.20 mm` neck-down.
- **Item 16 (Post-route optimisation):** Across all compared boards, **>60% of our excess vias are mid-route signal bounces and through-hole-only vias**, not SMD escapes (`interf_u`: `42` vs `9` `th_only`; `coldfire`: `167` vs `71` `signal | mid_route` plus `81` vs `32` `plane`; `video`: `462` vs `355` `signal | mid_route`; `multichannel_mixer`: `16` vs `4` `signal | mid_route`; `pic_programmer`: `8` vs `0` `th_only`). Prioritise (1) single-layer rerouting / via-pair removal on `th_only` and multi-via signal nets, and (2) same-layer daisy-chaining / stub consolidation on multi-pad power nets when pours are stripped.
- **Item 28 (Convergence):** `pic_programmer` spends `93.2%` of its expansions (`4.95M` / `5.31M`) oscillating across 17 negotiation passes while placing 8 `th_only` vias; `fastroute` finishes in `0.5 s` with `0` vias by keeping 65% of copper on `bottom_layer` and changing layers at through-hole pads.
- **Item 41 (100% completion):** Watch `StickHub`'s `+10 µm` pad safety margin (4 pad hits at `0.1537–0.1593 mm` on `pcb-routing`'s `+1V8`) and `video`'s 40 connections where `fastroute` relied on illegal `< 0.20 mm` track widths.
