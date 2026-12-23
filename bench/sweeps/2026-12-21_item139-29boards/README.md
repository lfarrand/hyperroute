# Item 139. Post-route passes on 29 boards

PC in use (functional kill-gate evaluation, zero wall-clock speed claims).

On 21 December 2026, the router ran all three passes in order at `bef33226`.
Only straight pad entry met the threshold.
The CLI disables the other two passes. The unit tests can still select them.

| Pass | Measure | Before | After | Boards with at least 10% reduction | Decision |
|---|---|---:|---:|---:|---|
| `jog_removal` | Jogs | 622 | 500 | 17/29 | Disable |
| `via_pair_removal` | Vias | 3,189 | 3,189 | 0/29 | Disable |
| `straight_pad_entry` | Non-straight pad entries | 11,360 | 7,418 | 27/29 | Keep |

A pass needs at least 20 boards with a reduction of 10% or more.
The check uses the counts immediately before and after each pass.
It compares integer counts before it rounds percentages.
A zero initial count gives no credit (`n/a`).
Jog removal missed the threshold by three boards. The via count did not change after grid cleanup.

## Method

- The PC used a Ryzen 9 9950X3D2, Windows 11 Pro and WSL2 Ubuntu 24.04 on ext4.
- Clang 18.1.3 built the Release executable with `-O3 -ffp-contract=off`.
- The harness ran `tools/kicad_roundtrip.py run BOARD OUT ROUTER --threads 16` with and without `--route-tidy`.
- Each run used ordinary pages and the same project rules. The harness removed tracks and pours.
- KiCad CLI and pcbnew used version 10.0.9. Only the path in the first DSN line differed between the two exports.
- KiCad compared each imported session with its stripped board. Both configurations had zero new DRC violations on each board.
- Each board kept the same open nets, connection counts and expansion count. There were 30 open connections on the demos and 748 on KRT.
- Default counts and expansions matched the Item 138 records `pc/0035` and `krt-boards/0028`.
- The stripped inputs had no declared tuned spans. Synthetic tests compared session bytes before and after each pass on protected copper.

## Results by board

The first eight rows are KiCad demos. The next 21 rows are KRT boards.
The columns show the counts before and after each pass and the percentage reduction.
Open connections and new DRC violations apply to both configurations.
[The data file](results.json) gives the rule flags, exact counts, guard refusals and SHA-256 values.

| Board | Jogs | Vias | Non-straight entries | Open | New DRC |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0 → 0 (n/a) | 0 → 0 (n/a) | 40 → 10 (75.0%) | 0 | 0 |
| `interf_u` | 24 → 19 (20.8%) | 86 → 86 (0.0%) | 387 → 133 (65.6%) | 2 | 0 |
| `pic_programmer` | 2 → 2 (0.0%) | 4 → 4 (0.0%) | 236 → 136 (42.4%) | 0 | 0 |
| `StickHub` | 10 → 9 (10.0%) | 50 → 50 (0.0%) | 378 → 311 (17.7%) | 4 | 0 |
| `multichannel_mixer-unrouted` | 3 → 2 (33.3%) | 38 → 38 (0.0%) | 310 → 163 (47.4%) | 0 | 0 |
| `complex_hierarchy` | 4 → 2 (50.0%) | 1 → 1 (0.0%) | 221 → 81 (63.3%) | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 48 → 41 (14.6%) | 359 → 359 (0.0%) | 792 → 441 (44.3%) | 0 | 0 |
| `video` | 174 → 142 (18.4%) | 927 → 927 (0.0%) | 2503 → 1568 (37.4%) | 24 | 0 |
| `cap_chain` | 0 → 0 (n/a) | 0 → 0 (n/a) | 8 → 0 (100.0%) | 0 | 0 |
| `esp_prog` | 0 → 0 (n/a) | 14 → 14 (0.0%) | 76 → 37 (51.3%) | 1 | 0 |
| `fb_t2q_fresh` | 41 → 35 (14.6%) | 124 → 124 (0.0%) | 176 → 101 (42.6%) | 24 | 0 |
| `fb_t2q_human` | 32 → 26 (18.8%) | 115 → 115 (0.0%) | 184 → 109 (40.8%) | 21 | 0 |
| `fb_t2q_pairs` | 41 → 35 (14.6%) | 124 → 124 (0.0%) | 176 → 101 (42.6%) | 24 | 0 |
| `fb_t2q_pairs2` | 20 → 15 (25.0%) | 103 → 103 (0.0%) | 177 → 103 (41.8%) | 21 | 0 |
| `flat_hierarchy` | 0 → 0 (n/a) | 2 → 2 (0.0%) | 245 → 145 (40.8%) | 0 | 0 |
| `glasgow_revC` | 66 → 56 (15.2%) | 279 → 279 (0.0%) | 1305 → 888 (32.0%) | 66 | 0 |
| `haasoscope_pro_max_test` | 13 → 7 (46.2%) | 173 → 173 (0.0%) | 468 → 414 (11.5%) | 208 | 0 |
| `lvds_converter_dualclk` | 0 → 0 (n/a) | 17 → 17 (0.0%) | 95 → 56 (41.1%) | 0 | 0 |
| `orangecrab_ext_pll` | 35 → 25 (28.6%) | 146 → 146 (0.0%) | 829 → 706 (14.8%) | 187 | 0 |
| `qfn_csi_underpad_diff` | 0 → 0 (n/a) | 3 → 3 (0.0%) | 8 → 4 (50.0%) | 0 | 0 |
| `qfn_diffpair_escape` | 0 → 0 (n/a) | 0 → 0 (n/a) | 2 → 2 (0.0%) | 0 | 0 |
| `qfn_interior_pads` | 0 → 0 (n/a) | 0 → 0 (n/a) | 6 → 2 (66.7%) | 0 | 0 |
| `qfn_underpad_coupling` | 0 → 0 (n/a) | 0 → 0 (n/a) | 0 → 0 (n/a) | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 31 → 21 (32.3%) | 78 → 78 (0.0%) | 292 → 235 (19.5%) | 46 | 0 |
| `sonde_u` | 0 → 0 (n/a) | 3 → 3 (0.0%) | 128 → 57 (55.5%) | 0 | 0 |
| `splitflap_driver` | 3 → 2 (33.3%) | 96 → 96 (0.0%) | 347 → 237 (31.7%) | 0 | 0 |
| `tigard` | 23 → 18 (21.7%) | 110 → 110 (0.0%) | 506 → 335 (33.8%) | 0 | 0 |
| `ulx3s` | 40 → 32 (20.0%) | 264 → 264 (0.0%) | 1179 → 835 (29.2%) | 136 | 0 |
| `watchy` | 12 → 11 (8.3%) | 73 → 73 (0.0%) | 286 → 208 (27.3%) | 14 | 0 |

