# Pin assignments and surface routing, 30 December 2026

**Measured on Apple M1 Max (`macos-arm64`) — functional closure, query counts, expansion counts, determinism, and KiCad 10.0.9 DRC verification only (no PC speed claim).**

The Release build used `2829a362f608ff4308aba81e9cd347aa33ee9af8`. Both KiCad CLI
and its bundled Python module reported 10.0.9. Every exported DSN had
`(host_version "10.0.9")`. All routing, scoring and tests were offline.

## Item 257. Decision for Lee

None of nine candidate groups across eight demos closed an open within one million
expansions. Seven demos reached the limit. On coldfire, interf_u, pic_programmer and
video the exchanged assignments even wrote the same copper. The mixer saved
0.331 mm at equal opens and vias. Reversing StickHub R1 lost two connections.
Each of the four synthetic groups closed two opens without losing any. These are
separate trials on two boards. Their gains cannot be added together on one board.

**Keep item 258 opt-in and leave item 262 closed.** The synthetic cases show a reason
to keep a bounded search available. The demos give no evidence for enabling it by
default. This study did not compare joint escape algorithms. The pinned plan already
marks both items done. Lee has yet to declare the real groups required by item 257.
These are proposed electrical equivalences for a routing screen, without permission
to change a design. Apply the plan's decision rule only after an approved study on
boards with genuine residual opens. A budget stop alone can leave an open.

### Group declarations

Each row gives the source pads in order. The destination list moves their nets in
that order. RR1 has equal branches to a fixed common pin. Only the listed taps move.
The other demo parts are ordinary two-terminal resistors. No GPIO, bus protocol,
connector pinout or programmable logic equivalence was assumed. The two interf_u
contracts overlap and were run separately.

| Board | Group | Part | Source pad = net | Pins | Orders | Best destinations |
|---|---|---|---|---:|---:|---|
| StickHub | R1-equal | R1 10k | `1=+5V`, `2=Net-(U1-VBUS_SENSE)` | 2 | 2 | 1, 2 |
| coldfire | R101-equal | R101 4,7K | `1=+3.3V`, `2=/CLKMOD0` | 2 | 2 | 1, 2 |
| complex_hierarchy | R201-equal | R201 1K | `1=Net-(C202-Pad1)`, `2=/ampli_ht_vertical/PIEZO_IN` | 2 | 2 | 1, 2 |
| ecc83-pp | R1-equal | R1 1.5K | `1=Net-(U1A-G)`, `2=Net-(U1A-K)` | 2 | 2 | 1, 2 |
| interf_u | RR1-equal | RR1 9x1K | `2=/REF5`, `3=/REF4` | 2 | 2 | 2, 3 |
| interf_u | RR1-three | RR1 9x1K | `2=/REF5`, `3=/REF4`, `4=/REF8` | 3 | 6 | 2, 3, 4 |
| multichannel_mixer-unrouted | R1-equal | R1 R1206_10K_1%_0.25W_100PPM | `1=Net-(IC1B-IN+)`, `2=+12V` | 2 | 2 | 2, 1 |
| pic_programmer | R1-equal | R1 10K | `1=/VPP_ON`, `2=Net-(D2-A)` | 2 | 2 | 1, 2 |
| video | RR1-equal | RR1 8x10K | `2=/buspci.sch/EQ0`, `3=/DQ31` | 2 | 2 | 2, 3 |
| cross-bga | bank0 | U1 | `A1=D0`, `A3=D2`, `B1=D4` | 3 | 6 | A3, A1, B1 |
| cross-bga | bank1 | U1 | `A2=D1`, `A4=D3`, `B2=D5` | 3 | 6 | A4, A2, B2 |
| cross-header | bank0 | J1 | `1=D0`, `3=D2`, `5=D4` | 3 | 6 | 3, 1, 5 |
| cross-header | bank1 | J1 | `2=D1`, `4=D3`, `6=D5` | 3 | 6 | 4, 2, 6 |

### Results

D is the declared order and B the best, including D. The open delta is B minus D.
Each result cell gives routed/total, opens, vias, mm and expansions, in that order.
KiCad opens are the on-board connectivity counts after import. Pool equality
covers every trial. The final column compares D with a separate no-swap route.
DRC counts new errors.

