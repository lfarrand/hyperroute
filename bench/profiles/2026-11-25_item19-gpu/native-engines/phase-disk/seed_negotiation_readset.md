# Exact A* occupancy read-set bound on video negotiation

Restricting occupancy validation from the full read-grown bounding box `[x0..x1] × [y0..y1]` to **only the exact `(l, x, y)` cells actually read by A*** (`count_` at planar probes, source disks and via checks) still misses every half-negotiation and whole-video target at scalar worker speed. Although selected negotiation searches touch only **26.27%** of their bounding-box layer tiles (18.63% across all 19,225 negotiation windows; 894,203,890 cell reads total), **3,122 of 6,276** selected windows still read at least one modified active `count_` cell from the immediately preceding batch even when granting private current-batch rip-ups, unconstrained same-pass lookahead, and full occupancy independence on Pass 1 (`pres_ == 0`). Across the six StudyPC reference clocks with unlimited 1× workers, negotiation still requires at least **42.884–46.113 s** (`+6.084` to `+6.491 s` over the half-phase targets of `36.796–39.622 s`), and whole video needs at least **57.519–61.508 s** (`+15.522` to `+19.511 s` over `41.997 s`) with every non-negotiation selected suffix instantaneous. [Per-window read sets](seed_negotiation_readset_windows.csv) · [Horizon counts](seed_negotiation_readset_horizons.csv) · [Six-trial deadline floors](seed_negotiation_readset_deadlines.csv) · [Bounding-box value audit](seed_negotiation_values.md)

## Six-trial negotiation and whole-process floors

All rows use private current-batch rip-ups (proven zero violations across all 228,148 earlier same-pass batch pairs), per-window snapshot selection, full same-pass lookahead (`H = pass`), and unlimited scalar-speed workers.

| Original clock | Half-neg. target (s) | Box tile-stamp floor (s) | Box cell-value floor (s) | Read-set `count_` cell floor (s) | Read-set `count_` + Pass 1 free floor (s) | Whole floor, other suffixes free (s) |
|---|---:|---:|---:|---:|---:|---:|
| HIP 1 | 39.414 | 51.180 | 49.383 | 46.126 | 45.821 | 61.508 |
| CPU 1 | 39.164 | 50.884 | 49.103 | 45.878 | 45.560 | 60.767 |
| CPU 2 | 39.622 | 51.583 | 49.769 | 46.443 | 46.113 | 61.348 |
| HIP 2 | 37.779 | 49.107 | 47.389 | 44.269 | 43.978 | 58.417 |
| HIP 3 | 37.211 | 48.378 | 46.647 | 43.567 | 43.295 | 57.519 |
| CPU 3 | 36.796 | 47.928 | 46.224 | 43.186 | 42.884 | 57.787 |

## Progression from bounding-box stamps to exact A* read sets

Every negotiation window on `video` runs with `margin_map() == false` (reading `count_` only, never `count_m_`), and all 1,458 Pass 1 windows run with `pres_ == 0.0f` (where occupancy does not affect edge or via costs). Even dropping unused `count_m_` updates and checking only cells actually read by A*, over half of selected negotiation suffix time remains causally coupled to batch `b - 1`:

| Criterion (`H = pass`, private rip-ups) | Scope | Early selected (`/ 6,276`) | Early suffix (s) | Unlimited 1× neg. floor (s) | Whole floor, other suffixes free (s) | 1×3× worker neg. floor (s) |
|---|---|---:|---:|---:|---:|---:|
| `priv_stamp` | Box 8×8 tile stamps | 1,867 | 11.296–12.072 | 47.928–51.583 | 62.601–66.866 | 21.108–22.747 |
| `priv_tile` | Box 8×8 `(count_, count_m_)` | 2,329 | 14.017–14.996 | 46.300–49.844 | 60.955–65.145 | 20.930–22.562 |
| `priv_cell` | Box clipped `[x0..x1] × [y0..y1]` | 2,364 | 14.165–15.149 | 46.224–49.769 | 60.870–65.070 | 20.927–22.559 |
| `priv_read_tile` | Read 8×8 `(count_, count_m_)` | 2,853 | 18.023–19.295 | 43.589–46.911 | 58.197–62.244 | 20.656–22.288 |
| `priv_read_tile_active` | Read 8×8 `count_` only | 2,874 | 18.175–19.464 | 43.500–46.809 | 58.109–62.148 | 20.622–22.260 |
| `priv_read_cell_both` | Read cells `(count_, count_m_)` | 2,950 | 18.861–20.193 | 43.217–46.480 | 57.822–61.846 | 20.596–22.237 |
| `priv_read_cell_active` | Read cells `count_` only | 2,964 | 19.058–20.408 | 43.186–46.443 | 57.790–61.813 | 20.592–22.231 |
| `priv_read_cell_pres` | Read cells `count_` + Pass 1 free | 3,154 | 20.053–21.515 | 42.884–46.113 | 57.519–61.508 | 20.592–22.231 |
| `priv_read_cell_pres` (whole net) | One common snapshot per net batch | 1,790 | 12.787–13.741 | 45.282–48.722 | 59.932–64.085 | 20.788–22.415 |