## Straight pad entry alone

At `be0e3d02`, the router ran again on the same 29 boards with the option off and on.
The default session bytes matched the first run on all boards.
The pad counts differ from the first table because jog removal no longer changes the input to the pad pass.
Straight pad entry alone reduced non-straight entries from 11,361 to 7,417.
It met the 10% threshold on 27 of 29 boards.
No board lost a connection or added a DRC violation.
At 1, 4 and 16 threads, the session bytes, expansion count and tidy report matched on every board.

| Board | Non-straight entries | Open | New DRC |
|---|---:|---:|---:|
| `ecc83-pp` | 40 → 10 (75.0%) | 0 | 0 |
| `interf_u` | 387 → 133 (65.6%) | 2 | 0 |
| `pic_programmer` | 236 → 136 (42.4%) | 0 | 0 |
| `StickHub` | 378 → 311 (17.7%) | 4 | 0 |
| `multichannel_mixer-unrouted` | 310 → 163 (47.4%) | 0 | 0 |
| `complex_hierarchy` | 221 → 81 (63.3%) | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 792 → 441 (44.3%) | 0 | 0 |
| `video` | 2503 → 1567 (37.4%) | 24 | 0 |
| `cap_chain` | 8 → 0 (100.0%) | 0 | 0 |
| `esp_prog` | 76 → 37 (51.3%) | 1 | 0 |
| `fb_t2q_fresh` | 176 → 101 (42.6%) | 24 | 0 |
| `fb_t2q_human` | 184 → 114 (38.0%) | 21 | 0 |
| `fb_t2q_pairs` | 176 → 101 (42.6%) | 24 | 0 |
| `fb_t2q_pairs2` | 177 → 103 (41.8%) | 21 | 0 |
| `flat_hierarchy` | 245 → 145 (40.8%) | 0 | 0 |
| `glasgow_revC` | 1305 → 886 (32.1%) | 66 | 0 |
| `haasoscope_pro_max_test` | 468 → 414 (11.5%) | 208 | 0 |
| `lvds_converter_dualclk` | 95 → 56 (41.1%) | 0 | 0 |
| `orangecrab_ext_pll` | 829 → 706 (14.8%) | 187 | 0 |
| `qfn_csi_underpad_diff` | 8 → 4 (50.0%) | 0 | 0 |
| `qfn_diffpair_escape` | 2 → 2 (0.0%) | 0 | 0 |
| `qfn_interior_pads` | 6 → 2 (66.7%) | 0 | 0 |
| `qfn_underpad_coupling` | 0 → 0 (n/a) | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 293 → 235 (19.8%) | 46 | 0 |
| `sonde_u` | 128 → 57 (55.5%) | 0 | 0 |
| `splitflap_driver` | 347 → 237 (31.7%) | 0 | 0 |
| `tigard` | 506 → 332 (34.4%) | 0 | 0 |
| `ulx3s` | 1179 → 835 (29.2%) | 136 | 0 |
| `watchy` | 286 → 208 (27.3%) | 14 | 0 |
