# Item 238: Topola and GridLess on public boards

**Date:** 25 December 2026.
**Boards:** 29 public boards (8 KiCad 10.0.9 demos and 21 public KRT boards from `bench/corpus/krt`). No private board was used.
**Referee:** KiCad `10.0.9` (`kicad-cli 10.0.9` and `pcbnew 10.0.9`) through `tools/kicad_roundtrip.py`.
**Timing status:** PC in use (no speed claim). Wall-clock times are informational only. Per-board router cap: `120 s`.
**Toolchain:** `rustc 1.101.0 (4fe83d837 2026-12-22)`, `cargo 1.101.0 (6b5fa4792 2026-12-16)`, Windows 11 x64 (`win32`). Both routers also built from source on WSL2 Ubuntu 24.04 with `rustc 1.89.0`.

## Router builds

| Router | Repository | Licence | Commit | Build command | Binary SHA-256 (Windows) |
|---|---|---|---|---|---|
| Topola | `https://codeberg.org/topola/topola` (official mirror `https://github.com/mikwielgus/topola`) | MIT | `2d92f8d9231f4ed96f8e80936d4cc69a828d3d97` | `cargo build --release -p topola-cli` | `e208064992ec5c28...` |
| GridLess | `https://github.com/bat654321/GridLess` | MIT | `22e9a10a2c41e838dea8e74718041354b060db6a` (`v0.2.0`) | `cargo build --release -p gridless-cli` | `1351819e0b1a267b...` |

## Summary across 29 public boards

Each board ran twice with the same router binary. A failed or timed-out board earns zero routed connections in the suite totals (2,835 demo connections; 4,688 KRT connections; 7,523 total).

| Router | Suite | Scored | Clean | Routed / total | New DRC (scored) | Crashes | Time limits | Byte-identical repeat (scored) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Topola | 8 demos | 2/8 | 0/8 | 2/2835 (0.1%) | 434 | 6 | 0 | 2/2 |
| Topola | 21 KRT | 5/21 | 0/21 | 12/4688 (0.3%) | 1096 | 10 | 6 | 5/5 |
| Topola | All 29 | 7/29 | 0/29 | 14/7523 (0.2%) | 1530 | 16 | 6 | 7/7 |
| GridLess | 8 demos | 2/8 | 2/8 | 132/2835 (4.7%) | 0 | 4 | 2 | 2/2 |
| GridLess | 21 KRT | 8/21 | 4/21 | 331/4688 (7.1%) | 15 | 6 | 7 | 7/8 |
| GridLess | All 29 | 10/29 | 6/29 | 463/7523 (6.2%) | 15 | 10 | 9 | 9/10 |

## Key findings

- **Topola (`topola-cli`):**
  - The default CLI (`crates/topola-cli/src/main.rs`) runs planar single-layer routing on layer 0 with fixed `routed_band_width: 100.0` (0.1 mm) and no vias.
  - It scored 7 of 29 boards (0 clean). Every scored board had `track_width` DRC violations because 0.1 mm is below the board rules. KiCad caps DRC output at 199 violations per type, so 1,530 new DRC violations is a lower bound.
  - On `multichannel_mixer-unrouted`, disconnected output copper increased KiCad's open count by 18 (`-18/160`).
  - It crashed (Rust panic, exit 101) on 16 of 29 boards during Specctra DSN parsing (`ExpectedStartOfList("boundary")` on 7 boards; `ExpectedEndOfList` on 9 boards) and hit the 120 s time limit on 6 boards.
  - All 7 scored boards produced byte-identical `.ses` outputs across the two runs.
- **GridLess (`gridless-cli`):**
  - It scored 10 of 29 boards and completed 6 boards cleanly with zero new DRC violations (`ecc83-pp`, `complex_hierarchy`, `cap_chain`, `qfn_diffpair_escape`, `qfn_interior_pads`, `qfn_underpad_coupling`).
  - The other 4 scored boards had 15 new DRC violations in total (`12` `clearance`, `3` `shorting_items`).
  - It crashed (Rust panic, exit 101) on 10 of 29 boards (`6` out-of-bounds panics in `crates/gridless/src/mesh.rs:348:42` at index `4294967294`; `4` `spade` CDT assertions at `spade-2.15.1/src/cdt.rs:978:21`) and hit the 120 s time limit on 9 boards.
  - On 9 of 10 scored boards, the two runs produced byte-identical `.kicad_pcb` files. On `splitflap_driver`, the two runs produced different `.kicad_pcb` bytes: both runs wrote the same multiset of 1,435 copper items and got the same KiCad score (`199/201`, `1` clearance violation, `85` vias, `2,722.5 mm`), but in a different item order.