| Board | Group | D | B | Δ opens | KiCad opens D/B | New DRC | 1t = 4t pool | D = base |
|---|---|---|---|---:|---:|---:|---|---|
| StickHub | R1-equal | 187/226, 39, 37, 274.183, 1002660 | 187/226, 39, 37, 274.183, 1002660 | 0 | 40/40 | 0 | yes | yes |
| coldfire | R101-equal | 71/534, 463, 13, 336.852, 1001402 | 71/534, 463, 13, 336.852, 1001402 | 0 | 462/462 | 0 | yes | yes |
| complex_hierarchy | R201-equal | 105/112, 7, 1, 957.421, 1000974 | 105/112, 7, 1, 957.421, 1000974 | 0 | 7/7 | 0 | yes | yes |
| ecc83-pp | R1-equal | 20/20, 0, 0, 205.722, 45501 | 20/20, 0, 0, 205.722, 45501 | 0 | 0/0 | 0 | yes | yes |
| interf_u | RR1-equal | 48/200, 152, 0, 425.682, 1006657 | 48/200, 152, 0, 425.682, 1006657 | 0 | 152/152 | 0 | yes | yes |
| interf_u | RR1-three | 48/200, 152, 0, 425.682, 1006657 | 48/200, 152, 0, 425.682, 1006657 | 0 | 152/152 | 0 | yes | yes |
| multichannel_mixer-unrouted | R1-equal | 116/160, 44, 7, 832.034, 1004101 | 116/160, 44, 7, 831.703, 1006300 | 0 | 47/47 | 0 | yes | yes |
| pic_programmer | R1-equal | 43/125, 82, 0, 466.411, 1082126 | 43/125, 82, 0, 466.411, 1082126 | 0 | 82/82 | 0 | yes | yes |
| video | RR1-equal | 64/1458, 1394, 25, 297.664, 1003880 | 64/1458, 1394, 25, 297.664, 1003880 | 0 | 1394/1394 | 0 | yes | yes |
| cross-bga | bank0 | 4/8, 4, 0, 16.800, 74924 | 6/8, 2, 0, 31.208, 41730 | -2 | 4/2 | 0 | yes | yes |
| cross-bga | bank1 | 4/8, 4, 0, 16.800, 74924 | 6/8, 2, 0, 31.374, 41638 | -2 | 4/2 | 0 | yes | yes |
| cross-header | bank0 | 4/8, 4, 0, 21.600, 45122 | 6/8, 2, 0, 32.400, 24077 | -2 | 4/2 | 0 | yes | yes |
| cross-header | bank1 | 4/8, 4, 0, 21.600, 45122 | 6/8, 2, 0, 32.400, 24077 | -2 | 4/2 | 0 | yes | yes |

KiCad and the native router count different numbers of opens on StickHub,
coldfire and the mixer. The mixer also has 40 off-board pads excluded by
`connection_counts`. Both measures agree on the change for every winner.
complex_hierarchy retained one existing silkscreen error. No new error appeared.

### Session SHA-256

An equals sign in B means the full D digest on the same row.

| Board and group | D | B |
|---|---|---|
| StickHub R1-equal | `ceece012ce6ccd0445917cec0c2c9df5d12ff0d9f524787e55049e4309981298` | `=` |
| coldfire R101-equal | `3835826613a611431f64da0d319b2b321245f8f64371a92b95df93c70378b49e` | `=` |
| complex_hierarchy R201-equal | `a159dcdfb59e464d9683155082042300c49414454cc75831dc90ec0a804ab988` | `=` |
| ecc83-pp R1-equal | `f18e938bfc6a9a09960aa22e67236130c795da6650e37bb754174f11612df07f` | `=` |
| interf_u RR1-equal | `713a44eaf1a94edb01f41322b495be32dac5feb46879f73c52a515cb769782a2` | `=` |
| interf_u RR1-three | `713a44eaf1a94edb01f41322b495be32dac5feb46879f73c52a515cb769782a2` | `=` |
| multichannel_mixer-unrouted R1-equal | `ffeb2fc8be24c32bbedab6cc311d8e3643ea9693b9a3266748c268d2e58dd9b4` | `deec9f192664c9127026bacb46c79be0678739dede49f3777e162d03e2873323` |
| pic_programmer R1-equal | `4459dc0e1340c86f59b7005e777526e0ac39d4efb6e4f0c6c0272d193a20868e` | `=` |
| video RR1-equal | `ab41eb8c5cb60e21e1b40ee5c173e3b48c97d7f610fb72ca1a07f390437b07df` | `=` |
| cross-bga bank0 | `30363a1c73ac68e591dc45add2bfb38771d69dd1896b7fa3b6436a97a74bf9b3` | `08be8e737bfadf37817c559c6cf2f2efd7003cbe9fb7cbd17f0e29b645cdcacc` |
| cross-bga bank1 | `30363a1c73ac68e591dc45add2bfb38771d69dd1896b7fa3b6436a97a74bf9b3` | `c805a7420cc70fb70149cf2972e92c597788839d62be2d3c16838d9e912659b0` |
| cross-header bank0 | `41892bbdbb563f8f3303cb8a17555e8f2f93b0bd37db97a539bbc5110144348e` | `d1e7dc747c86203464f92d499136fcf7160548816e0cf1e18d5c977da7fa443a` |
| cross-header bank1 | `41892bbdbb563f8f3303cb8a17555e8f2f93b0bd37db97a539bbc5110144348e` | `7d07ae3fe11071c35f47c719838b06a2a79bd075f7c44216361393f4cb1c3521` |

