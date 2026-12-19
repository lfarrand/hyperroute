# Item 127. Pad access on the 29 default boards

On 19 December 2026, KiCad 10.0.9 counted 30 open connections on the demos
and 748 on the KRT boards. The [ledger](ledger.csv) has one row for each.
The mixer has 40 more connections to off-board pads. The score excludes them.
See the counts [by board](boards.csv) and [by pad kind](kinds.csv).

| Pad kind | Open | Grid-only | Walled | Neck-down | Other |
| --- | ---: | ---: | ---: | ---: | ---: |
| SMD | 713 | 1 | 58 | 0 | 654 |
| Through-hole | 63 | 0 | 0 | 0 | 63 |
| Connector | 2 | 0 | 0 | 0 | 2 |
| All | 778 | 1 | 58 | 0 | 719 |

## Decisions

- **128.** Stop at the first test. Of 36 pads without a grid terminal,
  35 have a wall. Only RN1-2 on `rp2350_fpga_eensy_prePlane` has a legal
  full-width exit. The threshold is 20 connections.
- **131.** Test lane order. The router's default `cluster_buses` groups nets
  by their endpoints. A different member of the same group blocks 69 of
  the 90 open connections on `fb_t2q` (fresh 18, human 18, pairs 18, pairs2 15).
  Count a row once if any such member has positive forward or reverse cells
  in the matched [item 41 explanation](../2026-12-16_open-connection-ledger/bench_krt.json).
  The `bus_blockers` field separates names with a vertical bar.
  This passes the 30-case test. It does not predict how many a new order will fix.
- **K2.** Start with the 13 `bare only` rows. Eight are on OrangeCrab,
  three on RP2350 and two on ULX3S. Try OrangeCrab U3-B15 on RAM_UDQS+
  (edge 26). Identify the blocking copper before moving a branch.
  On Haasoscope, all 80 U3 pads in this ledger have full-width exits.
  Give K2 edge 9, U3-C3 on `/fpga_adc/lvds_rx3_1_P`, for the next path check.
  A repair still needs a KiCad check of both trees.
- **41, C10.** All 30 demo pads have a full-width exit. Check the path
  beyond the pad on video (24), StickHub (4) and interf_u (2).
  **183** can use the board, net, pad and KiCad endpoint descriptions.
  Edge numbers refer to this DRC report only.

## Evidence and limits

The base is `345e8540`. The router sources, headers, tools and KRT corpus
match the [item 94 run](../2026-12-19_item94-escape-lanes/README.md) at
`80b3995a`. The audit reads `pc/0034` and `krt-boards/0027`.
It checks all 29 DSN bodies (omit the first line with the file path) and
session SHA-256 values against [the saved results](../2026-12-19_item94-escape-lanes/results.json).
It compares project flags with the installed demos and the KRT corpus.
It checks the session bytes again after each probe. No router ran.

All DSN bodies match #263. Five sessions changed since then. They are video,
Glasgow, Haasoscope, OrangeCrab and ULX3S. The audit uses the saved default
pad reasons for these five. They have no detailed blocker counts. For
`no room`, the pitch test gives an inference only. At ULX3S AE1-1 on
`/usb/ANT_433MHz` the single pad gives no pitch. A local exit exists.
The cause stays unknown. The other 24 sessions retain the earlier detailed
explanations. For every board, [ledger.py](ledger.py) uses the pad identities
and reconciliation in [gap_report.py](../../../tools/gap_report.py).
It counts connections in the saved board with pcbnew and checks the DRC
rows by net. The cause and the local access test are separate. The original cause groups
include 604 pad-access rows (302 fine-pitch, 266 boxed-in and 36 without a
terminal). The remaining rows are 168 congestion, five without a blocker
and one unknown. A grid terminal can exist inside a pad with a wall at its
boundary. A wall here applies to tracks. The probe does not test a via in a pad.

[The probe](probe.cpp) reads DSN copper shapes and rules. It adds every SES
wire and via as fixed copper in a copy. It uses the production `StaticChecker`
with a 10 µm margin, including against session copper. It closes claimable
mask openings in that copy to avoid a second claim. Thus a failed search
can miss an exit. The static wall test excludes the session and leaves
claimable openings free. The default runs have no layer restrictions.
The probe checks the pad's copper on each applicable layer until it finds an exit.

