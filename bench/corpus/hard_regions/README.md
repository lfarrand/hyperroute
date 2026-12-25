# Hard-case regions (plan item 282)

This corpus holds 36 hard routing regions cut from public boards.
It covers three region types: 12 `two_layer_bus`, 12 `fine_pitch` and 12 `array_escape`.
Whole-board scores hide progress on these regions. Each region routes alone in less than 60 s.

**These regions are cut from third-party public boards.**
Each source keeps its upstream licence. See [NOTICES.md](NOTICES.md) and [regions.json](regions.json) for full attribution, source hashes and file checksums.
No held-out, private or unlicenced board is used.

## Cutting rule (`hard-region-v1`)

`tools/hard_regions.py` (and `tools/corpus.py cut-region`) cuts each region with one fixed rule:

1. Select all pads whose centre lies inside the cut box `[x0, y0, x1, y1]` in integer nanometres.
2. Find each named net that has at least one pad inside the box and at least one pad outside the box.
3. Place one through-hole edge anchor pad (`HR_EDGE_001` ...) outside the cut box for each crossing net.
   Use the designer track crossing point on the box edge when designer copper crosses it; otherwise project the line from the interior pad centroid to the nearest exterior pad onto the box edge.
   Space anchors along each edge without overlap and enclose all kept pads and anchors with a closed `Edge.Cuts` rectangle.
4. Keep the designer's copper inside the box (clipped segments, interior arcs and interior vias for the kept nets) inside the `.kicad_pcb` file as the reference copper.
5. Write canonical KiCad S-expression output (`version 20241229`) with sorted entities, integer-nanometre formatting, deterministic UUIDv5 identifiers and LF line endings.

The cutter gives byte-identical output on Linux and Windows.

## Commands

```bash
python3 tools/corpus.py check-hard-regions bench/corpus/hard_regions
python3 tools/corpus.py report-hard-regions bench/corpus/hard_regions
python3 tools/corpus.py show bench/corpus/hard_regions
```

## Regions and provenance

Full 64-character SHA-256 digests and source board hashes are in [regions.json](regions.json).

