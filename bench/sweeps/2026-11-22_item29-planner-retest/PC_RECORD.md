# Item 29 PC record

## What survives from 22 November 2026

The PC archive at `D:\hr-item29-2026-11-22` contains an A/B run on eight demos.
The clean source checkout and clone log identify `54edc044677491ace2230089f1d5efcd43c35fb1`.
The build log identifies Clang 23.1.6. Both the Release build and the A/B command exited
successfully. [run29.cmd](run29.cmd) used the DSNs in
`D:\hr-clang-2026-11-21\round_1`, their adjacent project rules, 32 threads, large pages,
an 1800 s limit and three interleaved rounds. The summary records the PC as in use.

The archive's `ab.json` matches [the committed summary](pc-ab-planner-vs-default.json).
All 48 reports agree with their summary rows on expansions, searches and routed connections.
Rehashing all 48 sessions with the A/B tool's rule (omit only the session and base-design
header lines) reproduces every recorded digest. Each board and setting has one digest across
its three rounds. [PC phase seconds](pc-phase-seconds.csv) gives the three router-reported
times for each phase, summing numbered negotiation passes within each run. On video,
negotiation took a median 103.21 s [102.95–106.43] off and 203.40 s [203.11–204.45]
on. Its 100.19 s increase accounts for most of the 132.27 s difference in median wall time.

The A/B tool stopped at the router report and session. The adjacent DRC reports in the DSN
input directory belong to an earlier run. [The scored planner rows](planner.json) came
from KiCad 10.0.8 on the cloud machine at `a29d38c`. Their router counts match all PC rounds,
but their KiCad import, DRC, score and elapsed times belong to that cloud run. The item 29
archive contains no complete PC `bench.py` run to file. The six PC records through `pc/0006`
also contain no planner-on run.

