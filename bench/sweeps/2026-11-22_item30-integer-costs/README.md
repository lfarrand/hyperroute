# Item 30: fixed-point integer search costs and Step 2 bucket queues on Lee's PC (2026-11-22)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 126 GB Windows-reported RAM, Windows 11 Pro, PC in use) with Clang 23.1.6 (`-O3 -DNDEBUG -ffp-contract=off`), Ninja, KiCad 10.0.8 exported DSNs (with `.kicad_pro`/`.kicad_dru` rule flags), and `--large-pages`, against `main` at `9ecbdb9`.

Raw files in this folder:
- [ab_full.json](ab_full.json) — 3-round interleaved `tools/ab_bench.py` run across all 8 KiCad demos (`float`, `int-radix`, `int-fradix`, `int-dial`).
- [per_pass_conflicts.json](per_pass_conflicts.json) — per-pass conflict-net counts for `float` vs `int-radix` (`128/181`) on all 8 demos.
- [screen1_s5_summary.json](screen1_s5_summary.json) — 1-round 8-demo screen of the coarser `32/45` (`-0.56%` diagonal error) unit + `1/16` present congestion.

## Design tested

- **Step 1 (`int-radix`, `128/181`):**
  - `Cost = uint32_t` (`kCostInf = 0xFFFFFFFFu`, `kCostMax = 0xFFFFFFFEu`, keeping `sizeof(NodeRec) == 16`).
  - Cardinal step `kCostUnit = 128` (`1 << 7`), diagonal step `kCostDiag = 181` (`181/128 = 1.4140625`, `-0.011%` vs `sqrt(2)`), exact integer octile heuristic (`(mx - mn)*128 + mn*181`), exact bend costs (`0.25 -> 32`, `0.5 -> 64`, `2.0 -> 256`).
  - `hist_` shrunk from `float` (4 B) to `uint16_t` (2 B) in `1/16` ticks (`0.5 -> 8` exact).
  - `pres_` in `1/256` ticks (`0.5 -> 128` exact, `kPenalisedPres = 1000 -> 256000` exact, capped at `65,536` real = `16,777,216` ticks; widening `pres_` to `uint64_t` capped at `1e9` real on branch `archive/item-30-integer-costs` produced byte-identical sessions on all 8 demos with 0 saturations, max `pres` `2,433.06`, and max cost `2.01%` of `kCostMax`), applied via a single 64×64→128-bit integer multiply (`__int128` / `_umul128`, zero division) and saturating addition.
  - `CoarseHeuristic`, `FineBackwardHeuristic`, and `corridor_search` converted to exact integer costs (eliminating `kHeurRoundSlack`, `kHeurAbsSlack`, and the remaining `1e-4f` stale tolerance in `corridor_search`).
  - Open list unchanged (`RadixHeap` with integer `(f << 32) | node` keys, no float bit-flip).
- **Step 2a (`int-fradix`, byte-identical to `int-radix` on all 8 demos):** 32-bucket `f`-only radix heap (`768 B`, L1-resident) with a 4-byte `QuadHeap32` for exact ascending `node` tie-breaking at `f == cur_f`.
- **Step 2b (`int-dial`, byte-identical to `int-radix` on all 8 demos):** `DialRadixHeap<4096>` epoch circular bucket queue with 4-byte `node` slots, 2-level `tzcnt` bitset, `QuadHeap32` for `f == cur_f`, and overflow `RadixHeap` (a 4-board screen of `DialRadixHeap<512>` was also run and was 1.5%–10% slower).

## 3-round interleaved PC A/B across all 8 demos (`ab_full.json`)

Every Step 2 variant (`int-fradix` and `int-dial`) produced **byte-identical sessions and exact identical expansions to `int-radix`** on all 8 demos.

