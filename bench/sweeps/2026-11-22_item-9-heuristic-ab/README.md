# Obstacle-aware heuristic A/B on Lee's PC (plan item 9, 2026-11-22)

Three interleaved rounds on all 8 KiCad 10.0.8 demos on Lee's PC comparing `main` at `fb846e3`
(post-PR #63 Item 27 worker pool and PR #64/#65 Item 34 `--large-pages`) against plan item 9 at
`624332c` (merged with `fb846e3`), run with `tools/ab_bench.py`.

- **Machine:** AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 125.6 GB RAM, Windows 11 Pro.
  The PC was in use during the run.
- **Toolchain:** Clang 23.1.6 (`clang++.exe`, `-O3 -ffp-contract=off`), CMake 4.5.1, Ninja;
  KiCad 10.0.8 DSNs and `project_rules` exported by `tools/ab_bench.py --demos` (pours stripped,
  default settings, all 32 threads, `--large-pages` off).
- **Method:** `tools/ab_bench.py --variant base=... --variant item9=... --demos --rounds 3`, one
  process at a time, rotating variant order (`[base, item9]`, `[item9, base]`, `[base, item9]`)
  and reversing board order on even rounds.
- **Self-consistency:** Every board was 100% self-consistent across all 3 rounds of both `base`
  and `item9` (identical session SHA-256, expansion count, and routed count within each variant).
  `tools/determinism.py --threads 32 --project-rules` also confirmed 8/8 byte-identical sessions
  and equal expansions between 2×32-thread and 1-thread runs on `624332c`.

## 3-round interleaved PC A/B results (all 8 demos)

| board | `base` wall (s) | `item9` wall (s) | `item9` vs `base` | verdict | `base` exp | `item9` exp | exp Δ | KiCad routed |
|---|---:|---:|---:|---|---:|---:|---:|---:|
| `ecc83-pp` | 0.03 `[0.03..0.06]` | 0.04 `[0.03..0.04]` | 0.97x | not resolved | 52,290 | 51,968 | -0.62% | 20/20 |
| `complex_hierarchy` | 0.28 `[0.28..0.29]` | 0.26 `[0.26..0.27]` | 1.10x | faster | 1,234,017 | 1,020,459 | -17.31% | 112/112 |
| `multichannel_mixer-unrouted` | 0.93 `[0.91..0.94]` | 0.93 `[0.91..0.94]` | 1.00x | not resolved | 5,776,850 | 5,026,043 | -13.00% | 160/200 |
| `pic_programmer` | 1.10 `[1.07..1.15]` | 1.04 `[1.04..1.10]` | 1.05x | not resolved | 5,975,912 | 5,311,093 | -11.13% | 125/125 |
| `StickHub` | 1.81 `[1.78..1.85]` | 1.87 `[1.84..1.88]` | 0.97x | not resolved | 6,672,479 | 6,632,984 | -0.59% | 224/226 |
| `interf_u` | 7.60 `[7.32..7.61]` | 8.49 `[8.44..9.09]` | 0.90x | slower (+4 routed) | 64,308,313 | 57,178,706 | -11.09% | 194 -> 198/200 |
| `kit-dev-coldfire-xilinx_5213` | 55.44 `[54.97..55.67]` | 48.18 `[47.30..48.40]` | **1.15x** | **faster** | 293,620,764 | 192,474,031 | **-34.45%** | 516/534 |
| `video` | 186.49 `[182.58..186.60]` | 141.98 `[137.87..144.83]` | **1.31x** | **faster** | 1,121,643,719 | 715,031,871 | **-36.25%** | 1347/1458 |
| **sum / total** | **253.68** | **202.79** | **1.25x** | **-50.89 s** | **1,499,283,944** | **982,727,155** | **-34.45%** | **2698 -> 2702/2875** |

All 8 boards have 0 new KiCad 10.0.8 DRC violations (`bench/history/pc/0002_2026-11-22_plan-item-9-obstacle-aware-heuristic_624332c.json`).
`interf_u` takes 0.89 s longer by median despite 11.1% fewer expansions because it routes 4 additional connections (`194 -> 198/200`) and evaluates fine-grid exact clearance checks on its PGA during the extra repair/second-chance wins.

Raw per-run rows are in `runs.jsonl` and aggregated JSON in `summary.json`.

## Ablation screen (1 run per variant on 3 boards, Lee's PC, Clang 23.1.6)

The design comparisons required by plan item 9 (current vs static costs, 3D vs 2D layer projection,
static ALT landmark table, exact failure test on vs off, backward Dijkstra vs backward A\*, and
corridors on vs off) were screened on the three large boards (`interf_u`, `coldfire`, `video`) with
one run per variant on Lee's PC (pre-merge against `main` `a5507d8`, before the minor cache/window
audit refinements; labelled as a screen, not an 8-board timing verdict):

| variant (screen) | `interf_u` exp (rtr, s) | `coldfire` exp (rtr, s) | `video` exp (rtr, s) |
|---|---|---|---|
| Baseline (`main` `a5507d8`) | 64,308,313 (194, 8.28 s) | 293,620,764 (525, 58.27 s) | 1,121,643,719 (1360, 196.67 s) |
| **Item 9 design (3D current `B=4` + Stage-2 fine + `eff_tbox` + 65M floor)** | **57,079,704 (-11.2%, 198, 8.85 s)** | **192,474,087 (-34.4%, 525, 49.12 s)** | **715,045,655 (-36.3%, 1360, 144.70 s)** |
| Exact failure test OFF | 67,649,570 (+5.2%, 198, 10.08 s) | 223,679,193 (-23.8%, 520, 48.06 s) | 1,012,584,317 (-9.7%, 1360, 187.09 s) |
| Backward Dijkstra (`hs = 0`) instead of backward A\* | 56,706,322 (-11.8%, 198, 9.16 s) | 194,068,247 (-33.9%, 523, 52.60 s) | 720,588,777 (-35.8%, 1360, 160.71 s) |
| Static costs only (ignoring routed copper & congestion) | 47,248,931 (-26.5%, 194, 7.18 s) | 229,626,603 (-21.8%, 519, 48.54 s) | 1,056,428,536 (-5.8%, 1357, 192.15 s) |
| 2D projected layers (current costs) | 47,062,948 (-26.8%, 194, 7.36 s) | 218,414,965 (-25.6%, 521, 46.16 s) | 1,082,175,437 (-3.5%, 1356, 195.10 s) |
| Static ALT landmark table (16 landmarks, `B=8`, cached) | 48,608,166 (-24.4%, 194, 8.00 s) | 226,308,866 (-22.9%, 523, 50.56 s) | 1,087,294,102 (-3.1%, 1357, 201.27 s) |
| Corridors OFF (with Item 9 heuristic) | 26,338,453 (-59.0%, 198, 4.12 s) | 485,372,029 (+65.3%, 534, 101.75 s) | 1,935,596,690 (+72.6%, 1406, 389.89 s) |
