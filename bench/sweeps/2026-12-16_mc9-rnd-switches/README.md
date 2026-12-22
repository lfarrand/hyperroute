# Step MC9 (plan item 81): `--rnd-decompose` and `--parallel-endgame` on the 29 boards and on tiled `video-4x` (2026-12-16)

The two options of Step MC9 (`RouterOptions::rnd_decompose` and `parallel_endgame`, merged in `#228`, `#232` and `#245`) had no command-line switch. This branch adds `--rnd-decompose` and `--parallel-endgame`. This folder records what the router does with each switch on, and with both on: routed connections, expansions, KiCad DRC and determinism, on KiCad's 8 demos, on the 21 boards of `bench/corpus/krt`, and on the synthetic `video-4x` board of Step S14.

> **Slot state: `in use`.** The PC was shared with other work. Under the [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) this folder holds counts, expansions, DRC results and session hashes only. It holds no seconds and makes no speed claim. The speed part of the item's kill bar is not measured here: see [What is left](#what-is-left-the-speed-part-of-the-kill-bar).

Per-board figures: [tables.md](tables.md). The same as data, with no local paths: [results.json](results.json). [collect.py](collect.py) generates both files and reports losses separately from errors in the evidence.

## Settings

| Name here | Options | Boards |
|---|---|---|
| `base_default` | none, the binary of `main` | 29 |
| `default` | none, the binary of this branch | 29 and `video-4x` |
| `rnd` | `--rnd-decompose` | 29 and `video-4x` |
| `pe` | `--parallel-endgame` | 29 and `video-4x` |
| `both` | `--rnd-decompose --parallel-endgame` | 29 and `video-4x` |
| `gr` | `--global-route` (the reference of the next row) | `video-4x` |
| `rnd_gr` | `--rnd-decompose --global-route` | `video-4x` |

`--wide-batch` is the default since item 64, so `default` is the `--wide-batch` router that the item's kill bar names. The last two rows are there because the portals of the region tree steer routes only through the corridors of `--global-route`: without it the tree changes only which nets an endgame wave takes first.

## Builds and inputs

