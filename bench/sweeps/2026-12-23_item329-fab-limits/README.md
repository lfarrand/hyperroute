# Fabrication limits on the 29 boards (item 329)

23 December 2026. HyperRoute compared the copper of each board file with the profile for its layer count.
KiCad 10.0.9 then ran its DRC with the same limits in the project rules. The boards have their original copper, and no board was routed.

The profiles have the values of item 330.
A finding does not prove an error on a board of a designer. The designer can have a different supplier or a finer process in mind.

## Counts

Each cell gives the HyperRoute findings and then the KiCad findings.

| Board | Profile | Track width | Copper spacing | Via ring | Copper to edge |
|---|---|---|---|---|---|
| ecc83-pp | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| interf_u | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 1 |
| pic_programmer | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| StickHub | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 3 / 2 |
| multichannel_mixer-unrouted | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| complex_hierarchy | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| kit-dev-coldfire-xilinx_5213 | `jlcpcb_4l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| video | `jlcpcb_4l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 1 |
| cap_chain | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| esp_prog | `jlcpcb_2l_standard` | 0 / 0 | 0 / 1 | 0 / 0 | 0 / 0 |
| fb_t2q_fresh | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| fb_t2q_human | `jlcpcb_2l_standard` | 0 / 0 | 8 / 8 | 0 / 0 | 0 / 0 |
| fb_t2q_pairs | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| fb_t2q_pairs2 | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| flat_hierarchy | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| glasgow_revC | `jlcpcb_4l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 1 |
| haasoscope_pro_max_test | `2026-standard-multilayer` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| lvds_converter_dualclk | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| orangecrab_ext_pll | `jlcpcb_6l_standard` | 0 / 0 | 26 / 26 | 0 / 0 | 0 / 0 |
| qfn_csi_underpad_diff | `jlcpcb_4l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| qfn_diffpair_escape | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| qfn_interior_pads | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| qfn_underpad_coupling | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| rp2350_fpga_eensy_prePlane | `jlcpcb_6l_standard` | 158 / 158 | 0 / 0 | 0 / 0 | 0 / 0 |
| sonde_u | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 1 |
| splitflap_driver | `jlcpcb_2l_standard` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| tigard | `jlcpcb_4l_standard` | 0 / 0 | 0 / 2 | 0 / 0 | 0 / 0 |
| ulx3s | `jlcpcb_4l_standard` | 0 / 0 | 0 / 12 | 0 / 0 | 0 / 0 |
| watchy | `jlcpcb_4l_standard` | 0 / 0 | 4 / 6 | 0 / 0 | 0 / 3 |

In total, 9 boards have one or more findings: 158 for track width, 38 for copper spacing, 0 for the via ring and 7 for the edge.
With `--fab-profile`, each of the 9 boards gets the verdict `drc-failed`.

## Differences from KiCad

- **Track width.** The two tools report the same 158 tracks, all on `rp2350_fpga_eensy_prePlane`. The text of the board file gives the same number.
- **Copper spacing.** KiCad reports 17 more items. On `esp_prog`, `tigard`, `ulx3s` and `watchy`, they are contacts between a pad and a copper drawing in the footprint.
  HyperRoute does not compare copper drawings. The report lists them in `limits_not_checked`.
  On `watchy`, the two tools report the same four contacts between pads of `J2` that have no number and no net.
- **Pads with the same number.** HyperRoute lists 5 pairs of near pads and makes no finding: 4 pairs without a net on `ulx3s` and 1 pair on `rp2350_fpga_eensy_prePlane`.
  The pair on `rp2350_fpga_eensy_prePlane` is pad 15 of `U8`. The two pads overlap, so the gap is 0. Their nets are `unconnected-(U8-VBAT-Pad15)` and `unconnected-(U8-VBAT-Pad15)_1`. KiCad reports none of the 5 pairs.
