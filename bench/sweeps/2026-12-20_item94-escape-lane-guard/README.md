# Item 94. Live routing check for PR #288 (`mixed_escape_rollback`)

The [draft](https://github.com/lfarrand/hyperroute/pull/288) at `2b95a7d6db30a1131ef42eb5a3faf267de63daec` used `main` at `45cd6f567db40713e75d40b4d59ea4ed312948ec` for comparison.
The PC was in use. The results give no speed comparison.

## Environment and build

The AMD Ryzen 9 9950X3D2 ran WSL Ubuntu 24.04 on ext4 with ordinary pages.
The Release build used `g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0` with `-O3 -DNDEBUG -std=c++20 -ffp-contract=off`.
The CLI gave `10.0.9`. The Python module gave `10.0.9-10.0.9~ubuntu24.04.1`.
The harness `tools/kicad_roundtrip.py` ran one router at a time. See the [full results](results.json).

## Board selection

The offline comparison found identical plans on 27 of 29 boards.
The live check used both boards with changes and one control board with active lanes.

## Results

Every run produced zero new KiCad 10.0.9 DRC violations after session import. Every `main --escape-lanes` session matched the archived 19 December Windows [lane run](../2026-12-19_item94-escape-lanes/lanes.json) byte for byte.

| Board | Arm | Routed (KiCad 10.0.9) | Vias | Track (mm) | Expansions | DRC before -> after | New DRC | Planned / used lanes | Session SHA-256 (prefix) |
| --- | --- | ---: | ---: | ---: | ---: | --- | ---: | --- | --- |
| `glasgow_revC` | `main` `--escape-lanes` (`8t`) | 732/811 | 318 | 3807.8 | 212,659,877 | 74 -> 74 | 0 | 151 / 101 | `b2c66765c493` |
| `glasgow_revC` | `head` `--escape-lanes` (`8t`) | 745/811 | 279 | 3598.5 | 221,876,514 | 74 -> 74 | 0 | 0 / 0 | `b4d5268bf3bd` |
| `glasgow_revC` | `head` `--escape-lanes` (`1t`) | 745/811 | 279 | 3598.5 | 221,876,514 | 74 -> 74 | 0 | 0 / 0 | `b4d5268bf3bd` |
| `glasgow_revC` | `head` default (`8t`) | 745/811 | 279 | 3598.5 | 221,876,514 | 74 -> 74 | 0 | n/a | `b4d5268bf3bd` |
| `orangecrab_ext_pll` | `main` `--escape-lanes` (`8t`) | 540/735 | 127 | 1442.8 | 210,022,665 | 205 -> 205 | 0 | 144 / 0 (guides) | `06b41881c7e2` |
| `orangecrab_ext_pll` | `head` `--escape-lanes` (`8t`) | 548/735 | 146 | 1544.3 | 249,558,079 | 205 -> 205 | 0 | 0 / 0 | `60626e0605ad` |
| `orangecrab_ext_pll` | `head` `--escape-lanes` (`1t`) | 548/735 | 146 | 1544.3 | 249,558,079 | 205 -> 205 | 0 | 0 / 0 | `60626e0605ad` |
| `orangecrab_ext_pll` | `head` default (`8t`) | 548/735 | 146 | 1544.3 | 249,558,079 | 205 -> 205 | 0 | n/a | `60626e0605ad` |
| `splitflap_driver` | `main` `--escape-lanes` (`8t`) | 201/201 | 132 | 3025.5 | 31,499,625 | 5 -> 5 | 0 | 119 / 89 | `d44d61346900` |
| `splitflap_driver` | `head` `--escape-lanes` (`8t`) | 201/201 | 132 | 3025.5 | 31,499,625 | 5 -> 5 | 0 | 119 / 89 | `d44d61346900` |
| `splitflap_driver` | `head` `--escape-lanes` (`1t`) | 201/201 | 132 | 3025.5 | 31,499,625 | 5 -> 5 | 0 | 119 / 89 | `d44d61346900` |

## Findings

1. Glasgow recovered 13 connections. The planner discarded 11 connector regions. U30 kept `partial_escape_rollback`.
   Bus inversions decreased from 1,074 to 1,073. The board gained 23 connections on 19 nets and lost 10 on 10 nets.
2. OrangeCrab recovered eight connections. The planner discarded 12 active regions. Five regions kept `partial_escape_rollback`.
   Bus inversions increased from 2,760 to 2,795. The board gained 29 connections on 21 nets and lost 21 on 16 nets.
3. The control board kept all 10 connector regions. It used 89 of 119 lanes and 30 of 54 escape vias.
   Its session matched the base session with `--escape-lanes`.
4. On all three boards, one and eight threads gave identical session hashes and expansion counts.
   Both default sessions matched the [19 December records](../2026-12-19_item94-escape-lanes/results.json).

This screen covered three boards. The [21 December check](../2026-12-21_item94-qualification/README.md) covered all 29 boards.