| board | `float` median s `[range]` (`ns/exp`) | `int-radix` median s `[range]` (`ns/exp`, Δ vs `float`) | `int-fradix` median s (`ns/exp`, Δ vs `int-radix`) | `int-dial` median s (`ns/exp`, Δ vs `int-radix`) | routed `float -> int` | exp Δ |
|---|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0.05 `[0.05..0.05]` (1035.3) | 0.05 `[0.05..0.05]` (998.6, -3.5%) | 0.05 (979.5, -1.9%) | 0.05 (1006.3, +0.8%) | 20 -> 20 | +0.6% |
| `complex_hierarchy` | 0.33 `[0.32..0.34]` (322.7) | 0.31 `[0.30..0.31]` (332.6, +3.1%) | 0.31 (330.7, -0.5%) | 0.32 (340.9, +2.5%) | 112 -> 112 | -8.7% |
| `multichannel_mixer-unrouted` | 1.00 `[0.98..1.19]` (198.1) | 1.05 `[1.00..1.22]` (177.7, -10.3%) | 1.10 (185.3, +4.3%) | 1.09 (183.7, +3.4%) | 160 -> 160 | +18.1% |
| `pic_programmer` | 1.07 `[1.04..1.25]` (200.8) | 0.97 `[0.89..1.08]` (212.7, +5.9%) | 0.91 (198.3, -6.8%) | 1.03 (225.1, +5.8%) | 125 -> 125 | -13.7% |
| `StickHub` | 2.23 `[2.21..2.30]` (337.0) | 1.94 `[1.92..2.02]` (266.1, -21.0%) | 2.01 (275.8, +3.6%) | 1.96 (269.3, +1.2%) | **231 -> 228** | +9.9% |
| `interf_u` | 10.57 `[9.36..10.66]` (184.9) | 7.71 `[6.52..7.92]` (172.9, **-6.5%**) | 7.60 (170.5, -1.4%) | 7.88 (176.6, +2.1%) | **198 -> 193** | -22.0% |
| `kit-dev-coldfire-xilinx_5213` | 54.12 `[48.45..55.00]` (281.2) | 44.15 `[44.05..56.23]` (246.4, **-12.4%**) | 45.04 (251.4, +2.0%) | 44.42 (247.9, +0.6%) | **525 -> 523** | -6.9% |
| `video` | 144.46 `[143.79..165.74]` (202.0) | 134.54 `[134.51..146.75]` (206.6, **+2.3%**) | 137.73 (211.5, +2.4%) | 137.30 (210.8, +2.1%) | **1360 -> 1356** | -8.9% |

*Note on `ns/exp` ranges on the three largest boards (PC in use):*
- `interf_u`: `float` `[163.8..186.5]`, `int-radix` `[146.2..177.5]`, `int-fradix` `[144.3..180.0]`, `int-dial` `[147.5..180.3]` — **not resolved** in `ns/exp` (ranges overlap), and even the medians (-6.5% / -7.8% / -4.5%) are well short of -15%.
- `kit-dev-coldfire-xilinx_5213`: `float` `[251.7..285.7]`, `int-radix` `[245.8..313.8]`, `int-fradix` `[250.9..286.0]`, `int-dial` `[247.1..259.4]` — **not resolved** between `float` and `int-radix`/`int-fradix` (in quiet Round 2, `float = 251.7`, `int-radix = 245.8` (-2.3%), `int-fradix = 250.9` (-0.3%), `int-dial = 247.1` (-1.8%)); none reaches -15%.
- `video`: `float` `[201.1..231.8]`, `int-radix` `[206.5..225.3]`, `int-fradix` `[210.6..248.6]`, `int-dial` `[210.4..235.5]` — **not resolved** (medians +2.3% to +4.7% slower).
- Note on routed counts: `ab_full.json` reports the router's own connection count (prior to KiCad import, which differs slightly from KiCad's count on `StickHub`, `coldfire` and `video`); both `float` and `int-*` ran on the identical DSN and rules.

## Per-pass negotiation convergence (`per_pass_conflicts.json`)

