# Item 325: Check the zone fills before a DC result

- Date: 2026-12-25
- KiCad: 10.0.9
- Compiler: GCC 13.3.0 (`-O3 -DKR_WERROR=ON`)
- Host state: **PC in use, screen only** (WSL2 on AMD Ryzen 9 9950X3D2 while other build and test workers ran). The timings below are a screen and make no exclusive speed claim.

## 1. Four-state check on the two source boards

Each case draws 1 A from `GND` on a 250 µm solver grid with `hyperroute --pcb-in ... --dc-cases ...`.
In state 2, we add a 1 mm track of a different net across the ground pour and do not refill the zones.
In state 3, we refill the modified board with `kicad-cli pcb drc --refill-zones --save-board` (KiCad 10.0.9).
In state 4, we remove all `(filled_polygon ...)` blocks from the board.

| Board and terminals | Saved fill | Old fill (no refill) | Refilled (KiCad 10.0.9) | No fill |
|---|---|---|---|---|
| `ecc83-pp`, `R4-2` to `P3-2` (`B.Cu`, cut net `Net-(P3-P1)`) | exit 0, `5.618 mV`, `status: "ok"` | **exit 4**, refused: `zone '00000000-0000-0000-0000-00004eed97a2' (net GND) touches track on net Net-(P3-P1)` | exit 4: `terminal P3-2 has no copper path to reference R4-2` (no old-fill refusal) | exit 4: `no copper path` + names `zone '00000000-0000-0000-0000-00004eed97a2' (net GND) has no saved fill on layer B.Cu` |
| `StickHub`, `J1-4` to `C38-2` (`F.Cu`/`B.Cu`, cut net `+5V`) | exit 0, `5.069 mV`, `status: "ok"` | **exit 4**, refused: `zone '6f0eccb4-673d-4cbf-a96f-9b070153f0fc' (net GND) touches track on net +5V (+1 more)` | exit 0, `6.430 mV`, `status: "ok"` | exit 4: `no copper path` + names both unfilled `GND` zones (`B.Cu` and `F.Cu`) |

## 2. All 29 benchmark boards after KiCad 10.0.9 refill

Every board was copied with its companion `.kicad_pro` and `.kicad_dru` files, refilled with KiCad 10.0.9 (`kicad-cli pcb drc --refill-zones --save-board`), and checked with `kr::check_zone_fills(pcb)` across all non-keepout copper zones (1 warm-up pass + 5 timed passes).
We also checked the routed `multichannel_mixer` demo alongside `multichannel_mixer-unrouted`.

- **False refusals across all 29 benchmark boards (30 including `multichannel_mixer`): 0.**
- **Largest board (`video`, 5,809,891 bytes, 4 copper layers, 2 zones, 3 fills, 118,842 fill vertices):** `min 24.476 ms`, `median 25.563 ms`, `max 28.100 ms` (`PC in use, screen only`).
- `lvds_converter_dualclk` has 1 zone with 0 saved fills after refill and reports `ok: true` with 1 missing-fill warning (no false refusal).

