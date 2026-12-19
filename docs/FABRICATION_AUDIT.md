# Drill depth and inside corners

Item 158, 19 December 2026. These checks give advice only. They do not change
the board, the routing rules, the diameter gate or the designer verdict.

## How to repeat the check

Use the original board files. The first eight rows are the KiCad 10.0.9 demos
in the order in `tools/bench.py`. The other rows are the 21 files in
[the KRT corpus](../bench/corpus/krt/README.md) at `45cd6f56`.
Keep the four `fb_t2q` files separate. These boards have their original copper.
This check does not route the board or run KiCad DRC.

```text
hyperroute --pcb-in board.kicad_pcb --audit-json board.json --report-html board.html --max-drill-aspect 8 --min-inside-radius-mm 0.25
```

Read `drill_aspect.worst_ratio` and `inside_corners.smallest_mm` in the JSON.
The HTML section **Fabrication advice** gives the limits, the worst values
and each finding. A board can have other audit findings. Check its verdict
separately.

## Assumptions

- The default maximum ratio is 8. The default minimum inside radius is 0.25 mm.
  These are examples. Ask the fabricator for both limits. A value at the limit
  meets the rule. Item 115 has no fabricator profile for these limits yet.
- Use the drill size in the board file as the finished diameter. Use the smaller
  dimension of a slot. Include plated and unplated holes. Use the board thickness
  for through holes. For a blind, buried or microvia, add the copper foils at
  both ends and all copper and dielectric layers between them. Exclude masks.
  The check does not model plating allowance or backdrilling.
- Use closed `Edge.Cuts` contours from board and footprint lines, rectangles,
  straight polygons, circles and three-point arcs. The material side changes
  at each nested contour. A sharp inside turn has zero radius. Use the original
  arc for its radius and tangents. Use chords only to find contour direction
  and nesting. Treat joins within about 0.006 degrees of tangency as smooth.
  The radius comparison allows 1 nm for rounding. Count the two halves of a
  circular cut-out and both ends of an oval pad slot separately.
- Use simple contours that do not intersect. Endpoints must match to the nearest
  nanometre. Check open or branched contours and unsupported shapes separately.
  The audit cannot certify an invalid outline.
- `not_run` means the check had no usable input. `partial` means that some
  inputs could not be checked. `complete` describes coverage. Check the
  findings to see which limits the board exceeds.

## Original boards on native Windows

The depth check used 4,101 holes on 19 boards. The other 10 boards had no
stackup. They contained 501 holes in total. The corner check examined 150
inside turns and rounded features on 31 closed contours and in pad slots.
All 29 boards had a closed outline. The checks found 49 ratios above 8 and
26 radii below 0.25 mm.

The CLI wrote JSON and HTML for all 29 boards. The new values matched a
separate read-only call to the two audit functions on each file. The whole-board
verdict was `complete-clean` on 6 boards, `incomplete` on 19 and `drc-failed` on 4
(StickHub, video, fb_t2q_human and orangecrab_ext_pll). These are the built-in
audit verdicts for the input files. No native KiCad DRC result is available
from this check.

The ratio column gives the maximum to six decimal places. The radius column
gives the minimum in millimetres. **None** means the outline and slots had
no inside corner. **0** means a sharp turn. A missing depth check gives no
ratio verdict.

| Board | Holes checked | Holes skipped | Ratio | Above 8 | Inside features | Radius (mm) | Below 0.25 mm |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 33 | 0 | 2 | 0 | 0 | None | 0 |
| `interf_u` | 401 | 0 | 2.667 | 0 | 2 | 0 | 2 |
| `pic_programmer` | 251 | 0 | 2.666667 | 0 | 0 | None | 0 |
| `StickHub` | 88 | 0 | 5.333333 | 0 | 6 | 0 | 2 |
| `multichannel_mixer-unrouted` | 0 | 154 | not run | n/a | 70 | 0.5 | 0 |
| `complex_hierarchy` | 165 | 0 | 2.285714 | 0 | 0 | None | 0 |
| `kit-dev-coldfire-xilinx_5213` | 526 | 0 | 4 | 0 | 6 | 0.508 | 0 |
| `video` | 1720 | 0 | 4.000495 | 0 | 7 | 0 | 7 |
| `cap_chain` | 0 | 4 | not run | n/a | 0 | None | 0 |
| `esp_prog` | 0 | 19 | not run | n/a | 8 | 0.3 | 0 |
| `fb_t2q_fresh` | 9 | 0 | 10.666667 | 9 | 0 | None | 0 |
| `fb_t2q_human` | 119 | 0 | 8 | 0 | 0 | None | 0 |
| `fb_t2q_pairs` | 9 | 0 | 10.666667 | 9 | 0 | None | 0 |
| `fb_t2q_pairs2` | 11 | 0 | 10.666667 | 11 | 0 | None | 0 |
| `flat_hierarchy` | 247 | 0 | 2.133333 | 0 | 0 | None | 0 |
| `glasgow_revC` | 153 | 0 | 5.333333 | 0 | 8 | 0.3 | 0 |
| `haasoscope_pro_max_test` | 4 | 0 | 5.396933 | 0 | 0 | None | 0 |
| `lvds_converter_dualclk` | 16 | 0 | 1.6 | 0 | 0 | None | 0 |
| `orangecrab_ext_pll` | 0 | 174 | not run | n/a | 4 | 0.3 | 0 |
| `qfn_csi_underpad_diff` | 0 | 4 | not run | n/a | 0 | None | 0 |
| `qfn_diffpair_escape` | 0 | 0 | not run | n/a | 0 | None | 0 |
| `qfn_interior_pads` | 0 | 0 | not run | n/a | 0 | None | 0 |
| `qfn_underpad_coupling` | 0 | 0 | not run | n/a | 0 | None | 0 |
| `rp2350_fpga_eensy_prePlane` | 154 | 0 | 10.666667 | 20 | 8 | 0.3 | 0 |
| `sonde_u` | 74 | 0 | 2 | 0 | 0 | None | 0 |
| `splitflap_driver` | 0 | 77 | not run | n/a | 0 | None | 0 |
| `tigard` | 0 | 69 | not run | n/a | 8 | 0.3 | 0 |
| `ulx3s` | 109 | 0 | 1.6 | 0 | 0 | None | 0 |
| `watchy` | 12 | 0 | 2 | 0 | 23 | 0 | 15 |