- **Board outline.** Each `Edge.Cuts` contour of the 29 boards is closed, so no board has an entry for an open outline. KiCad also reports no `invalid_outline`.
- **Copper to edge.** On `watchy`, KiCad reports a copper drawing of the antenna three times. HyperRoute lists it as not checked.
  On `StickHub`, the two tools report the ground zone on two layers. HyperRoute alone reports pad `JP1-1` at 0.135 mm from the edge.
  A calculation by hand gives the same distance. Pad `1` of `JP1` has the pad type `connect`. KiCad 10.0.9 does not do its edge check for a pad of this type. If a copy of the board has `smd` as the pad type, KiCad also reports 0.1350 mm.

An earlier run used the old limit of 0.127 mm for two layers. It gave 2,383 spacing findings and 1,387 width findings.
A separate calculation from the text of `fb_t2q_fresh` gave the same 290 pairs of near tracks.
The totals of KiCad in that run stopped at 199 or 499 for one type, so they were not complete.

## Changed counts

The first record of this folder (commit `3f8e8fad`) had other counts for one board. The rule for pads without a number caused the change.

| Count | Before | After | Reason |
|---|---:|---:|---|
| Spacing findings on `watchy` | 0 | 4 | The audit used two pads without a number as one pad. Now they are different pads, as in KiCad. |
| Spacing findings in total | 34 | 38 | The same 4 findings |
| Boards with a finding | 8 | 9 | `watchy` had no finding before. |
| Exit code of `watchy` | 2 | 3 | The verdict is now `drc-failed`. |
| Spacing items that only KiCad reports | 21 | 17 | The same 4 findings |

All the other counts are the same.

## Sample of findings

| Board | Finding | HyperRoute | KiCad |
|---|---|---|---|
| `glasgow_revC` | `SW1-3` to the edge | 0.170 mm | 0.170 mm |
| `video` | Zone `+5V` to the edge | 0.0105 mm | 0.0105 mm |
| `orangecrab_ext_pll` | 26 pairs of a pad and a via, 22 of them in contact | 0 to 0.0854 mm | 0 to 0.0854 mm |
| `fb_t2q_human` | Via of `VCC-DRAM` and a track of `SCKE1` | 0.0887 mm | 0.0887 mm |

## Ring of component holes

The old check compared the first size of an oval hole with the smaller size of the pad. It gave six false findings.
The new check measures the smallest copper width around the hole.

| Board | Old check | New check |
|---|---|---|
| `watchy`, `multichannel_mixer-unrouted`, `kit-dev-coldfire-xilinx_5213` | 6 findings with a ring of 0 | 0 |
| `complex_hierarchy` | 27 findings with a ring of 0.175 mm | 27 findings with a ring of 0.125 mm |
| `glasgow_revC`, `orangecrab_ext_pll` | 6 findings with a ring of 0.10 mm | The same 6 |

The pads of `complex_hierarchy` have an offset hole. For `Q201-1`, half of the pad length is 0.9 mm, the offset is 0.4 mm and the hole radius is 0.375 mm.
The ring is thus 0.125 mm. The limit is 0.18 mm.

## Audit time on `video`

The limit of the plan is 10% more audit time for the spacing check. The PC was in use, so these figures are not a speed claim.

One program ran the fabrication audit 15 times in turn with each set of checks. The table gives CPU time in seconds.

| Checks | Median | Minimum | Maximum |
|---|---|---|---|
| No new check | 1.504 | 1.197 | 1.751 |
| Width, via ring and edge | 1.645 | 1.434 | 2.181 |
| Width, via ring, edge and spacing | 1.797 | 1.550 | 2.440 |

The spacing check adds 0.15 s to the median. The complete audit has a median of 39.6 s, so the spacing check adds about 0.4%.
Compared with the fabrication audit alone, it adds 9% to the median and 8% to the minimum.

The complete audit also ran 12 times in turn with the base commit `a7cb71ab` and with the four checks, before the change to the values of item 330. The median CPU time was 39.6 s (34.8 s to 43.7 s) and 39.8 s (37.1 s to 45.1 s).
The difference between two runs in a pair was from -4.4% to +11.7%, so this measurement cannot show an effect of this size.
The spacing check stays on and has no separate option.

## Files

- `results.json`: the counts, the number of objects and the limits that the audit did not check.
- `compare.py`: the script that made the counts.
