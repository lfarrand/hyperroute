# Item 496. Tangent paths on 29 boards, 2026-12-28

With `--tangent-paths`, 21 boards used less track in both formats.
Of these, 10 boards had all on-board connections. Item 496 passes its kill criterion.
KiCad 10.0.9 found no new DRC errors and counted the same 6,729 of 7,523 connections in each case.
The default session for each board matched the base byte for byte.

## Results after import

Each difference is the tangent length minus the shortest legal control length for that board and format.
A negative value means less track. The error is the largest arc sagitta before session coordinate conversion (item 315).
The new DRC column counts errors. The paths column counts accepted tangent paths.

| Suite | Board | KiCad routed | Vias | Paths | Native difference (µm) | Session difference (µm) | Max error (µm) | New DRC |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| demo | `StickHub` | 222/226 | 50 | 0 | 0.000 | 0.000 | 0.500 | 0 |
| demo | `complex_hierarchy` | 112/112 | 1 | 10 | -42.264 | -42.437 | 0.499 | 0 |
| demo | `ecc83-pp` | 20/20 | 0 | 2 | -1.291 | -1.327 | 0.413 | 0 |
| demo | `interf_u` | 198/200 | 86 | 28 | -205.158 | -205.368 | 0.500 | 0 |
| demo | `kit-dev-coldfire-xilinx_5213` | 534/534 | 359 | 36 | -95.998 | -96.122 | 0.499 | 0 |
| demo | `multichannel_mixer-unrouted` | 160/160 | 38 | 7 | -26.523 | -26.547 | 0.499 | 0 |
| demo | `pic_programmer` | 125/125 | 4 | 10 | -63.405 | -63.659 | 0.500 | 0 |
| demo | `video` | 1434/1458 | 927 | 43 | -270.680 | -271.069 | 0.500 | 0 |
| krt | `cap_chain` | 4/4 | 0 | 0 | 0.000 | 0.000 | 0.000 | 0 |
| krt | `esp_prog` | 45/46 | 14 | 1 | -19.139 | -19.153 | 0.499 | 0 |
| krt | `fb_t2q_fresh` | 115/139 | 124 | 9 | -22.507 | -22.634 | 0.496 | 0 |
| krt | `fb_t2q_human` | 118/139 | 115 | 4 | -1.568 | -1.647 | 0.499 | 0 |
| krt | `fb_t2q_pairs` | 115/139 | 124 | 9 | -22.507 | -22.634 | 0.496 | 0 |
| krt | `fb_t2q_pairs2` | 118/139 | 103 | 8 | -32.184 | -32.590 | 0.500 | 0 |
| krt | `flat_hierarchy` | 127/127 | 2 | 6 | -8.803 | -8.822 | 0.499 | 0 |
| krt | `glasgow_revC` | 739/811 | 266 | 7 | -47.712 | -47.870 | 0.500 | 0 |
| krt | `haasoscope_pro_max_test` | 336/544 | 173 | 0 | 0.000 | 0.000 | 0.499 | 0 |
| krt | `lvds_converter_dualclk` | 54/54 | 17 | 2 | -32.799 | -32.820 | 0.497 | 0 |
| krt | `orangecrab_ext_pll` | 542/735 | 124 | 2 | -0.573 | -0.563 | 0.500 | 0 |
| krt | `qfn_csi_underpad_diff` | 4/4 | 3 | 0 | 0.000 | 0.000 | 0.000 | 0 |
| krt | `qfn_diffpair_escape` | 1/1 | 0 | 0 | 0.000 | 0.000 | 0.000 | 0 |
| krt | `qfn_interior_pads` | 3/3 | 0 | 0 | 0.000 | 0.000 | 0.000 | 0 |
| krt | `qfn_underpad_coupling` | 0/0 | 0 | 0 | 0.000 | 0.000 | 0.000 | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 179/227 | 79 | 5 | -12.872 | -12.939 | 0.498 | 0 |
| krt | `sonde_u` | 66/66 | 3 | 1 | -0.456 | -0.456 | 0.498 | 0 |
| krt | `splitflap_driver` | 201/201 | 96 | 3 | -19.540 | -19.537 | 0.498 | 0 |
| krt | `tigard` | 290/290 | 108 | 1 | -0.356 | -0.379 | 0.500 | 0 |
| krt | `ulx3s` | 689/827 | 256 | 5 | -312.476 | -312.594 | 0.499 | 0 |
| krt | `watchy` | 178/192 | 73 | 0 | 0.000 | 0.000 | 0.499 | 0 |
| Total | 29 boards | 6729/7523 | 3145 | 199 | -1238.812 | -1241.165 | 0.500 | 0 |

## Method

The base was `930db4da9ce4a39011fdd5e6e58258bc2a6ccea4`. The [earlier screen](../2026-12-26_item496-tangent-paths/README.md) used a saved session.
This check used fresh searches on the eight demos and 21 KRT boards.
The PC was in use (Ryzen 9 9950X3D2, WSL2 Ubuntu). GCC 13.3.0 built both routers with `-O3 -Werror -ffp-contract=off`.
All runs used ordinary pages. The base CLI and library used 12 threads.
This check makes no speed claim.

KiCad 10.0.9 exported each DSN without pours. All cases used the same DSN and project rules for each board.
The base CLI and the new library ran separate default searches. Their session hashes, expansion counts, search counts and routed counts matched.
The base ran on the PC. A test program used the new library on the PC for 28 boards and on `ub-2` for `video`.
It made four copies of the default route at full precision.

- `taut` used the taut corridor pass (242).
- `fillet` used the arc fillet pass (243).
- `both` used 242 and then 243.
- `tangent` used 242 and then 243 with tangent paths (496).

The program called `verify_routes()` for each case. It wrote native tracks and session chords from the same route with the production writers.
The native results use the DSN search. A separate search with `--pcb-in` can add pad rules and give different lengths.
A separate CLI run used `--tangent-paths` on each DSN. Each session matched the test program byte for byte.
The CLI used 16 threads on `ub-5` for `haasoscope_pro_max_test` and `kit-dev-coldfire-xilinx_5213`.
It used 16 threads on `ub-1` for the other 27 boards.

KiCad 10.0.9 on `ub-5` read the native boards and imported the sessions. It checked the default session and both formats for all four cases.
The harness removed temporary graphic keepouts and copied project rules before DRC. It compared error signatures with the board without tracks.
KiCad measured the track lengths, including arcs. The connection count excludes off-board pads (item 36).
Via nets, positions, layers, diameters and drills matched across the four cases within each format.
The session grid can round a via position differently from the native grid.

The [data](results.json) give the input and session hashes, project rules, work counts, via hashes and lengths in micrometers.
The default session hash applies to the base and candidate. The tangent session hash applies to the library and CLI.
The new DRC count is the maximum across the nine checks for each board.

## Pad contacts

Initial runs lost contacts on `glasgow_revC`, `orangecrab_ext_pll` and `watchy` after taut shortening.
The DSN polygons extended beyond some rounded corners. The taut and fillet passes now keep a safety margin inside the polygon.
On `ulx3s`, KiCad missed two contacts in the native fillet control where only the middle of an arc touched a pad.
The fillet pass now keeps a straight leg on the polygon. The table gives the results after these changes.