- **Commits:** `main` at `d59a3ce9449e472ba4c964393054fc19edf65c19`; this branch at `e337ce8f96e4c4d8e72954c8f6bfc7e665d9d656` (the commit that adds the switches; the commits after it change no router source).
- **Binaries:** both built here with AMD clang `24.0.0git` (`x86_64-pc-windows-msvc`), Ninja, Release (`-O3 -DNDEBUG`, `-ffp-contract=off`). SHA-256 of `hyperroute.exe`: `main` `4d65f40bed640e9e4f33f503c60f5b8c5f3d311022f9d21ee087d0fd7823cda3`, this branch `ee136235e3253d4451c807123b829453f74b7282db85fad8584cdcd1061a02f3`.
- **Host:** Lee's PC, AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors), Windows 11 Pro, KiCad `10.0.9`, ordinary pages.
- **Harness:** `tools/bench.py` (KiCad export, route at the router's default of 32 threads, import, KiCad DRC against the unrouted board) and `tools/determinism.py --project-rules` (two runs at N threads and one at 1 thread).
- **The tiled board is SYNTHETIC:** `video-4x` is four tiles of KiCad's `video` demo, made by `tools/tiled_video.py` (5,832 connections, 1,484 routable nets, 4 layers, a 102.5 um grid of 6,114 x 2,107 cells). SHA-256 of `video-4x.kicad_pcb`: `f134fea09456239d81f3cf0e770979dc66b336e22fa902906ce2a03a53261349`.
- **Baseline:** the binary of `main` reproduces `bench/history/pc/0026` and `bench/history/krt-boards/0019` exactly, routed connections and expansions, on 29/29 boards.

## Result in short

| Requirement | Result |
|---|---|
| Default output unchanged: the same session and expansions as `main` | **Met, 29/29 boards.** A report written without the switches has no `rnd_endgame` object. |
| 0 new KiCad DRC violations with a switch on | **Met.** 0 on 29/29 boards for each of `rnd`, `pe` and `both`, and 0 on `video-4x` for each of `rnd`, `pe`, `both` and `rnd_gr`. The verifier dropped no net, and no run stopped early. |
| No fewer routed connections than default on any board | **Not met.** Of the 29 boards, 3 lose connections (`interf_u` -1, `kit-dev-coldfire-xilinx_5213` -1, `orangecrab_ext_pll` -3) and 7 gain 13 between them: 6,743 routed against 6,735, of 7,523. `video-4x` loses 19 (`rnd`, `both`) or 25 (`pe`) of 5,832, and with `--global-route` it loses 58 against `--global-route` alone. |
| Same sessions and work at different thread counts | **Met.** All 94 checks matched the 32-thread benchmark. On all 29 boards, each of the three settings matched at 1 and 8 threads (87 checks). On synthetic `video-4x` they also matched at 16 threads (6 checks). The extra `rnd_gr` setting matched at 1 and 16 threads (1 check). |

Each check compares two runs at N threads with a single-thread run and compares the resulting SHA-256, expansions, routed count and searches with the benchmark. In the tables, `bench` means 32 requested threads. Blank determinism cells are reference runs. The plan specifies KiCad 10.0.8 for qualification. These results cover 10.0.9 only.

## What the switches do on these boards

- **None of the 29 boards is cut.** `--rnd-decompose` cuts a board of 500 or more routable nets; the largest of the 29, `video`, has 371. On these boards `--rnd-decompose` only turns on the waves of `--parallel-endgame`, and its session is the session of `--parallel-endgame`, byte for byte, on 29/29.
- **`both` is `rnd`.** The router runs the waves when either option is set, so `--parallel-endgame` adds nothing to `--rnd-decompose`: the same session on all 30 boards.
- **`video-4x` is cut** into 4 regions with 492 portals (1,484 routable nets: under 2,000, so a tree of depth 2). It is the only board here on which the region tree is built.
- **The waves have work on 15 of the 29 boards:** 1,283 waves, 2,370 nets, 4 results set aside for a later wave. On the other 14 boards no wave runs, and the session is the default session. 3 of the 15 (`StickHub`, `esp_prog`, `watchy`) also end with the default session. 12 boards get a different session.
- **Work on the 29 boards:** 5,072,730,883 expansions against 5,101,172,977 (-0.56%).

## Losses, board by board

Each loss is a finding. Nothing was tuned to remove it.

| Board | Setting | Connections | Reference | With the switch | Loss | What is lost |
|---|---|---:|---:|---:|---:|---|
| `interf_u` | `rnd`, `pe`, `both` | 200 | 198 | 197 | -1 | net `/PROG-`, 1 connection: "no room left by other nets' routing: U9-M12" |
| `kit-dev-coldfire-xilinx_5213` | `rnd`, `pe`, `both` | 534 | 534 | 533 | -1 | net `/QSPI_DIN`, 1 connection: "no room left by other nets' routing: U102-16". The default routes this board completely. |
| `orangecrab_ext_pll` | `rnd`, `pe`, `both` | 735 | 547 | 544 | -3 | 8 nets that the default completes are left incomplete, and 10 others are completed |
| `video-4x` (synthetic) | `rnd`, `both` | 5,832 | 5,650 | 5,631 | -19 | complete nets 1,318 to 1,307, of 1,484 |
| `video-4x` (synthetic) | `pe` | 5,832 | 5,650 | 5,625 | -25 | complete nets 1,318 to 1,302 |
| `video-4x` (synthetic) | `rnd_gr`, against `gr` | 5,832 | 5,520 | 5,462 | -58 | complete nets 1,217 to 1,191 |

Gains on the 29 boards, the same for the three settings: `fb_t2q_fresh` +2, `fb_t2q_human` +3, `fb_t2q_pairs` +2, `fb_t2q_pairs2` +2, `glasgow_revC` +1 (KiCad's count; the router's own count does not change), `rp2350_fpga_eensy_prePlane` +1, `ulx3s` +2. `video` (1,432 of 1,458) and `haasoscope_pro_max_test` (334 of 544) route the same number of connections in a different session.

## `video-4x`

SYNTHETIC board. Each setting's benchmark run, at 32 threads, used 9 workers (the report's `workers`).

### Each setting

