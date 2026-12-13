# Step S11: Price the negotiation tail (2026-12-13)

Evidence for **Step S11** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)), serving **Plan items 39 and 40** and **Decision 32** ([docs/PLAN.md](../../../docs/PLAN.md)): draw connections against A* expansions pass by pass on `video` and `kit-dev-coldfire-xilinx_5213` (plus all six other KiCad demos for completeness), and price a deterministic marginal-yield **stop rule** for Lee.

> [!IMPORTANT]
> **No wall-clock speed claims.** Other parallel agents shared Lee's PC during these runs, so wall-clock seconds are intentionally excluded from this folder and are **not** speed evidence. Every figure here is a deterministic, machine-independent count (A* expansions, negotiation passes, conflict nets, KiCad routed connections, vias, and KiCad 10.0.8 DRC violations). Every checkpoint and menu entry in `curve.json` and `stop_rule_sweep.json` records per-phase expansions (`negotiate`, `endgame`, `second chance`, `repair`, `cleanup`, `cleanup second chance`, `via pair removal`, `layer-change reroute`) so that **Step M5**'s exclusive-slot per-phase `ns/expansion` translates any operating point directly into PC seconds.

## Method and baseline verification

- **Base commit:** `origin/main` at `e888f58ab9ad` (`pc/0015` routing).
- **Build & oracle:** AMD clang 24.0.0git (522f87a2, x86_64-pc-windows-msvc, Ninja Release, -ffp-contract=off), KiCad `10.0.8`, `tools/bench.py` with each demo's project rules, `--profile-nets` on the 8-demo baseline, and `--max-iterations K` on every pass-cap checkpoint (scored end-to-end through KiCad 10.0.8 import + DRC).
- **Analysis tool:** `tools/tail_pricing.py` (unit-tested in `tests/python/test_tail_pricing.py`, zero KiCad required).
- **Stop rule, not a convergence schedule:** Plan item 28 ruled out convergence schedules (changing present-cost growth, history increment, net order, or partial-pass thresholds; `bench/sweeps/2026-11-23_item28-screen/`). Every rule evaluated here is a pure **stop rule**: passes `1..K` remain byte-identical to `main`, and the rule only decides when negotiation hands off to the existing endgame/second-chance/repair/cleanup pipeline.

### Baseline parity against `pc/0015` (all 8 demos)

Every single demo reproduces `pc/0015` to the exact A* expansion, KiCad routed count, via count, `.ses` SHA-256, and 0 new DRC violations. The final column shows each board's peak 4-pass trailing marginal cost (`window_exp / max(1, window_cleared)`), highlighting the order-of-magnitude separation between `video` and every other demo.

| board | KiCad routed | passes | total exp (`= pc/0015`) | neg exp | vias | new DRC | pass-1 exp/net | peak W=4 eff exp/cleared |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | 2 | 51,955 | 51,955 | 0 | 0 | 3,365 | - |
| `complex_hierarchy` | 112/112 | 6 | 1,022,729 | 964,409 | 0 | 0 | 4,457 | 0.03M |
| `multichannel_mixer-unrouted` | 160/160 | 5 | 3,183,005 | 2,592,899 | 41 | 0 | 6,480 | 0.06M |
| `StickHub` | 224/226 | 15 | 3,252,462 | 2,376,147 | 51 | 0 | 6,319 | 0.23M |
| `pic_programmer` | 125/125 | 19 | 6,497,388 | 6,081,474 | 5 | 0 | 14,104 | 0.82M |
| `interf_u` | 197/200 | 14 | 28,295,293 | 13,028,955 | 88 | 0 | 8,039 | 3.61M |
| `kit-dev-coldfire-xilinx_5213` | 530/534 | 23 | 116,027,594 | 91,432,287 | 287 | 0 | 27,369 | 10.15M |
| `video` | 1424/1458 | 38 | 1,162,163,375 | 913,937,936 | 935 | 0 | 54,034 | 83.21M |
| **All 8 demos** | **2792/2835** | — | **1,320,493,801** | **1,030,466,062** | **1407** | **0** | — | — |

Decision 32's working expansion ceiling is **+25% over `pc/0003`** (`982,727,155` × 1.25 = **`1,228,408,944`** across the 8 demos). Current `main` (`pc/0015`) sits at **`1,320,493,801`** (**+34.4%** vs `pc/0003`), above that ceiling solely because of `video`'s 24-pass negotiation tail.

## Why `--stall-iterations 6` misses `video`'s negotiation tail

In `src/router_negotiate.cpp` (`GridRouter::negotiate`, lines 1191–1198), negotiation stops early only when `conflict_nets` fails to set a strict new minimum (`next.size() < best_conflicts`) for `stall_iterations` (6) consecutive passes. After `#112` aligned the forward and reverse conflict checks, `video` keeps nudging `best_conflicts` down by 1–4 nets every few passes (`151 -> 148 -> 142 -> 140 -> 139 -> 137 -> 136 -> 135 -> 131`). Each single-net dip resets `since_best = 0`, stretching negotiation from 15 passes to **38 passes**:

