# Net chain fixtures

The two KiCad 11 QA projects below contain the same net names.
Their schematics specify opposite directions.
Each file here keeps only the data that the chain adapter needs.
The schematic records and board chain lists keep their original order.
The board extracts omit graphics, geometry and unrelated pads.
The project extracts keep the chain classes and bridge delay values.

| File stem | KiCad 11.0.0-rc1 source | Board Git blob |
| --- | --- | --- |
| `members` | [DRC tuning profiles](https://gitlab.com/kicad/code/kicad/-/tree/11.0.0-rc1/qa/data/pcbnew/drc_net_chain_tuning_profiles) | `dd8b20729bd9af5ae68d0ffe21db4b6d8a1ca252` |
| `terminals` | [Bridge tuning profiles](https://gitlab.com/kicad/code/kicad/-/blob/11.0.0-rc1/qa/data/pcbnew/net_chain_bridging_tuning_profiles.kicad_pcb) | `e399753764502fdaa57e363e22ad81db2ff5719b` |

To check the full QA files, copy each board, schematic and project to a separate test directory.
Use the file stems in the table.
Set `KR_CHAIN_QA_DIR` to that directory.
Run the Catch2 cases with the filter `[native_chains]`.

The synthetic board `routed.kicad_pcb` uses the KiCad 10 format.
It has two coupling capacitors, a series resistor and a path through two parts.
The file `pins.kicad_pcb` supplies the same pins for the isolated version 11 adapter.
Run the CTest case `python_native_chain_copy` with `KR_REQUIRE_LIVE=1`.
KiCad 10.0.9 saves a temporary copy and checks its connections.
The audit compares pin order and delay with the original board.
The test uses the sidecar for the named paths.
KiCad 10 cannot read the version 11 boards.
