# Regions of the large boards

Plan item 231 uses these four small copies as regression inputs. Each copy has the parts
near one error in the first large-board record, the project limits of its source board,
and no tracks, vias or zones. `tests/python/large_board_regions.py` makes the files from
`bench/corpus/large`. The region copies have changes from the source designs: most
parts, graphics and net classes are removed, and some copies have added probe pads.

| Region | Source design | Parts | Attribution |
|---|---|---|---|
| `jetson-j2` | [jetson-agx-thor-baseboard](../../../bench/corpus/large/jetson-agx-thor-baseboard/LICENSE) | J2, two probe pads | Copyright (c) 2025-2026 Antmicro |
| `lpddr4-j1` | [lpddr4-test-board](../../../bench/corpus/large/lpddr4-test-board/LICENSE) | J1, one probe pad | Copyright (c) 2021-2025 Antmicro |
| `polarfire-y5` | [polarfire-som](../../../bench/corpus/large/polarfire-som/LICENSE) | Y5, C171, two probe pads | Copyright (c) 2023-2025 Antmicro |
| `kintex-vdc` | [kintex-410t-devboard](../../../bench/corpus/large/kintex-410t-devboard/LICENSE) | C314, U44, C206, D17 | Copyright (c) 2022-2025 Antmicro |

The source designs and these copies have the Apache-2.0 licence. The
[large-board README](../../../bench/corpus/large/README.md) gives the source revisions.
