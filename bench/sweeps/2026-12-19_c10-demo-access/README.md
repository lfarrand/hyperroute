# Item 41, C10. Access to the 30 open demo connections

On 19 December 2026, two targeted runs connected five more pads with the other nets in place.
StickHub gained two connections on `+1V8`. Video gained one each on
`/graphic/HDREFOUT`, `/TVG3` and `/X_CLK`. Neither run lost a connection on any net.
KiCad 10.0.9 found no new DRC violations or class width errors in any of the eight runs.

These are separate functional checks. The default router still leaves 30 connections open.
Keep C10 open. Do not change the C11 limits. Decision 33 stays with Lee.

## Results

The [C10 list](../2026-12-17_c10-final-access/demo_pads.csv) has 30 open connections on 27 nets.
Each of `+1V8`, `/DQ1` and `/PTBE-1` has two. The other nets have one each.
The list excludes the two connections that C10 already made.

| Board | Default | Selected nets alone | All target nets with other copper fixed | Smaller set with other copper fixed |
| --- | ---: | ---: | ---: | ---: |
| StickHub | 222/226 | 11/11 | 224/226 | 222/226 |
| interf_u | 198/200 | 3/3 | 198/200 | No gain to check |
| video | 1,434/1,458 | 58/58 | 1,434/1,458 | 1,437/1,458 |

Use the [results](results.json) to check each net, pad, session hash and blocker.
The selected column counts all connections on the target nets. The other columns count the complete board.

1. **Selected.** Strip the tracks and pours. Route only the nets with an open connection.
   All the pads on each target net connected. This includes all 30 gaps.
   A fine pitch alone does not prevent access to these pads.
2. **Fixed.** Start from the default session. Remove the copper on the target nets and route those nets again.
   Keep the other nets fixed. On StickHub, the three nets together connected C13-1 and U1-28.
   On video, four nets closed. But `/DQ5`, `/BE-2`, `/ADR4` and `/PTWR` each lost one connection.
   A test of only the board total would miss these losses.
3. **Narrow.** Start again from the default session. Route only the nets that closed in step 2.
   On StickHub, `+1V8` alone did not recover either connection.
   On video, U24-6, U10-71 and U23-86 connected. U24-13 on `/CSYNC-OUT` stayed open.
   The other nets kept their copper.

In step 2 the search reported a static barrier for two gaps on StickHub, two on interf_u and 18 on video.
It reported other nets in the path for six gaps on video.
For example, `/TVG3` blocked the paths to U10-68 and U10-70.
The static search includes the fixed copper. The blockers apply to that trial and that path.
A reroute can also change the pad that the router names for a gap.
Do not use these results as proof that a board cannot meet its target.

## Checks and limits

Use KiCad's connected pad groups for each net. A net with three groups has two gaps.
The DRC list stopped at 499 entries on the selected video run. KiCad counted 1,400 open connections on the board.
A missing entry in that list cannot show that a net connected.
Compare the groups on the original session with the [default counts](../2026-12-19_item94-escape-lanes/results.json).
For each reroute, check the board total and compare all unselected wires and vias, including duplicates.
Check the session units and via definitions as well.

The PC was in use. The checks used ordinary pages and the [pc/0034 executable](../2026-12-19_item94-escape-lanes/run.json).
Its SHA-256 was `4563fcb7490cffbd0e61566e4bd4046451bce7a82461da766649e7ca141203d5`.
The router sources, headers, CMake file and round-trip tool at `80b3995a` match `345e8540`.
The checks used the installed KiCad 10.0.9 demos and their project rules. No speed comparison was made.

## Replay

Run these commands from the repository root in PowerShell. Use a Release build from `345e8540`.
Set `$router` to the full executable path. Set `$work` to a new directory outside the repository.
Use the three saved default sessions in the reference directory if their hashes match.
Otherwise, use the first three-board command to create them. Run one router at a time.

```powershell
$kit = 'C:\Program Files\KiCad\10.0'
$env:PATH = "$kit\bin;$env:PATH"
$py = "$kit\bin\python.exe"
$demos = "$kit\share\kicad\demos"
$check = 'bench/sweeps/2026-12-19_c10-demo-access'
kicad-cli version
& $py -c "import pcbnew; print(pcbnew.GetBuildVersion())"
& $py tools/bench.py --router $router --out "$work/reference" --route-timeout 3600 `
    "$demos/stickhub/StickHub.kicad_pcb" "$demos/interf_u/interf_u.kicad_pcb" "$demos/video/video.kicad_pcb"
& $py "$check/demo_access.py" $router $demos "$work/reference" "$work/trials"
& $py -m unittest discover -s tests/python -p test_demo_access.py
```

Compare `$work/trials/results.json` with [results.json](results.json).
Exit 2 from the router means that part of the route is open. Check the imported session in KiCad.
The script stops on a timeout, a DRC regression or a change to unselected copper.

## Next check

Test a bounded reroute of a group of nets. Keep a change only if no net loses a connection.
Add a synthetic case for the StickHub group and for the four losses on video before changing the router.
Repeat the default gates and the 29-board check for any routing change.