Because this bound ignores corridor coarse-search occupancy reads (`cx.corr_on` is active on 12,035 of 19,225 negotiation windows), preparation, validation and discard costs, and checks only the fine A* read set, it is a strict optimistic lower bound on exact same-pass speculative pre-issue at scalar worker speed.

## Whole-window critical path from pop 0 (zero 8,192-pop prefix, zero non-fine overhead)

Removing the 8,192-pop CPU prefix and allowing speculative workers to run **all 19,225 negotiation windows from pop 0 to finish** whenever their exact A* read set is unchanged — while granting **zero time** to all `8.875–9.603 s` of non-fine negotiation work (coarse corridor search, stamping, conflict counting) and unlimited 1× workers — still leaves a fine-window critical path of **47.681–51.304 s** under `priv_read_cell_pres` (`+10.885` to `+11.682 s` over every half-negotiation target, or **56.556–60.907 s** including non-fine work). Under `priv_read_cell_active` the fine-only critical path is **49.090–52.900 s** (`57.966–62.503 s` with non-fine work). [Whole-window critical-path table](seed_negotiation_readset_whole_windows.csv)

## Correctness capture and reproduction

One single-threaded scalar correctness route ran on the Mac (`Apple clang 21.0.0`, 158.105 s wall time; Mac diagnostic only, not a project speed measurement) from the pinned archived scalar source (`5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602`) on the pinned video export (`24b73ce27ab69e0894a2ab4c74e01bb54c53807b32fe9ed79a9e58d475647471`). Every one of the 894,203,890 recorded cell reads verified strictly inside its window’s read-grown bounding box `[x0..x1] × [y0..y1]`. The emitted `snapshot.tsv` matched StudyPC’s archived `snapshot.tsv` and [mac-negotiation-values.zip](mac-negotiation-values.zip) byte for byte (`6563ef2a8430981dbbecdcf09148c897fb6ff67f6bc166739c8bf3c4fea614ab`), all 22,410 ordered fine windows and the complete non-time logical report (37,011 searches, 715,034,267 expansions) matched scalar, the canonical session hash matched `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`, and fresh KiCad 10.0.8 import on the same-export project reported 1,347/1,458 routed, 5,371 tracks, 707 vias and zero new DRC violations. The Mac routing slot was released on completion.

Run from this directory with Python 3 and NumPy:

```sh
python3 -B -m unittest -v seed_negotiation_readset_test
python3 -B seed_negotiation_readset_verify.py
```

The raw archive [mac-negotiation-readset.zip](mac-negotiation-readset.zip) (`17,501,680` bytes, SHA-256 `526a9a8f7c6cbb250b844d2ac09276dbacfdbbd192b5c2377ef09e071bdeeb07`) contains `readset.bin`, `snapshot.tsv`, route outputs, process censuses, build pin, fresh KiCad import receipt and member SHA-256 manifest. [Audit summary](seed_negotiation_readset_audit.json) · [Capture hook](seed_negotiation_readset_capture.hpp) · [Mac runner](seed_negotiation_readset_run.py) · [Analyzer](seed_negotiation_readset.py) · [Verifier](seed_negotiation_readset_verify.py) · [Unit tests](seed_negotiation_readset_test.py)
