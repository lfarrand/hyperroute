# Item 107. Native pad centres against IPC-D-356

**19 December 2026.** KiCad 10.0.9 and the C++ reader agreed on all 13,041 pad
centres on the eight demos and 21 KRT boards. The largest upper bound was 899 nm.
The input included 61 oval drills and 1,665 pads with copper only on the back.
The check covers the pad anchor. It does not check the outline of a slot, the
centre of offset copper, net connectivity or the final fabrication files.

## How to repeat the check

Build `kr_tests`. Run this command from the repository root with KiCad 10.0.9
installed. Set the path to the test executable for your build.

```text
python tools/native_roundtrip_check.py --all-29 --ipcd356 --kr-tests build/tests/kr_tests.exe --strict --json live.json --markdown live.md
```

The Windows run used the reader at `345e8540`, the checker at `739c6595`, and
GCC 16.2.0 in Release mode. The focused test executable linked the CMake
`test_kicad_pcb.cpp` object, `kr_core` and Catch2. The tool reads the output of
`[.kicad_pcb_dump]` and runs `kicad-cli pcb export ipcd356` independently.
A mismatch names the board and the first pad. Use `--strict` for a nonzero exit.

## Why the export needs four origins

KiCad writes CUST 0 coordinates in steps of 2,540 nm. A single number can be
1,270 nm from the true value on either axis. The check uses the original file
and three temporary copies. Each copy moves the auxiliary origin by 635, 1,270
or 1,905 nm on both axes. The pad positions stay fixed.

The tool reverses the IPC Y axis and adds the origin. It intersects the four
rounding intervals on each axis. It measures the distance from the C++ centre
to the farthest corner of this rectangle. It rejects empty intersections and
distances above 1,000 nm. The table rounds each bound up to the next nanometre.
The bound includes export precision. It is not a measured displacement.

KiCad exported 12,668 copper pads. It omitted 373 mask-only or paste-only pads
on 12 boards. For these pads the tool adds F.Cu only on temporary copies and
repeats the four exports. It subtracts the original records at each origin,
including duplicates, before it checks the extra pads. These 373 checks verify
placement on the copies. The original netlists have no record for them.
Each record can match only one pad. The tool groups records by reference
and pin number. It selects the nearest unused position in each group.
On these boards, distinct positions in the same group were at least 500 µm
apart. Coincident pads retain their counts.

No source board changed. The run did not route any board.

## Results

[Pad records](results.json) contain the IPC-D-356 fields from the JSON report.

| Board | Pads checked | Of which mask or paste only | Upper bound (nm) | First difference |
|---|---:|---:|---:|---|
| StickHub | 278 | 4 | 877 | none |
| complex_hierarchy | 165 | 0 | 820 | none |
| ecc83-pp | 33 | 0 | 899 | none |
| interf_u | 379 | 0 | 899 | none |
| kit-dev-coldfire-xilinx_5213 | 825 | 4 | 899 | none |
| multichannel_mixer-unrouted | 327 | 0 | 877 | none |
| pic_programmer | 247 | 0 | 899 | none |
| video | 2118 | 0 | 891 | none |
| cap_chain | 8 | 0 | 863 | none |
| esp_prog | 77 | 0 | 860 | none |
| fb_t2q_fresh | 479 | 0 | 877 | none |
| fb_t2q_human | 479 | 0 | 877 | none |
| fb_t2q_pairs | 479 | 0 | 877 | none |
| fb_t2q_pairs2 | 479 | 0 | 877 | none |
| flat_hierarchy | 247 | 0 | 899 | none |
| glasgow_revC | 1149 | 8 | 888 | none |
| haasoscope_pro_max_test | 1079 | 9 | 891 | none |
| lvds_converter_dualclk | 76 | 0 | 805 | none |
| orangecrab_ext_pll | 1114 | 190 | 899 | none |
| qfn_csi_underpad_diff | 62 | 9 | 867 | none |
| qfn_diffpair_escape | 42 | 9 | 792 | none |
| qfn_interior_pads | 37 | 0 | 762 | none |
| qfn_underpad_coupling | 42 | 9 | 792 | none |
| rp2350_fpga_eensy_prePlane | 475 | 94 | 899 | none |
| sonde_u | 108 | 0 | 899 | none |
| splitflap_driver | 297 | 0 | 899 | none |
| tigard | 451 | 17 | 877 | none |
| ulx3s | 1177 | 4 | 899 | none |
| watchy | 312 | 16 | 877 | none |
