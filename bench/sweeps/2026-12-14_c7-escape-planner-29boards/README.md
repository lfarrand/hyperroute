# Step C7: `--escape-planner` 29-board PC record, interleaved A/B, and Step C8 pad maps (2026-12-14)

Measurement and evidence report for **Step C7: Re-measure the escape planner on both suites** (Plan items 15 and 29, [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)) on Lee's PC under the Step M2 timing protocol ([docs/BENCHMARKS.md](../../../docs/BENCHMARKS.md#pc-timing-protocol)).

Raw sanitized artifacts (zero local paths): [results.json](results.json) and Step C8 pad maps in [pad_map.json](pad_map.json).

## Executive summary and Step C9 promotion-bar verdict

**Recommendation for Step C9 (Plan item 15 / Decision 4): DO NOT promote `--escape-planner` to default.** It passes **1 of 4** Step C9 promotion bars (`coldfire` `534/534`) and **fails 3 of 4** (`video` time, demo via budget, and 29-board clean DRC + completion):

| Step C9 promotion bar | Target | Measured on `main` (`3ee6f87c`) | Verdict |
|---|---|---|---|
| coldfire reaches 534/534 (KiCad verified) | 534/534 | 534/534 (+3 vs 531/534 default; PLANNER_BASELINES PASS) | **PASS** |
| video no slower with --escape-planner (interleaved M2 A/B) | <= 1.00x wall time vs default | 638.20 s [623.32..819.78] vs 245.51 s [244.68..323.71] (2.60x slower, disjoint ranges; paired R1 2.53x, R2 2.60x, R3 2.55x; 3,307.0M vs 1,170.2M exp = 2.83x) | **FAIL** |
| <= +15% extra vias across the 8 KiCad demos vs pc/0018 | <= 1,505 vias (+15.0% over 1,309) | 1,791 vias (+482 / +36.82% vs 1,309; coldfire +122 / +48.61%, video +360 / +39.91%) | **FAIL** |
| Zero new KiCad 10.0.8 DRC violations on all 29 boards | 0 new DRC across all 29 boards (and no harness timeouts) | 8 demos: 0 new DRC; orangecrab_ext_pll: 0 new DRC (fixed); ulx3s: 0 new DRC (fixed); watchy: 7 new copper_edge_clearance DRC violations (Track [GND] on F.Cu); haasoscope_pro_max_test: timed out at 1,200 s cap (not DRC-scored) | **FAIL** |

Key findings across all 29 boards:

- **8 KiCad demos (`pc/0020` vs `pc/0018`):** **`2799/2835`** (`+1` net: `coldfire` `531 -> 534` **`+3`**, `video` `1429 -> 1427` **`-2`**; other 6 demos identical), **`1791` vias** vs `1,309` (**`+482` / `+36.82%`**, over `2.4×` the `+15%` cap), **`3,580,335,939` expansions** vs `1,332,859,563` (**`+168.62%` / `2.69×`**), **`0` new KiCad 10.0.8 DRC violations** across all 8 demos. `PLANNER_BASELINES` gate on `coldfire`: **PASS** (`534/534`, `230,066,614` expansions, `0` new DRC).
- **Interleaved M2 A/B speed (`default_32t` vs `escape_planner_32t`, 3 alternating rounds, ordinary pages):**
  - `video`: **`245.51 s`** `[244.68..323.71]` -> **`638.20 s`** `[623.32..819.78]` (**`2.60×` slower**, ratio `0.385×`, disjoint ranges, verdict **`slower`**; paired per-round slowdown `R1: 2.53×`, `R2: 2.60×`, `R3: 2.55×`; expansions `3,307.0M` vs `1,170.2M` = **`2.83×`**).
  - `kit-dev-coldfire-xilinx_5213`: **`32.02 s`** `[31.62..45.78]` -> **`47.29 s`** `[47.17..63.25]` (**`1.48×` slower**, ratio `0.677×`, disjoint ranges, verdict **`slower`**; paired per-round slowdown `R1: 1.38×`, `R2: 1.48×`, `R3: 1.49×`; expansions `230.1M` vs `119.4M` = **`1.93×`**).
