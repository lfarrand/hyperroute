# Item 120. Detour retry on 29 boards

PC in use (functional/count verification only, zero wall-clock speed claims).

Retry improved 16 of 857 flagged paths on 6 boards.
Fifteen paths were shorter. The largest reduction was 0.4 mm on `orangecrab_ext_pll`.
On the same board, `RAM_A13` used two vias instead of three.
Only this path cleared its flag. The number of flags fell from 857 to 856.
A shorter path can still exceed the ratio limit of 3 or the limit of 2 vias.
The [designer survey](../2026-12-19_item120-detours/README.md) gives the two limits.

KiCad 10.0.9 counted 6,745 of 7,523 connections in each run.
No board lost a connection or gained a DRC violation.
All 29 default sessions matched main (`9077feb2`) byte for byte.

## Branch check on ulx3s

An earlier build used main at `3d17b1f3`.
KiCad counted 691 connections before the first retry and 690 after it.
A 200 µm move left two tracks in contact only at their edges.
The verifier found no clearance error. KiCad found a split group of ground pads.
The retry now rejects a change that moves a track away from a branch endpoint on its centreline.
The table gives the results after this change.

## Results

The first eight rows are the KiCad demos. The other rows are the KRT boards.
The connection counts exclude pads off the board.
New DRC gives the default and retry counts against the same stripped board.
The last three columns count pad pairs in the router report.
An improved pair had a flag before retry and lost length or vias without an increase in either measure.

| Board | Connections | Default | Retry | New DRC | Flags before | Flags after | Improved |
|---|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20 | 20 | 20 | 0 / 0 | 0 | 0 | 0 |
| interf_u | 200 | 198 | 198 | 0 / 0 | 13 | 13 | 0 |
| pic_programmer | 125 | 125 | 125 | 0 / 0 | 2 | 2 | 0 |
| StickHub | 226 | 222 | 222 | 0 / 0 | 34 | 34 | 4 |
| multichannel_mixer-unrouted | 160 | 160 | 160 | 0 / 0 | 0 | 0 | 0 |
| complex_hierarchy | 112 | 112 | 112 | 0 / 0 | 3 | 3 | 0 |
| kit-dev-coldfire-xilinx_5213 | 534 | 534 | 534 | 0 / 0 | 76 | 76 | 0 |
| video | 1458 | 1434 | 1434 | 0 / 0 | 196 | 196 | 3 |
| cap_chain | 4 | 4 | 4 | 0 / 0 | 0 | 0 | 0 |
| esp_prog | 46 | 45 | 45 | 0 / 0 | 1 | 1 | 0 |
| fb_t2q_fresh | 139 | 115 | 115 | 0 / 0 | 13 | 13 | 0 |
| fb_t2q_human | 139 | 118 | 118 | 0 / 0 | 19 | 19 | 0 |
| fb_t2q_pairs | 139 | 115 | 115 | 0 / 0 | 13 | 13 | 0 |
| fb_t2q_pairs2 | 139 | 118 | 118 | 0 / 0 | 15 | 15 | 0 |
| flat_hierarchy | 127 | 127 | 127 | 0 / 0 | 2 | 2 | 0 |
| glasgow_revC | 811 | 745 | 745 | 0 / 0 | 111 | 111 | 2 |
| haasoscope_pro_max_test | 544 | 336 | 336 | 0 / 0 | 57 | 57 | 1 |
| lvds_converter_dualclk | 54 | 54 | 54 | 0 / 0 | 6 | 6 | 0 |
| orangecrab_ext_pll | 735 | 548 | 548 | 0 / 0 | 139 | 138 | 2 |
| qfn_csi_underpad_diff | 4 | 4 | 4 | 0 / 0 | 0 | 0 | 0 |
| qfn_diffpair_escape | 1 | 1 | 1 | 0 / 0 | 0 | 0 | 0 |
| qfn_interior_pads | 3 | 3 | 3 | 0 / 0 | 0 | 0 | 0 |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 / 0 | 0 | 0 | 0 |
| rp2350_fpga_eensy_prePlane | 227 | 181 | 181 | 0 / 0 | 29 | 29 | 0 |
| sonde_u | 66 | 66 | 66 | 0 / 0 | 0 | 0 | 0 |
| splitflap_driver | 201 | 201 | 201 | 0 / 0 | 11 | 11 | 0 |
| tigard | 290 | 290 | 290 | 0 / 0 | 16 | 16 | 0 |
| ulx3s | 827 | 691 | 691 | 0 / 0 | 90 | 90 | 4 |
| watchy | 192 | 178 | 178 | 0 / 0 | 11 | 11 | 0 |
| Total | 7523 | 6745 | 6745 | 0 / 0 | 857 | 856 | 16 |

## Paths that improved

The same track can serve more than one pad pair.
The length changes apply to the paths between pads.