| Setting | Options | Routed (KiCad), against its reference | New DRC | Vias | Expansions | Regions / portals | Waves / nets / deferred | Thread counts with one session | Session SHA-256 (first 12) |
|---|---|---:|---:|---:|---:|---:|---:|---|---|
| `default` | none | 5,650 | 0 | 4,810 | 5,638,682,057 |  /  |  /  /  |  | `a1dfd83081e2` |
| `rnd` | `--rnd-decompose` | 5,631 (-19) | 0 | 4,887 | 5,466,966,807 | 4 / 492 | 179 / 1,127 / 13 | 1=8=16=bench | `05e0ebf83325` |
| `pe` | `--parallel-endgame` | 5,625 (-25) | 0 | 4,698 | 5,445,958,036 | 0 / 0 | 189 / 1,160 / 13 | 1=8=16=bench | `54c6c0d8406d` |
| `both` | `--rnd-decompose` `--parallel-endgame` | 5,631 (-19) | 0 | 4,887 | 5,466,966,807 | 4 / 492 | 179 / 1,127 / 13 | 1=8=16=bench | `05e0ebf83325` |
| `gr` | `--global-route` | 5,520 | 0 | 4,574 | 2,936,128,846 |  /  |  /  /  |  | `6d7422d3b85e` |
| `rnd_gr` | `--rnd-decompose` `--global-route` | 5,462 (-58) | 0 | 4,958 | 3,665,736,873 | 4 / 492 | 198 / 1,564 / 28 | 1=16=bench | `299b58bed317` |

### Expansions by phase

| Phase | `default` | `rnd` | `pe` | `both` | `gr` | `rnd_gr` |
|---|---:|---:|---:|---:|---:|---:|
| negotiation | 3,271,902,951 | 3,271,902,951 | 3,271,902,951 | 3,271,902,951 | 1,176,534,826 | 1,180,258,316 |
| endgame | 620,384,825 | 660,216,722 | 557,008,265 | 660,216,722 | 571,712,523 | 1,110,286,567 |
| second chance | 647,392,964 | 584,818,957 | 719,816,533 | 584,818,957 | 662,912,556 | 545,175,636 |
| cleanup | 1,006,299,489 | 869,485,736 | 830,763,848 | 869,485,736 | 452,594,425 | 762,164,769 |
| cleanup second chance | 80,701,435 | 68,539,819 | 54,463,428 | 68,539,819 | 29,404,636 | 30,288,709 |
| via pair removal | 1,791,247 | 1,954,750 | 1,936,172 | 1,954,750 | 2,019,985 | 2,324,122 |
| layer-change reroute | 10,209,146 | 10,047,872 | 10,066,839 | 10,047,872 | 9,992,450 | 9,677,226 |
| global route |  |  |  |  | 25,117,257 | 20,101,549 |
| global replan |  |  |  |  | 5,840,188 | 5,459,979 |
| **total** | 5,638,682,057 | 5,466,966,807 | 5,445,958,036 | 5,466,966,807 | 2,936,128,846 | 3,665,736,873 |
| complete nets of 1,484 | 1,318 | 1,307 | 1,302 | 1,307 | 1,217 | 1,191 |

What the two tables show:

- **Without `--global-route`, nothing changes before the endgame.** The 20 negotiation passes do the same 3,271,902,951 expansions under `default`, `rnd`, `pe` and `both`. The settings part in the endgame.
- **The endgame and the second chance are 22.5% of the default's expansions** on this board (620,384,825 and 647,392,964 of 5,638,682,057). That is a share of the work counted, not of the time. Only the timed block below can give the share of the time.
- **The waves do about as much work as the serial phases they replace:** -3.0% expansions in total for `rnd` and -3.4% for `pe`. A speed-up, if there is one, has to come from the nets of a wave being searched side by side, and only a timed run can show that.
- **The tree changes little without `--global-route`:** `rnd` and `pe` differ by 6 routed connections and 0.4% of the expansions. Without the corridors of `--global-route` the portals steer no route.
- **With `--global-route` the portals cost work and connections on this board.** `rnd_gr` does 3,665,736,873 expansions against 2,936,128,846 for `gr` (+24.8%), its endgame does 1,110,286,567 against 571,712,523, and it routes 58 fewer connections. The portals themselves add no DRC violation.
- **The worker count is the same for all:** 9 of 32. `--max-scratch-mb` (2,048 by default) is the option that caps the worker count; a larger budget was not tried. A wave of up to 32 nets is searched by those 9 workers.


## Replay

Run from the repository root in PowerShell 7.4 or later on the PC. Use a new output directory and the two Release binaries identified above. Change the paths if rebuilding. The replay makes the original 32-thread setting explicit. Each determinism comparison uses the project and DSN saved by that board's benchmark run. The 8-thread and 16-thread batches go into separate directories.

