# Item 181. Sequential stop rule on synthetic tiled video

**Decision:** Retain the current sequential marginal-yield threshold of `40,000,000`
fine expansions per cleared conflict net (four-pass window, pass 10 minimum).
The router defaults stay the same.
These synthetic boards cannot replace qualification on the 29 real boards if a
future change is proposed.

## Test setup

Each pair uses the same binary, DSN, project rules and 32 requested threads.
Each run sets `--no-wide-batch --max-iterations 40 --stall-iterations 6 --profile-budget --progress`.
The pair changes only `--yield-stop-exp`, from `40000000` to `0`.
Zero disables the marginal-yield test.
It does not disable the six-pass stall test.
All eight runs use ordinary pages and no time limit.

The router normally sizes the shared second-chance and repair pool from work
already done.
An early stop can shrink that pool.
For this experiment only, apply [fixed-pool.patch](fixed-pool.patch) to a
separate source archive before you build.
The patch passes the existing floor of `65,000,000` expansions to the test hook
in `GridRouter::run`.
Every arm in all four pairs reported `pool = 65,000,000`.
Never use this build for a release or a default benchmark.

At pass 10 and each later pass, the router compares the best conflict count
four passes earlier with the current best conflict count.
It sums fine negotiation expansions (`Ctx::expansions`) across the last four passes.
Phase totals in `--report` JSON include `coarse_expansions`.
`tools/tail_pricing.py` now subtracts `coarse_expansions` before it computes
`window_expansions`, `window_effective_exp_per_cleared` and stop-rule decisions.
It also disables `window_exp_per_cleared` when `max_exp_per_cleared <= 0`.
That matches `src/router_negotiate.cpp` and `detail::marginal_yield_exceeded`.
On `video-4x` pass 29, passes 26 to 29 spent `702,850,075` fine expansions
(`41,344,122.06` per cleared net over 17 cleared) and `14,371,094` coarse
expansions (`717,221,169` total, or `42,189,480.53` per cleared net).
The stall test takes precedence over the marginal-yield test.

## Timing exclusion

Use all results below for deterministic functional counts only.
Exclude all wall-clock timings.
The PC was in use, and during the `video-2x` current run another session (item 136)
ran three synthetic unit tests (`route_board` on one power-plane case and two
via-span cases) outside the serial slot.
Pass stops, expansion counts, session geometry, KiCad 10.0.9 connection scores
and KiCad 10.0.9 DRC counts are deterministic and unaffected.

## Functional pairs on the PC

The experiment used commit `45cd6f56` with [fixed-pool.patch](fixed-pool.patch),
MinGW GCC 16.2.0 Release, Windows 11 and KiCad 10.0.9 (`kicad-cli` and `pcbnew`
both reported `10.0.9`).
The Ryzen 9 9950X3D2 has 16 cores and 32 logical processors.
The installed `video` demo matched the hashes pinned in `tools/tiled_video.py`.
All pairs use sequential negotiation without global guidance.
Each pair file records pass counters, DSN and session hashes, rule flags and
KiCad 10.0.9 scores.
[summary.json](summary.json) holds the replayed summary across all four sizes.

