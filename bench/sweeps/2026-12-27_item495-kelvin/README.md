# Item 495: Kelvin on the 29 benchmark boards

On 27 December 2026, the comparison used 8 KiCad demos and 21 public boards from `bench/corpus/krt`.
The PC was in use. It ran Ubuntu 24.04 on WSL2 on an AMD Ryzen 9 9950X3D2.
The times do not show relative speed. The Kelvin time limit was 120 s per board.

KiCad 10.0.9 supplied `kicad-cli` and `pcbnew`. The checks used `tools/kicad_roundtrip.py` and `tools/kelvin_adapter.py`.
The build required Rust 1.90 or later for `ordered-float@5.5.1`.
The WSL toolchain changed from `rustc 1.89.0 (29483883e 2025-08-04)` to `rustc 1.101.0 (4fe83d837 2026-12-22)`.
The build used `cargo 1.101.0 (6b5fa4792 2026-12-16)`.

## Router build

| Router | Repository | Licence | CLI version | Commit | Build command | Binary SHA-256 (Linux x86-64) |
|---|---|---|---|---|---|---|
| Kelvin | `https://github.com/hridaya423/kelvin` | GPL-3.0-or-later | `0.2.6` (`board-diff-v1-100-g0d1240dd7`) | `0d1240dd7e09b11d510196b60a660a9a8cc5f366` | `cargo build --release -p kelvin-cli --bin kelvin` | `d2c3f55fb994a4f0acfbf94a439ee101dafa874be26ad1b75af730b5781cddbb` |

## Options and guards

The command for each board was as follows.

```text
unshare -rn -- kelvin pcb autoroute <private_copy.kicad_pcb> -o <staged.kicad_pcb> --json --max-seconds 120
```

The adapter used private copies of the stripped board and its original `.kicad_pro` and `.kicad_dru` files, if present.
It blocked network access, set `KELVIN_OFFLINE=1`, removed proxy variables and used private `HOME` and `XDG_*` directories.
The source file hashes and directory lists did not change on any board.
The adapter checked the layers, thickness, setup, stackup, net classes, nets, pad assignments, keepouts and project rules.
In the record, `<kelvin>`, `<out>` and `<work>` identify the Kelvin source, output and temporary directories.

## Summary across 29 boards

The JSON field `total_connections` counts only boards with scores (5,769 connections).
The table includes all boards. A failed or unavailable run earns zero connections.
The [KRT baseline](../../history/krt-boards/0032_2026-12-26_item-296-repeatable-pc-results-for-krt-boards_7684f17.json) adds 735 connections for `orangecrab_ext_pll`, 827 for `ulx3s` and 192 for `watchy`.
Both counts exclude 40 off-board connections on `multichannel_mixer-unrouted`.

| Suite | Boards | Complete (clean) | Partial | Failed | Unavailable | Scored | Routed / suite total | Open pad groups (scored) | New KiCad DRC (scored) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 8 demos | 8 | 6 | 2 | 0 | 0 | 8 | 2,826 / 2,835 (99.7%) | 9 | 0 |
| 21 KRT | 21 | 13 | 5 | 3 | 0 | 18 | 2,557 / 4,688 (54.5%) | 377 | 0 |
| All 29 | 29 | 19 | 7 | 3 | 0 | 26 | 5,383 / 7,523 (71.6%) | 386 | 0 |

## Refusals and limits

- On `orangecrab_ext_pll`, Kelvin refused to save the board.
  It reported one more `unconnected_items` error and five more `track_dangling` warnings.
  The command did not use `--force`.
- On `ulx3s`, the time limit expired without a usable board.
- On `watchy`, the original adapter treated 92 temporary graphic keepouts as real rule areas.
  The corrected filter checks the suffix in `kr_tmp_keepout:<uuid>`.
  The record keeps the failed result. Kelvin's own count gives no KiCad score.

KiCad limited the list of open connections on four stripped boards.
These boards were `kit-dev-coldfire-xilinx_5213`, `video`, `glasgow_revC` and `haasoscope_pro_max_test`.
The initial classifier marked these runs as failures.
The final record uses the exact pad counts from `pcbnew`.
No violation type reached the limit of 199 on the 26 boards with scores.

The row status gives the KiCad result. The status in `provenance` describes the adapter exit before the KiCad checks.

## Per-board results

