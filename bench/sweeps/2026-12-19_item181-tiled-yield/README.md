# Item 181. Sequential stop rule on synthetic tiled video

The comparison is open. The router defaults stay the same. These synthetic boards
cannot show how the rule affects a real PCB.

Use the same binary, DSN, project rules and 32 requested threads for each pair.
Set `--no-wide-batch --max-iterations 40 --stall-iterations 6 --profile-budget`.
Change only `--yield-stop-exp`, from `40000000` to `0`. Zero disables the yield
test. It does not disable the stall test. Use ordinary pages and no time limit.

The router normally sizes the shared second chance and repair budget from work
already done. An early stop can reduce that budget. For this experiment only,
apply [fixed-pool.patch](fixed-pool.patch) to a separate source archive before
you build. It passes the existing floor of 65,000,000 expansions to the test
hook in `GridRouter::run`. Verify the reported pool limit in both runs.
This limit applies to the shared pool. It does not cap all work on the board.
Never use this build for a release or a default benchmark.

At pass 10, compare the best conflict count through pass 6 with the best
through pass 10. Count the fine expansions in passes 7 to 10. Subtract
`coarse_expansions` from each phase total before you use `tools/tail_pricing.py`.
The rule stops only if the sum exceeds 40,000,000 times the larger of one and
the decrease in the best count. The stall test takes precedence.

## What the saved data can show

[S14](../2026-12-15_s14-tiled-video-two-level/results.json) used KiCad 10.0.8
and commit `7e99333f`. At that commit, `wide_batch` was false by default.
Only five tiled runs used sequential negotiation. Four used global guidance.
Keep the 2× run without guidance separate from that series. Exclude all 14
wide-batch runs, including the untiled controls.

S14 kept total expansions for each pass. It omitted the coarse search count
for each pass. The global router total cannot replace that counter. Local
corridor searches also use the coarse grid. Thus each price in
[screen.json](screen.json) is an upper bound. The table gives the first window
that could exceed the limit. A later reduction in conflicts does not establish
a gain in routed connections.

| Synthetic video | Global guidance | Possible window | Best before | Best after | Best at end |
|---|---|---|---:|---:|---:|
| 2× | Off | 19 to 22 | 397 | 392 | 376 |
| 2× | On | 14 to 17 | 514 | 512 | 500 |
| 4× | On | 23 to 26 | 1,008 | 1,008 | 1,008 |
| 8× | On | 18 to 21 | 2,205 | 2,200 | 2,142 |
| 16× | On | 21 to 24 | 4,327 | 4,321 | 4,265 |

## Repeat the comparison

Use native Windows. Start in a clean source archive of this branch. Use an
empty external folder for `$work`. Set `$lockPath` to the shared router lock.
Reserve the serial slot before you run the last block.

```powershell
$study = 'bench/sweeps/2026-12-19_item181-tiled-yield'
$kc = 'C:/Program Files/KiCad/10.0'
$env:PATH = "$kc/bin;$env:PATH"
python "$study/replay.py"
python tests/python/test_tiled_yield.py
python tools/tiled_video.py "$kc/share/kicad/demos/video" "$work/boards"
git apply "$study/fixed-pool.patch"
cmake -S . -B "$work/build" -G Ninja -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++
cmake --build "$work/build" --target hyperroute --parallel 2
```

Use the KiCad Python interpreter for collection. Each size needs a new output
folder. The collector checks both KiCad versions, process names and free
resources before each start. It exports the DSN once. It keeps the two
reports and sessions, imports each session and compares the KiCad errors
against the stripped board. Keep the lock until the last process exits.

```powershell
$lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None')
try {
    foreach ($size in 2,4,8,16) {
        & "$kc/bin/python.exe" "$study/collect.py" "$work/build/hyperroute.exe" "$work/boards" "$work/runs" $size
        if ($LASTEXITCODE) { throw "Collection failed at $size tiles" }
    }
} finally {
    $lock.Dispose()
}
```

Replay a completed pair with `python "$study/replay.py" "$work/runs/video-2x/pair.json"`.
Replace `2x` with the required size. Each window uses the disabled run.
The replay checks the common pass counts and the router's stop message.
It lists all later improvements in the best conflict count. Subtract the
current result from the disabled result for every difference. A positive
work difference means that the stop saved work. A positive connection
difference means that it lost connections. Total work includes coarse
searches and all phases. Use KiCad to judge final connectivity.

Use the results for functional checks only. The PC was in use. A proposed
change still needs qualification on the 29 real boards.

The parent reported a possible overlap during the 2× current run. Item 136
ran three synthetic tests outside the reservation. One power-plane case and
two via-span cases called `route_board`. The command finished. Item 136 then
excluded both source files. Keep functional counts only. Exclude all timings.

## Functional pairs on the PC

The experiment used `45cd6f56` with the archive patch above, MinGW GCC 16.2.0
Release, Windows 11 and KiCad 10.0.9. The Ryzen 9 9950X3D2 has 16 cores and
32 logical processors. Both arms used ordinary pages. The installed demo matched
the hashes that the generator pins for KiCad 10.0.8. All pairs in this section
use sequential negotiation without global guidance. Each JSON file has the
pass counters, DSN and session hashes, rule flags and both KiCad scores.
Use `python "$study/replay.py" "$study/video-2x.json"` to repeat the calculation.

| Synthetic video | Stop pass / disabled passes | Best before / at stop / final disabled | Fine expansions in window | Price per conflict | KiCad current / disabled | Total expansions saved | New errors current / disabled |
|---|---:|---:|---:|---:|---:|---:|---:|
| [2×](video-2x.json) | 18 / 40 | 383 / 380 / 349 | 253,897,299 | 84,632,433 | 2,795 / 2,790 | 1,288,615,175 | 0 / 0 |