```powershell
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$py = 'C:\Program Files\KiCad\10.0\bin\python.exe'
$base = 'D:\hr-item81-mc9\build-base\hyperroute.exe'
$branch = 'D:\hr-item81-mc9\bin\hyperroute.exe'
$runs = 'D:\mc9-replay'
$sweep = 'bench/sweeps/2026-12-16_mc9-rnd-switches'
python tools/hidden.py python tools/tiled_video.py 'C:\Program Files\KiCad\10.0\share\kicad\demos\video' "$runs\boards"

$options = [ordered]@{
    base_default = @()
    default = @()
    rnd = @('--rnd-decompose')
    pe = @('--parallel-endgame')
    both = @('--rnd-decompose', '--parallel-endgame')
    gr = @('--global-route')
    rnd_gr = @('--rnd-decompose', '--global-route')
}
$suites = [ordered]@{
    demos = @('--demos', '--route-timeout', '1800')
    krt = @('--boards', 'bench/corpus/krt', '--route-timeout', '1800')
    tiled = @('--boards', "$runs\boards\video-4x", '--route-timeout', '5400')
}
foreach ($arm in $options.Keys) {
    $exe = if ($arm -eq 'base_default') { $base } else { $branch }
    $flags = $options[$arm]
    foreach ($suite in $suites.Keys) {
        if ($suite -eq 'tiled' -and $arm -eq 'base_default') { continue }
        if ($suite -ne 'tiled' -and $arm -in 'gr','rnd_gr') { continue }
        $inputArgs = $suites[$suite]
        $dir = "$runs\$arm\$suite"
        $file = "$runs\$arm-$suite.json"
        python tools/hidden.py $py tools/bench.py --router $exe @inputArgs --out $dir --json $file '--' --threads 32 @flags
        if ($arm -in 'base_default','default','gr') { continue }
        foreach ($n in 8,16) {
            if ($n -eq 16 -and $suite -ne 'tiled') { continue }
            if ($n -eq 8 -and $arm -eq 'rnd_gr') { continue }
            $folder = if ($n -eq 8) { 'det' } else { 'det16' }
            $dest = "$runs\$folder\$arm"
            New-Item -ItemType Directory -Force -Path $dest | Out-Null
            foreach ($row in (Get-Content -Raw $file | ConvertFrom-Json)) {
                $stem = $row.board
                python tools/hidden.py $py tools/determinism.py --router $exe --threads $n --project-rules --json "$dest\$stem.json" "$dir\$stem.dsn" '--' @flags
            }
        }
    }
}
python tools/hidden.py python "$sweep/collect.py" $runs --out "$runs\results.json" --md "$runs\tables.md"
python tools/hidden.py python -B "$sweep/test_collect.py"
```

The collector compares sessions, work, DRC and switch reports. It rejects missing boards, settings or thread batches. It lists connection losses separately so they remain visible even when all checks of the evidence pass. Add `--provenance FILE.json` to the collector to record the replay host, toolchain and input hashes. The last command tests the checked-in data and the incomplete-input checks.

## What is left: the speed part of the kill bar

The kill bar of item 81 has four parts, on Step S14's `4x` and `8x` tiled `video`. Where each stands at this commit:

| Part of the kill bar | State |
|---|---|
| `>= 1.5x` end to end over `--wide-batch` | **Not measured.** It needs an exclusive Step M2 slot, and the PC was in use. |
| 0 new KiCad 10.0.8 DRC violations | Open. KiCad 10.0.9 found zero new violations for every setting on `video-4x`. No `video-8x` results here. |
| `<= 0` routed connection loss | **Not met on `video-4x`:** -19 (`rnd`), -25 (`pe`), and -58 for `rnd_gr` against `gr`. These counts do not depend on the machine or on its load. |
| Identical at 1, 8 and 16 threads | Met for `rnd`, `pe` and `both` on `video-4x`. The additional portal comparison `rnd_gr` ran at 1 and 16 only, plus the 32-thread benchmark. No `video-8x` checks here. |

The loss alone breaks the bar as it is written ("close as no-go if portal overhead or quality loss breaks the bar"). The timing is still worth one slot: it says whether the waves are fast enough to be worth repairing.

Run the following two blocks in the same PowerShell 7.4+ session from the repository root. Reserve the PC first and use a new output directory. These commands use the measured build, ordinary pages and a separate discarded warm-up for each comparison.

