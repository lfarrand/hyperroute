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

Use the [results](results.json) to check each net, pad, session hash, copper diff and blocker.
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

## Copper-diff trace

On 20 December 2026, an offline KiCad 10.0.9 copper diff traced the saved reference, fixed and narrow boards for StickHub and video.
Each saved session matched the SHA-256 stored in [results.json](results.json).
The trace checked connected pad groups, segment and via counts, grid alignment and exact copper clearance on every changed net.

### Video gains in the fixed and narrow trials

| Net | Closed pad | Ref copper | Fixed copper | Narrow copper | Why narrow held or failed |
| --- | --- | --- | --- | --- | --- |
| `/graphic/HDREFOUT` | `U24-6` to `U7-2` | 0 seg, 0 via | 30 seg, 6 via | 23 seg, 8 via | Held; `top_copper` exit from `U24-6` had no conflict with reference copper |
| `/TVG3` | `U10-71` | 42 seg, 4 via | 51 seg, 7 via | 55 seg, 7 via | Held; `top_copper` stub and via near `U10-71` cleared fixed copper (`>= 225.3 um`) |
| `/X_CLK` | `U23-86` | 23 seg, 6 via | 39 seg, 6 via | 40 seg, 8 via | Held; exited `U23-86` west on `top_copper` to via `(90.727, 82.591)` with no reference conflict |
| `/CSYNC-OUT` | `U24-13` | 37 seg, 6 via | 59 seg, 6 via | 50 seg, 5 via | Failed; fixed exit from `U24-13` crossed `/PTWR` (`top_copper`) and `/DQ5` (`In1.Cu`), which stayed fixed in narrow |

- In the fixed trial (`grid_um = 90.7143`), `/CSYNC-OUT` exited `U24-13` south on `top_copper` to a `0.889 mm` via at `(136.525, 105.682)` and continued on `In1.Cu` to `(126.274, 103.414)`.
  That exit directly overlapped the removed reference routes of `/PTWR` (`-200.0 um` on `top_copper`, `-231.6 um` at the via) and `/DQ5` (`-200.0 um` on `In1.Cu`).
- In the narrow trial (`grid_um = 100.0`), `/PTWR` and `/DQ5` kept their reference copper. That corridor stayed closed and `U24-13` remained open as a `static` barrier.

### Video losses in the fixed trial

| Net | Ref open pad | Lost in fixed | Ref copper | Fixed copper | Copper-diff cause |
| --- | --- | --- | --- | --- | --- |
| `/PTWR` | `U23-16` | `U24-12`–`U11-108` | 3 seg, 0 via | 0 seg, 0 via | Direct displacement by `/CSYNC-OUT` (`-231.6 um`) and `/DQ1` (`-231.6 um`) |
| `/ADR4` | `U11-66` | `U23-43`–`U24-139` | 3 seg, 0 via | 0 seg, 0 via | Zero intrusion (nearest `/ADR3` `253.5 um`, `/ADR5` `281.0 um`); both pads marked `static` |
| `/BE-2` | `U11-62` | `U23-36`–`U24-146` | 3 seg, 0 via | 0 seg, 0 via | Zero intrusion (nearest `/BE-3` `313.1 um`, `/BE-1` `344.3 um`); both pads marked `static` |
| `/DQ5` | `U10-97` | `U11-94`, `U24-26` (closed `U10-97`) | 76 seg, 10 via | 89 seg, 11 via | Closed `U10-97`; lost two pads marked `static` (nearest `/DQ6` `244.4 um`, `/DQ4` `249.0 um`); `/DQ1` and `/CSYNC-OUT` crossed vacated trunk |

Two separate mechanisms caused the four losses on video:

1. **Direct copper displacement (`/PTWR`).** In the default session, `/PTWR` connected `U24-12` to `U11-108` with three `top_copper` segments (`9.678 mm`).
   In the fixed trial, `/CSYNC-OUT` crossed the upper diagonal segment (`-200.0 um`) and placed a via at `(136.525, 105.682)` across the vertical trunk (`-231.6 um`).
   Rerouted `/DQ1` placed a via at `(136.525, 107.496)` across the same trunk (`-231.6 um`).
   The router explanation listed the same two blockers (`/CSYNC-OUT` and `/DQ1`) for `U23-16` and `U24-12`.