| Board | Suite | Status | Routed (KiCad) | Open pad groups | New DRC | Vias | Track (mm) | Route (s, PC in use) | Refusal or partial reason |
|---|---|---|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | demos | complete | 20/20 | 0 | 0 | 0 | 248.5 | 0.47 | - |
| `interf_u` | demos | complete | 200/200 | 0 | 0 | 57 | 4493.4 | 3.43 | - |
| `pic_programmer` | demos | complete | 125/125 | 0 | 0 | 2 | 1879.5 | 3.99 | - |
| `StickHub` | demos | partial | 225/226 | 1 | 0 | 54 | 709.0 | 7.72 | 1 open pad group |
| `multichannel_mixer-unrouted` | demos | partial | 152/160 (40 off-board excluded) | 8 | 0 | 23 | 2163.4 | 29.55 | 8 open pad groups remaining |
| `complex_hierarchy` | demos | complete | 112/112 | 0 | 0 | 0 | 1348.7 | 2.12 | - |
| `kit-dev-coldfire-xilinx_5213` | demos | complete | 534/534 | 0 | 0 | 157 | 8683.9 | 20.41 | - |
| `video` | demos | complete | 1458/1458 | 0 | 0 | 515 | 34089.9 | 30.42 | - |
| `cap_chain` | krt-boards | complete | 4/4 | 0 | 0 | 0 | 39.0 | 0.39 | - |
| `esp_prog` | krt-boards | partial | 45/46 | 1 | 0 | 13 | 322.6 | 2.72 | 1 open pad group |
| `fb_t2q_fresh` | krt-boards | complete | 139/139 | 0 | 0 | 219 | 1619.8 | 18.41 | - |
| `fb_t2q_human` | krt-boards | partial | 137/139 | 2 | 0 | 183 | 1515.9 | 82.59 | 2 open pad groups remaining |
| `fb_t2q_pairs` | krt-boards | complete | 139/139 | 0 | 0 | 219 | 1619.8 | 18.67 | - |
| `fb_t2q_pairs2` | krt-boards | complete | 139/139 | 0 | 0 | 214 | 1618.2 | 20.82 | - |
| `flat_hierarchy` | krt-boards | complete | 127/127 | 0 | 0 | 1 | 1927.3 | 9.88 | - |
| `glasgow_revC` | krt-boards | partial | 743/811 | 68 | 0 | 308 | 3466.2 | 96.31 | 68 open pad groups remaining |
| `haasoscope_pro_max_test` | krt-boards | partial | 271/544 | 273 | 0 | 60 | 975.2 | 108.04 | time limit reached with open pad groups |
| `lvds_converter_dualclk` | krt-boards | complete | 54/54 | 0 | 0 | 17 | 508.5 | 0.66 | - |
| `orangecrab_ext_pll` | krt-boards | failed | - | - | - | - | - | 110.50 | Kelvin refused to save the board |
| `qfn_csi_underpad_diff` | krt-boards | complete | 4/4 | 0 | 0 | 2 | 92.8 | 0.47 | - |
| `qfn_diffpair_escape` | krt-boards | complete | 1/1 | 0 | 0 | 0 | 0.5 | 0.25 | - |
| `qfn_interior_pads` | krt-boards | complete | 3/3 | 0 | 0 | 0 | 4.6 | 0.26 | - |
| `qfn_underpad_coupling` | krt-boards | complete | 0/0 | 0 | 0 | 0 | 0.0 | 0.19 | - |
| `rp2350_fpga_eensy_prePlane` | krt-boards | partial | 194/227 | 33 | 0 | 93 | 912.1 | 41.35 | 33 open pad groups remaining |
| `sonde_u` | krt-boards | complete | 66/66 | 0 | 0 | 1 | 649.9 | 1.16 | - |
| `splitflap_driver` | krt-boards | complete | 201/201 | 0 | 0 | 72 | 2767.8 | 2.31 | - |
| `tigard` | krt-boards | complete | 290/290 | 0 | 0 | 94 | 1857.3 | 2.81 | - |
| `ulx3s` | krt-boards | failed | - | - | - | - | - | 138.22 | time limit reached without usable output |
| `watchy` | krt-boards | failed | - | - | - | - | - | 27.87 | The original filter rejected 92 temporary keepouts. |

## Data file

[results.json](results.json) gives the options, SHA-256 hashes, scores and refusal reasons for each board.
