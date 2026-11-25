# Plan item 32: results filed from `D:\hr-item32-2026-11-23`

## exp3a-norm-sealed — SYNTHETIC board, historical `#42` `norm()` A/B

**SYNTHETIC.** The only board is `StickHub-rules-sealed`, made by `tools/rule_corpus.py --sealed`
(DSN SHA-256 `fc64d4c0...a3de`). It is not a real board. Do not count it with the 29.

- Run on Lee's PC, 2026-11-23, 18:25 to 19:09 local time, by `run_item32.py run --job
  exp3a-norm-sealed` (`tools/ab_bench.py`, 3 rounds, order rotated, `--require-identical`,
  `--threads 32`).
- Variants (`provenance.json`): `pre42-hypot` = `d662942` before `#42`, router SHA-256
  `4e21c056...4967`; `pr42-sqrt` = `ccb96d9` (`#42`), router SHA-256 `23cc8c71...7a28`. Both built
  with clang++ 23.1.6, Release.
- `exp3a-norm-sealed.exit`: exit 0. `.err`: the per-run lines and the table, no error.
- Every run returned code 2: the router routes 213 of 233 connections on this board, and reports
  the board as incomplete. Both variants do so in every round. This is the board's result, not a
  failure of the run.

| board | pre42-hypot (s) | pr42-sqrt (s) | ratio | session | expansions |
|---|---|---|---|---|---|
| StickHub-rules-sealed (SYNTHETIC) | 451.12 [436.68..458.94] | 426.32 [408.53..433.80] | 1.06x | same | same (15,662,482) |

**What it shows:**

- **Output: sound.** All six sessions have the same SHA-256 (`ccac2473...c7bb`), the same
  expansions and the same 213/233 routed. `hypot` and `sqrt` give the same route here.
- **Seconds: not resolved.** The machine was not quiet during the run. Files written on `D:`
  show two other hyperroute builds (`D:\hr-build-gfx` and `D:\hr-build-step15-pad`) from 18:35 to
  18:42, with a test run in `hr-build-gfx`, and later work in `hr-build-step15-pad` (files at
  18:46, 18:52, 18:53, 19:02, 19:09). The builds overlap round 1 `pr42-sqrt` (18:33 to 18:40)
  and the start of round 2 `pr42-sqrt`. The load fell mostly on `pr42-sqrt` runs, and `pr42-sqrt`
  was still the faster in each round, so `#42` is not slower here. But the 1.06x figure was taken
  under load and is not a measurement. Repeat it in a quiet slot before quoting a number.

Files: `exp3a-norm-sealed/` holds `exp3a-norm-sealed.json` (the summary, the same bytes as
`runs/exp3a-norm-sealed/summary.json` on the PC), `.out`, `.err`, `.exit` and `runs.jsonl`.

SHA-256 of the files as written on the PC (git stores `.out` and `.err` with LF line ends, so their checked-out bytes may differ):

| file | SHA-256 |
|---|---|
| `exp3a-norm-sealed.json` | `9443a7e93a5037150604322a79a07dc4791f09af1b27fd754967e6a62cc450dc` |
| `exp3a-norm-sealed.out` | `e961f345d600575b1220600040da0c6b5eed962095678db3c3e040b55b5f49bb` |
| `exp3a-norm-sealed.err` | `1263c8bd50f2b8fad53ea5ffacd5df4d9379de08751f67d6cf4cdbe15c729671` |
| `exp3a-norm-sealed.exit` | `d1af40d23fd343e6047d07551baab122decec92652ed7fa1bef62dc4de14436d` |
| `runs.jsonl` | `7d7b8439390300f5e106edbf7e8949cf6a455708d7c85228f1631a2ffeb399a1` |

### exp3a repeat, 2026-11-24 — SYNTHETIC board, machine not idle

The first run was taken under load, so the coordinator gave the PC back and it was run again
(`repeat-2026-11-24/`). Run 21:14 to 22:02 UTC, `launch_item32.cmd run --job exp3a-norm-sealed`
inside one hidden console, same two routers (same SHA-256 as above; `provenance.json` rewritten
with the 11 new builds). The first run's files on the PC were moved to
`D:\hr-item32-2026-11-23\archive\exp3a-run1-2026-11-23` first.