- **Passes 1–14** (`411.26M` neg exp): rapid convergence — conflict nets drop from `344` to `151` (`-193`), and conflict vertices fall 37× from `196,187` to `5,248`.
- **Passes 15–38** (`502.67M` neg exp, 24 tail passes): `104` nets remain in conflict on **every single one** of the 24 tail passes (`115` in at least 22 of 24). Total conflict vertices hit their minimum at pass 30 (`3,920`) and then **climb back up** to `4,964` at pass 38. Meanwhile, `second chance`'s shared post-negotiation work pool (`max(65M, 10% of neg_exp)`) grows alongside negotiation expansions (`75.50M` at `K=25` -> `110.36M` at `K=38`) and still exhausts before `repair` searches a single net (`repair = 0` expansions across every checkpoint).
- Comparing KiCad's `unconnected_nets` across checkpoints confirms symmetric churn rather than monotone cleanup: between `K=15` and `K=38`, passes 16–38 close 28 connections while opening 19 previously routed ones (net `+9`); between `K=16` and `K=38`, passes 17–38 close 22 while opening 20 (net `+2`, `1422 -> 1424`); between `K=25` and `K=38`, passes 26–38 close 20 and open 20 (net **`0`**, `1424 -> 1424`) for `324.0M` extra expansions and `+68` vias; and between `K=28` and `K=38`, passes 29–38 close 14 while opening 18 (net **`-4`**, `1428 -> 1424`) for `256.9M` extra expansions and `+75` vias.

## `video`: pass-by-pass curve and KiCad-scored checkpoints

### All 20 KiCad 10.0.8 DRC-scored pass-cap checkpoints (`--max-iterations K`)

Every checkpoint has **0 new KiCad 10.0.8 DRC violations**. Post-negotiation phases (`endgame`, `second chance`, `cleanup`, etc.) are listed explicitly so Step M5 can weight each phase by its measured `ns/expansion`.

| cap K | KiCad routed (Δ vs 38) | total exp | saved vs 38 (%) | neg exp | endgame | 2nd chance | cleanup | exp / traded conn | vias (Δ) | new DRC |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 10 | 1410/1458 (-14) | 578.93M | 583.24M (50.2%) | 311.04M | 102.15M | 97.64M | 61.91M | 41.66M | 855 (-80) | 0 |
| 11 | 1416/1458 (-8) | 545.35M | 616.82M (53.1%) | 337.54M | 77.60M | 79.18M | 44.75M | 77.10M | 856 (-79) | 0 |
| 12 | 1416/1458 (-8) | 553.29M | 608.87M (52.4%) | 362.67M | 54.14M | 80.90M | 48.81M | 76.11M | 886 (-49) | 0 |
| 13 | 1416/1458 (-8) | 600.03M | 562.13M (48.4%) | 387.14M | 67.18M | 82.72M | 56.79M | 70.27M | 851 (-84) | 0 |
| 14 | 1420/1458 (-4) | 646.98M | 515.18M (44.3%) | 411.26M | 74.69M | 100.25M | 54.09M | 128.79M | 911 (-24) | 0 |
| 15 | 1415/1458 (-9) | 645.85M | 516.31M (44.4%) | 435.41M | 67.49M | 93.43M | 43.11M | 57.37M | 833 (-102) | 0 |
| 16 | 1422/1458 (-2) | 674.14M | 488.03M (42.0%) | 458.77M | 60.60M | 87.24M | 60.59M | 244.01M | 924 (-11) | 0 |
| 17 | 1419/1458 (-5) | 661.56M | 500.60M (43.1%) | 481.29M | 47.46M | 77.21M | 49.19M | 100.12M | 884 (-51) | 0 |
| 18 | 1420/1458 (-4) | 677.28M | 484.88M (41.7%) | 504.06M | 39.42M | 81.79M | 45.29M | 121.22M | 866 (-69) | 0 |
| 20 | 1419/1458 (-5) | 736.18M | 425.98M (36.7%) | 548.91M | 56.86M | 79.05M | 44.90M | 85.20M | 885 (-50) | 0 |
| 22 | 1422/1458 (-2) | 805.71M | 356.45M (30.7%) | 591.65M | 45.62M | 87.68M | 74.20M | 178.23M | 921 (-14) | 0 |
| 23 | 1423/1458 (-1) | 847.86M | 314.30M (27.0%) | 612.17M | 74.92M | 82.49M | 71.84M | 314.30M | 936 (+1) | 0 |
| 25 | 1424/1458 (+0) | 838.17M | 323.99M (27.9%) | 653.83M | 60.01M | 75.50M | 42.20M | - | 867 (-68) | 0 |
| 26 | 1421/1458 (-3) | 890.04M | 272.12M (23.4%) | 675.91M | 76.03M | 82.20M | 49.48M | 90.71M | 845 (-90) | 0 |
| 28 | 1428/1458 (+4) | 905.28M | 256.88M (22.1%) | 718.20M | 43.54M | 82.89M | 54.04M | - | 860 (-75) | 0 |
| 29 | 1428/1458 (+4) | 962.42M | 199.74M (17.2%) | 738.71M | 59.16M | 97.78M | 59.79M | - | 882 (-53) | 0 |
| 30 | 1425/1458 (+1) | 980.46M | 181.71M (15.6%) | 759.12M | 64.34M | 93.31M | 57.14M | - | 854 (-81) | 0 |
| 31 | 1421/1458 (-3) | 1026.36M | 135.81M (11.7%) | 779.05M | 76.18M | 93.38M | 71.55M | 45.27M | 848 (-87) | 0 |
| 34 | 1430/1458 (+6) | 1087.00M | 75.16M (6.5%) | 838.76M | 53.53M | 107.79M | 80.27M | - | 883 (-52) | 0 |
| 38 | 1424/1458 (+0) | 1162.16M | 0.00M (0.0%) | 913.94M | 59.68M | 110.36M | 71.22M | - | 935 (+0) | 0 |