- A witness starts on pad copper. The checker tests the full track capsule.
  A full-width exit puts the end disk beyond the pad. The probe tries the pin
  origin and up to 81 points on the pad, with 64 directions per point.
  The grid supplies no candidate points. Coordinates are in DSN µm, with Y up.
  `grid-only` also requires the saved router reason `no legal grid terminal`.
  Of 677 full-width witnesses on the saved boards, 676 had a terminal.
- A wall needs a proof on every pad layer. A track centre that leaves the pad
  must cross its boundary. Divide the pad box into four parts at each step.
  Discard a box if the distance from its centre to the nearest boundary exceeds
  its half diagonal. Otherwise subtract the half diagonal from the track radius.
  A disk of this smaller positive radius at the box centre lies inside every
  track disk with its centre in the box. If this disk fails clearance, each
  such track fails. All boundary boxes must fail. The 20,000-box limit per
  layer and 0.01 µm resolution limit cannot establish a wall.
- A neck-down needs a full-width wall and a clear narrower stub within
  the router's neck-down length. Use the smallest routable net width only
  if the net floor permits it. No actual wall had this option. No claim
  applies to arbitrary fabrication widths or changed design rules.
- The other 43 rows in `other` have limited evidence. On 30 OrangeCrab pads
  the centre crossed the rim but the search found no free full end disk.
  The 13 bare-board witnesses do not establish a clear exit with the session
  in place. Neither result proves a wall.

[spot.py](spot.py) put one 200 µm witness on each of two separate copies,
saved and reloaded the track and compared KiCad error identities and open
connections by net. Haasoscope U3-C3 had zero errors before and after, with
208 opens. RP2350 RN1-2 retained the same 104 errors and 46 opens.
Neither copy had a new error. Only these two local witnesses had this
additional KiCad check. No connection was repaired.

## Replay on native Windows

Use the x64 Visual Studio developer shell, CMake, Ninja and KiCad 10.0.9.
Run from the repository root. Set `$saved` to the original item 94 folder
on the PC. The two subfolders `demos` and `krt` contain each DSN, SES,
project files, route JSON, routed board and routed DRC JSON. The repository
holds the hashes and reports. It does not contain these complete work folders.
Use a separate output folder. No live route or timing run is necessary.

```powershell
$saved = 'D:\hr-plan-20261217-008d73dd\parent-mc-c0e2d031\278-c105a292'
$work = 'D:\hr-plan-20261217-008d73dd\run2\item-127\replay'
$env:Path = 'C:\Program Files\KiCad\10.0\bin;' + $env:Path
$py = 'C:\Program Files\KiCad\10.0\bin\python.exe'
$d = 'bench/sweeps/2026-12-19_item127-pad-access'
kicad-cli version
& $py -c 'import pcbnew; print(pcbnew.GetBuildVersion())'
cmake -S . -B $work -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
cmake --build $work --target kr_core --parallel 2
foreach ($name in 'probe','fixtures') {
    cl.exe /nologo /std:c++20 /EHsc /O2 /MD /W4 /WX /utf-8 /fp:strict /I include /I src /I "$work/generated" "$d/$name.cpp" "$work/kr_core.lib" "/Fo$work/$name.obj" "/Fe$work/$name.exe" /link ws2_32.lib advapi32.lib
    if ($LASTEXITCODE) { throw "Build failed for $name" }
}
& "$work/fixtures.exe"
& $py "$d/replay.py" $saved "$work/probe.exe" "$work/output"
foreach ($file in 'ledger.csv','boards.csv','kinds.csv') {
    if ((Get-FileHash "$d/$file").Hash -ne (Get-FileHash "$work/output/$file").Hash) { throw $file }
}
& $py "$d/spot.py" $saved
& $py -m unittest discover -s tests/python -p test_pad_access_ledger.py
```

Compare the CSVs with LF line endings. [The synthetic fixtures](fixtures.cpp)
test a gap between grid lines, a closed wall, a rim exit, the second face, the margin,
a legal and a forbidden neck-down, a wire, a via and an exhausted proof budget.