| Board | Net | Pads | Default mm | Retry mm | Vias before / after | Still flagged |
|---|---|---|---:|---:|---:|---|
| StickHub | `GND` | `J8-4` to `C9-2` | 12.733359 | 12.632344 | 3 / 3 | Yes |
| StickHub | `+5V` | `J7-1` to `R1-1` | 28.130241 | 28.029226 | 5 / 5 | Yes |
| StickHub | `+5V` | `J6-1` to `C30-1` | 49.591674 | 49.490659 | 3 / 3 | Yes |
| StickHub | `+5V` | `J2-1` to `C22-1` | 69.528791 | 69.427775 | 3 / 3 | Yes |
| video | `+3.3V` | `BUS1-A21` to `BUS1-B25` | 90.501461 | 90.432757 | 2 / 2 | Yes |
| video | `+3.3V` | `BUS1-B25` to `BUS1-A27` | 58.062673 | 57.993970 | 2 / 2 | Yes |
| video | `/BPCLK` | `U11-140` to `U23-30` | 38.198915 | 38.017487 | 3 / 3 | Yes |
| glasgow_revC | `/ENVB` | `U1-51` to `R46-1` | 66.768838 | 66.485996 | 4 / 4 | Yes |
| glasgow_revC | `/IO_Banks/VIOA` | `C49-1` to `D22-9` | 25.736248 | 25.719091 | 1 / 1 | Yes |
| haasoscope_pro_max_test | `/fpga_adc/lvds_rx3_12_P` | `IC1-F11` to `U3-E1` | 60.137973 | 59.996551 | 3 / 3 | Yes |
| orangecrab_ext_pll | `RAM_A13` | `U4-T3` to `U3-C1` | 17.198276 | 17.198276 | 3 / 2 | No |
| orangecrab_ext_pll | `/sheetIO/_USB_D_P` | `J3-3` to `R21-1` | 28.087720 | 27.687720 | 3 / 3 | Yes |
| ulx3s | `+1V1` | `C17-1` to `U1-T11` | 8.367006 | 8.296295 | 2 / 2 | Yes |
| ulx3s | `SDRAM_DQM0` | `U1-U19` to `U2-15` | 23.823759 | 23.682338 | 3 / 3 | Yes |
| ulx3s | `BTN_D` | `U1-V1` to `B4-2@1` | 32.843355 | 32.643355 | 3 / 3 | Yes |
| ulx3s | `/power/PWREN` | `U5-1` to `U4-1` | 53.656854 | 53.374012 | 3 / 3 | Yes |

## Repeatability

Only these boards had different copper after retry.
For each board, the retry sessions had the same bytes at 1, 4 and 16 threads.
The detour reports and expansion counts also agreed.

| Board | Retry session SHA-256 at 1, 4 and 16 threads |
|---|---|
| StickHub | `ecb2deace2f5137564df4baf9735946e6cf96ed89af7fa3675fb8d4fd53f10e7` |
| video | `20d44e53da2e6285356e1d4c1e1416fd6f307ce7918b6c140602142a69a99dfd` |
| glasgow_revC | `7bf802ade7434c144108824bdf4f63040b92cbee2c653b325f6d729aeec7be93` |
| haasoscope_pro_max_test | `a9772aa1f2385c7d8e940bd46e2de1a184e0c75e67c71431a0a8f750ac9a62e9` |
| orangecrab_ext_pll | `ae47c10c3896f2d183eafd54d478331d9914ec62286cdf56bbc3a8058ad67eb7` |
| ulx3s | `8f0e6ec4e6dd283ec4d67bfbbc39d7674af81c6ea33ee61d2a1e95d623ccc78e` |

[Results](results.json) gives the hashes for each run, project rules and measurements for each improved pair.
The detour hashes use the `detours` object with sorted keys and compact Python JSON separators.

## Method

The run started on 21 December 2026 and finished on 22 December.
The comparison used main at `9077feb2`. After the run, main advanced to `35915088`.
The native board reader changed. This test used the DSN reader.
All 29 input board hashes and project rule arguments still matched after the update.

- Use KiCad CLI and pcbnew 10.0.9 on the Ryzen 9 9950X3D2 PC under WSL Ubuntu on ext4.
- Build main and the candidate with Ninja, three jobs, Clang 18.1.3, Release and `KR_WERROR=ON`.
- Use `tools/bench.py` to select the boards. Use `tools/kicad_roundtrip.py` to prepare one DSN per board.
  Remove tracks, vias and pours. Keep the project rules.
- Run main, the candidate and the candidate with `--detour-retry` in sequence.
  Use `--threads 16`, ordinary pages and the same session filename in separate folders.
- Import each candidate session into a copy of the stripped board.
  Count connections with KiCad and compare DRC errors by identity and multiplicity.
- Use KiCad `GetConnectedItems` to group pads on each net by connectivity.
  The default and retry groups must match.
  Identify each pad by net name, reference, pad number, X and Y in nm and pad UUID, in that order.
  Some boards reuse pad UUIDs. For the group hash, sort the pad keys in each group and sort the list of groups.
  Use compact JSON with no trailing newline.
- Compare the net and both pad indices for each pair. Reject a lost path, a longer path or an extra via.
  Check the exact verifier report for each run.
