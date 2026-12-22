# Item 310. A second netlist check of the 29 routed boards

**Result.** KLayout and KiCad find the same 818 opens on the 29 routed boards.
They have 5 differences in the shorts. Each difference has a stated cause.

- Router: `5dc17aea`, Release build, default settings, `--threads 4`.
- Second tool: KLayout 0.30.14, the Python wheel. It needs no display.
- First tool: KiCad 10.0.9 (`kicad-cli pcb drc`).
- Boards: the 8 KiCad demos and the 21 boards of `bench/corpus/krt`.
- The PC was in use. This record makes no claim about speed.
- No board has a new DRC violation.

The [results](results.json) have each difference with its nets and pads.

## Method

`tools/netlist_check.py` does these steps for each board:

1. It plots the Gerber and drill files with KiCad.
2. KLayout reads the copper layers and the plated drill files, and extracts the copper nets.
3. The tool finds the extracted net at each pad, track, via and zone fill of the board file.
4. One net on two or more pieces of copper is an open. One piece of copper with two or more nets is a short.
5. The tool compares each open and each short with the DRC report of KiCad, by item.

## Results

Each cell of opens and shorts has: same / KiCad / KLayout.
KiCad counts pairs of items that make a short. KLayout counts pieces of copper with more than one net.
One piece can have many pairs, so the two numbers can be different for the same short.

| Suite | Board | Layers | Pads | Routed | Opens | Shorts | Differences |
| --- | --- | ---: | ---: | ---: | --- | --- | ---: |
| demos | `complex_hierarchy` | 2 | 165 | 112/112 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| demos | `ecc83-pp` | 2 | 33 | 20/20 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| demos | `interf_u` | 2 | 379 | 198/200 | 2 / 2 / 2 | 0 / 0 / 0 | 0 |
| demos | `kit-dev-coldfire-xilinx_5213` | 4 | 821 | 534/534 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| demos | `multichannel_mixer-unrouted` | 2 | 327 | 160/160 | 40 / 40 / 40 | 0 / 0 / 0 | 0 |
| demos | `pic_programmer` | 2 | 247 | 125/125 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| demos | `StickHub` | 2 | 274 | 222/226 | 4 / 4 / 4 | 0 / 0 / 0 | 0 |
| demos | `video` | 4 | 2118 | 1434/1458 | 24 / 24 / 24 | 0 / 0 / 0 | 0 |
| krt-boards | `cap_chain` | 2 | 8 | 4/4 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `esp_prog` | 2 | 77 | 45/46 | 1 / 1 / 1 | 0 / 0 / 0 | 0 |
| krt-boards | `fb_t2q_fresh` | 2 | 479 | 115/139 | 24 / 24 / 24 | 0 / 0 / 0 | 0 |
| krt-boards | `fb_t2q_human` | 2 | 479 | 118/139 | 21 / 21 / 21 | 0 / 0 / 0 | 0 |
| krt-boards | `fb_t2q_pairs` | 2 | 479 | 115/139 | 24 / 24 / 24 | 0 / 0 / 0 | 0 |
| krt-boards | `fb_t2q_pairs2` | 2 | 479 | 118/139 | 21 / 21 / 21 | 0 / 0 / 0 | 0 |
| krt-boards | `flat_hierarchy` | 2 | 247 | 127/127 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `glasgow_revC` | 4 | 1141 | 745/811 | 66 / 66 / 66 | 0 / 0 / 0 | 0 |
| krt-boards | `haasoscope_pro_max_test` | 10 | 1070 | 336/544 | 208 / 208 / 208 | 0 / 0 / 0 | 0 |
| krt-boards | `lvds_converter_dualclk` | 2 | 76 | 54/54 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `orangecrab_ext_pll` | 6 | 924 | 548/735 | 187 / 187 / 187 | 0 / 0 / 0 | 0 |
| krt-boards | `qfn_csi_underpad_diff` | 4 | 53 | 4/4 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `qfn_diffpair_escape` | 2 | 33 | 1/1 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `qfn_interior_pads` | 2 | 37 | 3/3 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `qfn_underpad_coupling` | 2 | 33 | 0/0 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `rp2350_fpga_eensy_prePlane` | 6 | 381 | 181/227 | 46 / 46 / 46 | 0 / 0 / 1 | 1 |
| krt-boards | `sonde_u` | 2 | 108 | 66/66 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `splitflap_driver` | 2 | 297 | 201/201 | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| krt-boards | `tigard` | 4 | 434 | 290/290 | 0 / 0 / 0 | 1 / 1 / 1 | 0 |
| krt-boards | `ulx3s` | 4 | 1173 | 691/827 | 136 / 136 / 136 | 1 / 4 / 4 | 3 |
| krt-boards | `watchy` | 4 | 296 | 178/192 | 14 / 14 / 14 | 0 / 1 / 1 | 1 |
| **Total** | | | **12668** | | **818 / 818 / 818** | **2 / 6 / 7** | **5** |