| board | passes `float -> int` | `float` conflict nets per pass | `int-radix` (`128/181`) conflict nets per pass |
|---|---:|---|---|
| `ecc83-pp` | 2 -> 2 | `6, 0` | `6, 0` |
| `complex_hierarchy` | **9 -> 10** | `37, 17, 6, 5, 6, 3, 1, 1, 0` | `37, 17, 5, 4, 2, 2, 2, 2, 1, 0` |
| `multichannel_mixer-unrouted` | **10 -> 11** | `36, 23, 19, 16, 12, 10, 5, 4, 3, 0` | `36, 26, 16, 16, 14, 12, 7, 4, 1, 1, 0` |
| `pic_programmer` | 17 -> 15 | `23, 15, 12, 10, 8, 6, 6, 4, 3, 4, 2, 2, 2, 2, 2, 3, 2` | `23, 14, 11, 8, 7, 6, 5, 3, 2, 2, 2, 3, 2, 2, 2` |
| `StickHub` | 40 -> 15 | `36, 28, ..., 5, 4, 4, 3, 4, 3, 4, 3, 3, 2, 2, 2, 2` | `36, 30, 26, 23, 16, 15, 16, 17, 12, 15, 14, 14, 12, 14, 16` |
| `interf_u` | 19 -> 17 | `94, 63, 57, 53, 49, 47, 46, 43, 41, 47, 44, 44, 39, 42, 41, 40, 46, 43, 41` | `97, 68, 59, 57, 54, 47, 40, 43, 41, 44, 39, 41, 45, 44, 41, 42, 49` |
| `kit-dev-coldfire-xilinx_5213` | 16 -> 13 | `177, 126, 100, 82, 76, 73, 73, 70, 67, 64, 72, 65, 69, 73, 67, 68` | `178, 124, 107, 85, 76, 72, 65, 67, 70, 65, 66, 66, 66` |
| `video` | 15 -> 14 | `344, 306, 282, 265, 241, 231, 229, 227, 213, 220, 218, 228, 230, 222, 227` | `347, 308, 284, 257, 231, 222, 223, 216, 221, 227, 226, 227, 220, 216` |

Coarser `32/45` (`-0.56%` diagonal error, `1/16` pres, [screen1_s5_summary.json](screen1_s5_summary.json), 1-round screen): `interf_u` 198 -> 192, `StickHub` 231 -> 228 (`+75.4%` exp), `multichannel_mixer` 10 -> 11 passes (`+13.5%` exp), `video` 1360 -> 1359 and 15 -> 24 passes (`+44.7%` exp).

## Verdict: not kept (ruled out)

Item 30 fails every clause of its **Done when** bar simultaneously:
1. **Completion:** routed fewer on 4 of 8 demos (`interf_u` -5, `StickHub` -3, `coldfire` -2, `video` -4; -14 total).
2. **Negotiation passes & expansions:** more passes on `complex_hierarchy` (9 -> 10) and `multichannel_mixer` (10 -> 11); expansions outside ±5% on 7 of 8 demos.
3. **Speed (`>= 15%` lower time/expansion on `interf_u` AND `coldfire`):** neither Step 1 nor Step 2 (`FRadixHeap`, `DialRadixHeap<4096>`, `DialRadixHeap<512>`) reached -15% on either board (medians -6.5% to -7.8% on `interf_u`, -10.6% to -12.4% on `coldfire` with overlapping ranges and quiet-round deltas of -0.3% to -2.3%, and +2.3% to +4.7% slower on `video`). Both Step 2 queues were byte-identical to Step 1 and unresolved or slower than `RadixHeap`.

**Larger-board caveat (`AGENTS.md`):** On boards near the 60M-cell cap where `hist_` (`240 MB` at `float`) competes for L3/RAM, shrinking `hist_` to `uint16_t` saves 120 MB without widening `NodeRec` (16 B), though it did not yield a 15% per-expansion speedup on today's demos. Revisiting fixed-point search costs would require a larger-board profile showing `open_list` + FP ALU above ~25% of active CPU and a negotiation schedule that preserves completion under exact integer tie-breaking.
