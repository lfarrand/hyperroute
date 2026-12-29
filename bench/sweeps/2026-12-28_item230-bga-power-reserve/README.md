# Item 230. Reserve BGA power vias before signal routing

**29 December 2026. Keep the option off.** No board lost a connection.
The gain was zero clean connections. Item 230 requires at least 20.
KiCad found 12 new thermal relief errors on two boards in each arm.
The option added no errors relative to off.

**The completion gate remains open.** The two PC records must show zero new
errors after refill. This run used `ub-1` in use. It supplies counts and
session comparisons only. It cannot replace either PC record.

## What the inputs exercise

KiCad exported 18 planes on 10 boards. The router found no eligible pad on
any of the 29 boards. No run reserved a site. This comparison checks the
case with no eligible pad. It cannot measure the benefit on an array with
an available plane.

- Haasoscope U3 has 529 pads, including 87 GND pads. The board has no
  zone. KiCad lists AB5, AB7, V17, Y14, Y16 and Y18 in open GND items.
- OrangeCrab U4 has 96 pads, including 20 GND pads. The only zone is a
  keepout. KiCad lists J2 in an open GND item.

## Results after zone refill

Each row gives counts for **both** off and on. All four session files
on each board matched byte for byte. The expansion counts also matched.
Gain is routed connections with the option on minus those with it off.
DRC gives the total error count after routing. New counts errors absent
from the same board after removal of tracks and vias and zone refill.