```powershell
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true  # PowerShell 7.4+
$py = 'C:\Program Files\KiCad\10.0\bin\python.exe'
$exe = 'D:\hr-item81-mc9\bin\hyperroute.exe'
$out = 'D:\mc9-m2'
if ((Get-FileHash -LiteralPath $exe).Hash -ne 'ee136235e3253d4451c807123b829453f74b7282db85fad8584cdcd1061a02f3') { throw 'Check the MC9 binary' }
python tools/hidden.py python tools/tiled_video.py 'C:\Program Files\KiCad\10.0\share\kicad\demos\video' "$out\tiled"
$boards = @("$out\tiled\video-4x\video-4x.kicad_pcb", "$out\tiled\video-8x\video-8x.kicad_pcb")
$arms = @('--variant', "wide=${exe}::--threads 32 --wide-batch",
          '--variant', "pe=${exe}::--threads 32 --wide-batch --parallel-endgame",
          '--variant', "rnd=${exe}::--threads 32 --wide-batch --rnd-decompose")
$portals = @('--variant', "gr=${exe}::--threads 32 --wide-batch --global-route",
             '--variant', "rnd_gr=${exe}::--threads 32 --wide-batch --global-route --rnd-decompose")

Add-Type -AssemblyName System.Windows.Forms
Add-Type 'using System.Runtime.InteropServices; public static class Mc9Power { [DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint flags); }'
function Write-Mc9State {
    Get-Date -Format o
    [System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus
    powercfg /getactivescheme
    powercfg /query SCHEME_CURRENT SUB_SLEEP
    Get-Process | Where-Object { $_.ProcessName -in 'hyperroute','clang','clang++','cl','ninja','link','kicad-cli' }
}
Write-Mc9State | Tee-Object "$out\before.txt"
```

Check the log for AC power (`Online`), a high-performance or balanced plan with both AC sleep and hibernate timeouts zero, and no competing work. Follow the [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) throughout. Monitor competing processes and wall-clock versus monotonic time before and after each run. The harness flag `--idle` only records a declaration. Reject the block on contention, sleep, power changes, clock jumps or unexplained speed shifts.

```powershell
if ([Mc9Power]::SetThreadExecutionState(2147483649) -eq 0) { throw 'Sleep guard failed' }
try {
    python tools/hidden.py $py tools/ab_bench.py --rounds 1 --out "$out\warmup" @arms @boards
    python tools/hidden.py $py tools/ab_bench.py --rounds 3 --idle --out "$out\ab" --json "$out\ab.json" @arms @boards
    Write-Mc9State | Tee-Object "$out\between.txt"
    python tools/hidden.py $py tools/ab_bench.py --rounds 1 --out "$out\warmup-gr" @portals @boards
    python tools/hidden.py $py tools/ab_bench.py --rounds 3 --idle --out "$out\ab-gr" --json "$out\ab-gr.json" @portals @boards
} finally {
    [void][Mc9Power]::SetThreadExecutionState(2147483648)
    Write-Mc9State | Tee-Object "$out\after.txt"
}
```

How to read it:

- `wide` is the default router: `--wide-batch` is on by default. The bar is met on a board when the median of `wide` is at least 1.5 times the median of `rnd` and the two ranges do not overlap. Ranges that overlap are "not resolved".
- `--require-identical` is left out, because the settings are meant to route differently. `ab_bench.py` still names a setting whose own runs differ (`DIFF (within NAME)`); that would be a determinism failure.
- Report each arm’s min, median, max, range, spread `(max - min) / median`, SHA-256 and expansion equality on each board. Use `wall_s` for the end-to-end comparison. The timing harness reports router counts. Repeat the tiled `bench.py` and `determinism.py` steps separately for `video-8x` to check KiCad counts, DRC and thread equality. Use KiCad 10.0.8 for the plan’s qualification on both sizes.
- Step S14 pinned the main thread with `--pin-main-cpu 20`. On `main` that option now fails `ab_bench.py`'s affinity audit, because Step MC8 moves the main thread between the two CCDs (`bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md` has the detail). The commands above leave it out. To use it, the audit has to be made to accept MC8's masks first.

## Files

- [README.md](README.md): this file.
- [tables.md](tables.md): per board and per setting, routed connections, new DRC violations, vias, expansions, regions and portals, waves, and the thread counts that gave one session.
- [results.json](results.json): the same and more (router counts, searches, passes, workers, session SHA-256, the report's `rnd_endgame` with its phases, each determinism result), plus the summary, the losses, the gains and the list of failed checks.
- [collect.py](collect.py) writes the two files above from the harness output and checks it.
- [test_collect.py](test_collect.py) checks the saved results and rejects incomplete comparisons.
