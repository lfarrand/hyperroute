# Item 361: dangling tracks from escape lanes

The PC was in use. This record makes no speed claim.
The base is `c1cbf41b`. All routes use 4 threads and the DSN files of an earlier run, the same for each router. KiCad 10.0.9 made each check, with the project rules of each board.

## Cause

The router already removed the lanes that no route used. The dangling tracks were lanes that a route did use:

- The router cut a used lane at the last point where it met other copper. It then made the lane longer until the edges only met. KiCad wants the end of a track to overlap other copper, thus the lane had an unconnected end, one track width past the join.
- The cut also used the grid cells of the path before the track was made straight. On a few lanes, the end was farther away.
- When a short end segment of a route met a lane in its middle, KiCad could count both ends of the segment as one.

## Change

- A lane ends at the point nearest to the last copper that it joins.
- A lane gets a corner where a short end segment of a route joins only the lane.
- A via or track that only meets the edge of a lane does not make the lane longer, if it also reaches the lane or its pad through other copper.
- A piece of a lane that joins nothing is removed. Each other contact stays. Copper of the board is not changed.

## Result

Each route with `--escape-lanes` has the same exit code, routed connections and expansions as before, and KiCad finds the same number of open connections. No board has a new KiCad error.
The default sessions of all 29 boards are byte-identical (line 1, which has the path, is not compared).

| Board | Dangling tracks, default | With lanes, before | After | Routed, default | With lanes, before | After | Open in KiCad with lanes, before | After |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `cap_chain` | 0 | 0 | 0 | 4 | 4 | 4 | 0 | 0 |
| `complex_hierarchy` | 0 | 4 | 0 | 112 | 112 | 112 | 0 | 0 |
| `ecc83-pp` | 0 | 0 | 0 | 20 | 20 | 20 | 0 | 0 |
| `esp_prog` | 0 | 0 | 0 | 45 | 45 | 45 | 1 | 1 |
| `fb_t2q_fresh` | 0 | 1 | 0 | 115 | 118 | 118 | 21 | 21 |
| `fb_t2q_human` | 0 | 0 | 0 | 118 | 117 | 117 | 22 | 22 |
| `fb_t2q_pairs` | 0 | 1 | 0 | 115 | 118 | 118 | 21 | 21 |
| `fb_t2q_pairs2` | 0 | 0 | 0 | 118 | 122 | 122 | 17 | 17 |
| `flat_hierarchy` | 0 | 8 | 0 | 127 | 127 | 127 | 0 | 0 |
| `glasgow_revC` | 0 | 16 | 0 | 813 | 797 | 797 | 79 | 79 |
| `haasoscope_pro_max_test` | 0 | 18 | 0 | 336 | 341 | 341 | 203 | 203 |
| `interf_u` | 0 | 14 | 0 | 198 | 193 | 193 | 7 | 7 |
| `kit-dev-coldfire-xilinx_5213` | 0 | 19 | 0 | 534 | 533 | 533 | 1 | 1 |
| `lvds_converter_dualclk` | 0 | 6 | 0 | 54 | 54 | 54 | 0 | 0 |
| `multichannel_mixer` | 0 | 3 | 0 | 160 | 160 | 160 | 40 | 40 |
| `orangecrab_ext_pll` | 0 | 0 | 0 | 553 | 545 | 545 | 195 | 195 |
| `pic_programmer` | 0 | 3 | 0 | 125 | 125 | 125 | 0 | 0 |
| `qfn_csi_underpad_diff` | 0 | 0 | 0 | 4 | 4 | 4 | 0 | 0 |
| `qfn_diffpair_escape` | 0 | 0 | 0 | 1 | 1 | 1 | 0 | 0 |
| `qfn_interior_pads` | 0 | 0 | 0 | 3 | 3 | 3 | 0 | 0 |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 0 | 0 | 0 | 195 | 195 | 195 | 46 | 46 |
| `sonde_u` | 0 | 11 | 0 | 66 | 66 | 66 | 0 | 0 |
| `splitflap_driver` | 0 | 19 | 0 | 201 | 201 | 201 | 0 | 0 |
| `StickHub` | 0 | 0 | 0 | 222 | 222 | 222 | 4 | 4 |
| `tigard` | 0 | 7 | 0 | 311 | 308 | 308 | 3 | 3 |
| `ulx3s` | 0 | 7 | 0 | 695 | 692 | 692 | 139 | 139 |
| `video` | 0 | 5 | 0 | 1434 | 1428 | 1428 | 30 | 30 |
| `watchy` | 0 | 0 | 0 | 178 | 178 | 178 | 14 | 14 |
| **Total** | **0** | **142** | **0** | **6857** | **6829** | **6829** | **843** | **843** |

The default route leaves 1 dangling via (`kit-dev-coldfire-xilinx_5213`). It is not from a lane, and this item does not change it. With `--escape-lanes`, no board has a dangling via.

KiCad stops its list of open connections at 499. No board here is at that limit.

`--escape-lanes` still routes fewer connections than the default on these boards. That is not new, and the option stays off by default.

## Review checks, 25 December 2026

KiCad 10.0.9 found one open connection on each of two small test boards at `ed2e8b1e`.
On one, a second pad overlaps the via but only touches the stub. On the other, a track
overlaps the round start of a stub but only touches the narrower pad. Removing the via
or stub opened the net. The trim now requires overlap at the replacement contact and
at each join on an alternate path. Both trimmed sessions have zero open connections.
The same boards without the via or stub still have one each.

A separate test removes two lane vias from one net. Removing them in ascending index
order removes the route via and disconnects the pads. The descending order keeps it.

On the same 29 inputs, all sessions with lanes matched `ed2e8b1e` byte for byte.
All default sessions matched `c1cbf41b` byte for byte. Both comparisons included the
first line. KiCad confirmed the counts above for every board with lanes.
