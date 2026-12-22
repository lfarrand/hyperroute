# Item 191: 29-board read-only antipad plane-slot and etching-sliver count record

Date: 2026-12-20. Tool: `hyperroute --pcb-in <board>.kicad_pcb --audit-board --threads 1 --audit-json <out.json>`.
Board set: all 8 KiCad 10.0.9 demo boards and all 21 `bench/corpus/krt` boards (29 boards total).
This scan is read-only. It does not route boards and makes no speed claim.

Default audit limits:

- `merged_plane_antipad_slot`: `max_slot_length = 1.50 mm`, `min_web = 0.15 mm` (`150 um`), refilled `filled_polygon` copper when present or exact antipad union when fills are absent.
- `same_net_etch_sliver`: `0.5 um < gap < 90.0 um` (`0.09 mm`) between non-incident same-net tracks, routed arcs, vias and pads where no other same-net copper bridges the gap.

Totals across all 29 boards: **279** `merged_plane_antipad_slot` findings (29 errors on differential-pair, clock/high-speed or switching-loop traces; 250 warnings on general adjacent-layer signals) and **45** `same_net_etch_sliver` findings.

| Suite | Board | Ref planes | Slots evaluated | `merged_plane_antipad_slot` (err / warn) | `same_net_etch_sliver` |
| --- | --- | ---: | ---: | ---: | ---: |
| kicad-demo | `ecc83-pp` | 1 | 2 | 0 (0 / 0) | 0 |
| kicad-demo | `interf_u` | 1 | 18 | 16 (2 / 14) | 0 |
| kicad-demo | `pic_programmer` | 1 | 29 | 1 (0 / 1) | 0 |
| kicad-demo | `StickHub` | 4 | 24 | 7 (4 / 3) | 4 |
| kicad-demo | `multichannel_mixer-unrouted` | 2 | 32 | 3 (0 / 3) | 1 |
| kicad-demo | `complex_hierarchy` | 1 | 18 | 1 (0 / 1) | 0 |
| kicad-demo | `kit-dev-coldfire-xilinx_5213` | 3 | 158 | 72 (14 / 58) | 1 |
| kicad-demo | `video` | 2 | 318 | 179 (9 / 170) | 8 |
| krt | `cap_chain` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `esp_prog` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `fb_t2q_fresh` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `fb_t2q_human` | 0 | 0 | 0 (0 / 0) | 2 |
| krt | `fb_t2q_pairs` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `fb_t2q_pairs2` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `flat_hierarchy` | 1 | 26 | 0 (0 / 0) | 0 |
| krt | `glasgow_revC` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `haasoscope_pro_max_test` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `lvds_converter_dualclk` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `orangecrab_ext_pll` | 0 | 0 | 0 (0 / 0) | 19 |
| krt | `qfn_csi_underpad_diff` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `qfn_diffpair_escape` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `qfn_interior_pads` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `qfn_underpad_coupling` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 0 | 0 | 0 (0 / 0) | 10 |
| krt | `sonde_u` | 1 | 5 | 0 (0 / 0) | 0 |
| krt | `splitflap_driver` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `tigard` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `ulx3s` | 0 | 0 | 0 (0 / 0) | 0 |
| krt | `watchy` | 0 | 0 | 0 (0 / 0) | 0 |

Notes:

- Most `bench/corpus/krt` boards are pre-pour starting files without reference-plane zones, so `Ref planes` is `0` on those boards.
- Raw per-board counts and pair-kind breakdowns are saved in [results.json](results.json).