| Region | Type | Source board | Licence | Revision | Box (mm) | Layers | Conns | Ref seg/via (mm) | SHA-256 (prefix) |
|---|---|---|---|---|---|---:|---:|---|---|
| `bus_interf_u_bus_u2` | `two_layer_bus` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[92, 115, 125, 141]` | 2 | 35 | 107/11 (574.3) | `5636acf00388` |
| `bus_interf_u_bus_u3` | `two_layer_bus` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[121, 115, 150, 141]` | 2 | 22 | 73/8 (316.8) | `ded263b417eb` |
| `bus_interf_u_bus_u1` | `two_layer_bus` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[149, 115, 176, 141]` | 2 | 23 | 65/3 (279.4) | `558d8ebf96d9` |
| `bus_interf_u_u8_u3` | `two_layer_bus` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[121, 102, 154, 127]` | 2 | 35 | 118/8 (488.8) | `5ff471913bfd` |
| `bus_interf_u_u5_bus` | `two_layer_bus` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[84, 58, 128, 82]` | 2 | 31 | 79/8 (603.2) | `d38cd0d6a200` |
| `bus_interf_u_p1_io` | `two_layer_bus` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[170, 64, 188, 115]` | 2 | 33 | 95/2 (322.6) | `228dda260381` |
| `bus_stickhub_j6_j8` | `two_layer_bus` | `StickHub` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[142, 86, 151, 109]` | 2 | 128 | 515/42 (333.5) | `66ecda4df529` |
| `bus_stickhub_j4_j5` | `two_layer_bus` | `StickHub` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[150, 80, 159, 100]` | 2 | 69 | 351/28 (263.2) | `72cca87ee665` |
| `bus_pic_prog_p3_p2` | `two_layer_bus` | `pic_programmer` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[167, 46, 218, 101]` | 2 | 16 | 43/2 (265.0) | `359336006b70` |
| `bus_pic_prog_u5_u6` | `two_layer_bus` | `pic_programmer` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[176, 106, 218, 131]` | 2 | 19 | 64/4 (225.8) | `8b98a309a153` |
| `bus_sonde_xilinx_j1_u1` | `two_layer_bus` | `sonde_xilinx` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[103, 71, 151, 108]` | 2 | 48 | 157/2 (463.2) | `5b4d01f12807` |
| `bus_lvds_dualclk_core` | `two_layer_bus` | `lvds_converter_dualclk` | MIT | `61565f35053a` | `[89, 60, 113, 79]` | 2 | 40 | none | `6fdd1f3c6583` |
| `fp_stickhub_u1_lqfp48` | `fine_pitch` | `StickHub` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[144, 92, 157.5, 108.5]` | 2 | 156 | 743/49 (410.1) | `44973e44300a` |
| `fp_coldfire_u102_lqfp100` | `fine_pitch` | `kit-dev-coldfire-xilinx_5213` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[126, 92, 145, 111]` | 4 | 100 | 481/41 (799.1) | `ec65bc208945` |
| `fp_coldfire_u301_tqfp144_nw` | `fine_pitch` | `kit-dev-coldfire-xilinx_5213` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[190, 100, 203, 113]` | 4 | 25 | 55/7 (63.0) | `3129a80880cb` |
| `fp_coldfire_u301_tqfp144_se` | `fine_pitch` | `kit-dev-coldfire-xilinx_5213` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[201, 111, 214, 124]` | 4 | 34 | 73/7 (103.4) | `d39c35443009` |
| `fp_video_u22_tqfp100` | `fine_pitch` | `video` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[296, 65.5, 314, 83.5]` | 4 | 86 | 314/38 (440.4) | `01e2b3682749` |
| `fp_video_u23_pqfp100` | `fine_pitch` | `video` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[91, 77.5, 116, 96.5]` | 4 | 95 | 300/30 (626.8) | `076d3acd29a8` |
| `fp_video_u11_pqfp160_n` | `fine_pitch` | `video` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[125, 113, 158, 128]` | 4 | 82 | 314/41 (705.7) | `ebbcc01aef5f` |
| `fp_glasgow_u1_qfn56` | `fine_pitch` | `glasgow_revC` | 0BSD OR Apache-2.0 | `61565f35053a` | `[64.5, 90, 75.5, 101]` | 4 | 76 | none | `aadaef2df26d` |
| `fp_watchy_u4_qfn56` | `fine_pitch` | `watchy` | MIT | `61565f35053a` | `[81.5, 81, 91, 90.5]` | 4 | 43 | none | `c9c1ac2ad277` |
| `fp_watchy_j3_zif24` | `fine_pitch` | `watchy` | MIT | `61565f35053a` | `[77, 96.5, 94.5, 101.5]` | 4 | 27 | none | `b8f919a4561c` |
| `fp_polarfire_j1_hirose` | `fine_pitch` | `polarfire-som` | Apache-2.0 | `1c787f6b8bb9` | `[188.5, 116.5, 210.5, 121]` | 14 | 107 | 712/100 (489.4) | `6dc48fc507f4` |
| `fp_lpddr4_u4_qfn56` | `fine_pitch` | `lpddr4-test-board` | Apache-2.0 | `5c8b5d3c27d6` | `[135.5, 102.5, 146, 113]` | 8 | 39 | 71/11 (59.5) | `c9600dbad90b` |
| `arr_interf_u_pga120_nw` | `array_escape` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[141.5, 66, 159, 83.5]` | 2 | 22 | 38/0 (105.2) | `91943e104ed1` |
| `arr_interf_u_pga120_se` | `array_escape` | `interf_u` | GPL-2.0 (kicad-demos 10.0.9) | `kicad-demos-10.0.9` | `[157, 81.5, 175, 99]` | 2 | 28 | 54/1 (127.1) | `9bd6b320a911` |
| `arr_glasgow_u30_bga121` | `array_escape` | `glasgow_revC` | 0BSD OR Apache-2.0 | `61565f35053a` | `[78.5, 90.5, 89, 100.5]` | 4 | 146 | none | `0f3124b8eef3` |
| `arr_haasoscope_u1_bga200_n` | `array_escape` | `haasoscope_pro_max_test` | MIT | `61565f35053a` | `[165, 95.5, 175.5, 103.5]` | 10 | 90 | none | `6e91d30103e3` |
| `arr_haasoscope_ic1_bga256_nw` | `array_escape` | `haasoscope_pro_max_test` | MIT | `61565f35053a` | `[135.5, 94, 144.5, 103]` | 10 | 67 | none | `1fb6b086f332` |
| `arr_haasoscope_u3_bga529_nw` | `array_escape` | `haasoscope_pro_max_test` | MIT | `61565f35053a` | `[186, 93.5, 195.5, 103]` | 10 | 81 | none | `b6c48b12f171` |
| `arr_lpddr4_u1_fbga25` | `array_escape` | `lpddr4-test-board` | Apache-2.0 | `5c8b5d3c27d6` | `[147.5, 94, 154, 100.5]` | 8 | 25 | 388/17 (67.4) | `82573d9870d0` |
| `arr_lpddr4_u3_bga484_nw` | `array_escape` | `lpddr4-test-board` | Apache-2.0 | `5c8b5d3c27d6` | `[158, 85, 168, 95]` | 8 | 104 | 227/56 (144.2) | `686d92c14d23` |
| `arr_polarfire_u16_bga80` | `array_escape` | `polarfire-som` | Apache-2.0 | `1c787f6b8bb9` | `[199.8, 143.5, 207, 150.6]` | 14 | 97 | 406/64 (207.7) | `a8382a4d11d8` |
| `arr_polarfire_u12_bga200_n` | `array_escape` | `polarfire-som` | Apache-2.0 | `1c787f6b8bb9` | `[175, 122, 185, 130]` | 14 | 121 | 532/88 (359.2) | `e75bd42fce01` |
| `arr_polarfire_u1_bga484_nw` | `array_escape` | `polarfire-som` | Apache-2.0 | `1c787f6b8bb9` | `[188.8, 123.8, 197, 132]` | 14 | 89 | 410/72 (203.0) | `c313316d5834` |
| `arr_kintex_u5_fbga78` | `array_escape` | `kintex-410t-devboard` | Apache-2.0 | `aeacd840ec3d` | `[163.5, 141.5, 175, 149.8]` | 10 | 149 | 354/73 (258.7) | `73828073b70e` |

## First record (25 December 2026)

- Commit: `8df7a18c`
- KiCad version: `10.0.9`
- Platform: `Windows 11 Pro, AMD Ryzen 9 9950X3D2, MSVC Release`
- Page mode: `ordinary`
- Slot: **PC in use (functional/count verification only, no speed claims)** (wall times are screen times only and make no speed claim)
- Machine-readable record: [results.json](results.json)

Classification rule:

- `complete`: all connections routed and zero new KiCad DRC violations.
- `partial`: at least one connection routed, at least one connection open and zero new KiCad DRC violations.
- `failed`: router error, any new KiCad DRC violation or zero routed connections when connections exist.

| Region type | Regions | Complete | Partial | Failed | Routed (KiCad) | New DRC | Max time (s) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `two_layer_bus` | 12 | 11 | 1 | 0 | 498/499 | 0 | 2.04 |
| `fine_pitch` | 12 | 6 | 6 | 0 | 849/870 | 0 | 13.05 |
| `array_escape` | 12 | 6 | 6 | 0 | 898/1019 | 0 | 12.81 |
| **Total** | **36** | **23** | **13** | **0** | **2245/2388** | **0** | **13.05** |

| Region | Type | Source board | Status | Routed | Expansions | Vias | Track (mm) | Ref track (mm) | New DRC | Time (s) |
|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|
| `bus_interf_u_bus_u2` | `two_layer_bus` | `interf_u` | `complete` | 35/35 | 1,321,809 | 8 | 584.0 | 574.3 | 0 | 2.04 |
| `bus_interf_u_bus_u3` | `two_layer_bus` | `interf_u` | `complete` | 22/22 | 128,292 | 0 | 203.5 | 316.8 | 0 | 1.32 |
| `bus_interf_u_bus_u1` | `two_layer_bus` | `interf_u` | `complete` | 23/23 | 266,304 | 0 | 241.3 | 279.4 | 0 | 0.30 |
| `bus_interf_u_u8_u3` | `two_layer_bus` | `interf_u` | `complete` | 35/35 | 389,837 | 0 | 367.4 | 488.8 | 0 | 0.32 |
| `bus_interf_u_u5_bus` | `two_layer_bus` | `interf_u` | `complete` | 31/31 | 2,086,688 | 8 | 726.3 | 603.2 | 0 | 1.70 |
| `bus_interf_u_p1_io` | `two_layer_bus` | `interf_u` | `complete` | 33/33 | 315,616 | 0 | 377.1 | 322.6 | 0 | 0.73 |
| `bus_stickhub_j6_j8` | `two_layer_bus` | `StickHub` | `partial` | 127/128 | 2,371,253 | 21 | 288.4 | 333.5 | 0 | 1.13 |
| `bus_stickhub_j4_j5` | `two_layer_bus` | `StickHub` | `complete` | 69/69 | 1,053,432 | 9 | 248.9 | 263.2 | 0 | 0.69 |
| `bus_pic_prog_p3_p2` | `two_layer_bus` | `pic_programmer` | `complete` | 16/16 | 748,574 | 0 | 389.1 | 265.0 | 0 | 0.37 |
| `bus_pic_prog_u5_u6` | `two_layer_bus` | `pic_programmer` | `complete` | 19/19 | 217,344 | 0 | 235.6 | 225.8 | 0 | 0.24 |
| `bus_sonde_xilinx_j1_u1` | `two_layer_bus` | `sonde_xilinx` | `complete` | 48/48 | 411,282 | 2 | 456.1 | 463.2 | 0 | 0.33 |
| `bus_lvds_dualclk_core` | `two_layer_bus` | `lvds_converter_dualclk` | `complete` | 40/40 | 1,341,307 | 15 | 277.5 | none | 0 | 0.48 |
| `fp_stickhub_u1_lqfp48` | `fine_pitch` | `StickHub` | `partial` | 154/156 | 3,068,719 | 36 | 372.3 | 410.1 | 0 | 1.48 |
| `fp_coldfire_u102_lqfp100` | `fine_pitch` | `kit-dev-coldfire-xilinx_5213` | `partial` | 99/100 | 21,692,557 | 81 | 1211.4 | 799.1 | 0 | 4.27 |
| `fp_coldfire_u301_tqfp144_nw` | `fine_pitch` | `kit-dev-coldfire-xilinx_5213` | `partial` | 24/25 | 2,127,645 | 0 | 172.1 | 63.0 | 0 | 0.74 |
| `fp_coldfire_u301_tqfp144_se` | `fine_pitch` | `kit-dev-coldfire-xilinx_5213` | `complete` | 34/34 | 1,518,956 | 6 | 213.7 | 103.4 | 0 | 0.39 |
| `fp_video_u22_tqfp100` | `fine_pitch` | `video` | `complete` | 86/86 | 5,565,830 | 62 | 927.1 | 440.4 | 0 | 1.20 |
| `fp_video_u23_pqfp100` | `fine_pitch` | `video` | `complete` | 95/95 | 7,940,347 | 31 | 713.0 | 626.8 | 0 | 1.05 |
| `fp_video_u11_pqfp160_n` | `fine_pitch` | `video` | `partial` | 81/82 | 15,964,297 | 34 | 834.3 | 705.7 | 0 | 1.79 |
| `fp_glasgow_u1_qfn56` | `fine_pitch` | `glasgow_revC` | `partial` | 72/76 | 13,189,145 | 23 | 434.2 | none | 0 | 1.27 |
| `fp_watchy_u4_qfn56` | `fine_pitch` | `watchy` | `partial` | 31/43 | 1,060,903 | 12 | 147.1 | none | 0 | 0.31 |
| `fp_watchy_j3_zif24` | `fine_pitch` | `watchy` | `complete` | 27/27 | 511,434 | 6 | 115.7 | none | 0 | 0.26 |
| `fp_polarfire_j1_hirose` | `fine_pitch` | `polarfire-som` | `complete` | 107/107 | 88,344,095 | 41 | 605.0 | 489.4 | 0 | 13.05 |
| `fp_lpddr4_u4_qfn56` | `fine_pitch` | `lpddr4-test-board` | `complete` | 39/39 | 3,911,461 | 10 | 141.5 | 59.5 | 0 | 0.71 |
| `arr_interf_u_pga120_nw` | `array_escape` | `interf_u` | `complete` | 22/22 | 66,244 | 0 | 188.8 | 105.2 | 0 | 0.12 |
| `arr_interf_u_pga120_se` | `array_escape` | `interf_u` | `complete` | 28/28 | 99,115 | 0 | 210.8 | 127.1 | 0 | 0.13 |
| `arr_glasgow_u30_bga121` | `array_escape` | `glasgow_revC` | `partial` | 103/146 | 72,913,852 | 52 | 742.5 | none | 0 | 5.49 |
| `arr_haasoscope_u1_bga200_n` | `array_escape` | `haasoscope_pro_max_test` | `partial` | 41/90 | 14,948,272 | 8 | 95.0 | none | 0 | 0.72 |
| `arr_haasoscope_ic1_bga256_nw` | `array_escape` | `haasoscope_pro_max_test` | `complete` | 67/67 | 275,592 | 5 | 75.6 | none | 0 | 0.18 |
| `arr_haasoscope_u3_bga529_nw` | `array_escape` | `haasoscope_pro_max_test` | `partial` | 56/81 | 140,230,263 | 35 | 444.0 | none | 0 | 5.62 |
| `arr_lpddr4_u1_fbga25` | `array_escape` | `lpddr4-test-board` | `complete` | 25/25 | 1,519,880 | 9 | 94.3 | 67.4 | 0 | 0.37 |
| `arr_lpddr4_u3_bga484_nw` | `array_escape` | `lpddr4-test-board` | `complete` | 104/104 | 9,918,156 | 29 | 351.5 | 144.2 | 0 | 0.98 |
| `arr_polarfire_u16_bga80` | `array_escape` | `polarfire-som` | `complete` | 97/97 | 50,344,575 | 53 | 418.4 | 207.7 | 0 | 4.85 |
| `arr_polarfire_u12_bga200_n` | `array_escape` | `polarfire-som` | `partial` | 120/121 | 57,135,316 | 34 | 491.9 | 359.2 | 0 | 10.67 |
| `arr_polarfire_u1_bga484_nw` | `array_escape` | `polarfire-som` | `partial` | 88/89 | 48,940,625 | 33 | 451.7 | 203.0 | 0 | 11.33 |
| `arr_kintex_u5_fbga78` | `array_escape` | `kintex-410t-devboard` | `partial` | 147/149 | 55,222,004 | 56 | 587.9 | 258.7 | 0 | 12.81 |
