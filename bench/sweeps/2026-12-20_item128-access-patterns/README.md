# Item 128. Kill-gate check for off-grid pad stubs and compatible access patterns

On 20 December 2026, this offline audit checked Item 128's Kill gate against the committed [Item 127 pad-access ledger](../2026-12-19_item127-pad-access/ledger.csv) on `origin/main` (`e59f0390`).
The ledger covers all 29 default benchmark boards from [pc/0034](../../history/pc/0034_2026-12-19_pr-278-default-routing-on-windows_80b3995.json) and [krt-boards/0027](../../history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json) with KiCad 10.0.9.
No router ran.
All 29 default sessions stay unchanged with zero new KiCad 10.0.9 DRC violations.

## Result

Item 128 closes at its first Kill gate.
Across all 29 boards, KiCad 10.0.9 counted 778 open on-board connections (`multichannel_mixer-unrouted` has 40 off-board pads that the score excludes).
Only **1** open connection is `grid-only`.
The Kill gate needs at least **20** `grid-only` open connections to build `--access-patterns`.
Because `1 < 20`, this item adds no router code and no command-line option.

See [summary.json](summary.json) for the machine-readable output from [audit.py](audit.py).

## Counts by suite

| Suite | Boards | Complete | Open | Grid-only | Walled | Neck-down | Other | No terminal | Full-width exit |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| KiCad demos (`pc/0034`) | 8 | 5 | 30 | 0 | 0 | 0 | 30 | 0 | 30 |
| KRT boards (`krt-boards/0027`) | 21 | 10 | 748 | 1 | 58 | 0 | 689 | 36 | 647 |
| All | 29 | 15 | 778 | 1 | 58 | 0 | 719 | 36 | 677 |

All 30 open connections on the 8 KiCad demos have full-width exits and legal grid terminals (`0` `grid-only`, `0` `walled`, `0` `neck-down`, `30` `other`).
Of the 36 `no terminal` rows on the KRT suite, 35 have static walls (`rp2350_fpga_eensy_prePlane` 20, `watchy` 14, `esp_prog` 1) and 1 is `grid-only`.
The 719 `other` rows include 676 full-width exits with a grid terminal, 30 rim exits on `orangecrab_ext_pll`, and 13 bare-board-only exits.

## Counts by pad kind

| Pad kind | Open | Grid-only | Walled | Neck-down | Other |
| --- | ---: | ---: | ---: | ---: | ---: |
| SMD | 713 | 1 | 58 | 0 | 654 |
| Through-hole (`PTH`) | 63 | 0 | 0 | 0 | 63 |
| Connector | 2 | 0 | 0 | 0 | 2 |
| All | 778 | 1 | 58 | 0 | 719 |

These counts match [kinds.csv](../2026-12-19_item127-pad-access/kinds.csv).

## The single grid-only connection

The Item 127 ledger has exactly one `grid-only` row:

- **Board:** `rp2350_fpga_eensy_prePlane` (KRT suite)
- **DRC edge:** `21` (in the Item 127 KiCad 10.0.9 report)
- **Net:** `/T8F49I2X/PIN.9`
- **Component and pad:** `RN1-2` (`SMD`; `Pad 2 [/T8F49I2X/PIN.9] of RN1 on F.Cu <-> PTH pad 11 [/T8F49I2X/PIN.9] of U8`)
- **Saved router reason and cause:** `no terminal` / `no-terminal`
- **Witness layer and width:** `F.Cu`, net width `200` µm (`narrow_um = 200`), stub width `200` µm
- **Witness coordinates (DSN µm, Y up):** `(143365, -113332.501)` to `(143965.01373291016, -113332.501)` (`+X` exit, length `600.014` µm)
- **Adjacent pads on `RN1`:** the other two open pads on `RN1` are `RN1-3` (edge `19`, `/T8F49I2X/PIN.6`) and `RN1-4` (edge `24`, `/T8F49I2X/PIN.5`). Both already have legal grid terminals (`other`, `full-width`, reason `static`). No second `grid-only` pad exists on `RN1` or on any other board.

In [Item 127's spot check](../2026-12-19_item127-pad-access/README.md), placing this `200` µm stub on a board copy added zero new KiCad errors and left the connection open.

## Counts by board

Every board in both suites appears below. These counts match [boards.csv](../2026-12-19_item127-pad-access/boards.csv).

| Suite | Board | Open | Grid-only | Walled | Neck-down | Other | No terminal | Full-width exit | Bare only |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| demos | `ecc83-pp` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| demos | `interf_u` | 2 | 0 | 0 | 0 | 2 | 0 | 2 | 0 |
| demos | `pic_programmer` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| demos | `StickHub` | 4 | 0 | 0 | 0 | 4 | 0 | 4 | 0 |
| demos | `multichannel_mixer-unrouted` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| demos | `complex_hierarchy` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| demos | `kit-dev-coldfire-xilinx_5213` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| demos | `video` | 24 | 0 | 0 | 0 | 24 | 0 | 24 | 0 |
| krt | `cap_chain` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `esp_prog` | 1 | 0 | 1 | 0 | 0 | 1 | 0 | 0 |
| krt | `fb_t2q_fresh` | 24 | 0 | 0 | 0 | 24 | 0 | 24 | 0 |
| krt | `fb_t2q_human` | 21 | 0 | 0 | 0 | 21 | 0 | 21 | 0 |
| krt | `fb_t2q_pairs` | 24 | 0 | 0 | 0 | 24 | 0 | 24 | 0 |
| krt | `fb_t2q_pairs2` | 21 | 0 | 0 | 0 | 21 | 0 | 21 | 0 |
| krt | `flat_hierarchy` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `glasgow_revC` | 66 | 0 | 0 | 0 | 66 | 0 | 66 | 0 |
| krt | `haasoscope_pro_max_test` | 208 | 0 | 22 | 0 | 186 | 0 | 186 | 0 |
| krt | `lvds_converter_dualclk` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `orangecrab_ext_pll` | 187 | 0 | 0 | 0 | 187 | 0 | 149 | 8 |
| krt | `qfn_csi_underpad_diff` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `qfn_diffpair_escape` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `qfn_interior_pads` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 46 | 1 | 21 | 0 | 24 | 21 | 22 | 3 |
| krt | `sonde_u` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `splitflap_driver` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `tigard` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `ulx3s` | 136 | 0 | 0 | 0 | 136 | 0 | 134 | 2 |
| krt | `watchy` | 14 | 0 | 14 | 0 | 0 | 14 | 0 | 0 |

## Large-board scope and reopening threshold

Do not rule out compatible off-grid pin-access patterns from the size of today's 29 boards alone (`AGENTS.md`).

- **Target board size and package geometry:** larger boards (such as Item 132's public large-board corpus) with dense fine-pitch (`<= 0.5 mm` pitch) BGA, mezzanine, and off-grid connector arrays where adjacent pin stubs compete for sub-grid exits.
- **Reopening measurement:** run Item 127's continuous-geometry pad-access audit on the large-board corpus. Re-open Item 128 if that audit counts at least **20** `grid-only` open connections, or if it measures neighbour-stub mutual blocking between adjacent off-grid exits on the same component.

## Offline check

Run the offline audit and unit tests from the repository root:

```sh
python3 bench/sweeps/2026-12-20_item128-access-patterns/audit.py --check bench/sweeps/2026-12-20_item128-access-patterns/summary.json
python3 -m unittest -v tests/python/test_item128_access_patterns.py
```