## Topola per-board results

| Board | Suite | Run 1 outcome | Routed (KiCad) | New DRC | Vias | Track (mm) | Run 1 route (s, PC in use) | Repeatability (Run 1 vs Run 2) |
|---|---|---|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | demos | ok | 20/20 | 199 | 0 | 364.0 | 0.80 | same bytes |
| `interf_u` | demos | crash | - | - | - | - | 1.57 | n/a (crash/crash) |
| `pic_programmer` | demos | crash | - | - | - | - | 3.55 | n/a (crash/crash) |
| `StickHub` | demos | crash | - | - | - | - | 7.68 | n/a (crash/crash) |
| `multichannel_mixer-unrouted` | demos | ok | -18/160 | 235 | 0 | 1811.0 | 7.82 | same bytes |
| `complex_hierarchy` | demos | crash | - | - | - | - | 0.70 | n/a (crash/crash) |
| `kit-dev-coldfire-xilinx_5213` | demos | crash | - | - | - | - | 2.22 | n/a (crash/crash) |
| `video` | demos | crash | - | - | - | - | 3.73 | n/a (crash/crash) |
| `cap_chain` | krt-boards | ok | 4/4 | 100 | 0 | 66.4 | 0.79 | same bytes |
| `esp_prog` | krt-boards | crash | - | - | - | - | 0.59 | n/a (crash/crash) |
| `fb_t2q_fresh` | krt-boards | time_limit | - | - | - | - | 120.67 | n/a (time_limit/time_limit) |
| `fb_t2q_human` | krt-boards | time_limit | - | - | - | - | 120.55 | n/a (time_limit/time_limit) |
| `fb_t2q_pairs` | krt-boards | time_limit | - | - | - | - | 120.84 | n/a (time_limit/time_limit) |
| `fb_t2q_pairs2` | krt-boards | time_limit | - | - | - | - | 120.45 | n/a (time_limit/time_limit) |
| `flat_hierarchy` | krt-boards | crash | - | - | - | - | 0.36 | n/a (crash/crash) |
| `glasgow_revC` | krt-boards | crash | - | - | - | - | 0.35 | n/a (crash/crash) |
| `haasoscope_pro_max_test` | krt-boards | time_limit | - | - | - | - | 120.32 | n/a (time_limit/time_limit) |
| `lvds_converter_dualclk` | krt-boards | time_limit | - | - | - | - | 120.30 | n/a (time_limit/time_limit) |
| `orangecrab_ext_pll` | krt-boards | crash | - | - | - | - | 0.33 | n/a (crash/crash) |
| `qfn_csi_underpad_diff` | krt-boards | ok | 4/4 | 511 | 0 | 117.3 | 2.07 | same bytes |
| `qfn_diffpair_escape` | krt-boards | ok | 1/1 | 121 | 0 | 13.4 | 0.35 | same bytes |
| `qfn_interior_pads` | krt-boards | ok | 3/3 | 204 | 0 | 34.1 | 0.36 | same bytes |
| `qfn_underpad_coupling` | krt-boards | ok | 0/0 | 160 | 0 | 17.2 | 0.41 | same bytes |
| `rp2350_fpga_eensy_prePlane` | krt-boards | crash | - | - | - | - | 0.33 | n/a (crash/crash) |
| `sonde_u` | krt-boards | crash | - | - | - | - | 0.33 | n/a (crash/crash) |
| `splitflap_driver` | krt-boards | crash | - | - | - | - | 0.39 | n/a (crash/crash) |
| `tigard` | krt-boards | crash | - | - | - | - | 0.42 | n/a (crash/crash) |
| `ulx3s` | krt-boards | crash | - | - | - | - | 0.40 | n/a (crash/crash) |
| `watchy` | krt-boards | crash | - | - | - | - | 0.37 | n/a (crash/crash) |

