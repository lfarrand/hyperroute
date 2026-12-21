# Item 94. Live routing check for PR #288 (`mixed_escape_rollback`)

This check tests [PR #288](https://github.com/lfarrand/hyperroute/pull/288) (`2b95a7d6db30a1131ef42eb5a3faf267de63daec`) against `main` (`45cd6f567db40713e75d40b4d59ea4ed312948ec`) with live routing, KiCad 10.0.9 session import, KiCad 10.0.9 DRC, and `1t == 8t` determinism.

**PC state: in use.** Parallel build tasks ran on the PC during this check. This record makes no wall-clock speed claims. It reports routed connections, vias, track length, A* expansions, escape-lane counts, session SHA-256 hashes, and KiCad 10.0.9 DRC counts only.

## Environment and build

- **Host:** Lee's PC (AMD Ryzen 9 9950X3D2), WSL Ubuntu 24.04 on native ext4 storage.
- **Compiler:** `g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0`.
- **Build flags:** Release (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`), ordinary pages.
- **KiCad versions:** `kicad-cli version` output `10.0.9`; `pcbnew.GetBuildVersion()` output `10.0.9-10.0.9~ubuntu24.04.1`.
- **Execution mode:** Serial routing (one `hyperroute` process at a time) through `tools/kicad_roundtrip.py`.
- **Raw data:** [results.json](results.json).

## Board selection

The offline planner comparison across all 29 benchmark boards in PR #288 showed identical escape-lane plans on 27 boards and changes on only `glasgow_revC` and `orangecrab_ext_pll`. This live check routes both changed boards and one unchanged active-lane control board (`splitflap_driver`, which plans 119 fixed connector lanes and 54 escape vias across 10 kept regions).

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

1. **`glasgow_revC` recovers all 13 lost connections.** The guard marks all 11 connector regions `mixed_escape_rollback` and keeps `U30` at `partial_escape_rollback`. Bus inversions return from `1074` to `1073`. Compared with `main --escape-lanes`, the board gains 23 connections across 19 nets and loses 10 across 10 nets (`+13` net), cuts vias by 39 (`318 -> 279`), and matches `head` default (`b4d5268bf3bd8ac90ec332d9b069d8957a418e079040e0ffeccd8935bfdb7f15`) byte for byte.
2. **`orangecrab_ext_pll` recovers all 8 lost connections.** The guard marks all 12 active regions `mixed_escape_rollback` and keeps 5 regions at `partial_escape_rollback`. Bus inversions return from `2760` to `2795`. Compared with `main --escape-lanes`, the board gains 29 connections across 21 nets and loses 21 across 16 nets (`+8` net), adds 19 vias (`127 -> 146`), and matches `head` default (`60626e0605ad16629c782382d8de30577d5a891f25d0df7737d080b2e80f0139`) byte for byte.
3. **The unchanged control board stays byte-identical.** On `splitflap_driver`, `head --escape-lanes` keeps all 10 connector regions (119 lanes planned, 89 used, 54 escape vias planned, 30 used) and matches `main --escape-lanes` (`d44d61346900a57a88c14ca48691f1a6cdd18394d6cf8eadc9bcb05c748a5557`) byte for byte.
4. **Thread determinism holds.** On all three boards, `--threads 1` and `--threads 8` produce identical session SHA-256 hashes and identical expansion counts.
5. **Default output does not change.** `--escape-lanes` remains off by default. Both `head` default runs match the archived 19 December Windows [default runs](../2026-12-19_item94-escape-lanes/results.json) byte for byte.

## Scope limits

This live check covers the two changed boards and one active-lane control board while the PC was in use. Together with the 27 unchanged offline planner checks, the two recoveries raise the 29-board `--escape-lanes` total from `6,720/7,523` to `6,741/7,523` (versus `6,745/7,523` default). A full 29-board live replay and exclusive Step M2 timing qualification remain open under item 94.
