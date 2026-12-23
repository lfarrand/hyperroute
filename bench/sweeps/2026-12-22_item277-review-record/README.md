# Item 277. Review record for 29 boards

PC in use (functional check only, no speed claim).

`tools/review_record.py` made a record for each of the 29 boards.
Each board was stripped, routed, imported and checked two times. **The two records of each board have the same bytes**, in JSON and in HTML.
Each JSON file agrees with [the schema](../../../tools/review_record.schema.json), and each reviewer field is empty.

KiCad 10.0.9 counted 6,745 of 7,523 connections and 0 new DRC violations.
The records have 1,834 connected nets, 601 open nets, 1,088 nets with one pad and 0 nets that are not checked.
The audits gave 29,159 findings. 14 boards have the verdict `complete-clean`.
KiCad did not cut a DRC list on any board.

**Note, 23 December 2026 (item 330).** These figures are from the audit before item 330. That audit used the multilayer limits on each board.
With the corrected limits, a 2-layer board needs a component hole ring of 0.18 mm, not 0.15 mm, so `complex_hierarchy` gets more `fab_profile` findings.
The verdicts do not change, because these findings do not change a verdict. The records were not made again.

## A fault that this check found

The first design made only the session import reproducible. The input copy still changed.
Two strips of one board gave different bytes on 15 of the 29 boards, because KiCad gave random UUIDs to the
temporary keepouts and to items without a UUID.
On `cap_chain`, footprints share a UUID. KiCad then sorts them by memory address, and 52 of 150 strips had the other order.
After the change, three strips of each board and 60 more strips of `cap_chain` gave the same bytes.

## Results

A net with a pad off the board is `open`, but the connection counts do not include it.
The last column gives the first 16 digits of the SHA-256 of the JSON file.

| Board | Connections | Nets connected | Open | One pad | Not checked | New DRC | Findings | Audit verdict | Record |
|---|---:|---:|---:|---:|---:|---:|---:|---|---|
| ecc83-pp | 20 of 20 | 9 | 0 | 4 | 0 | 0 | 39 | complete-clean | `5ed48a12a3a11cf4` |
| interf_u | 198 of 200 | 108 | 2 | 63 | 0 | 0 | 1,124 | incomplete | `7907e1ffaa6e154b` |
| pic_programmer | 125 of 125 | 34 | 0 | 77 | 0 | 0 | 370 | complete-clean | `1cc023be2acbc88b` |
| StickHub | 222 of 226 | 42 | 3 | 2 | 0 | 0 | 1,330 | incomplete | `f4b5f417414cb151` |
| multichannel_mixer-unrouted | 160 of 160 | 59 | 20 | 1 | 0 | 0 | 358 | incomplete | `bbd16f8fa77a72ae` |
| complex_hierarchy | 112 of 112 | 50 | 0 | 3 | 0 | 0 | 371 | complete-clean | `de85a5993b3ea29d` |
| kit-dev-coldfire-xilinx_5213 | 534 of 534 | 209 | 0 | 69 | 0 | 0 | 3,251 | complete-clean | `009045e02d3c44a0` |
| video | 1434 of 1458 | 349 | 22 | 217 | 0 | 0 | 8,402 | incomplete | `ffedf337a64f5614` |
| cap_chain | 4 of 4 | 4 | 0 | 0 | 0 | 0 | 12 | complete-clean | `e28a1b30ac18b61a` |
| esp_prog | 45 of 46 | 16 | 1 | 7 | 0 | 0 | 163 | incomplete | `7d4f9713b6f0a75d` |
| fb_t2q_fresh | 115 of 139 | 40 | 19 | 22 | 0 | 0 | 832 | incomplete | `82c4a25f768b6a3a` |
| fb_t2q_human | 118 of 139 | 40 | 19 | 22 | 0 | 0 | 790 | incomplete | `10c8cf7f97ed02af` |
| fb_t2q_pairs | 115 of 139 | 40 | 19 | 22 | 0 | 0 | 833 | incomplete | `c188a493f06c2ae9` |
| fb_t2q_pairs2 | 118 of 139 | 38 | 21 | 22 | 0 | 0 | 703 | incomplete | `b1adb88ac88fae3c` |
| flat_hierarchy | 127 of 127 | 34 | 0 | 77 | 0 | 0 | 360 | complete-clean | `8c796442cea1bc43` |
| glasgow_revC | 745 of 811 | 184 | 42 | 25 | 0 | 0 | 1,921 | drc-failed | `6c065b65223d69c2` |
| haasoscope_pro_max_test | 336 of 544 | 66 | 162 | 298 | 0 | 0 | 753 | incomplete | `1bb9b2fd3609dc56` |
| lvds_converter_dualclk | 54 of 54 | 14 | 0 | 8 | 0 | 0 | 141 | complete-clean | `b5b6783a1316b814` |
| orangecrab_ext_pll | 548 of 735 | 53 | 101 | 15 | 0 | 0 | 778 | incomplete | `ab8cbaa9296c2730` |
| qfn_csi_underpad_diff | 4 of 4 | 4 | 0 | 0 | 0 | 0 | 2 | complete-clean | `120fecd7f3ea1748` |
| qfn_diffpair_escape | 1 of 1 | 1 | 0 | 4 | 0 | 0 | 2 | complete-clean | `9982274f70470c01` |
| qfn_interior_pads | 3 of 3 | 2 | 0 | 6 | 0 | 0 | 4 | complete-clean | `f56b753f12fa2fe9` |
| qfn_underpad_coupling | 0 of 0 | 0 | 0 | 8 | 0 | 0 | 0 | complete-clean | `4534ec616a29420d` |
| rp2350_fpga_eensy_prePlane | 181 of 227 | 42 | 32 | 27 | 0 | 0 | 381 | incomplete | `8164951b204ae4bd` |
| sonde_u | 66 of 66 | 26 | 0 | 16 | 0 | 0 | 185 | complete-clean | `4ca5a8ac48dacd3d` |
| splitflap_driver | 201 of 201 | 83 | 0 | 0 | 0 | 0 | 978 | complete-clean | `c23eea6f20e9ce00` |
| tigard | 290 of 290 | 85 | 0 | 0 | 0 | 0 | 459 | complete-clean | `3e48845c676e9de4` |
| ulx3s | 691 of 827 | 163 | 124 | 42 | 0 | 0 | 3,209 | incomplete | `0fc2fd8d4d006474` |
| watchy | 178 of 192 | 39 | 14 | 31 | 0 | 0 | 1,408 | incomplete | `f34e2690bb2b3e0e` |

[Results](results.json) gives the full hashes and the number of findings of each audit.
The records are not in the repository. The smallest JSON file has 14,896 bytes and the largest has 4,187,710 bytes.

## Method

- Use KiCad 10.0.9 on the Ryzen 9 9950X3D2 PC under WSL Ubuntu on ext4. Other jobs used the PC during the run.
- Build commit `06d70d54` with g++ in Release. The SHA-256 of the router starts with `673e5a8e79d720bc`.
- For each board, run `tools/kicad_roundtrip.py run BOARD OUT hyperroute --threads 2` two times in separate folders.
- Run `tools/review_record.py OUT/BOARD.run.json --router hyperroute` on each folder.
- Compare the bytes of the two JSON files and of the two HTML files.
