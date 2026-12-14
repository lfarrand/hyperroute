# Step S4: Exact candidate qualification on all 29 boards (2026-12-14)

Exclusive-slot 29-board qualification of **Step S1 (`#181`)**, **Step S2 (`#179`)**, and **Step S3 (`#180`)** against `origin/main` (`b63bff81`) under the unified **Step M2 PC timing protocol** ([docs/BENCHMARKS.md](../../../docs/BENCHMARKS.md#pc-timing-protocol)).

Sanitized raw data (zero local paths): [results.json](results.json).

## Executive verdicts

| Candidate | PR | Branch (commit) | 8 demos sum (base → cand, speedup) | 21 KRT sum (base → cand, speedup) | 29-board total (base → cand, Δ, speedup) | Gains / Not resolved / Slowdowns | Identity & DRC | Verdict |
|---|---|---|---|---|---|---|---|---|
| **S1** | #181 | `origin/step-s1-exact-copper-rim` (`80ee9260`) | 626.31 s → **373.20 s** (1.678×) | 451.43 s → **333.59 s** (1.353×) | 1077.75 s → **706.79 s** (-370.95 s / -34.42%, **1.525×**) | 19 / 10 / 0 | 29/29 SHA, 29/29 exp, 0 new DRC | **KEEP** |
| **S2** | #179 | `origin/step-s2-tree-scans` (`c71b1670`) | 626.31 s → **633.69 s** (0.988×) | 451.43 s → **419.16 s** (1.077×) | 1077.75 s → **1052.85 s** (-24.89 s / -2.31%, **1.024×**) | 1 / 27 / 1 | 29/29 SHA, 29/29 exp, 0 new DRC | **REJECT** |
| **S3** | #180 | `origin/step-s3-radix-heap-refill` (`6a1faf0d`) | 626.31 s → **619.82 s** (1.010×) | 451.43 s → **418.87 s** (1.078×) | 1077.75 s → **1038.69 s** (-39.05 s / -3.62%, **1.038×**) | 3 / 26 / 0 | 29/29 SHA, 29/29 exp, 0 new DRC | **KEEP** |

### Step S4 acceptance checklist

| Criterion | S1 (`#181`) | S2 (`#179`) | S3 (`#180`) |
|---|---|---|---|
| 1. Byte-identical normalized `.ses` SHA-256 on all 29 boards | PASS | PASS | PASS |
| 2. Identical A* expansions on all 29 boards | PASS | PASS | PASS |
| 3. Zero new KiCad 10.0.8 DRC violations on all 29 boards | PASS | PASS | PASS |
| 4. Resolved gain outside run ranges (`cand.max < base.min`) on a target board | PASS | PASS | PASS |
| 5. Better 29-board total sum (`cand < base`) | PASS | PASS | PASS |
| 6. No resolved slowdown (`cand.min > base.max`) on any board | PASS | FAIL | PASS |

## Environment, provenance, and Step M2 protocol compliance

- **Host:** Lee's PC — AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors), 128 GB RAM installed, Windows 11 Pro, KiCad `10.0.8`.
- **Compiler & flags:** AMD clang `24.0.0git` (`ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138`, target `x86_64-pc-windows-msvc`), Ninja, Release (`-O3 -DNDEBUG -ffp-contract=off`), all four binaries built identically outside the repository before any timed run.
- **Arms tested (all branched from `origin/main` `b63bff81`):**
  - `base`: `origin/main` (`b63bff8169179735289ba3b8d5a0326f3a26b528`, binary SHA-256 `21206857a6df84f9`)
  - `s1`: `origin/step-s1-exact-copper-rim` / PR `#181` (`80ee9260dc8b1b7511f3e2881c6906ddf51741c7`, binary SHA-256 `ba072693f0b202a8`)
  - `s2`: `origin/step-s2-tree-scans` / PR `#179` (`c71b1670b2fd5cda4c4eb94bc3b84df6896ff4ca`, binary SHA-256 `9c844cd0fd21fb92`)
  - `s3`: `origin/step-s3-radix-heap-refill` / PR `#180` (`6a1faf0d1777304d53375d59e2e44083d5ba9d66`, binary SHA-256 `8684ac439608431d`)
- **Page mode:** ordinary pages (`--large-pages` omitted; `.route.json` `large_pages.status` = `['off']` on 100% of runs).
- **Slot state:** `exclusive` — zero competing router, compiler, KiCad, or benchmark processes before or after every run (`any_competing = False`).
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0`, verified unchanged across all batches (`power_plan_unchanged_no_sleep = True`). `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout; maximum `|wall - monotonic|` drift = `0.0073 s` (`any_sleep_suspected = False`).
- **Interleaving & warm-up:** All 29 DSNs and project rule flags were pre-exported once via KiCad `10.0.8` before timing started. Every batch ran a discarded untimed `base` warm-up pass before timed runs (and 27 of 29 boards ran an individual per-board warm-up pass, with `fb_t2q_human` and `fb_t2q_pairs2` running back-to-back in a hot batch; exact per-board `warmup_base_wall_s` is recorded in `results.json`), followed by 3 or 4 interleaved balanced Latin-square rounds (`[base, s1, s2, s3]`, `[s3, s2, s1, base]`, `[s1, base, s3, s2]`, `[s2, s3, base, s1]`).
- **KiCad 10.0.8 DRC:** Directly verified on all 29 boards post-timing using the saved `base` `.ses` files (`0` new DRC violations across all 29 boards; exact SHA-256 byte-identity proves the identical result for `s1`, `s2`, and `s3`).
- **Range verdict rule (`AGENTS.md`):** `gain` iff `cand.max < base.min` (`>= 3` runs/arm); `slowdown` iff `cand.min > base.max`; any overlapping or touching range is **`not resolved`**.

## Per-candidate rationale and dual-CCD variance note

- **S1 (`#181`, exact-copper spatial index & integer fast-path) — KEEP:** Passes all six Step S4 criteria decisively. Cuts the 29-board total by **370.95 s (−34.42%, 1.525×)**, cuts the 8-demo total by **253.11 s (−40.41%, 1.678×)**, and cuts the 21-KRT total by **117.84 s (−26.10%, 1.353×)**, with **19 resolved gains**, **10 not resolved** (mostly sub-second boards plus bimodal `ulx3s`), and **0 slowdowns**. On `video`, S1 cuts wall time from `550.84 s` `[543.86..551.26]` to **`334.94 s`** `[325.35..335.80]` (**−39.19%**, **1.645×**); on `kit-dev-coldfire-xilinx_5213`, from `60.37 s` to **`28.35 s`** (**−53.04%**).
- **S2 (`#179`, cut repeated tree scans in `route_connection`) — REJECT:** Fails Step S4 Criterion 6 (no resolved slowdown on any board). On `video`, every timed S2 run (`562.40 s`, `572.25 s`, `578.30 s`; median `572.25 s`) was strictly slower than `base.max` (`551.26 s`; median `550.84 s`), a resolved **+21.41 s (+3.89%) slowdown** that also slowed the 8-demo total (`626.31 s` → `633.69 s`, `+7.38 s` / `+1.18%`). Its only resolved gain across all 29 boards was on `glasgow_revC`, where S2 had a 23.5% run spread spanning the dual-CCD speed levels while `base` stayed on the slower level.
- **S3 (`#180`, base-16 radix heap with inline per-bucket min) — KEEP:** Passes all six Step S4 criteria. Cuts the 29-board total by **39.05 s (−3.62%, 1.038×)**, with **3 resolved gains** (`fb_t2q_fresh` −1.43%, `fb_t2q_human` −3.56%, `glasgow_revC` −10.44%), **26 not resolved**, and **0 slowdowns** across all 29 boards. The gains on `fb_t2q_fresh` (`base` 0.97% spread, `s3` 1.72% spread) and `fb_t2q_human` (`base` 3.40% spread, `s3` 1.52% spread) are cleanly resolved on low-noise boards; a larger portion of the 29-board median-sum saving (`fb_t2q_pairs` −14.1 s, `glasgow_revC` −11.4 s, `kit-dev-coldfire-xilinx_5213` −5.5 s) occurs on boards exhibiting dual-CCD placement spread (below), so the combined post-merge PC benchmark record (`S1 + S3`) will confirm the net steady-state gain on `main`.
- **Dual-CCD scheduling variance observed (relevant to Step M3):** On the dual-CCD AMD Ryzen 9 9950X3D2 (ordinary pages, exclusive slot, zero competing processes, zero sleep), several long mostly-single-threaded boards (`cpu_s ≈ wall_s`) still exhibited two discrete performance levels roughly **1.25–1.36×** apart depending on OS thread placement across CCDs — e.g. `kit-dev-coldfire-xilinx_5213` `base` (`48.27 s` vs `60.37–62.00 s`), `ulx3s` `base` (`53.73 s` vs `68.28–70.42 s`), `fb_t2q_pairs` `s1` (`25.90 s` vs `34.97–35.21 s`), `glasgow_revC` (`77–87 s` vs `98–109 s`), and `video` (`base` warmup `497.18 s` and `s3` R3 `515.52 s` vs `544–559 s`). Requiring strictly non-overlapping ranges (`cand.max < base.min` / `cand.min > base.max`) prevented this variance from producing false verdicts, and the raw per-run data in [results.json](results.json) provides additional evidence for Step M3 (main-thread pinning).

## S1 (#181, `origin/step-s1-exact-copper-rim`): Exact-copper spatial index & integer fast-path

- **29-board verdict:** **KEEP** — 29-board total `1077.75 s` → **`706.79 s`** (`-370.95 s`, `-34.42%`, **`1.525×`**).
- **Suite totals:** 8 demos `626.31 s` → `373.20 s` (`-40.41%`, `1.678×`); 21 KRT `451.43 s` → `333.59 s` (`-26.10%`, `1.353×`).
- **Board counts:** `19` `gain`, `10` `not resolved`, `0` `slowdown`.

| # | Suite | Board | Rounds | `base` med `[min..max]` (s) | `base` spread | Cand med `[min..max]` (s) | Cand spread | Δ (s / %) | Speedup | Verdict | SHA / exp / DRC |
|---:|---|---|---:|---|---:|---|---:|---|---:|---|---|
| 1 | demos | `ecc83-pp` | 4 | 0.1463 `[0.1416..0.1525]` | 7.45% | 0.1409 `[0.1362..0.1485]` | 8.73% | -0.0054 s (-3.69%) | 1.038× | **not resolved** | IDENTICAL / 0 DRC |
| 2 | demos | `interf_u` | 4 | 10.6468 `[10.3946..11.1608]` | 7.20% | 6.0583 `[5.8489..6.4135]` | 9.32% | -4.5885 s (-43.10%) | 1.757× | **gain** | IDENTICAL / 0 DRC |
| 3 | demos | `pic_programmer` | 4 | 1.6132 `[1.5762..1.7386]` | 10.07% | 1.4573 `[1.3329..1.5051]` | 11.82% | -0.1559 s (-9.66%) | 1.107× | **gain** | IDENTICAL / 0 DRC |
| 4 | demos | `StickHub` | 4 | 1.2126 `[1.1636..1.2394]` | 6.25% | 0.9691 `[0.9224..0.9948]` | 7.47% | -0.2435 s (-20.08%) | 1.251× | **gain** | IDENTICAL / 0 DRC |
| 5 | demos | `multichannel_mixer-unrouted` | 4 | 0.9565 `[0.9456..0.9699]` | 2.54% | 0.8357 `[0.7484..0.8815]` | 15.93% | -0.1208 s (-12.63%) | 1.145× | **gain** | IDENTICAL / 0 DRC |
| 6 | demos | `complex_hierarchy` | 4 | 0.5248 `[0.4796..0.5564]` | 14.64% | 0.4486 `[0.4340..0.4627]` | 6.40% | -0.0762 s (-14.52%) | 1.170× | **gain** | IDENTICAL / 0 DRC |
| 7 | demos | `kit-dev-coldfire-xilinx_5213` | 3 | 60.3680 `[48.2749..61.9965]` | 22.73% | 28.3515 `[28.0122..33.4440]` | 19.16% | -32.0165 s (-53.04%) | 2.129× | **gain** | IDENTICAL / 0 DRC |
| 8 | demos | `video` | 3 | 550.8439 `[543.8636..551.2601]` | 1.34% | 334.9416 `[325.3506..335.7956]` | 3.12% | -215.9023 s (-39.19%) | 1.645× | **gain** | IDENTICAL / 0 DRC |
| 9 | krt | `cap_chain` | 4 | 0.1402 `[0.1346..0.1560]` | 15.26% | 0.1431 `[0.1311..0.1582]` | 18.94% | +0.0029 s (+2.07%) | 0.980× | **not resolved** | IDENTICAL / 0 DRC |
| 10 | krt | `esp_prog` | 4 | 0.3475 `[0.3350..0.3562]` | 6.10% | 0.2852 `[0.2799..0.3046]` | 8.66% | -0.0623 s (-17.93%) | 1.218× | **gain** | IDENTICAL / 0 DRC |
| 11 | krt | `fb_t2q_fresh` | 3 | 56.0217 `[55.6125..56.1588]` | 0.97% | 33.8496 `[33.5817..33.9366]` | 1.05% | -22.1721 s (-39.58%) | 1.655× | **gain** | IDENTICAL / 0 DRC |
| 12 | krt | `fb_t2q_human` | 3 | 38.7741 `[38.1164..39.4334]` | 3.40% | 25.6435 `[25.5715..25.6705]` | 0.39% | -13.1306 s (-33.86%) | 1.512× | **gain** | IDENTICAL / 0 DRC |
| 13 | krt | `fb_t2q_pairs` | 3 | 56.2537 `[50.0764..56.4485]` | 11.33% | 34.9705 `[25.9035..35.2135]` | 26.62% | -21.2832 s (-37.83%) | 1.609× | **gain** | IDENTICAL / 0 DRC |
| 14 | krt | `fb_t2q_pairs2` | 3 | 34.3434 `[33.9726..35.5101]` | 4.48% | 21.2864 `[20.9338..21.2965]` | 1.70% | -13.0570 s (-38.02%) | 1.613× | **gain** | IDENTICAL / 0 DRC |
| 15 | krt | `flat_hierarchy` | 4 | 2.3478 `[2.2206..2.4457]` | 9.59% | 2.0658 `[1.9325..2.2428]` | 15.02% | -0.2820 s (-12.01%) | 1.137× | **not resolved** | IDENTICAL / 0 DRC |
| 16 | krt | `glasgow_revC` | 3 | 108.8439 `[103.0290..109.0708]` | 5.55% | 78.9495 `[78.6791..83.4560]` | 6.05% | -29.8944 s (-27.47%) | 1.379× | **gain** | IDENTICAL / 0 DRC |
| 17 | krt | `haasoscope_pro_max_test` | 3 | 29.6840 `[29.5336..30.6790]` | 3.86% | 28.4573 `[27.7649..28.8680]` | 3.88% | -1.2267 s (-4.13%) | 1.043× | **gain** | IDENTICAL / 0 DRC |
| 18 | krt | `lvds_converter_dualclk` | 4 | 0.4441 `[0.4075..0.4529]` | 10.22% | 0.3585 `[0.3265..0.4046]` | 21.79% | -0.0856 s (-19.27%) | 1.239× | **gain** | IDENTICAL / 0 DRC |
| 19 | krt | `orangecrab_ext_pll` | 3 | 37.1529 `[33.5946..37.1977]` | 9.70% | 27.7394 `[27.2836..27.8790]` | 2.15% | -9.4135 s (-25.34%) | 1.339× | **gain** | IDENTICAL / 0 DRC |
| 20 | krt | `qfn_csi_underpad_diff` | 4 | 0.3659 `[0.3517..0.3900]` | 10.47% | 0.3514 `[0.3391..0.3679]` | 8.20% | -0.0145 s (-3.96%) | 1.041× | **not resolved** | IDENTICAL / 0 DRC |
| 21 | krt | `qfn_diffpair_escape` | 4 | 0.1281 `[0.1142..0.1359]` | 16.93% | 0.1280 `[0.1253..0.1296]` | 3.36% | -0.0001 s (-0.08%) | 1.001× | **not resolved** | IDENTICAL / 0 DRC |
| 22 | krt | `qfn_interior_pads` | 4 | 0.1471 `[0.1337..0.1627]` | 19.71% | 0.1458 `[0.1203..0.1590]` | 26.54% | -0.0013 s (-0.88%) | 1.009× | **not resolved** | IDENTICAL / 0 DRC |
| 23 | krt | `qfn_underpad_coupling` | 4 | 0.1273 `[0.1197..0.1332]` | 10.61% | 0.1302 `[0.1272..0.1513]` | 18.51% | +0.0029 s (+2.28%) | 0.978× | **not resolved** | IDENTICAL / 0 DRC |
| 24 | krt | `rp2350_fpga_eensy_prePlane` | 4 | 10.1573 `[9.8003..10.5612]` | 7.49% | 8.9975 `[8.8580..9.1234]` | 2.95% | -1.1598 s (-11.42%) | 1.129× | **gain** | IDENTICAL / 0 DRC |
| 25 | krt | `sonde_u` | 4 | 0.3974 `[0.3777..0.4407]` | 15.85% | 0.3668 `[0.3510..0.5099]` | 43.32% | -0.0306 s (-7.70%) | 1.083× | **not resolved** | IDENTICAL / 0 DRC |
| 26 | krt | `splitflap_driver` | 4 | 2.7312 `[2.5873..2.8897]` | 11.07% | 1.8986 `[1.8106..1.9235]` | 5.95% | -0.8326 s (-30.48%) | 1.438× | **gain** | IDENTICAL / 0 DRC |
| 27 | krt | `tigard` | 4 | 3.5812 `[3.4771..3.8745]` | 11.10% | 2.8930 `[2.8359..2.9325]` | 3.34% | -0.6882 s (-19.22%) | 1.238× | **gain** | IDENTICAL / 0 DRC |
| 28 | krt | `ulx3s` | 3 | 68.2763 `[53.7291..70.4159]` | 24.44% | 63.8799 `[61.6732..68.3411]` | 10.44% | -4.3964 s (-6.44%) | 1.069× | **not resolved** | IDENTICAL / 0 DRC |
| 29 | krt | `watchy` | 4 | 1.1679 `[1.0658..1.3169]` | 21.50% | 1.0517 `[1.0147..1.1620]` | 14.01% | -0.1162 s (-9.95%) | 1.111× | **not resolved** | IDENTICAL / 0 DRC |
| | **demos** | **8-demo total** | | **626.31 s** | | **373.20 s** | | **-253.11 s (-40.41%)** | **1.678×** | | **8/8 IDENTICAL, 0 DRC** |
| | **krt** | **21-KRT total** | | **451.43 s** | | **333.59 s** | | **-117.84 s (-26.10%)** | **1.353×** | | **21/21 IDENTICAL, 0 DRC** |
| | **all** | **29-board grand total** | | **1077.75 s** | | **706.79 s** | | **-370.95 s (-34.42%)** | **1.525×** | **KEEP** | **29/29 IDENTICAL, 0 DRC** |

## S2 (#179, `origin/step-s2-tree-scans`): Cut repeated tree scans in route_connection

- **29-board verdict:** **REJECT** — 29-board total `1077.75 s` → **`1052.85 s`** (`-24.89 s`, `-2.31%`, **`1.024×`**).
- **Suite totals:** 8 demos `626.31 s` → `633.69 s` (`+1.18%`, `0.988×`); 21 KRT `451.43 s` → `419.16 s` (`-7.15%`, `1.077×`).
- **Board counts:** `1` `gain`, `27` `not resolved`, `1` `slowdown`.

| # | Suite | Board | Rounds | `base` med `[min..max]` (s) | `base` spread | Cand med `[min..max]` (s) | Cand spread | Δ (s / %) | Speedup | Verdict | SHA / exp / DRC |
|---:|---|---|---:|---|---:|---|---:|---|---:|---|---|
| 1 | demos | `ecc83-pp` | 4 | 0.1463 `[0.1416..0.1525]` | 7.45% | 0.1450 `[0.1401..0.1845]` | 30.63% | -0.0013 s (-0.89%) | 1.009× | **not resolved** | IDENTICAL / 0 DRC |
| 2 | demos | `interf_u` | 4 | 10.6468 `[10.3946..11.1608]` | 7.20% | 10.4253 `[10.0104..10.6683]` | 6.31% | -0.2215 s (-2.08%) | 1.021× | **not resolved** | IDENTICAL / 0 DRC |
| 3 | demos | `pic_programmer` | 4 | 1.6132 `[1.5762..1.7386]` | 10.07% | 1.7368 `[1.5718..1.7527]` | 10.42% | +0.1236 s (+7.66%) | 0.929× | **not resolved** | IDENTICAL / 0 DRC |
| 4 | demos | `StickHub` | 4 | 1.2126 `[1.1636..1.2394]` | 6.25% | 1.2099 `[1.0642..1.2537]` | 15.66% | -0.0027 s (-0.22%) | 1.002× | **not resolved** | IDENTICAL / 0 DRC |
| 5 | demos | `multichannel_mixer-unrouted` | 4 | 0.9565 `[0.9456..0.9699]` | 2.54% | 0.9360 `[0.8567..0.9784]` | 13.00% | -0.0205 s (-2.14%) | 1.022× | **not resolved** | IDENTICAL / 0 DRC |
| 6 | demos | `complex_hierarchy` | 4 | 0.5248 `[0.4796..0.5564]` | 14.64% | 0.5202 `[0.5070..0.5438]` | 7.07% | -0.0046 s (-0.88%) | 1.009× | **not resolved** | IDENTICAL / 0 DRC |
| 7 | demos | `kit-dev-coldfire-xilinx_5213` | 3 | 60.3680 `[48.2749..61.9965]` | 22.73% | 46.4690 `[41.9175..60.2825]` | 39.52% | -13.8990 s (-23.02%) | 1.299× | **not resolved** | IDENTICAL / 0 DRC |
| 8 | demos | `video` | 3 | 550.8439 `[543.8636..551.2601]` | 1.34% | 572.2496 `[562.3959..578.2977]` | 2.78% | +21.4057 s (+3.89%) | 0.963× | **slowdown** | IDENTICAL / 0 DRC |
| 9 | krt | `cap_chain` | 4 | 0.1402 `[0.1346..0.1560]` | 15.26% | 0.1389 `[0.1348..0.1502]` | 11.09% | -0.0013 s (-0.93%) | 1.009× | **not resolved** | IDENTICAL / 0 DRC |
| 10 | krt | `esp_prog` | 4 | 0.3475 `[0.3350..0.3562]` | 6.10% | 0.3528 `[0.3095..0.3684]` | 16.70% | +0.0053 s (+1.53%) | 0.985× | **not resolved** | IDENTICAL / 0 DRC |
| 11 | krt | `fb_t2q_fresh` | 3 | 56.0217 `[55.6125..56.1588]` | 0.97% | 57.4552 `[55.9811..57.8325]` | 3.22% | +1.4335 s (+2.56%) | 0.975× | **not resolved** | IDENTICAL / 0 DRC |
| 12 | krt | `fb_t2q_human` | 3 | 38.7741 `[38.1164..39.4334]` | 3.40% | 38.6767 `[38.0128..38.8118]` | 2.07% | -0.0974 s (-0.25%) | 1.002× | **not resolved** | IDENTICAL / 0 DRC |
| 13 | krt | `fb_t2q_pairs` | 3 | 56.2537 `[50.0764..56.4485]` | 11.33% | 43.9930 `[42.2267..61.8867]` | 44.69% | -12.2607 s (-21.80%) | 1.279× | **not resolved** | IDENTICAL / 0 DRC |
| 14 | krt | `fb_t2q_pairs2` | 3 | 34.3434 `[33.9726..35.5101]` | 4.48% | 34.3345 `[34.3195..34.7090]` | 1.13% | -0.0089 s (-0.03%) | 1.000× | **not resolved** | IDENTICAL / 0 DRC |
| 15 | krt | `flat_hierarchy` | 4 | 2.3478 `[2.2206..2.4457]` | 9.59% | 2.3225 `[2.3031..2.3789]` | 3.26% | -0.0253 s (-1.08%) | 1.011× | **not resolved** | IDENTICAL / 0 DRC |
| 16 | krt | `glasgow_revC` | 3 | 108.8439 `[103.0290..109.0708]` | 5.55% | 86.8020 `[77.2625..97.6706]` | 23.51% | -22.0419 s (-20.25%) | 1.254× | **gain** | IDENTICAL / 0 DRC |
| 17 | krt | `haasoscope_pro_max_test` | 3 | 29.6840 `[29.5336..30.6790]` | 3.86% | 29.3918 `[29.0514..29.9853]` | 3.18% | -0.2922 s (-0.98%) | 1.010× | **not resolved** | IDENTICAL / 0 DRC |
| 18 | krt | `lvds_converter_dualclk` | 4 | 0.4441 `[0.4075..0.4529]` | 10.22% | 0.4426 `[0.4128..0.4485]` | 8.07% | -0.0015 s (-0.34%) | 1.003× | **not resolved** | IDENTICAL / 0 DRC |
| 19 | krt | `orangecrab_ext_pll` | 3 | 37.1529 `[33.5946..37.1977]` | 9.70% | 37.4003 `[35.7505..50.9938]` | 40.76% | +0.2474 s (+0.67%) | 0.993× | **not resolved** | IDENTICAL / 0 DRC |
| 20 | krt | `qfn_csi_underpad_diff` | 4 | 0.3659 `[0.3517..0.3900]` | 10.47% | 0.3597 `[0.3420..0.3732]` | 8.67% | -0.0062 s (-1.69%) | 1.017× | **not resolved** | IDENTICAL / 0 DRC |
| 21 | krt | `qfn_diffpair_escape` | 4 | 0.1281 `[0.1142..0.1359]` | 16.93% | 0.1227 `[0.1149..0.1581]` | 35.19% | -0.0054 s (-4.22%) | 1.044× | **not resolved** | IDENTICAL / 0 DRC |
| 22 | krt | `qfn_interior_pads` | 4 | 0.1471 `[0.1337..0.1627]` | 19.71% | 0.1481 `[0.1235..0.1704]` | 31.67% | +0.0010 s (+0.68%) | 0.993× | **not resolved** | IDENTICAL / 0 DRC |
| 23 | krt | `qfn_underpad_coupling` | 4 | 0.1273 `[0.1197..0.1332]` | 10.61% | 0.1373 `[0.1278..0.1499]` | 16.10% | +0.0100 s (+7.86%) | 0.927× | **not resolved** | IDENTICAL / 0 DRC |
| 24 | krt | `rp2350_fpga_eensy_prePlane` | 4 | 10.1573 `[9.8003..10.5612]` | 7.49% | 10.0266 `[9.7510..10.3091]` | 5.57% | -0.1307 s (-1.29%) | 1.013× | **not resolved** | IDENTICAL / 0 DRC |
| 25 | krt | `sonde_u` | 4 | 0.3974 `[0.3777..0.4407]` | 15.85% | 0.3982 `[0.3670..0.4029]` | 9.02% | +0.0008 s (+0.20%) | 0.998× | **not resolved** | IDENTICAL / 0 DRC |
| 26 | krt | `splitflap_driver` | 4 | 2.7312 `[2.5873..2.8897]` | 11.07% | 2.6453 `[2.5362..2.6937]` | 5.95% | -0.0859 s (-3.15%) | 1.032× | **not resolved** | IDENTICAL / 0 DRC |
| 27 | krt | `tigard` | 4 | 3.5812 `[3.4771..3.8745]` | 11.10% | 3.4961 `[3.3139..3.7835]` | 13.43% | -0.0851 s (-2.38%) | 1.024× | **not resolved** | IDENTICAL / 0 DRC |
| 28 | krt | `ulx3s` | 3 | 68.2763 `[53.7291..70.4159]` | 24.44% | 69.3316 `[67.9277..70.4833]` | 3.69% | +1.0553 s (+1.55%) | 0.985× | **not resolved** | IDENTICAL / 0 DRC |
| 29 | krt | `watchy` | 4 | 1.1679 `[1.0658..1.3169]` | 21.50% | 1.1825 `[1.0605..1.2832]` | 18.83% | +0.0146 s (+1.25%) | 0.988× | **not resolved** | IDENTICAL / 0 DRC |
| | **demos** | **8-demo total** | | **626.31 s** | | **633.69 s** | | **+7.38 s (+1.18%)** | **0.988×** | | **8/8 IDENTICAL, 0 DRC** |
| | **krt** | **21-KRT total** | | **451.43 s** | | **419.16 s** | | **-32.27 s (-7.15%)** | **1.077×** | | **21/21 IDENTICAL, 0 DRC** |
| | **all** | **29-board grand total** | | **1077.75 s** | | **1052.85 s** | | **-24.89 s (-2.31%)** | **1.024×** | **REJECT** | **29/29 IDENTICAL, 0 DRC** |

## S3 (#180, `origin/step-s3-radix-heap-refill`): Base-16 radix heap with inline per-bucket min

- **29-board verdict:** **KEEP** — 29-board total `1077.75 s` → **`1038.69 s`** (`-39.05 s`, `-3.62%`, **`1.038×`**).
- **Suite totals:** 8 demos `626.31 s` → `619.82 s` (`-1.04%`, `1.010×`); 21 KRT `451.43 s` → `418.87 s` (`-7.21%`, `1.078×`).
- **Board counts:** `3` `gain`, `26` `not resolved`, `0` `slowdown`.

| # | Suite | Board | Rounds | `base` med `[min..max]` (s) | `base` spread | Cand med `[min..max]` (s) | Cand spread | Δ (s / %) | Speedup | Verdict | SHA / exp / DRC |
|---:|---|---|---:|---|---:|---|---:|---|---:|---|---|
| 1 | demos | `ecc83-pp` | 4 | 0.1463 `[0.1416..0.1525]` | 7.45% | 0.1375 `[0.1315..0.1486]` | 12.44% | -0.0088 s (-6.02%) | 1.064× | **not resolved** | IDENTICAL / 0 DRC |
| 2 | demos | `interf_u` | 4 | 10.6468 `[10.3946..11.1608]` | 7.20% | 10.5292 `[10.4230..10.5947]` | 1.63% | -0.1176 s (-1.10%) | 1.011× | **not resolved** | IDENTICAL / 0 DRC |
| 3 | demos | `pic_programmer` | 4 | 1.6132 `[1.5762..1.7386]` | 10.07% | 1.6767 `[1.6265..1.7468]` | 7.17% | +0.0635 s (+3.94%) | 0.962× | **not resolved** | IDENTICAL / 0 DRC |
| 4 | demos | `StickHub` | 4 | 1.2126 `[1.1636..1.2394]` | 6.25% | 1.2259 `[1.1395..1.3269]` | 15.29% | +0.0133 s (+1.10%) | 0.989× | **not resolved** | IDENTICAL / 0 DRC |
| 5 | demos | `multichannel_mixer-unrouted` | 4 | 0.9565 `[0.9456..0.9699]` | 2.54% | 0.9313 `[0.8482..0.9847]` | 14.66% | -0.0252 s (-2.63%) | 1.027× | **not resolved** | IDENTICAL / 0 DRC |
| 6 | demos | `complex_hierarchy` | 4 | 0.5248 `[0.4796..0.5564]` | 14.64% | 0.5168 `[0.5064..0.5269]` | 3.97% | -0.0080 s (-1.52%) | 1.016× | **not resolved** | IDENTICAL / 0 DRC |
| 7 | demos | `kit-dev-coldfire-xilinx_5213` | 3 | 60.3680 `[48.2749..61.9965]` | 22.73% | 54.8638 `[51.3263..58.3327]` | 12.77% | -5.5042 s (-9.12%) | 1.100× | **not resolved** | IDENTICAL / 0 DRC |
| 8 | demos | `video` | 3 | 550.8439 `[543.8636..551.2601]` | 1.34% | 549.9391 `[515.5200..559.3815]` | 7.98% | -0.9048 s (-0.16%) | 1.002× | **not resolved** | IDENTICAL / 0 DRC |
| 9 | krt | `cap_chain` | 4 | 0.1402 `[0.1346..0.1560]` | 15.26% | 0.1508 `[0.1323..0.1659]` | 22.27% | +0.0106 s (+7.56%) | 0.930× | **not resolved** | IDENTICAL / 0 DRC |
| 10 | krt | `esp_prog` | 4 | 0.3475 `[0.3350..0.3562]` | 6.10% | 0.3442 `[0.3281..0.3750]` | 13.63% | -0.0033 s (-0.95%) | 1.010× | **not resolved** | IDENTICAL / 0 DRC |
| 11 | krt | `fb_t2q_fresh` | 3 | 56.0217 `[55.6125..56.1588]` | 0.97% | 55.2223 `[54.5382..55.4903]` | 1.72% | -0.7994 s (-1.43%) | 1.014× | **gain** | IDENTICAL / 0 DRC |
| 12 | krt | `fb_t2q_human` | 3 | 38.7741 `[38.1164..39.4334]` | 3.40% | 37.3930 `[37.2831..37.8530]` | 1.52% | -1.3811 s (-3.56%) | 1.037× | **gain** | IDENTICAL / 0 DRC |
| 13 | krt | `fb_t2q_pairs` | 3 | 56.2537 `[50.0764..56.4485]` | 11.33% | 42.1565 `[40.9904..58.2658]` | 40.98% | -14.0972 s (-25.06%) | 1.334× | **not resolved** | IDENTICAL / 0 DRC |
| 14 | krt | `fb_t2q_pairs2` | 3 | 34.3434 `[33.9726..35.5101]` | 4.48% | 33.6514 `[33.4326..34.3171]` | 2.63% | -0.6920 s (-2.01%) | 1.021× | **not resolved** | IDENTICAL / 0 DRC |
| 15 | krt | `flat_hierarchy` | 4 | 2.3478 `[2.2206..2.4457]` | 9.59% | 2.3503 `[2.2279..2.5128]` | 12.12% | +0.0025 s (+0.11%) | 0.999× | **not resolved** | IDENTICAL / 0 DRC |
| 16 | krt | `glasgow_revC` | 3 | 108.8439 `[103.0290..109.0708]` | 5.55% | 97.4841 `[80.7166..99.4501]` | 19.22% | -11.3598 s (-10.44%) | 1.117× | **gain** | IDENTICAL / 0 DRC |
| 17 | krt | `haasoscope_pro_max_test` | 3 | 29.6840 `[29.5336..30.6790]` | 3.86% | 29.6036 `[29.0855..30.4278]` | 4.53% | -0.0804 s (-0.27%) | 1.003× | **not resolved** | IDENTICAL / 0 DRC |
| 18 | krt | `lvds_converter_dualclk` | 4 | 0.4441 `[0.4075..0.4529]` | 10.22% | 0.4432 `[0.4144..0.4716]` | 12.91% | -0.0009 s (-0.20%) | 1.002× | **not resolved** | IDENTICAL / 0 DRC |
| 19 | krt | `orangecrab_ext_pll` | 3 | 37.1529 `[33.5946..37.1977]` | 9.70% | 36.7969 `[35.3824..47.0902]` | 31.82% | -0.3560 s (-0.96%) | 1.010× | **not resolved** | IDENTICAL / 0 DRC |
| 20 | krt | `qfn_csi_underpad_diff` | 4 | 0.3659 `[0.3517..0.3900]` | 10.47% | 0.3480 `[0.3385..0.3554]` | 4.86% | -0.0179 s (-4.89%) | 1.051× | **not resolved** | IDENTICAL / 0 DRC |
| 21 | krt | `qfn_diffpair_escape` | 4 | 0.1281 `[0.1142..0.1359]` | 16.93% | 0.1327 `[0.1248..0.1461]` | 16.05% | +0.0046 s (+3.59%) | 0.965× | **not resolved** | IDENTICAL / 0 DRC |
| 22 | krt | `qfn_interior_pads` | 4 | 0.1471 `[0.1337..0.1627]` | 19.71% | 0.1396 `[0.1240..0.1604]` | 26.07% | -0.0075 s (-5.10%) | 1.054× | **not resolved** | IDENTICAL / 0 DRC |
| 23 | krt | `qfn_underpad_coupling` | 4 | 0.1273 `[0.1197..0.1332]` | 10.61% | 0.1279 `[0.1165..0.1354]` | 14.78% | +0.0006 s (+0.47%) | 0.995× | **not resolved** | IDENTICAL / 0 DRC |
| 24 | krt | `rp2350_fpga_eensy_prePlane` | 4 | 10.1573 `[9.8003..10.5612]` | 7.49% | 10.4580 `[9.9751..10.9849]` | 9.66% | +0.3007 s (+2.96%) | 0.971× | **not resolved** | IDENTICAL / 0 DRC |
| 25 | krt | `sonde_u` | 4 | 0.3974 `[0.3777..0.4407]` | 15.85% | 0.3629 `[0.3447..0.4000]` | 15.24% | -0.0345 s (-8.68%) | 1.095× | **not resolved** | IDENTICAL / 0 DRC |
| 26 | krt | `splitflap_driver` | 4 | 2.7312 `[2.5873..2.8897]` | 11.07% | 2.7199 `[2.6886..2.7589]` | 2.58% | -0.0113 s (-0.41%) | 1.004× | **not resolved** | IDENTICAL / 0 DRC |
| 27 | krt | `tigard` | 4 | 3.5812 `[3.4771..3.8745]` | 11.10% | 3.5280 `[3.4226..3.7972]` | 10.62% | -0.0532 s (-1.49%) | 1.015× | **not resolved** | IDENTICAL / 0 DRC |
| 28 | krt | `ulx3s` | 3 | 68.2763 `[53.7291..70.4159]` | 24.44% | 64.2666 `[54.4267..69.4871]` | 23.43% | -4.0097 s (-5.87%) | 1.062× | **not resolved** | IDENTICAL / 0 DRC |
| 29 | krt | `watchy` | 4 | 1.1679 `[1.0658..1.3169]` | 21.50% | 1.1925 `[1.0673..1.2407]` | 14.54% | +0.0246 s (+2.11%) | 0.979× | **not resolved** | IDENTICAL / 0 DRC |
| | **demos** | **8-demo total** | | **626.31 s** | | **619.82 s** | | **-6.49 s (-1.04%)** | **1.010×** | | **8/8 IDENTICAL, 0 DRC** |
| | **krt** | **21-KRT total** | | **451.43 s** | | **418.87 s** | | **-32.56 s (-7.21%)** | **1.078×** | | **21/21 IDENTICAL, 0 DRC** |
| | **all** | **29-board grand total** | | **1077.75 s** | | **1038.69 s** | | **-39.05 s (-3.62%)** | **1.038×** | **KEEP** | **29/29 IDENTICAL, 0 DRC** |

## All 29 boards: KiCad 10.0.8 DRC, connectivity, and exact session SHA-256

| # | Suite | Board | KiCad routed | Vias | New DRC | Expansions (all 4 arms) | Normalized `.ses` SHA-256 (prefix) |
|---:|---|---|---:|---:|---:|---:|---|
| 1 | demos | `ecc83-pp` | 20/20 | 0 | 0 | 51,955 | `db4ccc615c964edc` |
| 2 | demos | `interf_u` | 197/200 | 88 | 0 | 28,295,293 | `ba76d0200460aa92` |
| 3 | demos | `pic_programmer` | 125/125 | 5 | 0 | 6,497,388 | `4aa98f3933f96b72` |
| 4 | demos | `StickHub` | 224/226 | 51 | 0 | 3,252,462 | `79d12670e615a054` |
| 5 | demos | `multichannel_mixer-unrouted` | 160/160 (40 off-board) | 41 | 0 | 3,183,005 | `8f98f4276df9236b` |
| 6 | demos | `complex_hierarchy` | 112/112 | 0 | 0 | 1,022,729 | `44892ef2837df550` |
| 7 | demos | `kit-dev-coldfire-xilinx_5213` | 530/534 | 287 | 0 | 116,027,594 | `a1c141b289a30272` |
| 8 | demos | `video` | 1424/1458 | 935 | 0 | 1,162,163,375 | `38f6f42d43e86694` |
| 9 | krt | `cap_chain` | 4/4 | 0 | 0 | 3,252 | `e47d30e3761c0c97` |
| 10 | krt | `esp_prog` | 45/46 | 16 | 0 | 811,564 | `00757bb31dcc218e` |
| 11 | krt | `fb_t2q_fresh` | 120/139 | 116 | 0 | 165,186,639 | `db6bfa17e2ff1c5b` |
| 12 | krt | `fb_t2q_human` | 115/139 | 78 | 0 | 134,491,893 | `2546590ed4890646` |
| 13 | krt | `fb_t2q_pairs` | 120/139 | 116 | 0 | 165,186,639 | `db6bfa17e2ff1c5b` |
| 14 | krt | `fb_t2q_pairs2` | 118/139 | 103 | 0 | 131,317,767 | `98179ac9a3650020` |
| 15 | krt | `flat_hierarchy` | 127/127 | 2 | 0 | 5,616,402 | `4e5316f503ffc00d` |
| 16 | krt | `glasgow_revC` | 701/811 | 308 | 0 | 345,891,501 | `c0d3b0ce1e220d50` |
| 17 | krt | `haasoscope_pro_max_test` | 258/544 | 74 | 0 | 171,484,923 | `cc82f3b9199c31cb` |
| 18 | krt | `lvds_converter_dualclk` | 54/54 | 21 | 0 | 1,491,217 | `d1d580e279b210db` |
| 19 | krt | `orangecrab_ext_pll` | 521/735 | 131 | 0 | 182,433,253 | `b1eb74dcf91c7514` |
| 20 | krt | `qfn_csi_underpad_diff` | 4/4 | 3 | 0 | 1,471,486 | `c10228942541cd81` |
| 21 | krt | `qfn_diffpair_escape` | 1/1 | 0 | 0 | 4 | `161ee78f642c1e56` |
| 22 | krt | `qfn_interior_pads` | 3/3 | 0 | 0 | 38 | `949f6fa61885bc21` |
| 23 | krt | `qfn_underpad_coupling` | 0/0 | 0 | 0 | 0 | `79f21e7192b4685b` |
| 24 | krt | `rp2350_fpga_eensy_prePlane` | 148/227 | 37 | 0 | 48,158,071 | `6670ea9abaf6bdcb` |
| 25 | krt | `sonde_u` | 66/66 | 3 | 0 | 1,088,695 | `ae3d0852637e7e76` |
| 26 | krt | `splitflap_driver` | 201/201 | 122 | 0 | 8,826,666 | `3bb1798df12e73e8` |
| 27 | krt | `tigard` | 267/290 | 105 | 0 | 14,068,434 | `91c3fec7dd4245b6` |
| 28 | krt | `ulx3s` | 613/827 | 177 | 0 | 431,538,635 | `8a1c38a39bb4574a` |
| 29 | krt | `watchy` | 157/192 | 52 | 0 | 5,277,681 | `3bb3b0df659224aa` |
