# Step MC6(b) (Plan item 78, second half): Deterministic `--portfolio N` Parallel Search (2026-12-14)

**Verdict: PASS — exceeds kill criterion by 4.0× (`+40` additional KiCad 10.0.8-verified clean connections across 11 incomplete boards with `0` new DRC violations, `1t == 8t == 16t` exact `.ses` SHA-256 determinism, and `100%` bit-identical default `--portfolio 1` output).**

## Provenance & Scope

- **Base commit:** `9476c0f0` (`Step C8 (item 15): selective fine-pitch QFP escape planning and dead-end 1-layer via omission (#192)`)
- **Compiler:** AMD Clang 24.0.0 (`-O3 -DNDEBUG -ffp-contract=off -DKR_WERROR=ON`); also verified zero warnings on MSVC `/W4 /WX` (`-DKR_WERROR=ON`)
- **KiCad:** 10.0.8 (fresh `kicad-cli pcb drc` and `pcbnew` connectivity scoring via `tools/bench.py`)
- **Host slot:** `in use` (concurrent build/qualification activity on Lee's Ryzen 9 9950X3D2 PC, 16 cores / 32 threads, 128 GB RAM, Windows 11 Pro). **No exclusive-slot wall-time speedup is claimed**; every figure below is a machine- and thread-count-independent deterministic outcome (KiCad-verified routed connections, vias, track length, A\* expansions, `.ses` SHA-256, and KiCad 10.0.8 DRC).
- **Files:** `results.json` (sanitized per-board and per-attempt metrics, determinism digests, and default regression check; zero local paths).

## Portfolio Schedule (`--portfolio N`, `1..16`, default `1`)

Attempt `#0` is always the unmodified user baseline configuration, guaranteeing `--portfolio N` never regresses below single-run quality on any board. Attempts `#1..#7` (used by `--portfolio 8`; `#0..#3` used by `--portfolio 4`) cover orthogonal routing strategies:

| Index | Label | Strategy |
|---:|---|---|
| 0 | `baseline` | Unmodified user `opt` (hard safety floor) |
| 1 | `escape-planner` | Toggle Step C8 selective fine-pitch QFP escape planner |
| 2 | `soft-margin` | Toggle margin-priced negotiation (`--converge soft-margin`) |
| 3 | `wide-batch` | Toggle Step S7+MC2 Jacobi wide-batch waves (`max_iterations` capped to 20 when enabling from default 40) |
| 4 | `escape-soft-margin` | Selective QFP escapes + `soft-margin` negotiation |
| 5 | `two-phase` | Two-phase congestion ramp (`pres_growth=1.85, hist_increment=0.55`) |
| 6 | `slow-ramp-hist` | Gentler congestion ramp + stronger history + bar-locked repair (`pres_growth=1.5, hist_increment=0.7, repair_bar_locked=true`) |
| 7 | `big-partial-order` | Partial rerouting of large nets (`big_partial=16`) + longest-conflicting-first ordering (`conflict_order=true`) |

Winner selection (`portfolio_better`) enforces a strict deterministic total order over all `N` independently verified attempts:
`fewer verifier violations (0 strictly beats >0)` → `more connections routed` → `fewer vias` → `shorter track length (quantized to 1 µm)` → `lowest attempt index`.

## Kill Criterion Evaluation (`>= +10` Additional Clean Connections, `0` New KiCad DRC)

### 1. Incomplete KiCad Demos (`--portfolio 8` vs `pc/0018`)

| Board | `pc/0018` Baseline | `--portfolio 8` (KiCad) | Δ Routed | Δ Vias | Winner (`--portfolio 8`) | Winner (`--portfolio 4`, Δ router) | New KiCad DRC |
|---|---:|---:|---:|---:|---|---|---:|
| `interf_u` | 197/200 (66v) | **199/200** (60v) | **+2** | **-6** | `#7 big-partial-order` | `#3 wide-batch` (+1) | **0** |
| `StickHub` | 224/226 (49v) | **226/226** (60v) | **+2** (100%) | +11 | `#6 slow-ramp-hist` | `#0 baseline` (+0) | **0** |
| `kit-dev-coldfire-xilinx_5213` | 531/534 (251v) | **534/534** (242v) | **+3** (100%) | **-9** | `#2 soft-margin` | `#2 soft-margin` (+3) | **0** |
| `video` | 1429/1458 (902v) | **1439/1458** (865v) | **+10** | **-37** | `#6 slow-ramp-hist` | `#1 escape-planner` (+6) | **0** |
| **4-Demo Subtotal** | **2381/2418 (1268v)** | **2398/2418 (1227v)** | **+17** | **-41** | 3 distinct winners | **+10** (`--portfolio 4`) | **0** |

Highlights:
- Both `StickHub` (226/226; 0.69× original vias and track) and `kit-dev-coldfire-xilinx_5213` (534/534; 0.96× original vias, 0.86× original track) reach **100% completion** with `0` new DRC.
- On `coldfire`, four strategies (`#1`, `#2`, `#4`, `#7`) reached 534/534; `portfolio_better` deterministically picked `#2 soft-margin` at **242 vias** (9 fewer than baseline and 112 fewer than `#1 escape-planner` at 354 vias).
- Even `--portfolio 4` alone closes `+10` connections across the 4 incomplete demos.

### 2. Key Incomplete KRT Boards (`--portfolio 8` vs `krt-boards/0011`)

| Board | `krt-boards/0011` | `--portfolio 8` (KiCad) | Δ Routed | Δ Vias | Winner (`--portfolio 8`) | Winner (`--portfolio 4`, Δ router) | New KiCad DRC |
|---|---:|---:|---:|---:|---|---|---:|
| `watchy` | 158/192 (51v) | 158/192 (46v) | +0 | **-5** | `#2 soft-margin` | `#2 soft-margin` (+0, -5v) | **0** |
| `fb_t2q_pairs2` | 120/139 (105v) | **125/139** (126v) | **+5** | +21 | `#5 two-phase` | `#2 soft-margin` (+1) | **0** |
| `rp2350_fpga_eensy_prePlane` | 151/227 (32v) | **152/227** (34v) | **+1** | +2 | `#5 two-phase` | `#0 baseline` (+0) | **0** |
| `glasgow_revC` | 744/811 (275v) | **748/811** (291v) | **+4** | +16 | `#6 slow-ramp-hist` | `#0 baseline` (+0) | **0** |
| `orangecrab_ext_pll` | 533/735 (136v) | 533/735 (136v) | +0 | +0 | `#0 baseline` | `#0 baseline` (+0) | **0** |
| `ulx3s` | 690/827 (247v) | **697/827** (260v) | **+7** | +13 | `#2 soft-margin` | `#2 soft-margin` (+7) | **0** |
| `haasoscope_pro_max_test` | 318/544 (146v) | **324/544** (157v) | **+6** | +11 | `#6 slow-ramp-hist` | `#0 baseline` (+0) | **0** |
| **7-KRT Subtotal** | **2714/3475 (992v)** | **2737/3475 (1050v)** | **+23** | +58 | 4 distinct winners | **+8** (`--portfolio 4`) | **0** |

### 3. Combined Total & Strategy Diversity

- **Combined 11-board total (`--portfolio 8`):** **`+40` additional KiCad 10.0.8-verified clean connections** (`+17` demos + `+23` KRT; **`0` new DRC on all 11/11 boards**), **4.0×** the `>= +10` kill criterion.
- **Combined 11-board total (`--portfolio 4`):** **`+18` additional connections** (`+10` demos + `+8` KRT), **1.8×** the kill criterion.
- **Five distinct strategies won across the 11 boards** under `--portfolio 8`: `#6 slow-ramp-hist` (4 boards), `#2 soft-margin` (3 boards), `#5 two-phase` (2 boards), `#7 big-partial-order` (1 board), and `#0 baseline` (1 board, enforcing the zero-regression floor on `orangecrab_ext_pll`).

## Determinism (`1t == 8t == 16t` under `--portfolio 4`)

Every board produced the **exact same `.ses` SHA-256 digest**, winner index, routed count, and winner expansion count across `--threads 1`, `--threads 8`, and `--threads 16`:

| Board | Winner (`--portfolio 4`) | Routed | Expansions | `.ses` SHA-256 (`1t == 8t == 16t`) |
|---|---|---:|---:|---|
| `StickHub` | `#0 baseline` | 224/226 | 3,355,339 | `e8bab4a7024caf44...` (exact match across `1t`, `8t`, `16t`) |
| `interf_u` | `#3 wide-batch` | 198/200 | 31,995,304 | `acfec6d2b7447ee7...` (exact match across `1t`, `8t`, `16t`) |
| `kit-dev-coldfire-xilinx_5213` | `#2 soft-margin` | 534/534 | 124,919,219 | `8c738cd61dfbbc6f...` (exact match across `1t`, `8t`, `16t`) |

## Default Bit-Identity (`--portfolio 1`, CI Regression Gate)

All 5 default demo boards in `tools/ci_regression.py` (`BASELINES`) matched `BASELINES` with **exact expansion equality (`0` drift)** and **`0` new KiCad 10.0.8 DRC**:

- `ecc83-pp`: 20/20, `51,955` exp (exact), `0` new DRC
- `complex_hierarchy`: 112/112, `1,026,405` exp (exact), `0` new DRC
- `pic_programmer`: 125/125, `6,681,417` exp (exact), `0` new DRC
- `StickHub`: 224/226, `3,355,339` exp (exact), `0` new DRC
- `interf_u`: 197/200, `28,873,633` exp (exact), `0` new DRC