| Suite | Board | Routed off | Routed on | Gain | Open | Vias | DRC | New |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Demo | `ecc83-pp` | 14 | 14 | 0 | 0 | 0 | 0 | 0 |
| Demo | `interf_u` | 146 | 146 | 0 | 18 | 79 | 7 | 7 |
| Demo | `pic_programmer` | 84 | 84 | 0 | 2 | 2 | 0 | 0 |
| Demo | `StickHub` | 100 | 100 | 0 | 28 | 36 | 0 | 0 |
| Demo | `multichannel_mixer-unrouted` | 132 | 132 | 0 | 4 | 31 | 0 | 0 |
| Demo | `complex_hierarchy` | 87 | 87 | 0 | 0 | 0 | 1 | 0 |
| Demo | `kit-dev-coldfire-xilinx_5213` | 453 | 453 | 0 | 25 | 446 | 0 | 0 |
| Demo | `video` | 1204 | 1204 | 0 | 141 | 1069 | 0 | 0 |
| KRT | `cap_chain` | 4 | 4 | 0 | 0 | 0 | 0 | 0 |
| KRT | `esp_prog` | 45 | 45 | 0 | 1 | 14 | 1 | 0 |
| KRT | `fb_t2q_fresh` | 115 | 115 | 0 | 24 | 124 | 0 | 0 |
| KRT | `fb_t2q_human` | 118 | 118 | 0 | 21 | 115 | 0 | 0 |
| KRT | `fb_t2q_pairs` | 115 | 115 | 0 | 24 | 124 | 0 | 0 |
| KRT | `fb_t2q_pairs2` | 118 | 118 | 0 | 21 | 103 | 0 | 0 |
| KRT | `flat_hierarchy` | 85 | 85 | 0 | 2 | 1 | 7 | 5 |
| KRT | `glasgow_revC` | 739 | 739 | 0 | 72 | 266 | 74 | 0 |
| KRT | `haasoscope_pro_max_test` | 336 | 336 | 0 | 208 | 173 | 0 | 0 |
| KRT | `lvds_converter_dualclk` | 54 | 54 | 0 | 0 | 17 | 0 | 0 |
| KRT | `orangecrab_ext_pll` | 542 | 542 | 0 | 193 | 124 | 205 | 0 |
| KRT | `qfn_csi_underpad_diff` | 4 | 4 | 0 | 0 | 3 | 0 | 0 |
| KRT | `qfn_diffpair_escape` | 1 | 1 | 0 | 0 | 0 | 0 | 0 |
| KRT | `qfn_interior_pads` | 3 | 3 | 0 | 0 | 0 | 0 | 0 |
| KRT | `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| KRT | `rp2350_fpga_eensy_prePlane` | 179 | 179 | 0 | 48 | 79 | 104 | 0 |
| KRT | `sonde_u` | 45 | 45 | 0 | 3 | 5 | 36 | 0 |
| KRT | `splitflap_driver` | 201 | 201 | 0 | 0 | 96 | 5 | 0 |
| KRT | `tigard` | 290 | 290 | 0 | 0 | 108 | 48 | 0 |
| KRT | `ulx3s` | 689 | 689 | 0 | 138 | 256 | 283 | 0 |
| KRT | `watchy` | 178 | 178 | 0 | 14 | 73 | 219 | 0 |
| **Total** | **29 boards** | 6081 | 6081 | 0 | 987 | 3344 | 990 | 12 |

All 12 new errors were `starved_thermal` on the bottom GND zone.
The same pads failed with the option off and on, at 1 and 4 threads.

- `interf_u` had 0 errors before routing and 7 after. The affected pads
  were JP1.1, JP1.15, P1.18, U2.10, U9.C4, U9.G2 and U9.K11.
- `flat_hierarchy` had 2 errors before routing and 7 after. The affected
  pads were P2.8, P2.19, U2.10, U2.13 and U5.5.

Investigate the thermal relief failures with pours retained before
qualification. Use a board with a named plane under a fine-pitch array
to measure the effect on real pads.

## Method

1. Use commit `0f631677adbfebdc20fe8ff72b2fc108ed96bef1`, GCC 15.2.0
   Release, ordinary pages and KiCad 10.0.9 on Linux. Use the eight demos
   from `bench.demo_boards()` and the 21 entries from `bench.corpus_boards()`.
2. Call `kicad_roundtrip.prepare` with `keep_pours=True` and KiCad's
   `pcbnew`. Export once per board. Use the same DSN, project rules and
   `--skip-net` for each pour net in both arms. The usual stripped-pour
   records use different inputs.
3. For off, use the unmodified executable at the base commit. The change
   contains only tests and evidence. For on, link the same main object and
   core archive with GNU ld `--wrap` for `kr::route_board`. Copy the
   options, set only `bga_power_reserve = true` and call the real function.
   Check the plane count, `bga_power_pads` count and thread request in the
   wrapper. Run one router at a time. Use 1 and 4 threads in each arm.
4. Compare the raw session bytes and SHA-256 values. Import all 116 sessions
   separately. Use `kicad_roundtrip.scored` with refill on both boards.
   Exclude off-board pads. Count vias on the imported board. Use
   `kicad-cli pcb drc --refill-zones --severity-error` and compare error
   signatures with multiplicity via `new_violations`. Keep partial sessions
   (exit 2) and count their open connections.
5. [results.json](results.json) gives the input hashes, rule options, worker
   counts, session hashes, expansions and DRC evidence. Each refill entry
   groups equal results by session hash. The four run names identify the
   independent checks. Small boards can use fewer workers than requested.

## Implementation and fixture

`bga_power_pads` uses net identity, another copper layer and a regular
surface array with pitch at most 0.85 mm. It excludes a pad centre already
in a same-layer pour. It visits the inner rings first. The reverse order
within each ring follows row, column and pad index. The router tries four
sites clockwise on the grid. It checks the via, stub, plane boundary,
cutouts, earlier reservations and applicable routing rules. It reserves
the first legal site before the signal planners run. It skips an existing
pour connection. When another path wins, the router omits the unused stub
and via and removes the temporary obstacles at escape finalization.

The 0.8 mm fixture connected all four centre GND pads. All 12 signals
kept their escapes and passed the independent copper check. Requests for
1, 4 and 16 threads gave identical sessions and 1,152 expansions. The
13 nets limited the last run to 13 workers. Three independent links
outside the array let a second test use 1, 4 and 16 actual workers.
All three runs matched at 19 routed connections and 1,185 expansions.

The tests now let Catch2 discover every clearance and selection section.
An early return previously hid seven sections. A new case checks that a
permitted through via moves when its annulus overlaps a pour cutout.
No production source or default changed.
