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
The six projects here come from Antmicro, as listed in report 06. The offline check
with `tools/heldout_corpus.py dedupe` accepted all six against each other,
the eight demos, 21 KRT boards, 18 Copperhead boards and 17 sealed boards.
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

The class check does not verify all custom rules. Review the 171 rule notes
across the six projects before you assess a route.

See [the PC procedure](../../../docs/BENCHMARKS.md#public-large-boards-item-132) for the first run.
No completion, DRC, time or peak memory result is available yet.