## GridLess per-board results

| Board | Suite | Run 1 outcome | Routed (KiCad) | New DRC | Vias | Track (mm) | Run 1 route (s, PC in use) | Repeatability (Run 1 vs Run 2) |
|---|---|---|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | demos | ok | 20/20 | 0 | 0 | 242.3 | 0.57 | same bytes |
| `interf_u` | demos | crash | - | - | - | - | 0.40 | n/a (crash/crash) |
| `pic_programmer` | demos | crash | - | - | - | - | 0.44 | n/a (crash/crash) |
| `StickHub` | demos | crash | - | - | - | - | 0.41 | n/a (crash/crash) |
| `multichannel_mixer-unrouted` | demos | time_limit | - | - | - | - | 120.38 | n/a (time_limit/time_limit) |
| `complex_hierarchy` | demos | ok | 112/112 | 0 | 3 | 1326.0 | 2.21 | same bytes |
| `kit-dev-coldfire-xilinx_5213` | demos | crash | - | - | - | - | 0.47 | n/a (crash/crash) |
| `video` | demos | time_limit | - | - | - | - | 120.32 | n/a (time_limit/time_limit) |
| `cap_chain` | krt-boards | ok | 4/4 | 0 | 0 | 30.6 | 0.36 | same bytes |
| `esp_prog` | krt-boards | crash | - | - | - | - | 0.29 | n/a (crash/crash) |
| `fb_t2q_fresh` | krt-boards | time_limit | - | - | - | - | 120.34 | n/a (time_limit/time_limit) |
| `fb_t2q_human` | krt-boards | time_limit | - | - | - | - | 120.34 | n/a (time_limit/time_limit) |
| `fb_t2q_pairs` | krt-boards | time_limit | - | - | - | - | 120.30 | n/a (time_limit/time_limit) |
| `fb_t2q_pairs2` | krt-boards | time_limit | - | - | - | - | 120.32 | n/a (time_limit/time_limit) |
| `flat_hierarchy` | krt-boards | crash | - | - | - | - | 0.35 | n/a (crash/crash) |
| `glasgow_revC` | krt-boards | crash | - | - | - | - | 0.37 | n/a (crash/crash) |
| `haasoscope_pro_max_test` | krt-boards | time_limit | - | - | - | - | 120.32 | n/a (time_limit/time_limit) |
| `lvds_converter_dualclk` | krt-boards | ok | 54/54 | 7 | 18 | 549.0 | 17.45 | same bytes |
| `orangecrab_ext_pll` | krt-boards | crash | - | - | - | - | 0.37 | n/a (crash/crash) |
| `qfn_csi_underpad_diff` | krt-boards | ok | 4/4 | 4 | 1 | 117.8 | 3.83 | same bytes |
| `qfn_diffpair_escape` | krt-boards | ok | 1/1 | 0 | 0 | 0.5 | 0.32 | same bytes |
| `qfn_interior_pads` | krt-boards | ok | 3/3 | 0 | 0 | 4.8 | 0.35 | same bytes |
| `qfn_underpad_coupling` | krt-boards | ok | 0/0 | 0 | 0 | 0.0 | 0.34 | same bytes |
| `rp2350_fpga_eensy_prePlane` | krt-boards | time_limit | - | - | - | - | 120.27 | n/a (time_limit/time_limit) |
| `sonde_u` | krt-boards | ok | 66/66 | 3 | 1 | 667.9 | 9.90 | same bytes |
| `splitflap_driver` | krt-boards | ok | 199/201 | 1 | 85 | 2722.5 | 62.95 | different bytes (same score) |
| `tigard` | krt-boards | time_limit | - | - | - | - | 120.30 | n/a (time_limit/time_limit) |
| `ulx3s` | krt-boards | crash | - | - | - | - | 0.36 | n/a (crash/crash) |
| `watchy` | krt-boards | crash | - | - | - | - | 0.33 | n/a (crash/crash) |

## Data file

The complete per-board provenance, output SHA-256 hashes, and repeatability records are in [results.json](results.json).