The historical planner gate accepts the saved scored rows. Coldfire routed 541/542 by the
router, 532/534 by KiCad, zero new violations and 287,853,392 expansions. The
[manual planner workflow](https://github.com/lfarrand/hyperroute/actions/runs/45075426554)
passed at `54edc04`. Applying the gate from `9557422` to those same rows fails both routed
floors, now 542 and 533 after the quoted-pin repair. Item 36 also changed the demos' scoring
denominator from 2875 to 2835, with 40 off-board connections reported separately in `pc/0006`.
Keep the two versions' scores and gates with their own commits.

The subsequent [PC measurement](../2026-11-23_item29-pc/README.md) completed on 23 November. The commands below document the run. The demo record was filed; KRT exceeded its DRC ceilings.

## Fresh measurements at 9557422

Start in the item 29 PR worktree on Lee's PC **after the KRT baseline worker releases
the routing slot**. Run the blocks in order with PowerShell 7.3 or later. The commands reuse its verified binary. Use a clean checkout
of the measured source for the tools and corpus. The first block checks the executable
against the baseline worker's build provenance, checks KiCad and counts the boards without
routing. If measuring a later revision, obtain a new matching build and off controls and
record their provenance.

```powershell
$commit = '95574227d20cfbbda0810b9f8bbf12538c22bdce'
$baseline = 'D:\hr-krt-9557422-2026-11-23'
$build = Get-Content "$baseline\provenance.json" -Raw | ConvertFrom-Json
$exe = $build.exe
$py = $build.python
$env:PATH = "$(Split-Path $py);$env:PATH"
$worktree = (Get-Location).Path
$out = "D:\hr-item29-9557422-$(Get-Date -Format yyyyMMdd-HHmmss)"
New-Item -ItemType Directory -ErrorAction Stop $out | Out-Null
git worktree add --detach "$out/source" $commit
if ($LASTEXITCODE -ne 0) { throw 'Cannot check out the measured source' }
Set-Location "$out/source"
if ((git rev-parse 'HEAD^{tree}') -ne $build.tree -or (git status --porcelain --untracked-files=no)) {
    throw 'Use a clean checkout of the measured tree'
}
if ($build.source -ne $commit -or (Get-FileHash $exe).Hash -ne
    '914ff115f9f834ce68a8869dfa32e9cb18bc250fdac64b4211a26a4cad3d8fbb') {
    throw 'Source or router binary differs from the KRT control'
}
function Invoke-Python([string[]]$Arguments) {
    & $py @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Python exited $LASTEXITCODE" }
}
Invoke-Python @('-c', 'import pcbnew,sys; sys.path.insert(0,"tools"); import bench; assert pcbnew.GetBuildVersion()=="10.0.8" and len(bench.demo_boards())==8 and len(bench.corpus_boards("bench/corpus/krt")[1])==21')
Copy-Item "$baseline\provenance.json" "$out\binary-provenance.json"
$corpus = 'bench/corpus/krt'
$krtBoards = @((Get-Content "$corpus/corpus.json" -Raw | ConvertFrom-Json).boards |
    ForEach-Object { Join-Path $corpus $_.file })
```

The scored round trips use project rules, stripped pours and a 1200 s route cap. Keep both
JSON and the per-board outputs. Use the KRT baseline worker's completed, reviewed
`run.json` as the KRT off control after checking its commit, executable, flags and board
set. If that file is incomplete or has a different configuration, run the fourth job in
the same slot.

```powershell
function Measure-Suite($Name, [string[]]$Boards, [string[]]$Options) {
    Invoke-Python (@('tools/bench.py', '--router', "hyperroute=$exe") + $Boards +
        @('--route-timeout','1200','--out',"$out/$Name",'--json',"$out/$Name.json",
          '--md',"$out/$Name.md",'--','--large-pages','--threads','32') + $Options)
}
Measure-Suite 'demos-off' @('--demos') @()
Measure-Suite 'demos-on' @('--demos') @('--escape-planner')
Measure-Suite 'krt-on' @('--boards',$corpus) @('--escape-planner')
# Only if the baseline worker's KRT off control cannot be used:
# Measure-Suite 'krt-off' @('--boards',$corpus) @()
Invoke-Python @('tools/ci_regression.py','--baselines','full',"$out/demos-off.json")
Invoke-Python @('tools/ci_regression.py','--baselines','escape-planner',"$out/demos-on.json")
```

For timing, run the two settings in rotating order on the same exported DSN per board.
Each variant must reproduce its own session and work counts in all three rounds. A
difference between settings is expected. Report median and range per board and identify
any timeout or incomplete board before drawing a conclusion for the suite.

```powershell
function Measure-Time($Name, [string[]]$Boards) {
    Invoke-Python (@('tools/ab_bench.py','--variant',"default=$exe",
        '--variant',"planner=${exe}::--escape-planner",'--rounds','3','--timeout','1200',
        '--out',"$out/$Name",'--json',"$out/$Name.json") + $Boards +
        @('--','--large-pages','--threads','32'))
}
Measure-Time 'ab-demos' @('--demos')
Measure-Time 'ab-krt' $krtBoards
```

Compare planner-on sessions at one and 32 threads separately on both suites. The executable,
DSNs, project rules and planner setting are the same in each pair. Require matching sessions
and expansion counts across all three interleaved rounds.

```powershell
function Measure-PlannerThreads($Name, [string[]]$Boards) {
    Invoke-Python (@('tools/ab_bench.py','--variant',"one=${exe}::--threads 1",
        '--variant',"all=${exe}::--threads 32",'--require-identical','--rounds','3',
        '--timeout','1200','--out',"$out/$Name",'--json',"$out/$Name.json") +
        $Boards + @('--','--large-pages','--escape-planner'))
}
Measure-PlannerThreads 'ab-planner-threads-demos' @('--demos')
Measure-PlannerThreads 'ab-planner-threads-krt' $krtBoards
```

Before filing, require exactly one completed scored row per expected board and setting
(8 demos, 21 KRT). Inspect errors, timeouts, early stops, off-board agreement, class
widths, KiCad scores, copper and new violations. Compare with the same-commit off rows.
All demos and 18 KRT boards require zero new violations. For esp_prog, watchy and ulx3s
the upper bound is each board's same-commit default count. Preserve the raw results,
timing summaries, provenance, and the measurement dates. Keep an incomplete run as
evidence and leave its record pending.

After those checks, run the following from the **item 29 PR worktree**, using the same
PowerShell session. Record the date each suite actually ran (the command uses the final
JSON write date on the PC). Take the next record numbers on the up-to-date branch.

```powershell
Set-Location $worktree
foreach ($run in @(@('demos-on','pc'), @('krt-on','krt-boards'))) {
    $json = "$out/$($run[0]).json"
    $date = (Get-Item $json).LastWriteTime.ToString('yyyy-MM-dd')
    Invoke-Python @('tools/bench_history.py','record',$json,'--series',$run[1],
        '--commit',$commit,'--date',$date,'--label','Item 29 escape planner',
        '--machine',$build.cpu,'--kicad',$build.kicad,'--compiler',$build.compiler,
        '--settings','--escape-planner --large-pages --threads 32, pours stripped, 1200 s cap',
        '--notes','HyperRoute only. Off control and three interleaved timing rounds archived separately.')
}
Invoke-Python @('tools/bench_history.py','check')
```

Run the history/default-selection tests before pushing. The explicit planner setting keeps
these records out of the default baseline selection. The historical workflow link above
applies to the 2026-11-22 build only.