| Synthetic video | Connections | Stop pass / disabled passes (reason) | Best before / at stop / final disabled | Fine expansions in stop window | `window_effective_exp_per_cleared` | Later best drops | KiCad current / disabled | Lost connections (disabled - current) | Fine negotiation exp saved | Total exp saved (%) | New KiCad DRC (current / disabled) |
|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| [2×](video-2x.json) | 2,916 | 18 / 40 (`baseline_end`) | 383 / 380 / 349 | 253,897,299 | 84,632,433.00 | 10 | 2,795 / 2,790 | -5 | 1,440,480,973 | 1,288,615,175 (34.10%) | 0 / 0 |
| [4×](video-4x.json) | 5,832 | 29 / 37 (`baseline_stall`) | 711 / 694 / 684 | 702,850,075 | 41,344,122.06 | 1 | 5,631 / 5,634 | +3 | 1,062,498,756 | 1,061,792,520 (14.89%) | 0 / 0 |
| [8×](video-8x.json) | 11,664 | 22 / 37 (`baseline_stall`) | 1,528 / 1,517 / 1,466 | 642,160,393 | 58,378,217.55 | 5 | 11,144 / 11,087 | -57 | 2,468,831,008 | 2,292,666,851 (22.13%) | 0 / 0 |
| [16×](video-16x.json) | 23,328 | 40 / 40 (`baseline_end`) | 2,436 / 2,410 / 2,247 (peak pass 30) | — (did not fire) | peak 27,576,821.58 (pass 30, 26 cleared) | 0 | 22,634 / 22,634 | 0 | 0 | 0 (0.00%) | 0 / 0 |
| **Total** | **43,740** | 3 of 4 triggered | — | — | — | **16** | **42,204 / 42,145** | **-59** | **4,971,810,737** | **4,643,074,546 (13.86%)** | **0 / 0** |

Notes on each size:

- **2× (`video-2x`):** The stop rule fired at pass 18 (`3` conflicts cleared in passes 15 to 18).
  The disabled run continued to pass 40 and lowered its best conflict count 10 times (from 380 to 349 at pass 38).
  Even so, the stopped run routed 5 more KiCad-verified connections (`2,795` vs `2,790`) because endgame kept more clean connections (126 vs 118), while saving `1,288,615,175` total expansions (34.10%).
- **4× (`video-4x`):** The stop rule fired at pass 29 (`17` conflicts cleared in passes 26 to 29).
  The disabled run improved once more at pass 31 (694 to 684) and then stalled at pass 37.
  The stopped run saved `1,061,792,520` total expansions (14.89%) and traded 3 KiCad connections (`5,631` vs `5,634`), at a cost of `353,930,840` total expansions per connection.
- **8× (`video-8x`):** The stop rule fired at pass 22 (`11` conflicts cleared in passes 19 to 22).
  The disabled run improved 5 more times (1,517 to 1,466 at pass 31) and stalled at pass 37.
  The stopped run routed 57 more KiCad-verified connections (`11,144` vs `11,087`) because whole-board second-chance detours recovered more incomplete nets (63 vs 27), while saving `2,292,666,851` total expansions (22.13%).
- **16× (`video-16x`):** The stop rule did not fire.
  Every four-pass window cleared between 26 and 615 conflict nets, so `window_effective_exp_per_cleared` peaked at `27,576,821.58` at pass 30 (well below `40,000,000`).
  Both arms ran 40 passes with identical `12,244,103,002` total expansions and identical `22,634 / 23,328` KiCad connections.
  The two `.ses` files differ only on line 1 (`(session current.ses` vs `(session disabled.ses`); every route line after line 1 is byte-identical.

## Counterfactual threshold replay

Replaying the four disabled traces across candidate thresholds in `tools/tail_pricing.py`
shows why `40,000,000` stays the right operating point:

| Threshold (fine exp / cleared) | 2× stop (fine neg saved) | 4× stop (fine neg saved) | 8× stop (fine neg saved) | 16× stop (fine neg saved) |
|---:|---|---|---|---|
| 20,000,000 | pass 16 (1.57B) | pass 15 (3.13B) | pass 15 (3.64B) | pass 20 (3.47B) |
| 25,000,000 | pass 16 (1.57B) | pass 18 (2.72B) | pass 17 (3.29B) | pass 30 (1.64B) |
| 30,000,000 | pass 16 (1.57B) | pass 19 (2.59B) | pass 22 (2.47B) | pass 40 (none) |
| **40,000,000 (current)** | **pass 18 (1.44B)** | **pass 29 (1.06B)** | **pass 22 (2.47B)** | **pass 40 (none)** |
| 50,000,000 | pass 18 (1.44B) | pass 30 (0.92B) | pass 22 (2.47B) | pass 40 (none) |
| 60,000,000 | pass 18 (1.44B) | pass 30 (0.92B) | pass 27 (1.64B) | pass 40 (none) |
| 80,000,000 | pass 18 (1.44B) | pass 30 (0.92B) | pass 27 (1.64B) | pass 40 (none) |
| 100,000,000 | pass 19 (1.36B) | pass 30 (0.92B) | pass 27 (1.64B) | pass 40 (none) |

