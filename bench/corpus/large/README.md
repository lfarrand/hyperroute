# Public large boards

These six Antmicro designs are development inputs for item 132. Keep them out of the
sealed evaluation. The eight demos and the 21 KRT boards stay in their own suites.

## Sources and permission

Each link identifies the source revision. Each project README specifies Apache-2.0.
Each folder contains the original LICENSE. No source tree had a separate NOTICE file.
The licence covers the design files. HyperRoute does not change their licence.

| Design at the source revision | Attribution | Licence |
|---|---|---|
| [jetson-agx-thor-baseboard](https://github.com/antmicro/jetson-agx-thor-baseboard/tree/507847a5f8063fcba7b4f78de358bedb68962145) | Copyright (c) 2025-2026 Antmicro | [Apache-2.0](jetson-agx-thor-baseboard/LICENSE) |
| [kintex-410t-devboard](https://github.com/antmicro/kintex-410t-devboard/tree/aeacd840ec3d5b4d93b789ccd99c30c50da11d71) | Copyright (c) 2022-2025 Antmicro | [Apache-2.0](kintex-410t-devboard/LICENSE) |
| [rdimm-ddr4-tester](https://github.com/antmicro/rdimm-ddr4-tester/tree/e7c85ebc9eb35645a6c467b0362270a5792d2726) | Copyright (c) 2021-2023 Antmicro | [Apache-2.0](rdimm-ddr4-tester/LICENSE) |
| [rdimm-ddr5-tester](https://github.com/antmicro/rdimm-ddr5-tester/tree/85de45ca7921ddf26fcff6d561ce1719204d6ddd) | Copyright (c) 2021-2026 Antmicro | [Apache-2.0](rdimm-ddr5-tester/LICENSE) |
| [polarfire-som](https://github.com/antmicro/polarfire-som/tree/1c787f6b8bb91cfc65c87a11866b2d13cb3f11a0) | Copyright (c) 2023-2025 Antmicro | [Apache-2.0](polarfire-som/LICENSE) |
| [lpddr4-test-board](https://github.com/antmicro/lpddr4-test-board/tree/5c8b5d3c27d6f3e802dc2d9022a1b1e87b725e5b) | Copyright (c) 2021-2025 Antmicro | [Apache-2.0](lpddr4-test-board/LICENSE) |

## Input checks

[large-sources.json](large-sources.json) gives the full commit, credit and SHA-256
for each file. Each project folder has the name of its source repository. The files
come from the root of that repository. The board, project, rules and licence files
retain the original bytes. LPDDR4 has no separate rules file.

Run `python tools/corpus.py show bench/corpus/large` from the repository root.
The tool checks the source records, licence texts and hashes before it reads the
boards. It accepts only the two Apache-2.0 texts reviewed for this set. Review
each new design and its licence before you add it. The [manifest](corpus.json)
lists the project classes and the custom rules that the tool cannot apply.

PR #160 found no qualifying six-layer PCBench design for the sealed set.
The six projects here come from Antmicro, as listed in report 06. On 21 December 2026, all six designs passed this check.

```sh
python3 tools/heldout_corpus.py dedupe --candidates bench/corpus/large --references krt=bench/corpus/krt heldout=bench/corpus/heldout copperhead=bench/corpus/copperhead
```

The tool included the eight KiCad 10.0.9 demos. It compared the six designs with
each other and with 21 KRT, 17 sealed and 18 Copperhead boards and the demos.
It found no equal file SHA-256, no equal geometry hash and no near duplicate
at the 0.85 Jaccard threshold. The file hashes are in [large-sources.json](large-sources.json).
Include `large=bench/corpus/large` in the references for future sealed candidates.

## Before routing

On 19 December 2026, KiCad 10.0.9 read copies of these boards on Windows.
At HyperRoute commit `345e8540`, `kicad_roundtrip.prepare` removed the tracks,
vias and copper pours. It kept rule areas and exported each DSN.
`connection_counts` counted on-board ratsnest edges without a zone refill.
The counts were the same with all pads included.

An offline C++ probe read each DSN with the default options and the limits from
`project_rules`. It applied the rule floors and safety margin. It called
`plan_nets`, `plan_existing`, `report_existing` and `choose_grid` in that order.
It stopped before the search. The cell count includes all copper layers.

| Project | Connections | Layers | Columns | Rows | Cells |
|---|---:|---:|---:|---:|---:|
| jetson-agx-thor-baseboard | 3,462 | 10 | 3,252 | 1,809 | 58,828,680 |
| kintex-410t-devboard | 3,231 | 10 | 2,405 | 2,405 | 57,840,250 |
| lpddr4-test-board | 1,331 | 8 | 1,985 | 1,625 | 25,805,000 |
| polarfire-som | 1,667 | 14 | 1,215 | 885 | 15,053,850 |
| rdimm-ddr4-tester | 2,209 | 12 | 2,785 | 1,642 | 54,875,640 |
| rdimm-ddr5-tester | 2,544 | 12 | 2,805 | 1,748 | 58,837,680 |

## Net classes

Use KiCad 10.0.9 with its Python module. Run
`python tools/corpus.py check-large-classes` before the first route.
The command checks the licences and file hashes. It copies each project to a
temporary folder. It compares every named net on the source copy, the stripped
board and the DSN. It also checks the project and rule files and the class
floors in the router options. It does not start a router.

Each `net_classes_sha256` in [large-sources.json](large-sources.json) covers
the sorted list of `[net name, [effective class name, clearance in nm]]` pairs.
Use Python JSON with ASCII escapes and no spaces. This check detects a change
even if KiCad and its export lose the same assignment. The DSN name
`kicad_default` means `Default`.

On 19 December 2026, all 6,023 named nets on the six boards had the same class
and clearance in KiCad and the prepared DSNs. The DDR4 tester has nine class
definitions. Its project has no net assignments or patterns. The board has
919 named nets. KiCad assigned all 919 to `Default` with 90 µm clearance.
The DSN had the same 919 nets in `kicad_default`.

The DDR4 rules specify a 100 µm minimum for `40Ohm-se_DQ` outside the U15
courtyard on four layers. The option `--class-clearance-um 40Ohm-se_DQ=100.0`
stays in the input. The warning is correct. No net in this project uses that
class. Do not infer class membership from a net name.

For a control, use a separate temporary copy. Set
`net_settings.netclass_assignments` in that copy to
`{"HR_DQ0": ["40Ohm-se_DQ"]}`. Load the copy with `pcbnew.LoadBoard` and
export it with `kicad_roundtrip.prepare`. KiCad and the DSN then put only
`HR_DQ0` in that class at 100 µm. The other 918 nets stay in `Default`.
Keep this copy out of the benchmark.

## Custom rules and through drills

Run `python tools/corpus.py check-large-rules` with KiCad 10.0.9 Python.
The command checks the classes, rule notes and through vias in the benchmark inputs.
It checks the drill, pad diameter and annular ring on each layer.
It rejects a change to the Jetson net counts or an invalid drill.
It does not start a router.

For `bench.py --boards bench/corpus/large`, the harness checks the pinned files first.
It uses a temporary project for PolarFire and a stricter clearance for Jetson.
Each affected JSON row contains `manifest.benchmark_rules`. This field gives
the rule scope and the SHA-256 values of the source and export projects.
The [benchmark procedure](../../../docs/BENCHMARKS.md#public-large-boards-item-132) uses these two cases only in the large series.

### The 171 notes

On 19 December 2026 the five custom rule files had 67 rules and 176 constraints.
Each of the 171 notes identifies one `opt` value with no `min` or `max`.
These values specify preferred geometry. They do not set mandatory limits.
This includes all 47 pair gaps, even where the note mentions DRC.
A clean DRC report cannot show that the layout meets these preferences.

| Project | Width | Clearance | Pair gap | Total | Layer only | Inside courtyard | Outside courtyard | No class match |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Jetson | 4 | 0 | 4 | 8 | 8 | 0 | 0 | 0 |
| Kintex | 15 | 15 | 11 | 41 | 17 | 9 | 15 | 0 |
| LPDDR4 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| PolarFire | 8 | 8 | 6 | 22 | 22 | 0 | 0 | 0 |
| DDR4 | 27 | 23 | 18 | 68 | 0 | 0 | 0 | 68 |
| DDR5 | 12 | 12 | 8 | 32 | 23 | 6 | 0 | 3 |
| Total | 66 | 58 | 47 | 171 | 70 | 15 | 15 | 71 |

The last four columns divide the same notes by condition. First test the
class against the effective classes of named nets. Count each constraint once,
including a condition with several alternatives. For a match, record the layer
or courtyard condition. A match does not show that a track will enter the area
or that a pair exists. KiCad still selects the applicable rule at each location.

- Kintex uses U1 and J18. Two rules have the name `90OHM_diff_inner`.
  One selects the inside of U1 and one selects the outside. Keep both.
- LPDDR4 has no separate rules file. The project limits still apply.
- PolarFire specifies `(opt 0.mm)` for inner-layer clearance in `50OHM_SE_inner`.
  Keep the 90 µm board minimum.
- DDR4 has only `Default` nets. This also excludes the selector
  `40Ohm-diff_DQS`. Do not substitute `80Ohm-diff_DQS`.
- DDR5 uses U34. Its only `90Ohm-diff` rule has three preferences.
  The two project patterns use `/Debug FTDI/DBG_USB_N` and
  `/Debug FTDI/DBG_USB_P`. The board uses `/Debug FTDI + VNA/` for both nets.
  KiCad and the DSN give both nets the class `Default`. On temporary test pads,
  KiCad assigned the two shorter names to `90Ohm-diff`. The intended class
  for the actual USB nets is unknown. Do not change the source patterns.

### The five clearance minima

Four DDR4 constraints have a 100 µm minimum and a 400 µm preference.
They select In2, In5, In7 and In9 outside U15. The 100 µm class option remains
in the input. [No named net uses it](#net-classes).

The Jetson rule `(hs_zone_clearance` specifies 1 mm between a member of
`*diff*` and a zone on the same layer. It excludes net names that match
`*USB*`. Of 432 differential class assignments, 293 names occur in the DSN.
Group those names by class. The 200 names without `USB`
comprise 84 DP, 64 PCIE, 12 SFI and 40 CSI nets. The 93 USB names
comprise 75 USB SS and 18 USB 2.0 nets.

The prepared board has no copper pours. Its 60 board zones and six footprint
zones are rule areas. The option `--class-clearance-um "*diff*=1000.0"` still
targets all 293 nets. The class matcher in `src/board.cpp` raises their
100 µm clearance to 1 mm without the zone, layer or USB tests. This can
restrict routes. The effect on completion is unknown. Both projects retain
the numerical minima in the options. Neither option preserves the exact scope.
Keep both floors. Treat the Jetson result as a separate, more restrictive case.
It cannot predict completion with the original rule scope.

### Separate drill check

All dimensions are in µm. Each minimum comes from the original project.
The last column applies only to these input checks.

| Project | DSN pad / drill / ring | Minimum pad / drill / ring | Decision |
|---|---:|---:|---|
| Jetson | 450 / 100 / 175 | 450 / 100 / 125 | Keep the stricter class floor. |
| Kintex | 450 / 200 / 125 | 450 / 200 / 125 | Pass. The ring equals the minimum. |
| LPDDR4 | 500 / 200 / 150 | 450 / 150 / 50 | Pass. No custom rules file. |
| PolarFire | 450 / 100 / 175 | 350 / 150 / 100 | Use a 150 µm drill on a copy only. |
| DDR4 | 500 / 200 / 150 | 450 / 150 / 50 | Pass. Keep the unused class floor. |
| DDR5 | 450 / 100 / 175 | 450 / 100 / 125 | Pass. Keep the two USB nets in their KiCad class. |

PolarFire has 1,565 original vias at 350 / 150 µm. Its project class settings
give a 100 µm drill. After removal of the original copper, the DSN lists only
`Via[0-13]_450:100_um`. All five exported classes select it. The DSN reader
gets the drill from this name in `src/dsn_reader.cpp`. The project options carry no minimum through
drill. The class and clearance checks alone cannot detect this conflict.

On a disposable copy, change only `via_drill` from 0.10 to 0.15 mm in all
nine project classes. Keep the 0.45 mm pad. The control below writes this
project with LF line endings. Its SHA-256 is
`35d88b8845841ceddaa9cb45dc7aea78065a6733bc09d60b5863ba5d5dfd01b7`.
KiCad exported `Via[0-13]_450:150_um`. The ring is 150 µm on all 14 layers.
Only the path and the seven references to the via name changed in the
parsed DSN. The board, the padstack and five classes use that name.

The large series uses this copy for export and for the stripped DRC baseline.
The project minima and the custom rules stay the same. The router reports the grid for this export.
Do not replace the 450 µm pad with the 350 µm pad from the original copper.

### KiCad controls

Use KiCad 10.0.9. Put `kicad-cli` on PATH. Use KiCad Python
to run `python tests/python/large_board_controls.py -v` for controls 1 and 2.
The [tests](../../../tests/python/large_board_controls.py) check the source
hashes and use temporary copies. They use KiCad DRC without a zone refill.
The checks below use the original project rules unless a step specifies a change.

1. On the stripped PolarFire copy, add two isolated F.Cu to B.Cu vias.
   Use 0.45 mm diameter at (100, 100) and (105, 100) mm. Set the drills to
   0.10 and 0.15 mm respectively. KiCad reported one `drill_out_of_range`
   error at (100, 100), with 0.15 mm required. The second via had no drill error.
2. Use the Jetson project and rules on a test board. Put one 1 mm square
   F.Cu pad on each of the 293 actual differential nets. Use 3 mm pitch.
   Check the class of each pad. Match each DRC error to its pad by UUID.
   With a filled F.Cu GND zone at 0.5 mm, KiCad reported the 1 mm rule on
   all 200 included nets and none of the 93 USB nets. At 0.08 mm, it also
   reported the 0.1 mm floor on all 93 USB nets. At 1.1 mm there were no
   clearance errors. At 0.5 mm there were no errors with a B.Cu zone or
   with F.Cu GND pads in place of the zone. A net list alone cannot specify
   these conditions. Keep the 1 mm floor for the stricter case.
3. For each other project with a rules file, put two 1 mm square F.Cu pads
   on `+5V` and GND at (10, 10) and (11.5, 10) mm. Append
   `(rule "read_to_end" (constraint clearance (min 1mm)))` to the temporary
   rules file. KiCad reported `read_to_end` in all four cases, including
   PolarFire and Kintex. This checks that the file loaded through the last
   rule. It does not test each preferred value.
4. For the DDR5 name control, omit the added rule. Replace `+5V` with each
   USB name in turn. Read `GetNetClassName()` on the pad after `pcbnew.LoadBoard`.

Compare future DRC results with the stripped board for each project. The source
copies already have errors, including 13 hole clearance errors on Kintex and
three edge clearance errors on DDR5. These counts do not measure new violations.

See [the PC procedure](../../../docs/BENCHMARKS.md#public-large-boards-item-132) for the first run.
The [first record](../../../bench/history/large-boards/0001_2026-12-21_item-132-large-boards_4e43dc9.json) gives completion, new DRC violations, elapsed time and peak RSS for each board.
Four boards had one new DRC error each. The [second record](../../../bench/history/large-boards/0002_2026-12-21_item-132-stricter-copper-floors_e6fda26.json) uses stricter copper floors on those boards.
The PC was in use. These times give no speed comparison.
