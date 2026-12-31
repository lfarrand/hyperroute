# Item 232 · Six uncapped large boards

**ub-1 Linux deterministic verification (no speed claim)**

**13,423 of 14,444 connections routed (92.93%).** All six pairs of default sessions
matched byte for byte. KiCad found zero new errors on every board. The 34 pre-existing
errors remain. All 1,021 opens have a [connection-level explanation](explain_unrouted_summary.json).

## Default routing

ub-1 Linux — deterministic connectivity, expansion, memory, SHA-256, --explain-unrouted, and KiCad 10.0.9 DRC verification (no wall-clock speed claim; exclusive StudyPC timing to follow)

| Board | Routed/total | Vias | Expansions | Peak RSS MiB | DRC before/after/new | No terminal | Blocked | Static |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| jetson-agx-thor-baseboard | 2,719/3,462 | 985 | 1,155,766,337 | 8,997.1 | 0/0/0 | 743 | 0 | 0 |
| kintex-410t-devboard | 3,109/3,231 | 1,709 | 5,196,711,798 | 15,313.3 | 8/8/0 | 77 | 45 | 0 |
| lpddr4-test-board | 1,328/1,331 | 402 | 315,144,184 | 4,497.6 | 24/24/0 | 0 | 3 | 0 |
| polarfire-som | 1,597/1,667 | 925 | 3,649,184,700 | 9,027.7 | 2/2/0 | 0 | 69 | 1 |
| rdimm-ddr4-tester | 2,188/2,209 | 1,042 | 2,420,236,160 | 12,536.0 | 0/0/0 | 16 | 5 | 0 |
| rdimm-ddr5-tester | 2,482/2,544 | 1,082 | 2,730,696,090 | 12,359.8 | 0/0/0 | 36 | 26 | 0 |
| **Total** | **13,423/14,444** | **6,145** | **15,467,739,269** | | **34/34/0** | **872** | **148** | **1** |

Run 1 used project rules and router defaults. Run 2 added only `--explain-unrouted`.
The table uses run 1 because diagnostics can add search work and memory.
[results.json](results.json) records both raw session hashes, worker counts, expansions
and router peak RSS (GNU time `%M` in KiB divided by 1,024). Each pair used one DSN and
the same session basename in separate directories. No session bytes were normalized.

KiCad 10.0.9 has no `--max-drc-errors` option. Its JSON lists only 499 opens on each
stripped board and on routed Jetson. Item 222 uses `pcbnew` connectivity for both
counts on every board. No pads were off board. We compared the full error arrays from
`kicad-cli pcb drc --format json --severity-error` by type and item UUIDs, retaining
multiplicity. The verifier rejects a potentially capped error list.

For each net, the ledger counts one open per disconnected group beyond the reference
group. It favors an anchor with a pad absent from the diagnostic list, then the largest
group. Each remaining group contributes one explained pad, preferring a missing grid
terminal. These are representative endpoints, independent of KiCad's ratsnest ordering.
“Blocked” means other nets blocked the route. The sole static case was PolarFire GND
pad `U25-2`, where the search found no bare-board path. The ledger separates pad counts
from open connections.

## Opt-in region decomposition

ub-1 Linux — deterministic connectivity, expansion, memory, SHA-256, --explain-unrouted, and KiCad 10.0.9 DRC verification (no wall-clock speed claim; exclusive StudyPC timing to follow)

| Board | Regions | Routed | Vias | Expansions | Peak RSS MiB | New DRC | Shared SHA-256 of run 1, run 2 and RND |
|---|---:|---:|---:|---:|---:|---:|---|
| jetson-agx-thor-baseboard | 4 | 2,719 | 985 | 1,155,766,337 | 9,002.3 | 0 | `f64f95dee423c874e85df18185dd9788f4b9c975ddd6901a37924e4d819b71ff` |
| kintex-410t-devboard | 4 | 3,109 | 1,709 | 5,393,202,558 | 11,627.7 | 0 | `eab4f3ad40e21dc092c72e2adcc5aa919392924837602f67d35469215162146e` |
| lpddr4-test-board | 0 | 1,328 | 402 | 315,144,184 | 4,480.8 | 0 | `68405876de356e263ef8807bc0cef6d7b202c4d1a4927c730580bc8fb5a2c8c4` |
| polarfire-som | 0 | 1,597 | 925 | 3,697,816,792 | 7,509.4 | 0 | `57a38efcd74843b330988fad0014cc5e3be05912f6deb392fd63bf91f0fc5b23` |
| rdimm-ddr4-tester | 4 | 2,188 | 1,042 | 2,422,868,765 | 10,912.0 | 0 | `0e7bf19a5997e7c2b9119e9a0877f7cc64897504ff12c68067c0c391251b51d4` |
| rdimm-ddr5-tester | 4 | 2,482 | 1,082 | 2,769,720,658 | 10,930.2 | 0 | `14f42f1dae1a50a28cad5a022787de843c2b3c10d5f9b9b07b099f2f93da7316` |

The CLI exposes `--rnd-decompose`. One extra run per board produced the same copper
and 15,754,519,294 total expansions. LPDDR4 and PolarFire did not split. The other
four boards used four regions each.

## Reproduce on Linux

Build the router at `2829a362f608ff4308aba81e9cd347aa33ee9af8` (GNU C++ 15.2.0).
Use the verifier from this sweep. The host was in use, with ordinary pages and no
StudyPC slot. One router ran at a time to its normal stop rule, with automatic workers.
The [large corpus](../../corpus/large/README.md) harness checks the pinned sources,
applies Jetson's 1 mm class floor and sets PolarFire's temporary via drill to 150 µm.
The round trip strips tracks, vias and pours and keeps the project rules without refill.
The JSON includes the exact rule arguments. Use a fresh external scratch directory.

```sh
cmake -S . -B /tmp/hr232-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_GUI=OFF -DCMAKE_CXX_FLAGS_RELEASE='-O3 -DNDEBUG -ffp-contract=off'
cmake --build /tmp/hr232-build --target hyperroute -j 10
python3 tools/corpus.py check-large-classes
python3 tools/corpus.py check-large-rules
/tmp/hr232-build/hyperroute --help
python3 -B tools/verify_large_boards_item232.py --router /tmp/hr232-build/hyperroute --work /tmp/hr232-raw
python3 -B tools/verify_large_boards_item232.py --router /tmp/hr232-build/hyperroute --work /tmp/hr232-raw --rescore
python3 -m unittest tests/python/test_verify_large_boards_item232.py
```

The optional `--rescore` step repeats live imports, DRC and connectivity checks using
the saved sessions. The unit tests run offline.