**The machine was not idle.** Lee was using the PC this evening, and a `kicad-cli` DRC from
another of his projects ran at about 21:23 UTC (the coordinator saw it), during round 1. A
`kicad-cli` was still running when the job ended. No other router or build ran.

| board | pre42-hypot (s) | pr42-sqrt (s) | ratio | session | expansions |
|---|---|---|---|---|---|
| StickHub-rules-sealed (SYNTHETIC) | 473.27 [447.55..517.96] (range 15%) | 459.39 [439.91..520.89] (range 18%) | 1.03x, not resolved | same | same (15,662,482) |

- **Output: the same as the first run.** All six sessions have SHA-256 `ccac2473...c7bb`, 213/233
  routed, exit 0 for the job (router code 2 as before).
- **Seconds: not resolved, flagged.** Both ranges are far wider than 5%. Round 2 was the worst
  (`pr42-sqrt` 520.89 s wall against 427.61 s CPU: the router waited for the machine). The ranges
  overlap, and `tools/ab_bench.py` calls the 1.03x "not resolved". Taken with the first run, the
  two results agree on one thing only: `#42` does not make this board slower. Its size cannot be
  read from runs on a machine in use.

| file (`repeat-2026-11-24/exp3a-norm-sealed/`) | SHA-256 on the PC |
|---|---|
| `exp3a-norm-sealed.json` | `0147f8f6b984525c61293756fe5800b965ef3d03200aa56cbb40410800dd84c4` |
| `exp3a-norm-sealed.out` | `a9f9d7de7d875d0685ddef74409e8cb944611d1f8700b621577d756fdc51418a` |
| `exp3a-norm-sealed.err` | `380373d9b7f87a48ed1e3e3a4707726ba3f13b051760252d8c2f34a7824b7652` |
| `exp3a-norm-sealed.exit` | `d1af40d23fd343e6047d07551baab122decec92652ed7fa1bef62dc4de14436d` |
| `runs.jsonl` | `0ab23374800eaa9f70fa5edcf1bf93a6da113e23c221ffe4594260d482abbf85` |

## Night run, 2026-11-25 (`2026-11-25/`)

Lee scheduled the run for 02:00 UTC. The other projects on the PC agreed to stay off the CPU.
One driver (`D:\hr-item32-2026-11-23\tools-local\drive.ps1`) runs the jobs one at a time, each
inside one hidden console. It records total CPU use and Docker containers at the start and end
of each job, and every 30 s it lists foreign compilers, KiCad and routers. Each job folder has
`machine.jsonl` (those records), `table.md` and the raw files.

### exp3b-norm-demos — `#42` `norm()` on the 8 KiCad demos

Two runs. The repeat is the result. Run 1 was measured under load and is not qualified.

**Repeat: 06:03:39 to 06:46:34 UTC, exit 0** (`2026-11-25/exp3b-norm-demos/`). Lee asked for
it at about 05:58 UTC, when no other agent was working. Routers `pre42-hypot` (`d662942`) and
`pr42-sqrt` (`ccb96d9`), `--threads 32`, 3 rounds, `--require-identical`. Total CPU 9.6% at
the start and 6.5% at the end; no Docker container. The driver saw no foreign compiler, build,
KiCad or router during the job. The 20 s sampler saw no foreign compiler or build in 122
samples; in two samples it saw a `git` process of another project on this PC, and no CPU time
was recorded for that project's processes. A check ten seconds before the start measured 3.3%
CPU use by all processes together, mostly desktop programs. Lee's desktop session was open.

| board | pre42-hypot (s) | pr42-sqrt (s) | ratio | qualified |
|---|---|---|---|---|
| StickHub | 7.29 [7.27..7.51] | 7.03 [7.01..7.20] | 1.04x | yes |
| complex_hierarchy | 1.09 [1.07..1.13] | 1.06 [1.04..1.09] | 1.03x | **no** (range 6%) |
| ecc83-pp | 0.15 [0.12..0.15] | 0.14 [0.12..0.17] | 1.07x | **no** (ranges 25%, 36%) |
| interf_u | 12.96 [12.93..13.80] | 12.73 [12.68..13.60] | 1.02x | **no** (ranges 7%, 7%) |
| kit-dev-coldfire-xilinx_5213 | 111.78 [108.78..114.35] | 107.25 [107.21..107.87] | 1.04x | yes (ranges 5.0%, 0.6%) |
| multichannel_mixer-unrouted | 1.94 [1.94..2.00] | 1.85 [1.83..1.86] | 1.05x | yes |
| pic_programmer | 2.83 [2.82..2.83] | 2.72 [2.70..2.76] | 1.04x | yes |
| video | 290.01 [289.62..290.79] | 284.19 [283.56..288.07] | 1.02x | yes |