### How to repeat the pin study

1. Use the eight `tools/bench.py` demos. [The pin record](item257_results.json)
   includes source hashes, project hashes where present, each order, the index
   of the winner and both connectivity counts. Use KiCad Python and
   `kicad_roundtrip.strip_for_routing` with its defaults. Save as
   `board.kicad_pcb` and copy the matching project rules. The unrouted mixer
   has no same-stem project. StickHub's placement referee refused 46 existing
   courtyard overlaps before routing. For that row only, omit footprint graphics
   on F.CrtYd and B.CrtYd in the test copy. Its result excludes courtyard validation.
2. Build `kr_pin_permutation` and `hyperroute` in Release. Run
   `kr_pin_permutation board.kicad_pcb c.json 1000000`. Use
   `{"schema_version":1,"groups":[{"type":"pins","name":"RR1-three","ref":"RR1","pins":["2","3","4"]}]}`
   for the three-tap case. Substitute the record's group objects for the others.
   Put both disjoint banks of each synthetic fixture into its contract. Item 256
   verifies each order. The tool takes 2–8 pins, starts each order from the input
   board and minimizes opens, then vias, then rounded micrometres. First wins a tie.
   The limit is checked between work units. The table gives actual expansions.
3. The program emits TSV. To capture copper, use the observer of
   `kr::pin_permutation::measure` from `tools/pin_permutation.hpp` and call
   `kr::write_ses(out, board, route, "board.ses", "board.dsn")`. Generate the
   matching board with `apply_verified_swap_to_pcb` on the same moves.
   Independently call `route_board` on the unswapped original with the board
   builder, rule engine and floors of `src/pin_assignment.cpp::route_trial`,
   skipping swap application. Compare the resulting session bytes with D.
   This is a bounded native default, distinct from an unlimited DSN benchmark.
4. Replay the orders with four independent workers, worker k taking indices
   k, k+4, and so on. Two-order groups use two of the four slots. Compare bytes
   with the serial observer. A positive expansion limit requires a single search
   thread. For every trial that finished below the limit, also rerun the same
   assignment with four routing threads and no limit. Those bytes matched too.
   A null `ses_router_4t` marks a capped trial without that extra comparison.
5. Export each assigned board with KiCad Python. For SES import temporarily use
   standard copper layer names, then restore the demo aliases. Check that the
   imported track and via count matches all SES segments and vias. Run
   `kicad_roundtrip.drc` before and after import and compare signatures with
   `new_violations`. Get opens from `connection_counts` even if CLI truncates them.

The synthetic boards are 16 × 10 mm with two copper layers. A keepout from
x = 7.7 to 8.3 mm spans their height and blocks tracks and vias on both layers.
All pads are 0.65 mm across on F.Cu. The header has square pads 1–8 at y = 2,
with x = 3.2, 4.4, 11.6, 12.8, 5.6, 6.8, 9.2, 10.4 mm. The BGA replaces that
row with round pads A1–A4 and B1–B4 at y = 2 and 3.2, x = 5.6, 6.8, 9.2, 10.4.
The source nets in order are D0 through D7. J2 uses the header positions at
y = 8, square pads in the source numbering and nets D2, D3, D0, D1, D4, D5,
D6, D7. The four straight-through signals compete for space with the four
crossed ones. Both boards use native defaults without a project.

## Item 249. Surface checks

The six established fixtures recovered four connections. Each demo subset already
routed fully with the default clearance proxy. The extra front-slot test gained one.
On front-flat and the drawing-only barrier control, default routing used two vias
and the back layer. Surface routing rejected the direct path and left one open.
Keep the option experimental. A clean insulation audit does not imply closure.

Each row gives clearance and creepage in mm. H means HV, L means LV and A means
AUX. Each pair uses the same distances within a row. The table counts surface
queries and rejected candidate paths separately. Both thread requests, both
output formats and the two default runs passed their respective checks.

