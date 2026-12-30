# Recommended fabrication margins (item 331)

**29 December 2026. Keep the option off by default.** No board lost a connection.
Four boards gained 11 connections in total, from 6,729 to 6,740 of 7,523.
The via count increased by 17, from 3,145 to 3,162.
The other 25 boards gave identical session bytes. KiCad found no new DRC violations.

We compared the same 8 demo boards and 21 KRT boards with
the option off and on. KiCad counted the connections and vias after session import.
The stop condition in [item 331](../../../docs/PLAN.md#331-select-the-fabrication-limits-from-copper-weight-mask-color-and-margin-level)
applies to each board separately.

## Method

We used trial commit `6815c3e4f296b4540e42eaabb87345db9eb0147c` on
`2aabd609fec1310cdcc5c96ef9829025c93110ea`. The host was ub-2, a shared Linux machine.
GCC 15 built the library with `-O3 -DNDEBUG -Werror -ffp-contract=off`.
Both runs used two threads, ordinary pages and the same project rules.
We did not measure speed.

1. Use `demo_boards()` from `tools/bench.py` and the boards in `bench/corpus/krt`.
   For each board, call `project_rules()` and `prepare()` from `tools/kicad_roundtrip.py`.
   Use KiCad 10.0.9 with `pcbnew`. Strip the copper and pours once per pair.
2. Read the same DSN with `read_dsn()` for both runs. Start with the default
   `RouterOptions`, set `threads` to 2 and apply the project limits in the
   [results](results.json). Use `route_board(board, options)` for the control.
   For the trial, read the stripped board with `read_kicad_pcb()` and call
   `route_with_fab_margins(board, pcb, options, default_fab_capability_profile(board.layers.size()))`.
   This is the routing function for `--fab-recommended`. We used the library so the
   control follows the standard DSN benchmark. The CLI with `--pcb-in` also loads native board rules.
3. Use `write_ses()` with the session and DSN file names. Import each session into
   a separate copy with `import_ses()`. Run `scored()`, `copper_stats()` and
   `new_violations()` against the stripped board without a pour refill.
   The results include both router and KiCad counts, the expansion counts and the
   SHA-256 hashes of both inputs and each session.

The trial first requires 0.35 mm from a component hole wall to other copper
on the outer layers and a via ring of 0.075 mm. It keeps the first copper fixed.
For connections still open, it permits 0.28 mm and 0.05 mm, respectively.
Stricter project rules still apply.

## Results

| Board | Off, connected | On, connected | Off, vias | On, vias | Off, new DRC | On, new DRC |
|---|---:|---:|---:|---:|---:|---:|
| `StickHub` | 222/226 | 222/226 | 50 | 50 | 0 | 0 |
| `cap_chain` | 4/4 | 4/4 | 0 | 0 | 0 | 0 |
| `complex_hierarchy` | 112/112 | 112/112 | 1 | 1 | 0 | 0 |
| `ecc83-pp` | 20/20 | 20/20 | 0 | 0 | 0 | 0 |
| `esp_prog` | 45/46 | 45/46 | 14 | 14 | 0 | 0 |
| `fb_t2q_fresh` | 115/139 | 115/139 | 124 | 124 | 0 | 0 |
| `fb_t2q_human` | 118/139 | 118/139 | 115 | 115 | 0 | 0 |
| `fb_t2q_pairs` | 115/139 | 115/139 | 124 | 124 | 0 | 0 |
| `fb_t2q_pairs2` | 118/139 | 118/139 | 103 | 103 | 0 | 0 |
| `flat_hierarchy` | 127/127 | 127/127 | 2 | 2 | 0 | 0 |
| `glasgow_revC` | 739/811 | 740/811 | 266 | 267 | 0 | 0 |
| `haasoscope_pro_max_test` | 336/544 | 336/544 | 173 | 173 | 0 | 0 |
| `interf_u` | 198/200 | 198/200 | 86 | 86 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 534/534 | 359 | 359 | 0 | 0 |
| `lvds_converter_dualclk` | 54/54 | 54/54 | 17 | 17 | 0 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | 160/160 | 38 | 38 | 0 | 0 |
| `orangecrab_ext_pll` | 542/735 | 542/735 | 124 | 124 | 0 | 0 |
| `pic_programmer` | 125/125 | 125/125 | 4 | 4 | 0 | 0 |
| `qfn_csi_underpad_diff` | 4/4 | 4/4 | 3 | 3 | 0 | 0 |
| `qfn_diffpair_escape` | 1/1 | 1/1 | 0 | 0 | 0 | 0 |
| `qfn_interior_pads` | 3/3 | 3/3 | 0 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 0/0 | 0/0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 179/227 | 185/227 | 79 | 83 | 0 | 0 |
| `sonde_u` | 66/66 | 66/66 | 3 | 3 | 0 | 0 |
| `splitflap_driver` | 201/201 | 201/201 | 96 | 96 | 0 | 0 |
| `tigard` | 290/290 | 290/290 | 108 | 108 | 0 | 0 |
| `ulx3s` | 689/827 | 691/827 | 256 | 261 | 0 | 0 |
| `video` | 1434/1458 | 1436/1458 | 927 | 934 | 0 | 0 |
| `watchy` | 178/192 | 178/192 | 73 | 73 | 0 | 0 |
| **Total** | 6729/7523 | 6740/7523 | 3145 | 3162 | 0 | 0 |

## CLI checks

We also tested four boards through the program with `--input`, `--pcb-in`,
`--threads 2` and the project rules, with and without `--fab-recommended`.
These checks use the native board rules in both runs.
Each pair gave identical session bytes and zero new KiCad violations.

| Board | Connected in both runs | Vias in both runs |
|---|---:|---:|
| `esp_prog` | 45/46 | 17 |
| `fb_t2q_fresh` | 115/139 | 124 |
| `fb_t2q_pairs` | 115/139 | 124 |
| `fb_t2q_pairs2` | 118/139 | 103 |

We stopped a fifth CLI check during the control on `orangecrab_ext_pll`.
It supplies no CLI result. The DSN comparison above includes both completed runs on that board.
The difference in the control via count on `esp_prog` shows why we keep the two comparisons separate.

After the trial, commit `bbc389ed` corrected the mask audit tolerance and the wording
of a retry note. It made no change to the routes. We used `tools/determinism.py` to route twice
with two threads and once with one thread per board. The session bytes, connection counts,
expansions and searches matched on all six boards. We used the default route on
`ecc83-pp`, `interf_u`, `pic_programmer`, `StickHub` and `multichannel_mixer-unrouted`.
We used `--pcb-in` and `--fab-recommended` on `esp_prog`.