"Qualified" means both ranges are 5% of the median or less.

- **Sessions: byte-identical between the arms on all 8 boards** (SHA-256 and expansions the
  same). No failure, no difference.
- **Seconds:** on the five qualified boards `#42` is 1.02x to 1.05x: video 1.02x, coldfire
  1.04x, StickHub 1.04x, pic_programmer 1.04x, multichannel 1.05x. The three boards that are
  not qualified point the same way (1.02x to 1.07x) but do not count. Read together: `#42`
  does not make the demos slower, and it gains 2 to 5% where the timing is tight enough to say.
- Three rounds on one machine with a desktop session open. This is one qualified run, not a
  distribution.

**Run 1: 02:02:36 to 02:58:02 UTC, exit 0, not qualified** (raw files in
`2026-11-25/exp3b-norm-demos-run1-under-load/`). The machine was under foreign load for much
of it, and the first version of this section understated that:

- The driver recorded 20 foreign `clang++` processes at 02:13:55 UTC and 32 at 02:25:29 UTC.
- Object files were written in four worktrees of another project on this PC from 02:12 to
  02:29 UTC.
- A `g++` compile of that project ran from about 02:32 to 02:35:40 UTC, about half a core.
- The sampler of that run started at 02:35:53 and did not list `clang++`, so it shows none of
  this. It now lists `clang`, `clang++`, MSVC, Ninja and MSBuild too.

Both arms were about 30% slower in run 1 than in the repeat (video 375.67 s and 371.78 s
against 290.01 s and 284.19 s; coldfire 144.72 s and 142.23 s against 111.78 s and 107.25 s).
Sessions were byte-identical in run 1 too, and they equal the repeat's.

What the repeat confirms from run 1: identical sessions, and `#42` not slower on the two large
boards (run 1 gave 1.02x on coldfire and 1.01x on video). What it does not confirm: 1.08x on
StickHub (repeat 1.04x), 0.99x on interf_u (repeat 1.02x, not qualified) and 0.86x on
ecc83-pp (repeat 1.07x, not qualified).

### Driver fault, 02:58 to 02:59 UTC

After exp3b the driver's `$w = Waiting` overwrote `$W` (PowerShell names ignore case), so the
next jobs got an empty work root. `exp2-hoist` and `exp1a-msvc-isa` ended in about 10 s with
exit 1 and nothing routed; `exp1b-clangcl-isa` was stopped as it started. Nothing was written
outside the work root and nothing was filed. `drive-state.jsonl` marks the three as not run.

### Driver stopped for the repeat, 06:01 UTC

`exp1b-clangcl-isa` had started at 06:00:18 UTC. The coordinator stopped the driver at 06:01
UTC, under two minutes into that job, to run the exp3b repeat first as Lee asked. Nothing of
that start was filed. `exp1b-clangcl-isa` started again at 06:46:47 UTC, after the repeat.
The driver now uses `$reqs`, watches `g++`, `gcc`, `cc1plus` and `cc1` too, and stops without
filing if a job ends in under 60 s or leaves no result file. It was restarted at 03:01:56 UTC
from `exp2-hoist`.

## Builds (2026-11-24)

All 13 routers are built in `D:\hr-item32-2026-11-23\builds` (`provenance.json` here has each
SHA-256). The first MSVC build failed: setting `CMAKE_CXX_FLAGS` dropped CMake's default
`/DWIN32 /D_WINDOWS /EHsc /GR`, and C4530 became an error under `/WX`. The manifest now carries
those four flags for the MSVC and clang-cl builds (`7cf72d7`).

## Jobs not run yet

At 03:02 UTC on 2026-11-25: `exp2-hoist` is running; `exp1a-msvc-isa`, `exp1b-clangcl-isa`,
`exp3c-norm-krt` and a third `exp3a-norm-sealed` follow in the night run.