| Case | Domains | Air / surface | Default routed | Surface routed | Vias | Expansions | Queries | Rejected | Item 247 failures | New DRC | 1t = 4t | Default repeat |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|
| coldfire | H L | 2.5 / 6.4 | 2/2 | 2/2 | 0 | 16 | 8 | 0 | 0 | 0 | yes | yes |
| multichannel_mixer-unrouted | H L | 2.5 / 6.4 | 6/6 | 6/6 | 0 | 265 | 24 | 0 | 0 | 0 | yes | yes |
| video | H L | 2.5 / 6.4 | 2/2 | 2/2 | 0 | 11 | 8 | 0 | 0 | 0 | yes | yes |
| four-layer | H L A | 0.5 / 5.5 | 1/2 | 2/2 | 1 | 1850 | 12 | 0 | 0 | 0 | yes | yes |
| front-flat | H L | 0.5 / 5.5 | 1/1 | 0/1 | 0 | 81 | 1 | 1 | 0 | 0 | yes | yes |
| front-slot | H L | 0.5 / 5.5 | 0/1 | 1/1 | 0 | 81 | 4 | 0 | 0 | 0 | yes | yes |
| inner-track | H L A | 0.5 / 5.5 | 1/2 | 2/2 | 2 | 10045 | 20 | 0 | 0 | 0 | yes | yes |
| raised-no-credit | H L | 0.5 / 5.5 | 1/1 | 0/1 | 0 | 81 | 1 | 1 | 0 | 0 | yes | yes |
| slotted | H L A | 0.5 / 5.5 | 1/2 | 2/2 | 0 | 162 | 8 | 0 | 0 | 0 | yes | yes |
| undersized | H L A | 0.5 / 5.5 | 1/2 | 1/2 | 0 | 162 | 5 | 1 | 0 | 0 | yes | yes |
| unslotted | H L A | 0.5 / 5.5 | 1/2 | 1/2 | 0 | 162 | 5 | 1 | 0 | 0 | yes | yes |
| via-crossing | H L A | 0.5 / 5.5 | 1/2 | 2/2 | 1 | 1850 | 12 | 0 | 0 | 0 | yes | yes |

### Inputs and independent verification

[The surface record](item249_results.json) gives both thread requests, each
session SHA-256, the repeated default hash and the measured air and surface
distances for every pair. These 400 V example inputs are test conditions.
They establish no voltage rating or safety certification.

* Use [the original fixture generator](../2026-12-28_item249-surface-route/hv.py)
  for slotted, unslotted, undersized, four-layer, via-crossing and inner-track.
  HV includes HV1 and, on inner-track, W1 and W2. LV and AUX have their named nets.
  Use the two `surface_pcb` cases in `tests/test_insulation.cpp` for front-flat
  and front-slot with the same project and a two-domain contract. For
  raised-no-credit, put the same 10 × 1 mm rectangle on Dwgs.User on front-flat.
  This is a negative control. The pinned model has no raised dielectric height
  input and gives the marking no surface credit. Physical raised barriers remain untested.
* The demo cases use real placements, outlines, stacks and complete selected
  nets. These are reduced test boards. The pinned router requires rectangular
  or round outer SMD pads, domain membership for every pad, no zones or hardware
  and polygonal boundaries. On stripped copies retain only pads of the two nets
  below and their footprints. Remove zones and non-outline board graphics,
  use standard copper names and square off rounded rectangles. Leaving copper
  text on coldfire or video produced an unknown audit, so those attempts were
  excluded. No original demo is qualified for high voltage.
* Use `creepage_kicad_compare.build_kicad_project(0.8)` with a 0.2 mm minimum
  track width. Use the example insulation record from `build_insulation_spec`,
  the pair distances above, a 0.8 mm minimum groove and 1 mm inner clearance
  on multilayer boards. Apply the matching KiCad creepage rule between the
  selected primary and secondary nets. On coldfire add a rectangular milled
  slot from (168, 68) to (169, 80) mm on Edge.Cuts.

| Demo | Primary (H) | Secondary (L) |
|---|---|---|
| coldfire | `Net-(U203-C1+)` (C210.1, U203.1) | `Net-(U202-C1+)` (C205.1, U202.1) |
| multichannel_mixer-unrouted | `Net-(IC5A-IN-)` (C33.1, IC5.2, R37.2, R38.1) | `Net-(IC2A-IN-)` (C6.1, IC2.2, R4.2, R5.1) |
| video | `Net-(C40-Pad2)` (C40.2, R23.2) | `Net-(C39-Pad2)` (C39.2, R24.2) |

Run `kicad_roundtrip.run` with KiCad Python, the stem `fixture` and empty extra
arguments before and after routing with `--route-surface --insulation-domains domains.json
--threads N --pcb-out native.kicad_pcb` for N = 1 and 4. The harness supplies
`--pcb-in`. Check canonical DSN hashes and compare matching SES files byte for byte.
Surface mode forces one search worker. The query counter includes segment and via
checks during search and validation of the result and both output representations.

Copy the project and rules to each native output. Run KiCad DRC on the imported
session and the native board against the stripped baseline. Reopen each output
in a separate `hyperroute --pcb-in BOARD --insulation-domains domains.json
--audit-json REPORT` invocation. Require every item 247 pair to pass and no
unknowns. Check opens separately. Tests of these saved records run offline with
`python3 -m pytest tests/python/test_item257_249_records.py`.
