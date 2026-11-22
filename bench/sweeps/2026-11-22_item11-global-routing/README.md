# Plan item 11: congestion-aware global routing (`--global-route`)

**Date:** 2026-11-22  
**Machine:** Lee's PC — AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 125.6 GB RAM, Windows 11 Pro (**PC in use**).  
**Toolchain:** Clang 23.1.6 (`-O3 -ffp-contract=off`), Ninja, KiCad 10.0.8, `--large-pages` on all runs.  
**Base commit:** `main` = `a29d38c` (Item 33 merged on top of Item 10 `ea758fa` / Item 9 `354b529`; baseline `pc/0003` routes identically).

## Summary

Plan item 11 adds a standalone, deterministic PathFinder-style negotiated global router (`src/global_router.hpp`, `src/global_router.cpp`) behind `--global-route` (off by default). Its `GlobalGraph` is parameterized by boundary capacities, per-cell via capacities and cell size, and exposes `GlobalGraph::coarsen()` and `GlobalRouter::lower_cells()` for multi-level stacking (plan item 31).

On all 8 KiCad 10.0.8 demos (`run_final.json`, also filed as canonical non-default PC record `pc/0004` in `bench/history/pc/` and `docs/BENCHMARK_HISTORY.md`), `--global-route` produces **0 new KiCad DRC violations on every board**, is **byte-identical across 32 threads and 1 thread** (`det_global.json`), and leaves default routing (`--no-global-route`) 100% unchanged on all 8 demos.

It stays **opt-in** because no tested design met every bar of Item 11's **Done when** simultaneously:
- On `video`, clean adaptive corridors (`v4b`, merged) cut total expansions by **40.9%** (`715.0M -> 422.8M`, negotiation `-57.1%`) and cut wall time by **1.36x** (`149.09 s -> 109.35 s` median, 3 rounds interleaved), crossing the `-40%` bar at the cost of **5 connections** (`1342/1458` vs `1347/1458`).
- On `pic_programmer` (`125/125`, same 9 vias) it cuts expansions by **39.6%** (`1.39x` faster) and on `multichannel_mixer` (`160/200`) by **23.5%** (`1.14x` faster); `ecc83-pp` and `StickHub` are below the 250k cell/layer threshold and skip global routing identically.
- On 2-layer `interf_u` (142 tight 254–264 µm channels), every one of the 8 tested global-routing variants lost 3–9 connections (`189–195/200` vs `198/200`), because 1 mm coarse capacities cannot distinguish 2-layer pin-to-pin topological traps.

## Full 8-demo KiCad 10.0.8 round trip (`run_final.json` vs `pc/0003`)

All runs with `--large-pages`, 32 threads, pours stripped, KiCad 10.0.8 DRC.

| board | grid cells/L | base routed | `--global-route` routed | base exp | `--global-route` exp | exp Δ | neg exp Δ | coarse nodes | coarse exp | coarse (s) | vias (base -> glob) | new DRC |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 56,224 | 20/20 | 20/20 | 51,968 | 51,968 | +0.0% | +0.0% | 0 | 0 | 0.00 | 0 -> 0 | 0 |
| `interf_u` | 503,571 | 198/200 | 189/200 | 57,178,706 | 62,259,943 | +8.9% | -62.6% | 28,290 | 277,312 | 0.03 | 77 -> 103 | 0 |
| `pic_programmer` | 637,177 | 125/125 | 125/125 | 5,311,093 | 3,208,813 | **-39.6%** | -52.2% | 35,490 | 233,757 | 0.03 | 9 -> 9 | 0 |
| `StickHub` | 133,340 | 224/226 | 224/226 | 6,632,984 | 6,632,984 | +0.0% | +0.0% | 0 | 0 | 0.00 | 65 -> 65 | 0 |
| `multichannel_mixer-unrouted` | 1,232,075 | 160/200 | 160/200 | 5,026,043 | 3,844,417 | **-23.5%** | -35.9% | 24,864 | 30,271 | 0.01 | 34 -> 41 | 0 |
| `complex_hierarchy` | 326,400 | 112/112 | 112/112 | 1,020,459 | 1,363,103 | +33.6% | -3.9% | 18,190 | 61,658 | 0.01 | 3 -> 4 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 2,023,525 | 516/534 | 515/534 | 192,474,031 | 171,604,169 | **-10.8%** | -27.3% | 56,784 | 522,630 | 0.09 | 297 -> 337 | 0 |
| `video` | 4,068,545 | 1347/1458 | 1342/1458 | 715,031,871 | 422,821,560 | **-40.9%** | **-57.1%** | 135,648 | 4,061,586 | 0.51 | 707 -> 746 | 0 |
| **total** | | **2702/2875** | **2687/2875** | **982,727,155** | **671,786,957** | **-31.6%** | | | | | **1192 -> 1305** | **0** |

## 3-round interleaved PC A/B (`summary.json`, `runs.jsonl`)

`tools/ab_bench.py --demos --rounds 3` comparing `default` (`--large-pages`) vs `global` (`--global-route --large-pages`), 32 threads, Clang 23.1.6, PC in use. Every board produced identical sessions and expansion counts across all 3 runs of each variant.

