# Step S7: `watchy` cutout edge-clearance DRC fix and `--wide-batch` routed-floor recovery (2026-12-14)

Verification and evidence report for **Step S7: Hold every routed floor under `--wide-batch`** (Plan item 64, [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)).

> **Scope note:** This is a functional, KiCad 10.0.8 DRC, routed/via/expansion count, and thread-count determinism (`1t == 8t == 16t`) verification — **not** an exclusive-slot PC wall-clock timing claim. Exclusive-slot interleaved M2 A/B timing on the combined `--wide-batch` + MC2 stack is deferred to Step S8 / MC2 qualification.

Raw sanitized data (zero local paths): [results.json](results.json).

## Executive summary

- **Hard DRC blocker eliminated — `0` new KiCad 10.0.8 DRC violations on all 29/29 boards under `--wide-batch`:**
  - `watchy` `--wide-batch`: **`0` new DRC** (`158/192`, `51` vias), down from **`6`** `copper_edge_clearance` violations in Step S5 (`krt-boards/0012`).
  - `watchy` `--escape-planner`: **`0` new DRC** (`160/192`, `51` vias), down from **`7`** `copper_edge_clearance` violations in Step C7 (`krt-boards/0013`).
  - `watchy` default: **`0` new DRC** (`158/192`, `51` vias).
  - **Root cause:** KiCad exports interior `Edge.Cuts` board holes (such as `watchy`'s two strap cutouts) as solid `signal` keepouts, which `src/dsn_reader.cpp` parses into `Board::cutouts`. However, `build_static_items()` in `src/obstacles.cpp` only emitted `StaticItem::Kind::Edge` items for outer `b.outlines`, never for `b.cutouts`. As a result, tracks and vias routed near a cutout only enforced ordinary keepout clearance (`200 µm`) instead of `edge_clearance_um` (`500 µm` on `watchy`). Emitting every polygon in `b.cutouts` as `StaticItem::Kind::Edge` (`layer = -1`, `net = -1`, `clearance = opt.edge_clearance_um`) enforces board-edge clearance uniformly across grid construction, A* search, pull-tight smoothing, and exact verification.
  - **Default routing impact:** `watchy` is the only board of the 29 with interior `Edge.Cuts` cutouts. Default routing (`--wide-batch` OFF) stays **100% bit-identical** on all `BASELINES` boards, `kit-dev-coldfire-xilinx_5213`, and `test_golden.cpp` (exact expansion, via, and routed match to `pc/0018`, `0` new DRC).
- **Routed-floor recovery under `--wide-batch` (`+33` net connections vs Step S5, `-40.7%` of the deficit closed, `-105` fewer vias than default):**
  - **8 demos:** **`2,792 / 2,835`** (`+12` vs Step S5 `2,780/2,835`, `-6` net vs default `pc/0018` `2,798/2,835`); **`1,276` vias** (`-33` vs default `1,309`, `-9` vs S5 `1,285`). **7 of 8 demos are at or above default routed count:** `StickHub` recovered (`222 -> 224/226`, `0` vs default), `interf_u` holds above default (`198/200`, `+1`), `kit-dev-coldfire-xilinx_5213` improves further (`533/534`, `+2` above default, `+1` vs S5), and `video` recovers **`+10`** (`1,410 -> 1,420/1,458`, `-9` vs default `1,429`, `-26.53%` fewer expansions than default).
  - **21 KRT boards:** **`3,807 / 4,688`** (`+21` vs Step S5 `3,786/4,688`, `-42` net vs default `krt-boards/0011` `3,849/4,688`); **`1,503` vias** (`-72` vs default `1,575`, `-22` vs S5 `1,525`). Major recoveries vs S5: `glasgow_revC` `+10` (`728 -> 738`), `ulx3s` `+8` (`678 -> 686`), `fb_t2q_pairs2` `+6` (`109 -> 115`), `fb_t2q_human` `+1` (`117 -> 118`); `orangecrab_ext_pll` `-4` vs S5 (`521 -> 517`).
  - **All 29 boards:** **`6,599 / 7,523`** (`+33` vs Step S5 `6,566/7,523`, `-48` net vs default `6,647/7,523`), **`2,779` vias** (`-105` vs default `2,884`, `-31` vs S5 `2,810`), **`0` new KiCad 10.0.8 DRC violations on 29/29 boards**.
- **Thread-count determinism (`1t == 8t == 16t` under `--wide-batch`):** **`6/6 PASS`** — exact normalized `.ses` SHA-256, A* expansion, search, and routed count equality across `1`, `8`, and `16` threads on `watchy`, `StickHub`, `interf_u`, `kit-dev-coldfire-xilinx_5213`, `video`, and `glasgow_revC`.

## Root cause of `--wide-batch` routed-floor deficits and changes made

Diagnostic inspection of Step S5's 10 boards below default revealed three distinct bottlenecks specific to `opt_.wide_batch`:

1. **Premature negotiation cap (`src/cli.cpp`, `README.md`):** `--wide-batch` defaulted `--max-iterations` to `14` (vs `40` in sequential mode). On congested boards (`video`, `glasgow_revC`, `ulx3s`, `StickHub`, `kit-dev-coldfire-xilinx_5213`), conflict counts were still falling steeply at iteration 14. Raising the `--wide-batch` default to **`20`** lets Jacobi negotiation converge without inflating total work on `video` (`859.8M` exp = `-26.53%` below default `1,170.2M`).
2. **Stall-tail Jacobi oscillation (`src/router_negotiate.cpp`):** Under `K=4` Jacobi waves, some boards (notably `interf_u`, hitting `36` conflicting nets at pass 10 before drifting to `38..43` over the 6-pass stall tail) end negotiation in a higher-conflict state than an earlier pass. Snapshotting `best_states` at the lowest `(conflict_nets, conflict_vertices)` pass and restoring only nets whose copper changed when `last_conflicts > best_conflicts` preserves the best negotiated separation into `settle_conflicts()` (`interf_u`: `198/200` at `32.0M` expansions vs `195/200` at `57.2M` without restoration).
3. **Unchunked penalised `second_chance` starving parallel rip-up repair (`src/router_endgame.cpp`):** In Step S5, `second_chance` threw all incomplete nets into one full wave for passes `2` and `3` and blindly retried every rejected net up to 4× even when no accepted wave sibling overlapped its candidate box. On `fb_t2q_pairs2`, `orangecrab_ext_pll`, `ulx3s`, and `glasgow_revC`, this burned the entire shared `extra_budget_` inside `second_chance`, leaving `repair` starved at `0.00M` expansions. Filtering `retry` to candidates whose widened box overlaps an accepted sibling's old or new widened box (`accepted_boxes`), and chunking penalised (`pass >= 2`) waves to `kPenalisedWave = 16` per pass (running `pass 2` across chunks before `pass 3`, checking `extra_left()` between chunks, and passing unattempted `denied` nets to `starved_clear_pass` when `first_pass == 2`) unlocks parallel rip-up repair while staying strictly deterministic.

### Approaches tested and rejected (not shipped)

- Dropping `kWideBatchCoPower` at `pass >= 5`, widening to `8` waves at `pass >= 8`, and falling back to disjoint windows at `since_best >= 2`: regressed all 5 screened boards.
- Running `pass 2` and `pass 3` together per chunk in `second_chance`: lost 11 connections vs finishing cheap seeded `pass 2` detours across all chunks before whole-net `pass 3`.
- Spreading top-4 power nets across waves `0..3`: helped `fb_t2q_*`, regressed `orangecrab_ext_pll (-10)`, `coldfire (-5)`, and `interf_u (-3)`.
- Post-Jacobi 2-pass disjoint-window polish tail: regressed `interf_u (-3)`, `coldfire (-1)`, and `fb_t2q_fresh (-1)`.
- Hard-reserving half of `extra_budget_` in `second_chance`: slightly worse on `video`, `ulx3s`, and `glasgow_revC`.

## Environment and build verification

- **Base commit:** `59d8b892df500b74d605586c0c3ef08172ed8a0c` (`origin/main`, including Step MC2 `#190` parallel `layer-change reroute`)
- **Primary compiler:** `AMD clang 24.0.0git` (`-O3 -DNDEBUG -ffp-contract=off -DKR_WERROR=ON`, Ninja Release, built outside the clone) — **0 warnings, 0 errors**
- **MSVC compile check:** `MSVC 19.44.35230.0` (`/W4 /WX`, `-DKR_WERROR=ON`, Ninja Release, built outside the clone) — **0 warnings, 0 errors** (`173/173` targets)
- **KiCad version:** `10.0.8`
- **Unit & regression tests:**
  - Full CTest suite: **`493/493` passed (100%)**, including `test_golden`, `test_parallel_repair`, `test_parallel_via_reduce`, `test_briefs.py`, `test_tools.py`, `check_options.py`, `check_version.py --sources`, and two new Catch2 regression tests:
    - `tests/test_off_board.cpp`: `board cutout enforces copper-to-edge clearance in verifier, router, and pull-tight`
    - `tests/test_endgame_budget.cpp`: `wide_batch second_chance chunks penalised waves, skips non-interfering retries, and stays deterministic`
  - Default routing (`--wide-batch` OFF): exact expansion, via, and routed match to `pc/0018` / `BASELINES` on `ecc83-pp`, `complex_hierarchy`, `pic_programmer`, `StickHub`, `interf_u`, and `kit-dev-coldfire-xilinx_5213`, plus `0` new DRC on `watchy`.

## `watchy` KiCad 10.0.8 DRC verification across all modes

| Mode | Routed (KiCad) | Vias | Expansions | Pre-fix new DRC | Step S7 new DRC |
|---|---:|---:|---:|---:|---:|
| Default (`--wide-batch` OFF) | `158/192` | 51 | 5,139,178 | 0 (`krt-boards/0011`) | **0** |
| `--wide-batch` | `158/192` | 51 | 5,720,440 | 6 (`krt-boards/0012`) | **0** |
| `--escape-planner` | `160/192` | 51 | 4,925,207 | 7 (`krt-boards/0013`) | **0** |

## Thread-count determinism (`1t == 8t == 16t` under `--wide-batch`)

All 6 boards matched identically across `1`, `8`, and `16` threads on normalized `.ses` SHA-256, A* expansions, A* searches, and router routed count:

| Board | Suite | Normalized `.ses` SHA-256 (prefix) | Expansions (`1t = 8t = 16t`) | Searches | Router routed | Verdict |
|---|---|---|---:|---:|---:|---|
| `watchy` | krt | `842a5b01fbbf` | 5,720,440 | 1,411 | 158 | **PASS** |
| `StickHub` | demos | `faf4072bf39b` | 6,616,329 | 3,505 | 224 | **PASS** |
| `interf_u` | demos | `fe4d8c5e8c03` | 31,995,304 | 4,398 | 198 | **PASS** |
| `kit-dev-coldfire-xilinx_5213` | demos | `6bcb5b929058` | 122,358,192 | 13,949 | 533 | **PASS** |
| `video` | demos | `c1dc60ae7b05` | 859,756,527 | 48,836 | 1,420 | **PASS** |
| `glasgow_revC` | krt | `885bdfda3787` | 350,606,501 | 22,309 | 802 | **PASS** |

## Signed routed-floor trade list for Step S8

After Step S7, **`0` new DRC violations** remain across all 29 boards, **18 boards** match default `pc/0018` / `krt-boards/0011` identically, **2 demos** exceed default, and **9 boards** (1 demo, 8 KRT; down from 10 in Step S5) sit below default routed count. The remaining deficits are structural to `K=4` Jacobi stale-snapshot negotiation versus 35–40-iteration sequential routing and are handed to Lee's Step S8 default decision as the signed trade list:

### Remaining boards below default routed floor (9 boards, down from 10 in S5)

| Board | Suite | Connections | Default (`pc/0018` / `krt/0011`) | S5 `--wide-batch` | S7 `--wide-batch` | Δ vs default | Δ vs S5 |
|---|---|---:|---:|---:|---:|---:|---:|
| `video` | demos | 1458 | 1429 | 1410 | **1420** | **-9** | **+10** |
| `orangecrab_ext_pll` | krt | 735 | 533 | 521 | **517** | **-16** | -4 |
| `glasgow_revC` | krt | 811 | 744 | 728 | **738** | **-6** | **+10** |
| `haasoscope_pro_max_test` | krt | 544 | 318 | 312 | **312** | **-6** | 0 |
| `fb_t2q_pairs2` | krt | 139 | 120 | 109 | **115** | **-5** | **+6** |
| `ulx3s` | krt | 827 | 690 | 678 | **686** | **-4** | **+8** |
| `fb_t2q_human` | krt | 139 | 121 | 117 | **118** | **-3** | **+1** |
| `fb_t2q_fresh` | krt | 139 | 121 | 120 | **120** | **-1** | 0 |
| `fb_t2q_pairs` | krt | 139 | 121 | 120 | **120** | **-1** | 0 |

### Boards above default routed floor (2 demos)

| Board | Suite | Connections | Default (`pc/0018`) | S5 `--wide-batch` | S7 `--wide-batch` | Δ vs default | Δ vs S5 |
|---|---|---:|---:|---:|---:|---:|---:|
| `kit-dev-coldfire-xilinx_5213` | demos | 534 | 531 | 532 | **533** | **+2** | **+1** |
| `interf_u` | demos | 200 | 197 | 199 | **198** | **+1** | -1 |

`StickHub` (`224/226`, `+2` vs S5) moved out of the below-default list and matches default `pc/0018` identically.

## Complete 29-board comparison (Step S7 `--wide-batch` vs Step S5 and default `main`)

| Board | Suite | Routed S7 (S5 / def) | Δ vs def | Δ vs S5 | Vias S7 (S5 / def) | Expansions S7 | Δ exp vs def | New DRC (S7 / S5) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | demos | 20/20 (20 / 20) | 0 | 0 | 0 (0 / 0) | 51,955 | +0.00% | **0** / 0 |
| `interf_u` | demos | 198/200 (199 / 197) | **+1** | -1 | 86 (84 / 66) | 31,995,304 | +10.81% | **0** / 0 |
| `pic_programmer` | demos | 125/125 (125 / 125) | 0 | 0 | 4 (0 / 1) | 3,236,096 | -51.57% | **0** / 0 |
| `StickHub` | demos | 224/226 (222 / 224) | **0** | **+2** | 51 (50 / 49) | 6,616,329 | +97.19% | **0** / 0 |
| `multichannel_mixer-unrouted` | demos | 160/160 (40 off) (160 / 160) | 0 | 0 | 38 (38 / 40) | 4,348,976 | +34.13% | **0** / 0 |
| `complex_hierarchy` | demos | 112/112 (112 / 112) | 0 | 0 | 1 (2 / 0) | 1,001,634 | -2.41% | **0** / 0 |
| `kit-dev-coldfire-xilinx_5213` | demos | 533/534 (532 / 531) | **+2** | **+1** | 249 (263 / 251) | 122,358,192 | +2.48% | **0** / 0 |
| `video` | demos | 1420/1458 (1410 / 1429) | -9 | **+10** | 847 (848 / 902) | 859,756,527 | -26.53% | **0** / 0 |
| `cap_chain` | krt | 4/4 (4 / 4) | 0 | 0 | 0 (0 / 0) | 3,252 | +0.00% | **0** / 0 |
| `esp_prog` | krt | 45/46 (45 / 45) | 0 | 0 | 14 (14 / 14) | 880,948 | +0.11% | **0** / 0 |
| `fb_t2q_fresh` | krt | 120/139 (120 / 121) | -1 | 0 | 105 (130 / 118) | 157,357,617 | -7.50% | **0** / 0 |
| `fb_t2q_human` | krt | 118/139 (117 / 121) | -3 | **+1** | 100 (105 / 111) | 133,762,661 | -2.93% | **0** / 0 |
| `fb_t2q_pairs` | krt | 120/139 (120 / 121) | -1 | 0 | 105 (130 / 118) | 157,357,617 | -7.50% | **0** / 0 |
| `fb_t2q_pairs2` | krt | 115/139 (109 / 120) | -5 | **+6** | 100 (86 / 105) | 131,907,268 | -1.39% | **0** / 0 |
| `flat_hierarchy` | krt | 127/127 (127 / 127) | 0 | 0 | 2 (2 / 1) | 5,283,358 | -5.59% | **0** / 0 |
| `glasgow_revC` | krt | 738/811 (728 / 744) | -6 | **+10** | 270 (261 / 275) | 350,606,501 | +11.97% | **0** / 0 |
| `haasoscope_pro_max_test` | krt | 312/544 (312 / 318) | -6 | 0 | 139 (139 / 146) | 581,432,278 | -26.71% | **0** / 0 |
| `lvds_converter_dualclk` | krt | 54/54 (54 / 54) | 0 | 0 | 17 (12 / 12) | 1,547,856 | +0.91% | **0** / 0 |
| `orangecrab_ext_pll` | krt | 517/735 (521 / 533) | -16 | -4 | 112 (126 / 136) | 235,472,858 | +24.80% | **0** / 0 |
| `qfn_csi_underpad_diff` | krt | 4/4 (4 / 4) | 0 | 0 | 3 (3 / 3) | 1,511,055 | +0.00% | **0** / 0 |
| `qfn_diffpair_escape` | krt | 1/1 (1 / 1) | 0 | 0 | 0 (0 / 0) | 4 | +0.00% | **0** / 0 |
| `qfn_interior_pads` | krt | 3/3 (3 / 3) | 0 | 0 | 0 (0 / 0) | 38 | +0.00% | **0** / 0 |
| `qfn_underpad_coupling` | krt | 0/0 (0 / 0) | 0 | 0 | 0 (0 / 0) | 0 | n/a | **0** / 0 |
| `rp2350_fpga_eensy_prePlane` | krt | 151/227 (151 / 151) | 0 | 0 | 37 (32 / 32) | 36,854,861 | -2.20% | **0** / 0 |
| `sonde_u` | krt | 66/66 (66 / 66) | 0 | 0 | 3 (3 / 3) | 1,221,785 | +3.69% | **0** / 0 |
| `splitflap_driver` | krt | 201/201 (201 / 201) | 0 | 0 | 101 (100 / 106) | 9,794,914 | +8.89% | **0** / 0 |
| `tigard` | krt | 267/290 (267 / 267) | 0 | 0 | 94 (94 / 97) | 17,834,177 | +23.20% | **0** / 0 |
| `ulx3s` | krt | 686/827 (678 / 690) | -4 | **+8** | 250 (239 / 247) | 636,497,627 | +43.14% | **0** / 0 |
| `watchy` | krt | 158/192 (158 / 158) | 0 | 0 | 51 (49 / 51) | 5,720,440 | +10.98% | **0** / 6 |
| **8 demos total** | — | **2792/2835** (2780 / 2798) | **-6** | **+12** | **1276** (1285 / 1309) | **1,029,365,013** | **-22.77%** | **0** / 0 |
| **21 KRT total** | — | **3807/4688** (3786 / 3849) | **-42** | **+21** | **1503** (1525 / 1575) | **2,465,047,115** | **+1.50%** | **0** / 6 |
| **All 29 total** | — | **6599/7523** (6566 / 6647) | **-48** | **+33** | **2779** (2810 / 2884) | **3,494,412,128** | **-7.10%** | **0** / 6 |