## Why the evidence supports retaining 40,000,000

1. **No premature stop on larger boards.**
   A fixed `40,000,000` threshold does not trigger too early as tile count grows.
   On `video-16x` (23,328 connections), total conflict reductions per window grow
   faster than fine expansions per pass, so `window_effective_exp_per_cleared`
   stays below `27.6M` through pass 40.
2. **Large expansion savings with a net connection gain.**
   Across all four sizes, the current threshold saved `4,643,074,546` total
   expansions (`13.86%`), routed `59` more KiCad-verified connections
   (`42,204` vs `42,145`) and produced `0` new KiCad 10.0.9 DRC violations.
   The only size that lost connections (`4×`, `-3`) saved `353.9M` total
   expansions per traded connection.
3. **No clear benefit from raising or lowering the threshold.**
   Lowering the threshold to `25M` or `20M` cuts `16×` negotiation early while it
   still clears 26 or more conflict nets per window.
   Raising the threshold to `60M`–`100M` gives back `0.15B` to `0.98B` fine
   negotiation expansions on `4×` and `8×` without a proven connection gain.

## What the saved S14 data showed

[S14](../2026-12-15_s14-tiled-video-two-level/results.json) used KiCad 10.0.8
and commit `7e99333f`.
At that commit, `wide_batch` was false by default.
Only five tiled runs used sequential negotiation.
Four used global guidance.
Keep the 2× run without guidance separate from that series.
Exclude all 14 wide-batch runs, including the untiled controls.

S14 kept total expansions for each pass and omitted `coarse_expansions`.
Each price in [screen.json](screen.json) is therefore an inclusive upper bound.

| Synthetic video | Global guidance | Possible window | Best before | Best after | Best at end |
|---|---|---|---:|---:|---:|
| 2× | Off | 19 to 22 | 397 | 392 | 376 |
| 2× | On | 14 to 17 | 514 | 512 | 500 |
| 4× | On | 23 to 26 | 1,008 | 1,008 | 1,008 |
| 8× | On | 18 to 21 | 2,205 | 2,200 | 2,142 |
| 16× | On | 21 to 24 | 4,327 | 4,321 | 4,265 |

## Replay and repeat the comparison

Replay all four saved pairs offline (no router or KiCad needed):

```powershell
$study = 'bench/sweeps/2026-12-19_item181-tiled-yield'
python "$study/replay.py" --summary
python "$study/replay.py" "$study/video-2x.json"
python "$study/replay.py" "$study/video-4x.json"
python "$study/replay.py" "$study/video-8x.json"
python "$study/replay.py" "$study/video-16x.json"
python "$study/replay.py"
python tests/python/test_tail_pricing.py
python tests/python/test_tiled_yield.py
```

To collect fresh pairs on native Windows, start in a clean source archive, use
an external `$work` folder and reserve the serial router lock `$lockPath`:

```powershell
$study = 'bench/sweeps/2026-12-19_item181-tiled-yield'
$kc = 'C:/Program Files/KiCad/10.0'
$env:PATH = "$kc/bin;$env:PATH"
python tools/tiled_video.py "$kc/share/kicad/demos/video" "$work/boards"
git apply "$study/fixed-pool.patch"
cmake -S . -B "$work/build" -G Ninja -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++
cmake --build "$work/build" --target hyperroute --parallel 2

$lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None')
try {
    foreach ($size in 2,4,8,16) {
        & "$kc/bin/python.exe" "$study/collect.py" "$work/build/hyperroute.exe" "$work/boards" "$work/runs" $size
        if ($LASTEXITCODE) { throw "Collection failed at $size tiles" }
    }
} finally {
    $lock.Dispose()
}
```
