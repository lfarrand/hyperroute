# Step C2: Plan item 40 closeout (2026-12-13)

Closes **plan item 40** (*Paths the search accepts and the conflict count refuses*) and executes
**Step C2** of `docs/NEXT_STEPS.md` on `origin/main` at `25380761` (after PR #113 and PR #112,
matching [PC record 0015](../../history/pc/0015_2026-12-13_pr-112-item-40-check-agreement-on-windows_1e6664f.json)).

Two follow-ups remained after PR #112 merged:

1. Move `--explain-unrouted` to run **after `pull_tight`** (`smoothing`) in its own `explain`
   phase against the post-smoothing copper that the exported session actually holds, keeping
   default routing byte-identical, confirming `reverse-only = 0` on all 8 demos, and re-checking
   the two `video` pads (`/DQ6` `U10-99` and `/TVI1` `U24-107`) that PR #112 reported with an
   unused conflict-free path.
2. Run `RouterOptions::self_check` over **`video`** and all other 7 KiCad demos, recording
   `forward_reverse = 0` and zero total self-check failures on every demo.

Saved artifacts in this folder:

- [gaps.json](gaps.json): verbatim `tools/gap_report.py` output across all 8 KiCad demos after
  moving `--explain-unrouted` post-`pull_tight`.
- [self_check.json](self_check.json): per-board `RouterOptions::self_check` counts, routing and
  explain expansion counts, verifier / `copper_connected()` checks, and `.ses` SHA-256 identity
  checks across all 8 KiCad demos (including `video`).

## Provenance