| board | `default` median `[min..max]` (s) | `global` median `[min..max]` (s) | `global` vs `default` | exp Δ |
|---|---:|---:|---|---:|
| `ecc83-pp` | 0.04 `[0.04..0.05]` | 0.04 `[0.04..0.04]` | 0.93x (not resolved; skipped) | 0.0% |
| `interf_u` | 8.71 `[8.60..10.29]` | 9.56 `[9.13..10.71]` | 0.91x (not resolved) | +8.9% |
| `pic_programmer` | 1.09 `[1.06..1.11]` | 0.78 `[0.74..0.90]` | **1.39x (faster)** | -39.6% |
| `StickHub` | 1.98 `[1.98..2.09]` | 2.05 `[1.89..2.08]` | 0.96x (not resolved; skipped) | 0.0% |
| `multichannel_mixer-unrouted` | 0.99 `[0.96..1.07]` | 0.87 `[0.84..0.92]` | **1.14x (faster)** | -23.5% |
| `complex_hierarchy` | 0.27 `[0.26..0.34]` | 0.39 `[0.39..0.48]` | 0.70x (slower) | +33.6% |
| `kit-dev-coldfire-xilinx_5213` | 47.95 `[47.82..58.06]` | 48.38 `[42.43..49.60]` | 0.99x (not resolved) | -10.8% |
| `video` | 149.09 `[142.61..155.97]` | 109.35 `[108.14..111.59]` | **1.36x (faster)** | -40.9% |
| **sum of medians** | **210.12** | **171.41** | **1.23x (-38.71 s)** | **-31.6%** |

## Design-space sweep (`v1`–`v8`, screens and 8-board runs)

All variants produced 0 new KiCad DRC violations on every board run.

| variant | design | scope | `video` routed (`>=1347`) | `video` exp (`<=429M`) | `coldfire` routed / exp | `interf_u` routed / exp | `pic_prog` exp |
|---|---|---|---:|---:|---|---|---:|
| `main` (`pc/0003`) | baseline (no global route) | 8 demos | 1347 | 715.0M | 516 / 192.5M | 198 / 57.2M | 5.31M |
| `v1` | 2D `R=2`, soft layer bias `1.25x`, replan /3, unbounded coarse A* | 8 demos | **1357** (+10) | 1,324.5M (329M glob) | **524** (+8) / 246.2M | 192 / 77.7M | 8.29M |
| `v2` | fast bounded weighted coarse A* (`1.5x`, 5.2M glob), 3D 1-layer `R=1` passes 1–8 -> 2D `R=1` | 8 demos | 1337 | 834.4M | 515 / 236.1M | 195 / 81.8M | 4.70M |
| `v3` | pair-3D `{l, l^1}` diamond `R=1` passes 1–12 -> 2D, replan pass 3 only (bare DSN screen) | 4-board screen | 1352* | 829.4M | 524* / 238.6M | 188* / 52.5M | 4.84M |
| `v4` | 2D adaptive `R=0/R=1` (`>=75%` cap hotspot) + 90° inner-corner smoothing + skip if `corr >= win` | 8 demos | **1350** (+3) | 732.4M | 513 / 212.5M | 189 / 47.7M | 4.84M |
| **`v4b` (merged)** | same as `v4`, strict overflow hotspot (`load > cap \|\| hist > 1.5`) | **8 demos + 3-round A/B** | 1342 (-5) | **422.8M (-40.9%)** | 515 / **171.6M** (-10.8%) | 189 / 62.3M | **3.21M** (-39.6%) |
| `v5` | `v4b` + `min_win=60k` + fine-grid conflict feedback to `replan` | 4-board screen | 1322 | 647.9M | **517** (+1) / **160.9M** (-16.4%) | 190 / 69.2M | 3.67M |
| `v6` | `v4b` only on `big` (`>250k`) windows | 4-board screen | 1341 | 619.7M | 509 / 185.9M | 193 / 48.7M | 5.09M |
| `v7` | Stage A (`v4b`) -> Stage B (`>250k` `R=1`, release `<=250k`) on stall | 4-board screen | **1355** (+8) | 804.9M | **521** (+5) / 197.6M | 193 / 58.0M | 4.74M |
| `v8` | `v7` + corner-graph corridor geodesic heuristic `h_corr` | 4-board screen | 1325 | 980.1M | 509 / 253.7M | 193 / 63.3M | 4.33M |

## Determinism (`det_global.json`)

`tools/determinism.py --threads 32 --project-rules -- --global-route --large-pages`: 2 runs at 32 threads + 1 run at 1 thread gave byte-identical `.ses` SHA-256 hashes, routed counts, expansions and search counts on `pic_programmer` (`3,208,813` exp), `interf_u` (`62,259,943` exp) and `kit-dev-coldfire-xilinx_5213` (`171,604,169` exp). In the 3-round A/B, all 3 runs of `video` under `--global-route` were also byte-identical (`422,821,560` exp).

## Files in this folder

- `run_final.json` — full 8-demo KiCad 10.0.8 round-trip JSON (routed counts, DRC, phases, `work.global_*`).
- `summary.json` — 3-round interleaved PC A/B summary (`default` vs `global`, `--large-pages`).
- `runs.jsonl` — all 48 individual A/B run rows (wall s, CPU s, expansions, session SHA-256).
- `det_global.json` — 32-thread vs 1-thread determinism check with `--global-route`.
