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

## Run when the serial router slot is available

Set `$router` to the full path of the built executable. Use the inputs
and options above. Run one router at a time on the PC in use. Use ordinary
pages. The command below starts 24 runs. It has not run yet.

```powershell
& $python tools/determinism.py --router $router --out-dir routed @options @dsns
```

Check the exit code and the failure list in `routed/results.json`.
A failed or stopped run prevents a range for that board. Record the JSON
and the three ranges for each board here before you close item 114.
The ranges include only seeded runs. They exclude the original input.