Key observations on `video`'s pass-cap curve:

- **Early knee (`K=10 -> K=11..12`):** Stopping at `K=10` dumps `163` conflicting nets into `endgame` (`102.15M`), making `K=10` (`578.93M`) *more* expensive than `K=11` (`545.35M`) and `K=12` (`553.29M`) while routing 6 fewer connections (`1410` vs `1416`).
- **Pass 14 (`K=14`):** `1420/1458` (`-4` vs `1424`) at `646.98M` (`-515.18M`, `-44.3%`; **`128.79M`** per traded connection), with `911` vias (`-24`).
- **Pass 15 (`K=15`):** `1415/1458` (`-9` vs `1424`, still `+68` over `pc/0014`'s `1347`) at `645.85M` (`-516.31M`, `-44.4%` vs `pc/0015`, and `74.66M` *below* pre-#112 `pc/0014`), with `833` vias (`-102`).
- **Pass 16 (`K=16`, hit by `yield_w4_m20M_p10`):** `1422/1458` (**`-2`** vs `1424`, `+75` over `pc/0014`) at `674.14M` (`-488.03M`, `-42.0%`; **`244.01M`** per traded connection), with `924` vias (`-11`) and **all 7 other demos 100% untouched**.
- **Pass 17 (`K=17`, hit by `yield_w4_m25M_p10` and `yield_w4_m30M_p10`):** `1419/1458` (`-5` vs `1424`) at `661.56M` (`-500.60M`, `-43.1%`; **`100.12M`** per traded connection), with `884` vias (`-51`), **all 7 other demos and all 21 KRT boards untouched**.
- **Pass 25 (`K=25`, hit by `yield_w4_m40M_p10` — zero-loss Pareto point):** `1424/1458` (**`+0`** vs `1424`) at `838.17M` (`-323.99M`, `-27.9%`), with `867` vias (**`-68`**), all-8 total `996.50M` (`+1.4%` vs `pc/0003`, well inside Decision 32's `+25%` ceiling), and **all 7 other demos + all 21 KRT boards untouched**.
- **Passes 28, 29, 30, and 34 (`K=29` hit by `yield_w5_m40M..50M_p10`, `K=30` hit by `yield_w4_m50M..80M_p10` — all strictly Pareto-dominate baseline `K=38`):** `K=28` routes **`1428/1458`** (**`+4`** vs `1424`) at `905.28M` (`-256.88M`, `860` vias / `-75`), `K=29` routes **`1428/1458`** (**`+4`** vs `1424`) at `962.42M` (`-199.74M`, `882` vias / `-53`, with all 7 other demos and all 21 KRT boards untouched), `K=30` routes **`1425/1458`** (**`+1`** vs `1424`) at `980.46M` (`-181.71M`, `854` vias / `-81`), and `K=34` peaks at **`1430/1458`** (**`+6`** vs `1424`) at `1087.00M` (`-75.16M`, `883` vias / `-52`). Passes 26–38 are strictly dominated churn.

### `video`: pass-by-pass trace (trailing window `W = 4`)

| pass | nets | pass exp | cum neg exp | conflicts | conf verts | best | Δbest | W=4 exp | W=4 clr | W=4 eff exp/clr | KiCad routed | total exp |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 371 | 20.05M | 20.05M | 344 | 196,187 | 344 | 0 | - | - | - |  |  |
| 2 | 344 | 41.90M | 61.95M | 297 | 27,100 | 297 | 47 | - | - | - |  |  |
| 3 | 297 | 38.75M | 100.70M | 256 | 16,012 | 256 | 41 | - | - | - |  |  |
| 4 | 256 | 34.25M | 134.95M | 222 | 12,272 | 222 | 34 | - | - | - |  |  |
| 5 | 222 | 32.44M | 167.39M | 205 | 10,090 | 205 | 17 | 147.34M | 139 | 1.06M |  |  |
| 6 | 205 | 30.61M | 198.00M | 184 | 8,062 | 184 | 21 | 136.05M | 113 | 1.20M |  |  |
| 7 | 184 | 28.70M | 226.70M | 176 | 7,180 | 176 | 8 | 126.00M | 80 | 1.58M |  |  |
| 8 | 176 | 29.11M | 255.80M | 165 | 6,782 | 165 | 11 | 120.86M | 57 | 2.12M |  |  |
| 9 | 165 | 27.51M | 283.31M | 161 | 6,061 | 161 | 4 | 115.92M | 44 | 2.63M |  |  |
| 10 | 161 | 27.73M | 311.04M | 163 | 5,864 | 161 | 0 | 113.04M | 23 | 4.91M | 1410/1458 | 578.93M |
| 11 | 163 | 26.50M | 337.54M | 156 | 5,568 | 156 | 5 | 110.84M | 20 | 5.54M | 1416/1458 | 545.35M |
| 12 | 156 | 25.13M | 362.67M | 152 | 5,400 | 152 | 4 | 106.86M | 13 | 8.22M | 1416/1458 | 553.29M |
| 13 | 152 | 24.47M | 387.14M | 151 | 5,329 | 151 | 1 | 103.83M | 10 | 10.38M | 1416/1458 | 600.03M |
| 14 | 151 | 24.12M | 411.26M | 153 | 5,248 | 151 | 0 | 100.23M | 10 | 10.02M | 1420/1458 | 646.98M |
| 15 | 153 | 24.14M | 435.41M | 153 | 5,036 | 151 | 0 | 97.87M | 5 | 19.57M | 1415/1458 | 645.85M |
| 16 | 153 | 23.37M | 458.77M | 148 | 4,684 | 148 | 3 | 96.11M | 4 | 24.03M | 1422/1458 | 674.14M |
| 17 | 148 | 22.52M | 481.29M | 148 | 4,534 | 148 | 0 | 94.15M | 3 | 31.38M | 1419/1458 | 661.56M |
| 18 | 148 | 22.76M | 504.06M | 142 | 4,380 | 142 | 6 | 92.79M | 9 | 10.31M | 1420/1458 | 677.28M |
| 19 | 142 | 22.21M | 526.26M | 148 | 4,398 | 142 | 0 | 90.86M | 9 | 10.10M |  |  |
| 20 | 148 | 22.64M | 548.91M | 140 | 4,368 | 140 | 2 | 90.13M | 8 | 11.27M | 1419/1458 | 736.18M |
| 21 | 140 | 21.39M | 570.29M | 139 | 4,106 | 139 | 1 | 89.00M | 9 | 9.89M |  |  |
| 22 | 139 | 21.35M | 591.65M | 141 | 4,087 | 139 | 0 | 87.59M | 3 | 29.20M | 1422/1458 | 805.71M |
| 23 | 141 | 20.52M | 612.17M | 141 | 3,970 | 139 | 0 | 85.90M | 3 | 28.63M | 1423/1458 | 847.86M |
| 24 | 141 | 20.53M | 632.70M | 137 | 3,955 | 137 | 2 | 83.79M | 3 | 27.93M |  |  |
| 25 | 137 | 21.14M | 653.83M | 141 | 4,079 | 137 | 0 | 83.54M | 2 | 41.77M | 1424/1458 | 838.17M |
| 26 | 141 | 22.08M | 675.91M | 136 | 3,954 | 136 | 1 | 84.26M | 3 | 28.09M | 1421/1458 | 890.04M |
| 27 | 136 | 21.54M | 697.45M | 135 | 4,126 | 135 | 1 | 85.28M | 4 | 21.32M |  |  |
| 28 | 135 | 20.75M | 718.20M | 135 | 3,922 | 135 | 0 | 85.50M | 2 | 42.75M | 1428/1458 | 905.28M |
| 29 | 135 | 20.51M | 738.71M | 137 | 3,789 | 135 | 0 | 84.87M | 2 | 42.44M | 1428/1458 | 962.42M |
| 30 | 137 | 20.42M | 759.12M | 140 | 3,920 | 135 | 0 | 83.21M | 1 | 83.21M | 1425/1458 | 980.46M |
| 31 | 140 | 19.92M | 779.05M | 136 | 3,982 | 135 | 0 | 81.60M | 0 | 81.60M | 1421/1458 | 1026.36M |
| 32 | 136 | 20.37M | 799.42M | 131 | 4,032 | 131 | 4 | 81.22M | 4 | 20.31M |  |  |
| 33 | 131 | 18.43M | 817.85M | 132 | 4,556 | 131 | 0 | 79.14M | 4 | 19.79M |  |  |
| 34 | 132 | 20.91M | 838.76M | 132 | 4,393 | 131 | 0 | 79.64M | 4 | 19.91M | 1430/1458 | 1087.00M |
| 35 | 132 | 18.22M | 856.98M | 132 | 4,391 | 131 | 0 | 77.93M | 4 | 19.48M |  |  |
| 36 | 132 | 18.27M | 875.25M | 132 | 4,729 | 131 | 0 | 75.83M | 0 | 75.83M |  |  |
| 37 | 132 | 19.40M | 894.65M | 136 | 4,829 | 131 | 0 | 76.80M | 0 | 76.80M |  |  |
| 38 | 136 | 19.29M | 913.94M | 134 | 4,964 | 131 | 0 | 75.18M | 0 | 75.18M | 1424/1458 | 1162.16M |

## `kit-dev-coldfire-xilinx_5213`: pass-by-pass curve and KiCad-scored checkpoints

Coldfire runs `23` passes on `main` (`91.43M` negotiation exp, `116.03M` total exp, `530/534`, `287` vias). Its 4-pass trailing marginal cost never exceeds **`10.15M`** (briefly at pass 15, just before passes 16–17 drop conflicts `23 -> 15`). Every checkpoint across `K = 6..23` has **0 new KiCad 10.0.8 DRC violations**:

| cap K | KiCad routed (Δ vs 23) | total exp | saved vs 23 (%) | neg exp | endgame | 2nd chance | repair | cleanup | vias (Δ) | new DRC |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 6 | 529/534 (-1) | 117.99M | -1.96M (-1.7%) | 48.66M | 2.29M | 9.18M | 42.78M | 10.58M | 280 (-7) | 0 |
| 8 | 532/534 (+2) | 97.25M | 18.78M (16.2%) | 55.23M | 2.49M | 4.41M | 20.07M | 11.70M | 278 (-9) | 0 |
| 10 | 529/534 (-1) | 96.65M | 19.38M (16.7%) | 61.14M | 1.07M | 4.77M | 14.84M | 10.60M | 283 (-4) | 0 |
| 12 | 531/534 (+1) | 102.95M | 13.08M (11.3%) | 65.73M | 1.26M | 6.86M | 10.59M | 14.16M | 282 (-5) | 0 |
| 14 | 531/534 (+1) | 104.09M | 11.94M (10.3%) | 71.25M | 2.03M | 4.89M | 9.36M | 12.39M | 286 (-1) | 0 |
| 15 | 531/534 (+1) | 114.38M | 1.65M (1.4%) | 73.56M | 2.71M | 6.88M | 13.51M | 15.06M | 292 (+5) | 0 |
| 16 | 533/534 (+3) | 120.86M | -4.84M (-4.2%) | 76.44M | 2.55M | 5.65M | 11.86M | 15.11M | 287 (+0) | 0 |
| 17 | 531/534 (+1) | 107.03M | 8.99M (7.8%) | 78.74M | 1.49M | 4.16M | 5.06M | 14.12M | 276 (-11) | 0 |
| 18 | 533/534 (+3) | 102.52M | 13.51M (11.6%) | 80.61M | 2.92M | 3.01M | 3.03M | 10.87M | 289 (+2) | 0 |
| 20 | 530/534 (+0) | 110.35M | 5.67M (4.9%) | 84.96M | 2.34M | 2.60M | 3.31M | 13.83M | 287 (+0) | 0 |
| 22 | 530/534 (+0) | 116.25M | -0.22M (-0.2%) | 89.16M | 2.09M | 2.60M | 4.14M | 15.10M | 277 (-10) | 0 |
| 23 | 530/534 (+0) | 116.03M | 0.00M (0.0%) | 91.43M | 1.78M | 1.67M | 3.91M | 13.50M | 287 (+0) | 0 |

Key observations on `coldfire`:

- **Too-early cutoff backfires (`K=6`):** Stopping at pass 6 leaves 40 conflicting nets for `repair` (`42.78M` expansions), pushing total work to `117.99M` — higher than running all 23 passes (`116.03M`) while losing one connection (`529/534`).
- **Mid-tail variance (`K=12..18`):** Because `repair` has room to run on `coldfire`, stopping between passes 12 and 18 actually routes **531 to 533 / 534** (`+1` to `+3` over baseline's `530/534`) for less work (`102.5M`–`114.4M`, except `K=16` at `120.9M`).
- **Zero collateral impact for `M >= 12M`:** Any marginal-yield threshold `M >= 12M` (with `W = 4`) leaves `coldfire` and all six smaller demos **100% untouched (byte-identical)**.

### `kit-dev-coldfire-xilinx_5213`: pass-by-pass trace (trailing window `W = 4`)

| pass | nets | pass exp | cum neg exp | conflicts | conf verts | best | Δbest | W=4 exp | W=4 clr | W=4 eff exp/clr | KiCad routed | total exp |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 209 | 5.72M | 5.72M | 177 | 37,856 | 177 | 0 | - | - | - |  |  |
| 2 | 177 | 12.06M | 17.78M | 111 | 5,326 | 111 | 66 | - | - | - |  |  |
| 3 | 111 | 10.22M | 27.99M | 95 | 2,619 | 95 | 16 | - | - | - |  |  |
| 4 | 95 | 8.54M | 36.53M | 79 | 1,451 | 79 | 16 | - | - | - |  |  |
| 5 | 79 | 7.05M | 43.58M | 57 | 844 | 57 | 22 | 37.86M | 120 | 0.32M |  |  |
| 6 | 57 | 5.08M | 48.66M | 40 | 481 | 40 | 17 | 30.88M | 71 | 0.43M | 529/534 | 117.99M |
| 7 | 40 | 3.38M | 52.04M | 36 | 383 | 36 | 4 | 24.05M | 59 | 0.41M |  |  |
| 8 | 36 | 3.19M | 55.23M | 38 | 408 | 36 | 0 | 18.70M | 43 | 0.43M | 532/534 | 97.25M |
| 9 | 38 | 3.24M | 58.48M | 31 | 397 | 31 | 5 | 14.90M | 26 | 0.57M |  |  |
| 10 | 31 | 2.66M | 61.14M | 25 | 284 | 25 | 6 | 12.48M | 15 | 0.83M | 529/534 | 96.65M |
| 11 | 25 | 2.27M | 63.41M | 24 | 284 | 24 | 1 | 11.36M | 12 | 0.95M |  |  |
| 12 | 24 | 2.32M | 65.73M | 29 | 264 | 24 | 0 | 10.50M | 12 | 0.87M | 531/534 | 102.95M |
| 13 | 29 | 2.91M | 68.64M | 27 | 237 | 24 | 0 | 10.16M | 7 | 1.45M |  |  |
| 14 | 27 | 2.61M | 71.25M | 23 | 207 | 23 | 1 | 10.11M | 2 | 5.05M | 531/534 | 104.09M |
| 15 | 23 | 2.32M | 73.56M | 29 | 246 | 23 | 0 | 10.15M | 1 | 10.15M | 531/534 | 114.38M |
| 16 | 29 | 2.88M | 76.44M | 21 | 213 | 21 | 2 | 10.71M | 3 | 3.57M | 533/534 | 120.86M |
| 17 | 21 | 2.30M | 78.74M | 15 | 149 | 15 | 6 | 10.10M | 9 | 1.12M | 531/534 | 107.03M |
| 18 | 15 | 1.87M | 80.61M | 16 | 154 | 15 | 0 | 9.37M | 8 | 1.17M | 533/534 | 102.52M |
| 19 | 16 | 2.06M | 82.67M | 19 | 166 | 15 | 0 | 9.11M | 8 | 1.14M |  |  |
| 20 | 19 | 2.29M | 84.96M | 16 | 135 | 15 | 0 | 8.52M | 6 | 1.42M | 530/534 | 110.35M |
| 21 | 16 | 2.08M | 87.04M | 18 | 153 | 15 | 0 | 8.30M | 0 | 8.30M |  |  |
| 22 | 18 | 2.13M | 89.16M | 17 | 131 | 15 | 0 | 8.55M | 0 | 8.55M | 530/534 | 116.25M |
| 23 | 17 | 2.27M | 91.43M | 18 | 144 | 15 | 0 | 8.76M | 0 | 8.76M | 530/534 | 116.03M |

## Deterministic marginal-yield stop rule & Decision-32 pricing menu

### Recommended stop-rule form (`window_exp_per_cleared`)

At the end of negotiation pass `iter + 1` (0-indexed `iter` in `src/router_negotiate.cpp`), after computing `expansions` across `ctx_` and updating `best_conflicts` (keeping the existing `next.empty()` and `since_best >= opt_.stall_iterations` exits intact):

```cpp
// Before the negotiation loop:
//   const long long neg_start_exp = total_expansions();
//   std::vector<long long> cum_neg_exp;
//   std::vector<std::size_t> best_history;
// After updating best_conflicts and checking since_best >= opt_.stall_iterations:
cum_neg_exp.push_back(expansions - neg_start_exp);
best_history.push_back(best_conflicts);
// Exact integer predicate (zero floating-point rounding, deterministic across OS/compiler/threads).
// Parameters: window W (recommended 4), max_exp_per_cleared M, min_pass P_min (recommended 10).
if (iter + 1 >= P_min && iter >= W && !next.empty()) {
    const long long window_exp = cum_neg_exp[iter] - cum_neg_exp[iter - W];
    const std::size_t window_cleared = best_history[iter - W] - best_conflicts;
    const long long denom = static_cast<long long>(std::max<std::size_t>(1, window_cleared));
    if (window_exp >= M && window_exp > M * denom) {
        note(res, "negotiation stopped after " + std::to_string(iter + 1) + " passes on marginal yield");
        ++iter;
        break;
    }
}
```

Why this form works cleanly:

1. **Pure stop rule:** Passes `1..K` execute the exact same searches, batches, and stamps as `main`.
2. **Exact integer arithmetic:** No division, no floating-point drift, 100% deterministic across compilers, platforms, and thread counts.
3. **Built-in small-board immunity:** Because `max(1, window_cleared) >= 1`, `window_exp > M * denom` can **never** fire on any board whose `W`-pass work is at most `M`. All six smaller demos peak at `<= 3.61M` over `W = 4` (`ecc83-pp`, `complex_hierarchy`, `multichannel_mixer` converge cleanly; `StickHub` peaks at `0.23M`, `pic_programmer` at `0.82M`, `interf_u` at `3.61M`), and `coldfire` peaks at `10.15M`.
4. **Why `W = 4` over `W = 3`:** With `W = 3`, a single 3-pass flat spot (`passes 13..15` on `video`, `window_cleared = 0`, `w_exp = 72.7M`) collapses every `M` from `15M` to `60M` onto the same cliff at pass 15. `W = 4` (still shorter than `stall_iterations = 6`) smooths 2–3 pass pauses and provides a clean monotone ladder across `video`'s tail (`K = 15, 16, 17, 25, 30, 38`).

### Decision-32 pricing menu (all 8 demos, 100% KiCad 10.0.8 DRC-verified)

Every row below is a distinct verified operating point from `stop_rule_sweep.json` (`53` candidate rules simulated across all 8 demos; every triggered checkpoint verified through KiCad 10.0.8 with **0 new DRC violations**). Equivalent rules that stop every demo at the exact same pass are collapsed to one representative row (full mapping in `stop_rule_sweep.json`).

| representative rule | triggered boards (`@pass`) | `video` routed (Δ) | `video` total exp (Δ) | `coldfire` routed (Δ) | all 8 routed | all 8 exp (vs `pc/0003`) | exp / traded conn | Δvias | untouched demos | new DRC |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `yield_w3_m8M_p10` | `video@11` | 1416/1458 (-8) | 545.35M (-616.82M) | 530/534 (+0) | 2784/2835 | 703.68M (-28.4% <=25%) | 77.10M | -79 | 7/8 | 0 |
| `yield_w4_m8M_p10` | `kit-dev-coldfire-xilinx_5213@15`, `video@12` | 1416/1458 (-8) | 553.29M (-608.87M) | 531/534 (+1) | 2785/2835 | 709.97M (-27.8% <=25%) | 87.22M | -44 | 6/8 | 0 |
| `yield_w4_m10M_p10` | `kit-dev-coldfire-xilinx_5213@15`, `video@13` | 1416/1458 (-8) | 600.03M (-562.13M) | 531/534 (+1) | 2785/2835 | 756.72M (-23.0% <=25%) | 80.54M | -79 | 6/8 | 0 |
| `yield_w5_m8M_p10` | `kit-dev-coldfire-xilinx_5213@22`, `video@13` | 1416/1458 (-8) | 600.03M (-562.13M) | 530/534 (+0) | 2784/2835 | 758.59M (-22.8% <=25%) | 70.24M | -94 | 6/8 | 0 |
| `cap_15` | `pic_programmer@15`, `kit-dev-coldfire-xilinx_5213@15`, `video@15` | 1415/1458 (-9) | 645.85M (-516.31M) | 531/534 (+1) | 2784/2835 | 801.88M (-18.4% <=25%) | 64.83M | -97 | 5/8 | 0 |
| `norm_w4_k200_floor10M` | `kit-dev-coldfire-xilinx_5213@15`, `video@15` | 1415/1458 (-9) | 645.85M (-516.31M) | 531/534 (+1) | 2784/2835 | 802.54M (-18.3% <=25%) | 64.74M | -97 | 6/8 | 0 |
| `yield_w4_m12M_p10` | `video@15` | 1415/1458 (-9) | 645.85M (-516.31M) | 530/534 (+0) | 2783/2835 | 804.19M (-18.2% <=25%) | 57.37M | -102 | 7/8 | 0 |
| `yield_w3_m10M_p10` | `video@14` | 1420/1458 (-4) | 646.98M (-515.18M) | 530/534 (+0) | 2788/2835 | 805.31M (-18.1% <=25%) | 128.79M | -24 | 7/8 | 0 |
| `yield_w5_m10M_p10` | `kit-dev-coldfire-xilinx_5213@22`, `video@14` | 1420/1458 (-4) | 646.98M (-515.18M) | 530/534 (+0) | 2788/2835 | 805.53M (-18.0% <=25%) | 128.74M | -34 | 6/8 | 0 |
| `yield_w4_m25M_p10` | `video@17` | 1419/1458 (-5) | 661.56M (-500.60M) | 530/534 (+0) | 2787/2835 | 819.89M (-16.6% <=25%) | 100.12M | -51 | 7/8 | 0 |
| `cap_18` | `pic_programmer@18`, `kit-dev-coldfire-xilinx_5213@18`, `video@18` | 1420/1458 (-4) | 677.28M (-484.88M) | 533/534 (+3) | 2791/2835 | 821.94M (-16.4% <=25%) | 498.55M | -67 | 5/8 | 0 |
| `yield_w4_m20M_p10` | `video@16` | 1422/1458 (-2) | 674.14M (-488.03M) | 530/534 (+0) | 2790/2835 | 832.47M (-15.3% <=25%) | 244.01M | -11 | 7/8 | 0 |
| `cap_20` | `kit-dev-coldfire-xilinx_5213@20`, `video@20` | 1419/1458 (-5) | 736.18M (-425.98M) | 530/534 (+0) | 2787/2835 | 888.84M (-9.6% <=25%) | 86.33M | -50 | 6/8 | 0 |
| `cap_22` | `kit-dev-coldfire-xilinx_5213@22`, `video@22` | 1422/1458 (-2) | 805.71M (-356.45M) | 530/534 (+0) | 2790/2835 | 964.26M (-1.9% <=25%) | 178.12M | -24 | 6/8 | 0 |
| `yield_w4_m40M_p10` | `video@25` | 1424/1458 (+0) | 838.17M (-323.99M) | 530/534 (+0) | 2792/2835 | 996.50M (+1.4% <=25%) | - | -68 | 7/8 | 0 |
| `yield_w5_m30M_p10` | `video@23` | 1423/1458 (-1) | 847.86M (-314.30M) | 530/534 (+0) | 2791/2835 | 1006.19M (+2.4% <=25%) | 314.30M | +1 | 7/8 | 0 |
| `stall_drop8_s6_floor10M` | `video@26` | 1421/1458 (-3) | 890.04M (-272.12M) | 530/534 (+0) | 2789/2835 | 1048.37M (+6.7% <=25%) | 90.71M | -90 | 7/8 | 0 |
| `yield_w5_m40M_p10` | `video@29` | 1428/1458 (+4) | 962.42M (-199.74M) | 530/534 (+0) | 2796/2835 | 1120.75M (+14.0% <=25%) | - | -53 | 7/8 | 0 |
| `yield_w4_m50M_p10` | `video@30` | 1425/1458 (+1) | 980.46M (-181.71M) | 530/534 (+0) | 2793/2835 | 1138.79M (+15.9% <=25%) | - | -81 | 7/8 | 0 |
| `stall_drop5_s6_floor10M` | `kit-dev-coldfire-xilinx_5213@16`, `video@30` | 1425/1458 (+1) | 980.46M (-181.71M) | 533/534 (+3) | 2796/2835 | 1143.62M (+16.4% <=25%) | - | -81 | 6/8 | 0 |
| `yield_w5_m60M_p10` | `video@31` | 1421/1458 (-3) | 1026.36M (-135.81M) | 530/534 (+0) | 2789/2835 | 1184.69M (+20.6% <=25%) | 45.27M | -87 | 7/8 | 0 |
| `baseline_default` | none (baseline) | 1424/1458 (+0) | 1162.16M (0.00M) | 530/534 (+0) | 2792/2835 | 1320.49M (+34.4% >25%) | - | +0 | 8/8 | 0 |

### Curated `W = 4` marginal-yield ladder (all 7 other demos 100% byte-identical for `M >= 12M`)

| threshold `M` (`W=4, P_min=10`) | `video` stop pass | `video` routed (Δ) | `video` exp saved (%) | all 8 exp (vs `pc/0003`) | marginal price (exp / traded conn) | `video` Δvias | KRT screen (`krt-boards/0008`)* |
|---|---:|---:|---:|---:|---:|---:|---|
| `12M` / cleared net | 15 | 1415/1458 (-9) | 516.31M (44.4%) | 804.19M (-18.2%) | 57.37M | -102 | 6 boards (`glasgow@19`, `orangecrab@12`, 4× `fb_t2q`) |
| `15M` / cleared net | 15 | 1415/1458 (-9) | 516.31M (44.4%) | 804.19M (-18.2%) | 57.37M | -102 | 6 boards (`glasgow@19`, `orangecrab@12`, 4× `fb_t2q`) |
| `20M` / cleared net | 16 | 1422/1458 (-2) | 488.03M (42.0%) | 832.47M (-15.3%) | 244.01M | -11 | 2 boards (`glasgow@19` -113M neg, `orangecrab@12` -11M neg) |
| `25M` / cleared net | 17 | 1419/1458 (-5) | 500.60M (43.1%) | 819.89M (-16.6%) | 100.12M | -51 | 0/21 (all 21 KRT boards untouched) |
| `30M` / cleared net | 17 | 1419/1458 (-5) | 500.60M (43.1%) | 819.89M (-16.6%) | 100.12M | -51 | 0/21 (all 21 KRT boards untouched) |
| `40M` / cleared net | 25 | 1424/1458 (+0) | 323.99M (27.9%) | 996.50M (+1.4%) | - | -68 | 0/21 (all 21 KRT boards untouched) |
| `50M` / cleared net | 30 | 1425/1458 (+1) | 181.71M (15.6%) | 1138.79M (+15.9%) | - | -81 | 0/21 (all 21 KRT boards untouched) |
| `100M` / cleared net | 38 | 1424/1458 (+0) | 0.00M (0.0%) | 1320.49M (+34.4%) | - | +0 | 0/21 (baseline) |

*Offline simulation against `bench/history/krt-boards/0008` (whose condensed history omits final-pass `conflict_nets`, so passes `1..P-1` are exact; Step S12 runs live KiCad 10.0.8 verification across all 21 KRT boards once Lee picks a threshold).

## Scaling to larger boards and other rule families

- **Absolute `M` (`window_exp_per_cleared`) vs board-normalized `K * (pass1_exp / pass1_nets)` (`window_pass1_mult`):** On the 8 demos, both families trace the same `video` operating points (`norm_w4_k400_floor10M` -> `video@16`, `k500` -> `video@17`, `k750` -> `video@25`, `k1000` -> `video@30`). On `krt-boards/0008`, however, `window_pass1_mult` fires aggressively on `fb_t2q_*` even at `K=1500x` (because its uncluttered pass-1 cost is tiny, `10.9k` exp/net) while missing `glasgow_revC`'s 40-pass tail (whose pass-1 cost is `220k` exp/net). Absolute `M` directly prices total work per conflict-net cleared and directly corresponds to PC seconds via Step M5's `ns/expansion`.
- **Larger boards (e.g., 2×–16× tiled `video` in Step S14):** When board area and net count scale by `S`, a healthy pass with `S×` more conflicting nets clears `S×` more nets in `S×` more window expansions, so `window_exp / window_cleared` stays bounded by O(per-net search cost) during active convergence and spikes only when the whole board stalls on a handful of nets. However, if per-net search windows also grow on very large boards (say 4×–16× tiled `video`), a fixed `M` calibrated for `video` (`1,458` connections) could fire earlier than intended. Before locking `M` permanently for multi-thousand-net boards, Step S14 should log `window_effective_exp_per_cleared` on the 2×, 4×, 8×, and 16× tiled `video` boards (without changing default routing first) to confirm whether per-net search growth requires scaling `M` with grid or net-window size.
- **Fixed pass caps (`cap_15`..`cap_25`):** Included in `stop_rule_sweep.json` as references only. Unlike the marginal-yield rule, a fixed pass cap (`cap_15`, `cap_18`, `cap_22`) blindly cuts `pic_programmer` and `coldfire` even while they are cheap (`< 2M/pass`) and would truncate any future board that is still converging rapidly past pass 15.

## Files in this folder

- `curve.json`: machine-readable pass-by-pass curves (`W = 4`) for all 8 demos, all 20 KiCad-scored `video` checkpoints, all 12 KiCad-scored `coldfire` checkpoints, consecutive marginal-yield intervals, and per-phase expansions for Step M5.
- `stop_rule_sweep.json`: full evaluation of all 53 candidate stop rules across all 8 demos plus the collapsed verified Decision-32 pricing menu.
- `README.md`: this report.

## Next steps (waits for Lee & Step M5 -> Step S12)

1. **Step M5** supplies exclusive-slot per-phase `ns/expansion` on current `main`, turning every menu row's phase expansions in `stop_rule_sweep.json` into PC seconds.
2. **Lee (Decision 32)** chooses the marginal-yield threshold `M` (and confirms `W = 4, P_min = 10`, or selects an alternative operating point from the menu above).
3. **Step S12** implements the chosen integer stop rule in `src/router_negotiate.cpp` (~10 lines alongside `since_best >= opt_.stall_iterations`), verifies all 29 boards (8 demos + 21 KRT boards) through KiCad 10.0.8 DRC, records both PC benchmark series, and updates `FULL_BASELINES` and golden hashes.
