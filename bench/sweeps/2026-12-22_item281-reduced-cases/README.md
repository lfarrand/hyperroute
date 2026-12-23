# Reduced cases from KiCad demos (2026-12-22, item 281)

This folder holds the results of `tools/reduce_case.py` on four demos of KiCad 10.0.9.
[Item 281](../../../docs/PLAN.md#281-reduce-a-failing-board-to-a-small-case-that-a-user-can-share) asks for one open connection from each of three demos.

## Result

**The tool reduces one open connection from each of three demos to 9 nets or fewer.**

| Demo | Open pad | Cause | Nets | Parts | Pads | Layers | Bytes | Trials | Stopped |
|---|---|---|---:|---:|---:|---:|---:|---:|---|
| StickHub | U1-28 of +1V8 | blocked by other nets | 47 to 9 | 94 to 31 | 274 to 132 | 2 to 2 | 28,086 to 13,094 | 311 | no more units can go |
| openair-max | U5-14 of /SCL | static | 156 to 4 | 210 to 4 | 650 to 43 | 4 to 2 | 56,038 to 4,237 | 68 | no more units can go |
| RoyalBlue54L-Feather | U6-14 of /Connectors/UART.RX | blocked by other nets | 95 to 3 | 71 to 2 | 389 to 72 | 8 to 1 | 40,972 to 4,258 | 59 | no more units can go |
| interf_u | BUS1-57 of /PC-A5 | blocked by other nets | 173 to 137 | 25 to 25 | 379 to 379 | 2 to 2 | 73,394 to 72,026 | 300 | trial limit |

A new run of each `case.dsn`, with the command in its record, shows the same pad open for the same cause.

**`interf_u` does not become small.** This connection is open because many nets use the same area.
The removal of a group of nets opens a path, so most nets must stay. The run stopped at its limit of 300 trials.
It does not count as one of the three demos.

These demos gave no case:

- `kit-dev-coldfire-xilinx_5213`: stopped after one hour of work, because each trial was slow on the busy computer.
- `tiny_tapeout`: the first route did not finish in 600 s. The computer was overloaded.
- `microwave` and `sonde xilinx`: the router reports no open connection.

## How to repeat

```bash
python3 tools/reduce_case.py BOARD --router build/hyperroute --out case
```

| Demo | Input | SHA-256 of the input | Router commit | Options |
|---|---|---|---|---|
| StickHub | DSN from `tools/kicad_roundtrip.py` | `afe62be96ff940de7c5b13b309941018dc1520f8b137637df2053be8fcdeb3fb` | `5dc17aea` | `--jobs 4 --threads 1` |
| openair-max | `One-Air-Max.kicad_pcb` | `a577ba5e2b337c9b827f3c30256161a1893da8303d278fb7db10dba4f02ea810` | `5dc17aea` | `--jobs 4 --threads 1` |
| RoyalBlue54L-Feather | `RoyalBlue54L-Feather.kicad_pcb` | `535dbe212f43a8bab12b23277e176a94ac9694177258af2981c0e7b08e4b7252` | `a9854dc4` | `--jobs 3 --threads 2 --trial-timeout 1800` |
| interf_u | DSN from `tools/kicad_roundtrip.py` | `f088de547ba221284b92ba2c8ded4eeaf02d318d067a10fb8f5055581f6fc182` | `a9854dc4` | `--net /PC-A5 --max-trials 300 --jobs 6 --threads 1` |

Each JSON file is the `case.json` of one demo. It gives the failure, the command and the SHA-256 of the case.
The router was a Clang 18 Release build on WSL Ubuntu. The PC was in use, so this record gives no times.
