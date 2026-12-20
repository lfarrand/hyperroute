# Item 114. Check the effect of DSN declaration order

Keep the DSN and the project rules for each of the eight KiCad demos.
Use the same router, options and thread count for each run. Change only
the order of the direct `net` lists in `network` and the direct `component`
lists in `placement`. Keep each list intact. This keeps the order of the
pins in a net and the order of the places in a component.

Record the seed and the SHA-256 of each input and session. For each board,
give the minimum and maximum of these three router results.

| Quantity | Field in the router report |
| --- | --- |
| Routed connections | `connections_routed` |
| Vias | `copper_audit.vias` |
| Track length in mm | `copper_audit.track_mm` |

A change between different inputs is a measurement. The separate determinism
check still requires identical sessions and work counts for the same input.
These counts do not show KiCad connectivity, DRC results or speed.

## Prepare the sweep

Use KiCad 10.0.9 on Windows. Build HyperRoute from `345e8540` with CMake
in Release mode. Run these commands from the repository root with KiCad
Python. Use a new output directory each time. The preparation step uses
the same stripped boards and project rules as the benchmark.

```powershell
$python = 'C:/Program Files/KiCad/10.0/bin/python.exe'
& $python -c "import sys; sys.path.insert(0, 'tools'); import bench, kicad_roundtrip as kr; boards = bench.demo_boards(); assert len(boards) == 8; [kr.prepare(b, 'inputs') for b in boards]"
$dsns = @(Get-ChildItem -File inputs/*.dsn | Sort-Object Name | ForEach-Object { $_.FullName })
if ($dsns.Count -ne 8) { throw 'Expected eight demos' }
$options = @('--permutations', '3', '--seed', '0', '--threads', '32', '--project-rules')
& $python tools/determinism.py --emit-only --out-dir preflight @options @dsns
```

The tool sorts each group by the SHA-256 of `seed:kind:index` in UTF-8.
The index starts at zero within each kind (`net` or `component`). The tool
keeps the file name in each board and seed directory. Small inputs can
repeat an order. Check the DSN hashes before you interpret the ranges.

## Input check on 19 December 2026

[The input record](preflight.json) gives the source and variant hashes and
the project options for all eight demos. Each board had three different
orders for seeds 0, 1 and 2. A second export of the variants from the same
sources gave the same hashes. The source DSN header includes the export
path. A different path changes the file hash.

For each of the 24 variants, we read the source and the variant with
`session_copper.tree`. We sorted the direct net and component lists in
their own slots and compared the full trees. All matched. We also compared
the flags with the flags from each original demo. The multichannel demo
has no project file with the same stem, so its list is empty.

## Run the order test

Set `$router` to the full path of the built executable. Use the inputs
and options above. Run one router at a time.

```powershell
& $python tools/determinism.py --router $router --out-dir routed @options @dsns
```

## Results on 19 December 2026

Lee's Windows PC was in use. We used ordinary pages and 32 threads.
The router was a Release build of `345e8540` with MinGW GCC 16.2.0.
The SHA-256 of the executable was
`e1427bee2d87d49ad18ecc1c885eb73154a231da6cfa2fe5031d13a8575036b2`.
The sweep used `tools/determinism.py` from `ec1d87d4`. All 24 runs
finished. The [router record](results.json) has no failures. We checked
each input and session hash against the files and each range against
the three router reports. No original DSN is in the ranges.

| Board | Router connections | Vias | Track length (mm) | KiCad connections |
| --- | ---: | ---: | ---: | ---: |
| `complex_hierarchy` | 112 | 0 | 1163.204 to 1197.981 | 112 of 112 |
| `ecc83-pp` | 20 | 0 | 206.036 | 20 of 20 |
| `interf_u` | 196 to 200 | 64 to 91 | 4610.363 to 4984.854 | 196 to 200 of 200 |
| `kit-dev-coldfire-xilinx_5213` | 529 to 534 | 334 to 384 | 8263.116 to 8814.131 | 529 to 534 of 534 |
| `multichannel_mixer-unrouted` | 160 | 33 to 38 | 1634.971 to 1719.737 | 160 of 160 |
| `pic_programmer` | 125 | 4 to 5 | 1746.154 to 1752.442 | 125 of 125 |
| `StickHub` | 222 to 224 | 41 to 55 | 497.700 to 549.659 | 222 to 224 of 226 |
| `video` | 1427 to 1429 | 981 to 1034 | 33711.589 to 34971.043 | 1427 to 1429 of 1458 |

The routed count changed on four boards. The largest difference was five
connections on `coldfire`. The via count changed on six boards and track
length changed on seven. For example, all three orders on `pic_programmer`
routed all 125 connections, with four or five vias. The three seeds
show the observed range only. They do not give a bound for other orders.

The sweep ran its own processes in sequence under one exclusive file
lock. No router was active at the start. During seed 2 on `video`, a
process check showed a second HyperRoute process with a different parent.
It had exited by the next check. We could not verify its task. Use these
results only for functional checks. We did not measure speed.

## KiCad checks

We used `tools/kicad_roundtrip.py` with KiCad CLI and pcbnew 10.0.9.
For each session we used `import_ses` on the stripped board with its
project rules. We ran `drc` at error severity before and after import,
without zone refill. We used `new_violations` to compare the errors and
`scored` to count the connections. The [KiCad record](kicad.json)
identifies each session by its SHA-256.

KiCad confirmed the router count and the via count on every run. The
score excludes 40 off-board connections on `multichannel_mixer-unrouted`.
The off-board pad lists agreed. KiCad found no open net missing from the
router reports and no new DRC errors. The stripped `complex_hierarchy`
board already had one `silk_overlap` error. It remained after each import.

## Tests

Run `python tests/python/test_tools.py Determinism DeclarationOrder -v`.
All 11 tests passed. They check the exact declaration order, quoted pins,
repeat runs, project flags and ranges. They also check that failed or
incomplete runs cannot supply a range. The test runner simulates router
output in these unit tests. The table shows results from the Windows executable.
