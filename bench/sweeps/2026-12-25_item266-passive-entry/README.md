# Item 266. Track entry at small passive parts

The read-only audit found 51 unequal pairs on the designer boards and 305 on the routed boards. Each column counts parts. A part can have both a track difference and a pour difference. The total counts that part once.

| Board | Checked, design | Track | Pour | Total | Checked, routed | Track | Pour | Total |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| StickHub | 42 | 32 | 15 | 35 | 42 | 20 | 0 | 20 |
| cap_chain | 2 | 0 | 0 | 0 | 2 | 0 | 0 | 0 |
| complex_hierarchy | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| ecc83-pp | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| esp_prog | 8 | 0 | 0 | 0 | 8 | 2 | 0 | 2 |
| fb_t2q_fresh | 18 | 0 | 0 | 0 | 18 | 11 | 0 | 11 |
| fb_t2q_human | 18 | 14 | 0 | 14 | 18 | 14 | 0 | 14 |
| fb_t2q_pairs | 18 | 0 | 0 | 0 | 18 | 11 | 0 | 11 |
| fb_t2q_pairs2 | 18 | 0 | 0 | 0 | 18 | 13 | 0 | 13 |
| flat_hierarchy | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| glasgow_revC | 152 | 0 | 0 | 0 | 152 | 85 | 0 | 85 |
| haasoscope_pro_max_test | 4 | 0 | 0 | 0 | 4 | 4 | 0 | 4 |
| interf_u | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| lvds_converter_dualclk | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| multichannel_mixer-unrouted | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| orangecrab_ext_pll | 27 | 1 | 0 | 1 | 27 | 18 | 0 | 18 |
| pic_programmer | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| qfn_csi_underpad_diff | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| qfn_diffpair_escape | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| qfn_interior_pads | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| rp2350_fpga_eensy_prePlane | 1 | 1 | 0 | 1 | 1 | 0 | 0 | 0 |
| sonde_u | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| splitflap_driver | 23 | 0 | 0 | 0 | 23 | 12 | 0 | 12 |
| tigard | 52 | 0 | 0 | 0 | 52 | 30 | 0 | 30 |
| ulx3s | 112 | 0 | 0 | 0 | 112 | 57 | 0 | 57 |
| video | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| watchy | 49 | 0 | 0 | 0 | 49 | 28 | 0 | 28 |
| All 29 | 544 | 48 | 15 | 51 | 544 | 305 | 0 | 305 |

## Recheck on 25 December 2026

The audit now skips a pair if a pad has a chamfer or a chamfer ratio.
It also stops the width check at a junction inside a track segment.
The three new tests failed on `94743421` and passed after the corrections.
The tests include all four corners, both sides of the board and rotations of 0, 37 and 90 degrees.
The branch tests use split and continuous tracks in both directions. They check width
changes before, at and after 0.25 mm.

We repeated the audit on the same 29 pairs of saved boards. We did not route them again.
None of the 58 files had a chamfer or a chamfer ratio. The junction correction did
not change any reported width or finding on these boards. The two sets of 58 audit
reports were identical byte for byte. The counts and the limits below still apply.

## How to read the counts

The screening limits were a maximum body size of 1.6 mm and a maximum ratio of 1.5. These are engineering assumptions. See the [user guide](../../../docs/USER_GUIDE.md#track-entry-at-a-small-passive-part). A track difference means that the width ratio or the count ratio exceeded the limit. A pour difference means that only one pad had a given type of contact.

Only 15 boards had eligible parts. Two more parts had no usable body dimensions.
Eight of the 15 boards had no tracks or arcs at the start. They had 402 eligible parts and 218 findings after routing.
On the other seven boards, the totals were 51 on the original boards and 87 after routing.
Some of the original boards had only part of the copper in place.

The width ratio exceeded the limit on 8 original and 31 routed parts. The entry count ratio exceeded the limit on 44 original and 290 routed parts.
Of these, 31 original and 83 routed parts had an entry on only one pad.
A pad without a track can have a connection to a pour.

The default benchmark removes tracks, vias and pours before it routes. It can leave pads open. A lower count can result from the loss of a pour or of both entries. A zero with no checked parts gives no evidence of balance. The comparison does not establish an assembly improvement or a need for a routing cost.

The [record](results.json) gives each board, its rule options, input and session hashes, and the counts. The field `designer_segments_and_arcs` counts top-level segments and arcs in the saved design copy. The field `missing` counts parts without usable body dimensions. The field `skipped` counts parts with unsupported pads. The `source_sha256` value covers the original board file. The DSN and session hashes exclude only line 1, which contains the file name or path.

## Method

The source for the audit was `8df7a18c` plus item 266. All 29 route sessions were from previous runs. The DSN exports, rule checks, refills and audits were new. The PC was in use. This is a functional check with KiCad 10.0.9 on Ubuntu. It makes no speed claim.

1. Use the eight installed demos and the 21 public KRT boards. Export each board again with `tools/kicad_roundtrip.py`, function `prepare`, with the default options and the KiCad Python module. Compare the DSN after line 1. Compare the presence and bytes of the project and custom rule files and the options from `project_rules`.

2. Use the saved default sessions of item 361 for the demos (4 threads). Its base `c1cbf41b` has the same source files as `8df7a18c`. Check the run script, input paths, session digest prefixes, connection counts and expansions against the saved summary. For nine KRT boards the earlier export preceded the keepout correction in item 384. Use the public item 384 KRT run for all 21 instead (16 threads). Check all file hashes and options against the run manifests. All 29 selected DSN bodies and rule sets match. For the stripped boards, 18 files matched byte for byte. The other 11 matched after exclusion of temporary graphic keepout zones and UUIDs.

All 21 KRT manifests give the same router SHA-256, `da8cad53a7a9d42356dad7bbf0bb84eaaeee82d71e050c3b7f56654f23b090d2`.
Each saved route report matches its row in the original benchmark output. The function
`condense_run` in `tools/bench_history.py` reproduced all 21 rows of
[record 0031](../../history/krt-boards/0031_2026-12-24_item-384-permitted-keepouts-on-krt-boards_ec92aa9.json)
exactly. That record gives source revision `ec92aa96498a1ba260aba12b8f37b254e6b6f69d`.
This checkout does not contain that commit. The revision is from the record. The binary was not rebuilt.

3. Refill and save local copies of both copper states with the same project rules. Run `kr::audit_passive_entries` on each saved board with the default profile. Count the findings, including a separate count for each cause. No router ran for this check.

4. Import each saved session again into the new stripped board. Compare the saved track, arc and via records
with those in the routed copy. Ignore only record order and UUIDs. All 28,711 records matched,
including 3,145 vias. This comparison includes the via dimensions. An earlier check with the KiCad
Python module gave a warning for a via width query without a layer. The file comparison avoids that query.