| Suite | Board | File bytes | Layers | Zones | Fills | Fill vertices | Missing | Stale | Check min / median / max (ms) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| demo | `ecc83-pp` | 156,865 | 2 | 1 | 1 | 1,759 | 0 | 0 | 0.267 / 0.277 / 0.346 |
| demo | `interf_u` | 630,428 | 2 | 1 | 23 | 9,545 | 0 | 0 | 1.081 / 1.096 / 1.195 |
| demo | `pic_programmer` | 644,581 | 2 | 1 | 3 | 10,278 | 0 | 0 | 2.077 / 2.193 / 2.468 |
| demo | `StickHub` | 1,067,486 | 2 | 5 | 11 | 7,731 | 0 | 0 | 4.773 / 4.867 / 8.483 |
| demo | `multichannel_mixer-unrouted` | 2,096,929 | 2 | 1 | 2 | 24,569 | 0 | 0 | 3.843 / 4.525 / 5.536 |
| demo | `complex_hierarchy` | 901,656 | 2 | 1 | 169 | 14,117 | 0 | 0 | 4.005 / 5.106 / 15.126 |
| demo | `kit-dev-coldfire-xilinx_5213` | 2,863,407 | 4 | 3 | 44 | 55,384 | 0 | 0 | 15.882 / 19.847 / 24.637 |
| demo | `video` | 5,809,891 | 4 | 2 | 3 | 118,842 | 0 | 0 | 24.476 / 25.563 / 28.100 |
| krt | `cap_chain` | 17,078 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `esp_prog` | 110,634 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.002 |
| krt | `fb_t2q_fresh` | 264,526 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `fb_t2q_human` | 439,625 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.002 |
| krt | `fb_t2q_pairs` | 264,526 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `fb_t2q_pairs2` | 264,389 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.002 |
| krt | `flat_hierarchy` | 805,441 | 2 | 1 | 1 | 14,252 | 0 | 0 | 1.252 / 1.283 / 1.742 |
| krt | `glasgow_revC` | 1,912,139 | 4 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `haasoscope_pro_max_test` | 307,773 | 10 | 0 | 0 | 0 | 0 | 0 | 0.001 / 0.001 / 0.002 |
| krt | `lvds_converter_dualclk` | 70,627 | 2 | 1 | 0 | 0 | 1 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `orangecrab_ext_pll` | 964,116 | 6 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.002 |
| krt | `qfn_csi_underpad_diff` | 24,949 | 4 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `qfn_diffpair_escape` | 17,940 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `qfn_interior_pads` | 17,143 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `qfn_underpad_coupling` | 17,657 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `rp2350_fpga_eensy_prePlane` | 540,033 | 6 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `sonde_u` | 325,002 | 2 | 1 | 4 | 5,361 | 0 | 0 | 0.422 / 0.444 / 0.523 |
| krt | `splitflap_driver` | 322,706 | 2 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `tigard` | 574,615 | 4 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `ulx3s` | 1,197,443 | 4 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| krt | `watchy` | 354,774 | 4 | 0 | 0 | 0 | 0 | 0 | 0.000 / 0.000 / 0.001 |
| demo (routed extra) | `multichannel_mixer` | 2,110,465 | 2 | 2 | 9 | 22,364 | 0 | 0 | 3.950 / 4.302 / 4.669 |

## 3. Audit of commands that calculate from saved zone fills

| Command | Saved-fill calculation | Zone-fill check behavior |
|---|---|---|
| `--dc-cases` | Solves DC IR drop, current density, via barrel currents, thermal coupling, and `V_min` sign-off from `filled_polygons`. | Runs `check_zone_fills` on the case net (and `return_net` when active) before solving. Refuses stale fills (exit 4). Warns on missing fill layers, appends them to "no copper path" failures, and writes `zone_fill_check` (with limitation) to JSON. |
| `--audit-board` (including `V_min` sign-off, hygiene pour-section checks, SI reference planes, antipad slivers, fabrication spacing, gate loops, protection checks, sense taps, power-stage pours, `--commutation-loops`, `--insulation-domains`) | Uses saved `filled_polygons` for copper paths, reference planes, plane slots, spacing, and `V_min` IR drop. | Runs `check_zone_fills(pcb)` once for the whole board and writes `zone_fill_check` in `--audit-json` when copper zones exist. Refuses any `V_min` sign-off case with a stale fill and appends missing-fill details to `V_min` "no copper path" failures. |
| `--inspect-diff-pair` | Reads `filled_polygons` on reference layers for reference-plane coverage, gaps, and return-via checks. | Runs `check_zone_fills(pcb)`, writes `zone_fill_check` in JSON when copper zones exist, and adds a warning if a fill is stale. |
| `--inspect-channel` | Reads `filled_polygons` on reference layers for channel reference-plane coverage. | Runs `check_zone_fills(pcb)`, writes `zone_fill_check` in JSON when copper zones exist, and adds a warning if a fill is stale. |
| `--preflight` | Checks board inputs (`src/board_input.cpp`). | Already reports missing zone fills per layer (`F::Fills`). Does not compute electrical results. |
| `--tune-diff-pair`, `--match-lengths`, `--add-teardrops`, `--verify-against-input` | Modifies or checks copper while keeping or comparing zone signatures. | Does not compute electrical results assuming fills are current; `--tune-diff-pair` and `--match-lengths` report zones that need refill in KiCad. |

## 4. What this check cannot detect

The check detects only missing fills and saved fills that touch or overlap copper of another net.
It cannot detect a fill that is too small, retracted, or missing copper after a removed obstacle, or a change to zone clearance or thermal settings.
Refill all zones in KiCad after any board edit.