- **21 KRT boards (`krt-boards/0013` vs `krt-boards/0011`):**
  - Historical item 29 DRC regressions on **`orangecrab_ext_pll` (`0` new DRC)** and **`ulx3s` (`0` new DRC)** are confirmed **fixed** on current `main`.
  - However, **`watchy`** regressed with **`7` new `copper_edge_clearance` DRC violations** (all `Track [GND] on F.Cu`, actual `0.2321..0.3024 mm` vs `0.5000 mm` edge constraint; default `krt-boards/0011` has `0`).
  - **`haasoscope_pro_max_test`** hit the **`1,200 s` harness cap** (`timed_out: true`, `error: "timeout"`, vs `318/544` in `203.76 s` default). A 5-second diagnostic probe shows `plan_escapes()` placed `129` escape vias (of `764` fine-pitch pins) in `0.153 s`, pushing negotiation A* search work (`36.8M` expansions in `negotiate 1` alone) past `1,200 s`.
  - Across the **20 completed KRT boards**, `--escape-planner` routed **`3492/4144`** (**`-39`** vs `3531`: `glasgow_revC -20`, `orangecrab_ext_pll -12`, `ulx3s -5`, `tigard -3`, `watchy +1`) with **`1597` vias** (**`+168` / `+11.76%`** vs `1429` on those 20 boards). Counting timed-out `haasoscope_pro_max_test` as `0`, KRT totals **`3492/4688`** (`-357`).

## Environment and provenance