- **Base commit:** `2538076137e86296bb187fab0cb4c12d9ab5e194` (`origin/main`, 2026-12-13; branch later merged with docs/dashboard-only `origin/main` `e888f58a` with zero router source changes).
- **Compiler & build:** `AMD clang version 24.0.0git (https://github.com/ROCm/llvm-project.git 522f87a2aede45bb5060a6a1972ac45945c07138)`,
  target `x86_64-pc-windows-msvc`, Ninja, `Release` (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`),
  built outside the clone.
- **KiCad:** `10.0.8` (`pcbnew` Python module and `kicad-cli`).
- **Machine:** Lee's PC — Windows 11 Pro (`10.0.26300`), AMD Ryzen 9 9950X3D2 (16 cores, 32 threads),
  128 GB RAM installed (126 GB usable reported by Windows).
- **Timing note (NOT speed evidence):** All runs executed while Lee's PC was shared with parallel
  sessions. Wall-clock times are not speed measurements and no speedup is claimed.

## Default routing byte-identity and agreement with `pc/0015`

With `--explain-unrouted` off, routing runs identically to `origin/main` (`25380761`) and
`pc/0015`: no `explain` phase is added, no wire snapshot is taken, and every demo produces the
exact same `.ses` bytes and exact same routing expansions. With `--explain-unrouted` on, the
exported `.ses` is byte-identical to the default run and to `pc/0015` / Step C1, and every
non-`explain` phase matches `pc/0015` to the single expansion:

| board | routed (KiCad) | off-board | new DRC | vias | track (mm) | routing exp (= `pc/0015`) | post-smooth `explain` exp | wires straightened | `.ses` SHA-256 (16 hex, = plain & `main`) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | 20/20 | 0 | 0 | 0 | 206.0 | 51,955 | +0 | 3 | `5ac6e1e20abe4863` |
| interf_u | 197/200 | 0 | 0 | 88 | 4,613.5 | 28,295,293 | +1,441,238 | 119 | `9c43844c79abccca` |
| pic_programmer | 125/125 | 0 | 0 | 5 | 1,791.0 | 6,497,388 | +0 | 44 | `f117a09b90b0a7df` |
| StickHub | 224/226 | 0 | 0 | 51 | 500.4 | 3,252,462 | +6,048 | 66 | `82e895f211c898a1` |
| multichannel_mixer-unrouted | 160/160 | 40 | 0 | 41 | 1,702.6 | 3,183,005 | +0 | 43 | `05b07cc65689a5f1` |
| complex_hierarchy | 112/112 | 0 | 0 | 0 | 1,189.2 | 1,022,729 | +0 | 35 | `58270f4e4f651093` |
| kit-dev-coldfire-xilinx_5213 | 530/534 | 0 | 0 | 287 | 7,772.5 | 116,027,594 | +1,538,727 | 304 | `9a5311637b8df5ae` |
| video | 1,424/1,458 | 0 | 0 | 935 | 32,132.7 | 1,162,163,375 | +100,931,284 | 1,022 | `d8667a539a740314` |
| **Total** | **2,792/2,835** | **40** | **0** | **1,407** | **49,907.9** | **1,320,493,801** | **+103,917,297** | **1,636** | all 8 byte-identical |

## `self_check` across all 8 KiCad demos (including `video`)

Run with `RouterOptions::self_check = true` and `explain_unrouted = true` using each demo's exact
KiCad project rules (as passed by `tools/kicad_roundtrip.py`). `check_maps()` also runs directly
after `sync_smoothed_copper()` inside `explain_unrouted_nets()`, confirming the re-stamped
post-`pull_tight` occupancy maps, 2D via maps, net boxes and exact-copper index agree with
`states_[ni].conns`. Every demo passed `verify_routes()` with 0 violations, `copper_connected()` on
every complete on-board net, and produced a `.ses` byte-identical to default `hyperroute`:

| board | routed | routing exp (= `pc/0015`) | `self_check.runs` | `class_compared` | `conflict_counts` | `introduced` | `occupancy` | `site_maps` | `net_boxes` | `class_tests` | `forward_reverse` | `failures` | `.ses` = plain |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | 20/20 | 51,955 | 6 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| interf_u | 197/200 | 28,295,293 | 230 | 5,887,988 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| pic_programmer | 125/125 | 6,497,388 | 36 | 3,020,799 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| StickHub | 224/226 | 3,252,462 | 98 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| multichannel_mixer-unrouted | 160/160 | 3,183,005 | 48 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| complex_hierarchy | 112/112 | 1,022,729 | 11 | 2,123,590 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| kit-dev-coldfire-xilinx_5213 | 530/534 | 116,027,594 | 363 | 98,243,975 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| video | 1,424/1,458 | 1,162,163,375 | 1,346 | 3,581,482 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** | yes |
| **Total** | **2,792/2,835** | **1,320,493,801** | **2,138** | **112,857,834** | **0** | **0** | **0** | **0** | **0** | **0** | **0** | **0** | **8/8 yes** |

## Post-`pull_tight` `--explain-unrouted` cause breakdown (all 8 demos)

Classified by `tools/gap_report.py` on the post-`pull_tight` run (`gaps.json`):

| board | routed / total | off-board excluded | new DRC | on-board open | `no-blocker` | `reverse-only` | `fine-pitch` | `congestion` | `no-terminal` / `boxed-in` / `limit` / `reader` / `indeterminate` |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20 / 20 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| interf_u | 197 / 200 | 0 | 0 | 3 | 1 | 0 | 0 | 2 | 0 |
| pic_programmer | 125 / 125 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| StickHub | 224 / 226 | 0 | 0 | 2 | 0 | 0 | 1 | 1 | 0 |
| multichannel_mixer-unrouted | 160 / 160 | 40 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| complex_hierarchy | 112 / 112 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | 530 / 534 | 0 | 0 | 4 | 1 | 0 | 2 | 1 | 0 |
| video | 1,424 / 1,458 | 0 | 0 | 34 | 9 | 0 | 24 | 1 | 0 |
| **Total (post-`pull_tight`)** | **2,792 / 2,835** | **40** | **0** | **43** | **11** | **0** | **27** | **5** | **0** |
| *Pre-`pull_tight` (Step C1, `25380761`)* | *2,792 / 2,835* | *40* | *0* | *43* | *8* | *0* | *29* | *6* | *0* |

- **`reverse-only` is `0` across all 8 demos on post-`pull_tight` copper.**
- Reconciliation quality: `0` unmatched explanations, `0` router-only explanations, `0` ambiguous
  edges, `0` indeterminate edges across all 8 demos (all 43 on-board KiCad DRC edges matched 1-to-1
  by endpoint).

### What changed when checking post-`pull_tight` copper (7 of 43 open connections)

`pull_tight` straightened 1,636 wires across the 8 demos (1,022 on `video`, 304 on `coldfire`, 119
on `interf_u`, 66 on `StickHub`). Checking the final smoothed geometry reclassified 7 of the 43
open connections relative to pre-`pull_tight` Step C1:

| board | net | pad | pre-`pull_tight` (C1) | post-`pull_tight` (C2) | post-`pull_tight` path / blockers |
|---|---|---|---|---|---|
| `interf_u` | `/PC-A3` | `BUS1-59` | `congestion` (33 fwd / 30 rev, 4 blockers) | **`no-blocker`** | 322.591 mm, 2 vias, 0 blockers (verified KiCad DRC-clean below) |
| `video` | `/DQ6` | `U10-99` | `no-blocker` (40.528 mm, 4 vias) | **`fine-pitch`** | 28.403 mm, 1 via; 27 fwd / 28 rev (`/DQ7` 18/18, `/TVG5` 9/10) |
| `video` | `/CLKCDA` | `U24-76` | `no-blocker` (191.482 mm, 4 vias) | **`fine-pitch`** | 197.051 mm, 6 vias; 47 fwd / 46 rev (`/RAS4-` 24/24, `/TVR0` 9/9, `/CAS2-` 7/7, `/TVR1` 7/6) |
| `video` | `/TVRAM29` | `U22-60` | `fine-pitch` (16 fwd / 14 rev, `GND`, `/TVRAM27`) | **`no-blocker`** | 104.699 mm, 2 vias, 0 blockers |
| `video` | `/RDCDA-` | `U23-72` | `fine-pitch` (110 fwd / 104 rev, 10 blockers) | **`no-blocker`** | 285.827 mm, 9 vias, 0 blockers |
| `video` | `/PTBE-0` | `U23-20` | `fine-pitch` (17 fwd / 33 rev, 4 blockers) | **`no-blocker`** | 67.701 mm, 5 vias, 0 blockers |
| `video` | `/PTBE-0` | `U24-158` | `fine-pitch` (18 fwd / 10 rev, 2 blockers) | **`no-blocker`** | 58.038 mm, 5 vias, 0 blockers |

- **Independent KiCad 10.0.8 verification of `interf_u` `BUS1-59`:** exporting the final routed
  `interf_u.routed.kicad_pcb` back to DSN and running `hyperroute --incremental --only-nets /PC-A3`
  at the 1 µm track-to-track margin (`--clearance-margin-um 1`) routes `BUS1-59` cleanly; re-importing
  into KiCad 10.0.8 passes DRC with **0 violations** and reduces `interf_u` unconnected items from
  3 to 2 (`198/200`). This confirms that `pull_tight` genuinely opened a legal channel that did not
  exist before smoothing.

### Resolution of the two historical `video` pads from PR #112

`docs/PLAN.md` item 40 and `bench/sweeps/2026-11-24_item40-check-agreement/README.md` noted two
former `reverse-only` pads on `video` that showed an unused conflict-free path on pre-`pull_tight`
copper:

1. **`/DQ6` `U10-99`:** On post-`pull_tight` copper, **no conflict-free path exists**. Straightening
   `/DQ7` and `/TVG5` moved their tracks into the pre-smoothing channel, so `U10-99` is now
   classified `fine-pitch` (`27` forward / `28` reverse conflict cells against `/DQ7` 18/18 and
   `/TVG5` 9/10, at `(334.736, 104.049)` mm).
2. **`/TVI1` `U24-107`:** Remains **`no-blocker`** (`222.412 mm`, 4 vias, `max_history = 6`) on
   post-`pull_tight` copper. Like the other `video` `no-blocker` pads, it stays unrouted because
   `second chance` consumed `video`'s entire shared extra-work budget (`110.36M` expansions), leaving
   `repair` and `cleanup second chance` at `0` expansions even after cleanup, via reduction and
   pull-tight opened room. This belongs to plan item 39 / Step C3, not item 40.

## Item 40 closeout summary and accepted trades

- **Historical 35-path KiCad 10.0.8 audit** (`bench/sweeps/2026-11-23_item40-reverse-paths/` and
  `bench/sweeps/2026-11-24_item40-check-agreement/`): `8` KiCad-clean (`7` `video`, `1` `coldfire`
  — all in the `+2m` rim of a padded via disk) and `27` KiCad-refused (`22` `video`, `5` `coldfire`,
  `93` errors total: `47` `clearance`, `42` `shorting_items`, `4` `tracks_crossing` — all `93`
  against tracks that `pull_tight` moved after the pre-smoothing diagnostic search). Counts are now
  recorded in `docs/PERFORMANCE.md`.
- **Routing gains (PR #112, `pc/0015`, `krt-boards/0008`):** `+88` demo connections (`2,792/2,835`;
  `coldfire` `518 -> 530/534` at `-39.0%` expansions and `534/534` with `--escape-planner`; `video`
  `1,347 -> 1,424/1,458`), `+118` KRT connections (`3,643/4,688`, zero losses on any board, `-7.2%`
  total expansions), `0` new KiCad 10.0.8 DRC violations on all 29 boards.
- **Accepted missed bars (Lee, 2026-11-24 and 2026-11-30):**
  - `interf_u` at `197/200` (`-1` vs `198/200`, at `-51.3%` expansions).
  - `video` expansions `+61.3%` (`720.5M -> 1,162.2M`, for `+77` connections; tail stop-rule pricing
    is tracked separately in Step S11).
- **Downstream hand-off (Step C3 / item 39):** On post-`pull_tight` copper, `no-blocker` stands at
  `11` across the 8 demos (`video` 9, `coldfire` 1, `interf_u` 1).