2. **Static fixed-copper blocking of removed routes (`/ADR4`, `/BE-2` and `/DQ5` at `U11-94` and `U24-26`).**
   For `/ADR4` (`U23-43`–`U24-139`, `10.912 mm`) and `/BE-2` (`U23-36`–`U24-146`, `10.949 mm`), no copper in the fixed trial came within the `200.0 um` rule of their removed `top_copper` segments.
   The nearest copper was unchanged background routing (`/ADR3` at `253.5 um`, `/ADR5` at `281.0 um`, `/BE-3` at `313.1 um`, `/BE-1` at `344.3 um`).
   When those adjacent tracks entered the fixed trial as static obstacles, the router reported all four pads as `static` (`boxed in`) and dropped both nets to zero segments.
   On `/DQ5`, the fixed trial actually closed its previously open pad `U10-97` via a new `top_copper` stub, via at `(333.556, 92.982)` and `B.Cu` track (in space vacated by `/TVR0`, gap `-18.5 um` against reference `/TVR0`), while losing both `U11-94` and `U24-26` (net change `-1`).
   Near `U11-94` and `U24-26`, no rerouted net intruded on `/DQ5`'s removed `top_copper` segments (nearest fixed background copper was `/DQ6` at `244.4 um`, `/DQ4` at `249.0 um` and `/buspci.sch/EA6` at `225.2 um`), yet the router marked both pads as `static`.
   Further along `/DQ5`'s vacated trunk, rerouted `/DQ1` (`-480.4 um` via, `-200.0 um` `In1.Cu`) and `/CSYNC-OUT` (`-200.0 um` `In1.Cu`) occupied the corridor.

### StickHub gains on `+1V8`

- In the fixed trial, `+1V8` connected `U1-28` (`148.691, 102.577`) and `C13-1` (`147.618, 103.482`) to `C4-1` (`149.118, 104.982`) on `B.Cu` with five segments (`15` segments, `0` vias total).
- The new `+1V8` copper had zero clearance conflicts with any net in the reference or narrow boards. The nearest other-net copper was `/XO` at `179.2 um` on `B.Cu`, above the `150.0 um` rule.
- Removing `/U3D-` and `/U7D-` did not free space near `U1-28` or `C13-1`. Both nets had only one `F.Cu` stub each more than `11 mm` north (`y = 91.39 mm` and `90.39 mm`).
- The gain came from grid alignment under `--only-nets` (`choose_aligned_pitch` in `src/router_grid.cpp`).
  Both `fixed` and `narrow` chose `grid_um = 74.7059` (versus `71.4286 um` in the default route), but dropping `/U3D-` and `/U7D-` shifted the X-grid phase by `22.1 um` (`25.6 um` in `fixed` versus `3.5 um` in `narrow`, with Y phase unchanged at `5.8 um`).
  That `22.1 um` X-phase shift determined whether `U1-28` and `C13-1` found discrete `B.Cu` grid exits around the rotated `U1` and 0402 pads.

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

To repeat only the offline copper-diff trace on saved trial boards without running the router, pass `--trace-only <results.json>` to `demo_access.py`.
Compare `$work/trials/results.json` with [results.json](results.json).
Exit 2 from the router means that part of the route is open. Check the imported session in KiCad.
The script stops on a timeout, a DRC regression or a change to unselected copper.

## Next check

1. Reproduce the StickHub rotated-pad grid-phase sensitivity (`22.1 um` X-phase shift on `+1V8`) in a synthetic case and test local off-grid pad access without changing the whole-board grid.
2. Reproduce the video static fixed-copper pad-access loss (`/ADR4`, `/BE-2`, `/DQ5` at `U11-94` and `U24-26`) and the `/CSYNC-OUT` / `/PTWR` corridor trade-off in synthetic cases before changing the router.
3. Test a bounded group reroute that keeps a change only when no net loses a connection.
4. Repeat the default gates and the 29-board check for any routing change.