The opens include the 40 connections of `multichannel_mixer-unrouted` to parts that are off the board.

## Cause of each difference

All the shorts are in the copper of the parts. The router did not make them.

| Board | Nets | Cause |
| --- | --- | --- |
| `rp2350_fpga_eensy_prePlane` | the two `unconnected-(U8-VBAT-Pad15)` nets | The two pads have the number 15 on the same part. KiCad gives each pad its own net and permits the overlap. |
| `ulx3s` | `+1V1`, `/power/P1V1` | Copper without a net on a part touches the two nets. KiCad reports a clearance of 0 mm and not a short. |
| `ulx3s` | `+2V5`, `/power/P2V5` | The same cause. |
| `ulx3s` | `+3V3`, `/power/P3V3` | The same cause. |
| `watchy` | `GND`, `Net-(AE1-FEED)` | The antenna AE1 has two polygons without a net that touch each other. KiCad reports the contact at each end only. |

## Boards with zone fills

The 29 routed boards have no zone fills, because the benchmark removes the pours before it routes.
Thus 12 KiCad demo boards as their designers drew them were a second check. This check is not a part of the 29-board result.

- On 8 boards, the two tools have the same result: `StickHub`, `pic_programmer`, `video`, `ecc83-pp_v2`,
  `complex_hierarchy`, `multichannel_mixer`, `kit-dev-coldfire-xilinx_5213` and, after the net tie change, `tinytapeout-demo`.
- `tinytapeout-demo` has 9 net ties. They are the reason that the tool has the cause `net_tie`.
- `One-Air-Max` has 4 shorts in KLayout only. Two have a cause. The other two are net ties; this board did not run again after that change.
- `RoyalBlue54L-Feather` has 183 vias with a drill of 0.00001 mm. KiCad writes them to the drill file with a diameter of 0.000 mm.
  KLayout thus finds no hole, and each net that uses these vias is open. KiCad reports no open.
- `CM5_MINIMA_3` has one GND zone fill that touches no other item. KLayout reports it as an open.
  KiCad reports it as the warning `isolated_copper`, and the check reads only the errors.
- `microwave` has 6 contacts between a polygon and a pad, both without a net. KiCad reports them as shorts. They are not in the netlist, so the tool does not find them.

## Limits

- KiCad plots the files. An error in the KiCad plotter is thus in the input of the two tools.
- `tools/kicad_noswig.py` reads the netlist from the board file.
- The tool counts opens for each net. Two errors that cancel each other in one net can stay hidden.
- pcb-rnd was not tried, because KLayout ran without a display.

## Do the check again

```bash
python3 -m pip install klayout==0.30.14
python3 tools/bench.py --router build/hyperroute --out out-demos --demos
python3 tools/bench.py --router build/hyperroute --out out-krt --boards bench/corpus/krt
python3 tools/netlist_check.py out-demos/*.routed.kicad_pcb out-krt/*.routed.kicad_pcb --saved-drc
```

The workflow `.github/workflows/netlist-gate.yml` does the same each week.