- **Commit:** `3ee6f87c3de33b705c2a7a8ae9d2f48623cea274` (`origin/main`, includes `#112`, `#113`, `#146` S6, `#157` C6, `#164` C3, `#166` R4, `#168` K2 Cause #1, `#180` S3, `#181` S1, `#182` S4, `#184` S5)
- **Compiler:** `AMD clang 24.0.0git (ROCm/llvm-project 522f87a2, Release, -O3 -ffp-contract=off)`
- **Compile flags:** `-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off` (Ninja Release, built outside the clone)
- **Binary SHA-256:** `c6f5a1aecc552342a0d85a2232bf14e2cddcbceff0ea4f5984f8db7bb19cb033`
- **Host:** `Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 threads)`, 128 GB RAM installed, KiCad `10.0.8`
- **Page mode:** ordinary pages (no `--large-pages`); `large_pages.status == "off"` verified on all `28/28` completed bench runs and all `12/12` interleaved A/B runs (`40/40` timed runs)
- **Power plan:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` (identical before and after both blocks)
- **Sleep guard & wall-monotonic clock drift:** `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout; bench block drift `-0.0338 s` (demos `-0.0120 s`, KRT `-0.0218 s`), A/B block drift `-0.0400 s` over `3162.7 s`
- **Slot state:**
  - 8 KiCad demos (`pc/0020`): `exclusive` (`0` competing processes across `16:58:49`–`17:14:17 UTC`, `1` discarded `pic_programmer` warm-up in `6.68 s`).
  - 21 KRT boards (`krt-boards/0013`): labelled `in use` (JetBrains Rider IDE + its `open-telemetry-satellite` `java.exe` launched mid-KRT at `17:26:47 UTC`; `0` competing router/compiler/KiCad processes; single-run record seconds carry no speed claim per Step M2 rule 6).
  - Interleaved A/B block (`coldfire`, `video`): `exclusive` (`0` competing router/compiler/KiCad/benchmark processes before and after; `1` discarded `interf_u` default warm-up in `6.46 s`).
- **Filed PC records:** [pc/0020](../../history/pc/0020_2026-12-14_step-c7-items-15-and-29-escape-planner-on-windows_3ee6f87.json) and [krt-boards/0013](../../history/krt-boards/0013_2026-12-14_step-c7-items-15-and-29-escape-planner-on-krt-boards_3ee6f87.json); `FULL_BASELINES` stays tied to default-settings `pc/0018` (`default_settings() == False` for `--escape-planner`).

## Interleaved M2 A/B speed verification (`default_32t` vs `escape_planner_32t`)

Three interleaved alternating rounds (`AB / BA / AB`) after warm-up on identical pre-exported KiCad 10.0.8 DSNs and project rule flags (ordinary pages, 32 threads). Both arms were 100% self-consistent across all 3 rounds (identical `.ses` SHA-256 and exact expansion count within each arm).

| Board | `default_32t` median `[min..max]` (s) | Spread | `escape_planner_32t` median `[min..max]` (s) | Spread | Median slowdown (`esc / def`) | Ratio (`def / esc`) | Expansions (`esc / def`) | Verdict |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| `kit-dev-coldfire-xilinx_5213` | **32.02** `[31.62..45.78]` | 44.22% | **47.29** `[47.17..63.25]` | 34.00% | **1.48×** | 0.677× | 1.93× | **slower** |
| `video` | **245.51** `[244.68..323.71]` | 32.19% | **638.20** `[623.32..819.78]` | 30.78% | **2.60×** | 0.385× | 2.83× | **slower** |

### Per-round A/B runs (chronological execution order)

| Round | Board | Variant | Wall (s) | Router (s) | CPU (s) | Expansions | Routed | `.ses` SHA-256 (prefix) | `large_pages` |
|---:|---|---|---:|---:|---:|---:|---:|---|---|
| 1 | `kit-dev-coldfire-xilinx_5213` | `default_32t` | 45.78 | 45.44 | 47.69 | 119,400,347 | 531/534 | `e12344b274b1` | `off` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `escape_planner_32t` | 63.25 | 63.01 | 63.05 | 230,066,614 | 534/534 | `a93e13a4b61f` | `off` |
| 1 | `video` | `default_32t` | 323.71 | 323.41 | 331.20 | 1,170,228,205 | 1429/1458 | `b3e7b0a092ac` | `off` |
| 1 | `video` | `escape_planner_32t` | 819.78 | 819.38 | 827.98 | 3,307,038,314 | 1427/1458 | `d7fd8b2e6f25` | `off` |
| 2 | `video` | `escape_planner_32t` | 638.20 | 637.86 | 653.53 | 3,307,038,314 | 1427/1458 | `d7fd8b2e6f25` | `off` |
| 2 | `video` | `default_32t` | 245.51 | 245.32 | 253.73 | 1,170,228,205 | 1429/1458 | `b3e7b0a092ac` | `off` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `escape_planner_32t` | 47.29 | 47.12 | 47.77 | 230,066,614 | 534/534 | `a93e13a4b61f` | `off` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `default_32t` | 32.02 | 31.86 | 32.52 | 119,400,347 | 531/534 | `e12344b274b1` | `off` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `default_32t` | 31.62 | 31.42 | 32.14 | 119,400,347 | 531/534 | `e12344b274b1` | `off` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `escape_planner_32t` | 47.17 | 47.01 | 47.53 | 230,066,614 | 534/534 | `a93e13a4b61f` | `off` |
| 3 | `video` | `default_32t` | 244.68 | 244.49 | 253.11 | 1,170,228,205 | 1429/1458 | `b3e7b0a092ac` | `off` |
| 3 | `video` | `escape_planner_32t` | 623.32 | 623.07 | 637.08 | 3,307,038,314 | 1427/1458 | `d7fd8b2e6f25` | `off` |

**Step M2 variance & dual-CCD note:** Round 1 executed on the slower non-X3D CCD of the Ryzen 9 9950X3D2 (`video` default `323.71 s` / escape `819.78 s`, `coldfire` default `45.78 s` / escape `63.25 s`), while Rounds 2 and 3 executed on the faster X3D CCD (`video` default `245.51 / 244.68 s`, escape `638.20 / 623.32 s`; same-CCD spread `0.34%` / `2.39%`), yielding `30.8%–44.2%` overall 3-round spreads (the same `~1.3×` dual-CCD speed-level effect motivating Step M3). Because the arm ranges are completely disjoint (`video` gap `299.61 s`: max default `323.71 s` vs min escape `623.32 s`), every paired round shows a tight slowdown (`video`: `R1 2.53×`, `R2 2.60×`, `R3 2.55×`; `coldfire`: `R1 1.38×`, `R2 1.48×`, `R3 1.49×`), and machine-independent expansions jump **`2.83×`** on `video` (`1.93×` on `coldfire`), the **`slower`** verdict and Step C9 Bar #2 **FAIL** are unambiguous.

## Complete 29-board comparison (`--escape-planner` vs default `main`)

Comparing `--escape-planner` (`pc/0020` + `krt-boards/0013`) against default `main` (`pc/0018` + `krt-boards/0011`). Single-run record seconds carry provenance but are **not** interleaved A/B speed claims; see the interleaved table above for A/B verdicts.

| Board | Suite | Routed (esc / def) | Δ routed | Vias (esc / def) | Δ vias (%) | Expansions (esc) | Δ exp (%) | New DRC | Router s (esc / def) | Proc s (esc) | Escapes (used/placed/fine) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | demos | 20/20 (20) | 0 | 0 / 0 | 0 (0.00%) | 51,955 | +0.00% | 0 | 0.02 / 0.01 | 0.13 | — |
| `interf_u` | demos | 197/200 (197) | 0 | 66 / 66 | 0 (0.00%) | 28,873,633 | +0.00% | 0 | 6.21 / 5.02 | 6.35 | 0/0/28 |
| `pic_programmer` | demos | 125/125 (125) | 0 | 1 / 1 | 0 (0.00%) | 6,681,417 | +0.00% | 0 | 1.44 / 1.17 | 1.65 | — |
| `StickHub` | demos | 224/226 (224) | 0 | 49 / 49 | 0 (0.00%) | 3,355,339 | +0.00% | 0 | 1.21 / 0.94 | 1.32 | 0/0/46 |
| `multichannel_mixer-unrouted` | demos | 160/160 (40 off) (160) | 0 | 40 / 40 | 0 (0.00%) | 3,242,262 | +0.00% | 0 | 0.74 / 0.65 | 0.89 | — |
| `complex_hierarchy` | demos | 112/112 (112) | 0 | 0 / 0 | 0 (0.00%) | 1,026,405 | +0.00% | 0 | 0.39 / 0.27 | 0.54 | — |
| `kit-dev-coldfire-xilinx_5213` | demos | 534/534 (531) | **+3** | 373 / 251 | +122 (+48.61%) | 230,066,614 | +92.69% | 0 | 63.79 / 35.67 | 64.04 | 157/175/183 |
| `video` | demos | 1427/1458 (1429) | **-2** | 1262 / 902 | +360 (+39.91%) | 3,307,038,314 | +182.60% | 0 | 803.11 / 280.36 | 803.47 | 506/572/695 |
| `cap_chain` | krt | 4/4 (4) | 0 | 0 / 0 | 0 (0.00%) | 3,252 | +0.00% | 0 | 0.01 / 0.01 | 0.13 | — |
| `esp_prog` | krt | 45/46 (45) | 0 | 21 / 14 | +7 (+50.00%) | 1,270,757 | +44.40% | 0 | 0.23 / 0.14 | 0.36 | 11/13/15 |
| `fb_t2q_fresh` | krt | 121/139 (121) | 0 | 118 / 118 | 0 (0.00%) | 170,116,771 | +0.00% | 0 | 36.31 / 30.15 | 36.46 | — |
| `fb_t2q_human` | krt | 121/139 (121) | 0 | 111 / 111 | 0 (0.00%) | 137,800,373 | +0.00% | 0 | 23.54 / 20.61 | 23.65 | — |
| `fb_t2q_pairs` | krt | 121/139 (121) | 0 | 118 / 118 | 0 (0.00%) | 170,116,771 | +0.00% | 0 | 35.23 / 28.47 | 35.41 | — |
| `fb_t2q_pairs2` | krt | 120/139 (120) | 0 | 105 / 105 | 0 (0.00%) | 133,770,757 | +0.00% | 0 | 27.55 / 22.20 | 27.67 | — |
| `flat_hierarchy` | krt | 127/127 (127) | 0 | 1 / 1 | 0 (0.00%) | 5,596,203 | +0.00% | 0 | 1.99 / 1.64 | 2.17 | — |
| `glasgow_revC` | krt | 724/811 (744) | **-20** | 361 / 275 | +86 (+31.27%) | 258,232,179 | -17.53% | 0 | 59.43 / 63.90 | 59.61 | 133/151/455 |
| `haasoscope_pro_max_test` | krt | **TIMEOUT**/544 (318) | **-318** | — / 146 | n/a | — | n/a | — | **cap** / 203.76 | 1200.15 | — |
| `lvds_converter_dualclk` | krt | 54/54 (54) | 0 | 34 / 12 | +22 (+183.33%) | 1,267,277 | -17.38% | 0 | 0.26 / 0.23 | 0.42 | 34/36/36 |
| `orangecrab_ext_pll` | krt | 521/735 (533) | **-12** | 130 / 136 | -6 (-4.41%) | 197,123,004 | +4.48% | 0 | 40.01 / 32.82 | 40.16 | 14/23/584 |
| `qfn_csi_underpad_diff` | krt | 4/4 (4) | 0 | 4 / 3 | +1 (+33.33%) | 115,768 | -92.34% | 0 | 0.03 / 0.17 | 0.18 | 4/4/4 |
| `qfn_diffpair_escape` | krt | 1/1 (1) | 0 | 0 / 0 | 0 (0.00%) | 4 | +0.00% | 0 | 0.01 / 0.01 | 0.15 | 0/2/2 |
| `qfn_interior_pads` | krt | 3/3 (3) | 0 | 0 / 0 | 0 (0.00%) | 38 | +0.00% | 0 | 0.01 / 0.01 | 0.18 | 0/3/5 |
| `qfn_underpad_coupling` | krt | 0/0 (0) | 0 | 0 / 0 | 0 (0.00%) | 0 | n/a | 0 | 0.00 / 0.00 | 0.12 | — |
| `rp2350_fpga_eensy_prePlane` | krt | 151/227 (151) | 0 | 35 / 32 | +3 (+9.38%) | 63,423,199 | +68.30% | 0 | 11.41 / 5.85 | 11.53 | 9/11/136 |
| `sonde_u` | krt | 66/66 (66) | 0 | 3 / 3 | 0 (0.00%) | 1,178,302 | +0.00% | 0 | 0.26 / 0.20 | 0.38 | — |
| `splitflap_driver` | krt | 201/201 (201) | 0 | 106 / 106 | 0 (0.00%) | 8,994,962 | +0.00% | 0 | 2.30 / 1.66 | 2.50 | — |
| `tigard` | krt | 264/290 (267) | **-3** | 132 / 97 | +35 (+36.08%) | 10,957,185 | -24.31% | 0 | 2.36 / 2.46 | 2.51 | 89/119/193 |
| `ulx3s` | krt | 685/827 (690) | **-5** | 269 / 247 | +22 (+8.91%) | 572,300,299 | +28.70% | 0 | 128.03 / 91.37 | 128.23 | 54/87/540 |
| `watchy` | krt | 159/192 (158) | **+1** | 49 / 51 | -2 (-3.92%) | 4,942,176 | -4.12% | **7** | 1.06 / 0.88 | 1.19 | 7/9/69 |
| **8 demos total** | — | **2799/2835** (2798) | **+1** | **1791** / 1309 | **+482 (+36.82%)** | **3,580,335,939** | **+168.62%** | **0** | **876.91** / 324.09 | **878.39** | — |
| **20 completed KRT** | — | **3492/4144** (3531) | **-39** | **1597** / 1429 | **+168 (+11.76%)** | **1,737,209,277** | **+6.23%** | **7** | **370.03** / 302.78 | **373.01** | — |
| **All 21 KRT (incl. timeout=0)** | — | **3492/4688** (3849) | **-357** | — | — | — | — | **7** | — | **1573.16** | — |
| **All 29 total (incl. timeout=0)** | — | **6291/7523** (6647) | **-356** | — | — | — | — | **7** | — | **2451.55** | — |

## KiCad 10.0.8 DRC findings (`watchy`, `orangecrab_ext_pll`, `ulx3s`)

- **`orangecrab_ext_pll`:** **`0` new DRC violations** (historical item 29 violation resolved).
- **`ulx3s`:** **`0` new DRC violations** (historical item 29 violation resolved).
- **`watchy`:** **`7` new `copper_edge_clearance` violations** (default `krt-boards/0011` has `0`). All 7 are `Track [GND] on F.Cu` against `Edge.Cuts` segments near `(71.6, 72.152407)` and `(99.597593, 72.152407)` (`actual 0.2321..0.3024 mm` vs `0.5000 mm` board edge constraint) — the same `watchy` edge-clearance zone that also appeared under `--wide-batch` in Step S5 (`krt-boards/0012`, 6 violations).
- **`haasoscope_pro_max_test`:** timed out at the `1,200 s` harness cap before KiCad import/DRC could run.

## Per-pad escape and open-connection map on `coldfire` and `video` (feeds Step C8)

Full per-pad evidence, KiCad `gap_report.py` causes, `connectivity_diff.py` native pad-group splits/joins, verbose `no-escape` pin lists, and per-net via deltas are saved in [pad_map.json](pad_map.json).

### Summary of planner behavior on `coldfire` and `video`

| Metric | `coldfire` default | `coldfire` `--escape-planner` | `video` default | `video` `--escape-planner` |
|---|---:|---:|---:|---:|
| Routed (KiCad) | 531/534 | **534/534** (`+3`) | 1429/1458 | **1427/1458** (`-2`) |
| Vias | 251 | **373** (`+122`) | 902 | **1262** (`+360`) |
| Fine-pitch pins detected | — | 183 | — | 695 |
| Escape vias placed | — | 175 | — | 572 |
| Escape vias used / dropped | — | 157 / 18 | — | 506 / 66 |
| `no-escape` pins (verbose) | — | 8 | — | 120 |
| KiCad open: `fine-pitch` | 2 | 0 | 21 | **27** (`+6`) |
| KiCad open: `congestion` | 1 | 0 | 1 | **3** (`+2`) |
| KiCad open: `no-blocker` | 0 | 0 | 7 | **1** (`-6`) |
| Nets gaining / losing vias | — | +69 / -31 | — | +185 / -67 |
| Post-route cleanup vias removed | 26 | 34 | 114 | 101 |
| Layer-change reroute vias removed | 57 | 49 | 130 | 76 |

### Why `--escape-planner` blows up vias and runtime (takeaways for Step C8)

1. **Every kept escape is frozen (`work_.fixed_vias`) during negotiation and cleanup:** On `coldfire`, `157` of `175` placed escape vias are marked `used` (any path touching the escape's terminal keeps the via permanently), adding `+122` net vias across `69` nets even after cleanup (`34` removed) and layer-change reroute (`49` removed). On `video`, `506` of `572` placed escape vias are kept, adding `+360` net vias across `185` nets.
2. **Frozen fanout fields congest fine-pitch footprints on `video`:** While `--escape-planner` closes all `3` remaining opens on `coldfire` (`531 -> 534`, `0` opens), on `video` it closes `28` default opens while **newly opening `30` connections** (`1` remains open in both). Fine-pitch opens on `video` *rise* from `21` to `27` (`+6`), and `120` fine-pitch pins found no legal escape (`BUS1` 95, `U24` 8, `U23` 7, `U11` 5, `U10` 3, `U22` 2). Meanwhile, negotiation must route around `572` fixed escape vias, driving expansions from `1,170.2M` to `3,307.0M` (`2.83×`) and wall time `2.60×` slower.
3. **Step C8 action:** Do not reserve blanket fixed escape vias for every fine-pitch pin. Instead, use [pad_map.json](pad_map.json) to compare which pads actually need an escape (`coldfire`'s 3 closed opens vs `video`'s 21 default fine-pitch opens and 120 `no-escape` pins), allow cleanup/via-reduction to remove redundant escape vias when same-layer access survives, and avoid freezing unused vias as obstacles during negotiation.

### `kit-dev-coldfire-xilinx_5213`: the 3 default opens closed by `--escape-planner`

| Net | Endpoints | Default cause | Blockers |
|---|---|---|---|
| `+3.3V` | `C116-1`, `U102-68` | congestion | `/AN3` (14), `/GPT2` (3), `/AN2` (2), `/PST0` (1), `/PWM5` (1) |
| `+3.3V` | `U102-68`, `U102-57` | fine-pitch | `/PST3` (11), `/PWM5` (6), `GND` (5), `/GPT0` (4), `/UCTS0` (1) |
| `Net-(U102-TCLK/PSTCLK/CLKOUT)` | `R114-1`, `U102-64` | fine-pitch | `/PST0` (12), `/PWM7` (8) |

### `video`: open-connection churn (`default` 29 opens vs `--escape-planner` 31 opens)

- **Closed by `--escape-planner`:** `28` connections
- **Newly opened by `--escape-planner`:** `30` connections
- **Open in both arms:** `1` connection
- **Top `no-escape` parts on `video` (`120` pins total):** `BUS1` (95), `U24` (8), `U23` (7), `U11` (5), `U10` (3), `U22` (2)
- **Top `no-escape` parts on `coldfire` (`8` pins total):** `U102` (6), `U301` (2)
