# Which features exceed the Standard class? (Item 271)

On 29 December 2026, **7 of 29 boards** crossed at least one of the eight limits in the
`precision_standard` profile. The [full reports](results.json) give each feature's ID,
measurement and unit, the layer, and the net and coordinates where applicable. Each board
has its file hash, the complete Item 271 JSON and a summary of the Item 190 comparison.

We used the original copper in the eight KiCad 10.0.9 demos named in `tools/bench.py` and
all 21 [KRT files](../../corpus/krt/README.md), including all four `fb_t2q_*` entries.
We did not route, strip tracks, refill zones or run a speed comparison. The counts describe
the files as supplied, including the unrouted mixer.

## What crossed a limit

- Five boards have 126 plated via holes of 0.15 mm. Each must reach 0.20 mm to meet the drill limit.
- On `rp2350_fpga_eensy_prePlane`, 891 trace segments fall below 100 µm. The widths are
  76.2 µm (99), 88.9 µm (59), 90 µm (728) and 99.6 µm (5).
- Two pairs on the coldfire demo have 95.3 µm gaps on `GND`. The RP2350 board has
  three pairs on `/RP2354A/1V1`, two at 33.05 µm and one at about 32.53 µm. All are on `F.Cu`.
- On `haasoscope_pro_max_test`, `In1.Cu` through `In8.Cu` specify 15.2 µm each.
  That gives about 0.434 oz/ft² with the profile's nominal conversion of 35 µm per oz/ft².

The first four columns count the features to change for that limit. A gap is a trace pair.
One edit may clear several pairs, and a trace can also have a width finding. The counts
are per limit. A zero means no crossing found among checked features. **15 boards have 89
unchecked entries** for slots or missing measurements. The last two columns count Item 190 findings.

| Board | Drills | Widths | Gaps | Light layers | Unchecked | 190 small via | 190 fill/cap |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `interf_u` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `pic_programmer` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `StickHub` | 0 | 0 | 0 | 0 | 1 | 0 | 2 |
| `multichannel_mixer-unrouted` | 0 | 0 | 0 | 0 | 37 | 0 | 0 |
| `complex_hierarchy` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 0 | 0 | 2 | 0 | 3 | 0 | 6 |
| `video` | 0 | 0 | 0 | 0 | 0 | 0 | 42 |
| `cap_chain` | 0 | 0 | 0 | 0 | 2 | 0 | 0 |
| `esp_prog` | 0 | 0 | 0 | 0 | 6 | 0 | 0 |
| `fb_t2q_fresh` | 9 | 0 | 0 | 0 | 0 | 9 | 9 |
| `fb_t2q_human` | 0 | 0 | 0 | 0 | 0 | 0 | 4 |
| `fb_t2q_pairs` | 9 | 0 | 0 | 0 | 0 | 9 | 9 |
| `fb_t2q_pairs2` | 11 | 0 | 0 | 0 | 0 | 11 | 11 |
| `flat_hierarchy` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `glasgow_revC` | 0 | 0 | 0 | 0 | 4 | 0 | 0 |
| `haasoscope_pro_max_test` | 0 | 0 | 0 | 8 | 0 | 0 | 0 |
| `lvds_converter_dualclk` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `orangecrab_ext_pll` | 77 | 0 | 0 | 0 | 8 | 77 | 162 |
| `qfn_csi_underpad_diff` | 0 | 0 | 0 | 0 | 4 | 0 | 0 |
| `qfn_diffpair_escape` | 0 | 0 | 0 | 0 | 2 | 0 | 0 |
| `qfn_interior_pads` | 0 | 0 | 0 | 0 | 2 | 0 | 0 |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 2 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 20 | 891 | 3 | 0 | 4 | 20 | 27 |
| `sonde_u` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `splitflap_driver` | 0 | 0 | 0 | 0 | 2 | 0 | 0 |
| `tigard` | 0 | 0 | 0 | 0 | 8 | 0 | 0 |
| `ulx3s` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `watchy` | 0 | 0 | 0 | 0 | 4 | 0 | 0 |
| **Total** | **126** | **891** | **5** | **8** | **89** | **126** | **272** |

## Item 190 comparison

The kill criterion does not hold. Item 190's `surcharge_findings` already locate individual
vias by coordinates and give drill and pad sizes. Its report totals all surcharges.
On these files the 126 small-via findings match the 126 drilled features by position and
diameter, including multiplicity. Its other 272 findings concern filling and capping vias.
These two classes can overlap.

Item 190 estimates a surcharge for some larger drills with small pads as well.
The Item 271 fixture with a 0.22 mm drill, a 0.40 mm land and a 90 µm track shows the difference.
Item 190 flags the via. The published Standard class flags the track alone.
Physical DRC findings elsewhere in the fabrication audit do not supply a list of crossings
and change counts by published class limit.

## Source and scope

Profile `precision_standard`, version `2026-12-27.1`, uses the
[Standard and Advanced capability tables](https://precisionpcbs.com/pcb-capabilities)
read on 27 December and checked again on 29 December 2026. The supplier says the
Advanced process may affect price and lead time. The report gives no prices.

The profile checks the 0.20 mm drilled-hole floor separately for plated and unplated round
holes, 0.10 mm minimum trace width and trace spacing, no blind vias, at most 14 layers,
and finished copper from 0.5 through 4 oz/ft². Nominal hole and stackup dimensions stand
in for finished dimensions. Equality meets a limit. This is a screen of those eight limits.
It cannot establish eligibility for a supplier's complete process.

The library on the base commit reported 2,935 close same-net trace pairs. For example,
on `ecc83-pp` a 0.8 mm wide track runs between the ends of segments starting with
`51dc66a4` and `ea04ecd2`. Their apparent 6.923 µm gap is solid copper.
The audit now probes the closest gap for same-net traces, via lands, pads and filled zones.
It probes the ends and middle of parallel overlaps. Chords locate the probe on curves,
while distances use the original arcs. Five pairs remain. Sampling can miss a partially
exposed space elsewhere along the pair. This check does not reconstruct the etched artwork.

## Reproduction

The base was `2aabd609fec1310cdcc5c96ef9829025c93110ea`. We built `978aece3` in Release
with Apple Clang 21.0.0 on an Apple M4 Pro. For each file in the report, run the following
with the native board path in place of `board.kicad_pcb`.

```sh
hyperroute --pcb-in board.kicad_pcb --fab-price-class precision_standard
```

The output is the board's `item271` object. For the `item190` summary, call
`kr::audit_board_fab_profile(kr::read_kicad_pcb_file(path))` with its default layer selection.
Group `surcharge_findings` by `code`. Compare each `small_via_surcharge` tuple
`(x_um, y_um, drill_um)` with the `plated_drill` tuples
`(subject.x_um, subject.y_um, measured)`. The two profiles serve different purposes.
The report records both profile IDs and versions for each board.
