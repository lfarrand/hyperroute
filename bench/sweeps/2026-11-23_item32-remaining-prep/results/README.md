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

Later finding, 10:00 UTC (see "PC sleep and two speed levels" below): the same step of about
1.28x appeared in later jobs with no foreign load at all, and the repeat ran inside a period in
which every job was fast. So the foreign load in run 1 is a fact, but it is not shown to be the
cause of the slower times. The ratios between the two arms inside each run are not affected:
both arms of the repeat ran at one speed level, which is why their ranges are narrow.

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

### PC sleep and two speed levels (found at 10:00 UTC)

Two things on the PC changed the times of this night run. Neither is foreign load.

**The PC slept from 05:21:07 to 05:45:54 UTC.** The Windows System log has Kernel-Power events
42 (entering sleep) and 107 (resumed), and the sampler has a gap from 05:21:11 to 05:46:05 UTC
(1,494 s). The display had gone off at 05:15:02 UTC. `exp1a-msvc-isa` was in round 3: the run
of ulx3s with `msvc-avx2` was frozen for that time and reports 1,562 s of wall time for 87 s of
CPU time. That one sample is void. Nothing else was running across the sleep.

**The same router ran at two speed levels, about 1.28x apart.** Round totals show it:

| job | round 1 | round 2 | round 3 |
|---|---|---|---|
| exp3b-norm-demos, repeat (06:03 to 06:46) | 847 s | 845 s | 848 s |
| exp2-hoist (03:01 to 03:50) | 997 s | 964 s | 944 s |
| exp1a-msvc-isa (03:51 to 05:55) | 2,025 s | 2,016 s | 3,373 s (includes the sleep) |
| exp1b-clangcl-isa (06:46 to 08:59) | 2,248 s | 2,835 s | 2,871 s |
| exp3c-norm-krt (08:59 to 09:44) | 976 s | 787 s | 898 s |

- In round 1 of `exp1b-clangcl-isa` every board over 5 s took 0.73 to 1.00 of its median time
  (median 0.78), in all six arms. Rounds 2 and 3 took 0.99 to 1.27.
- The first fast period began about three minutes after the PC resumed at 05:46 UTC (the first
  run after the resume was still slow) and ended at about 07:27 UTC. The whole exp3b repeat is
  inside it. A second one ran from about 09:18 to about 09:34 UTC, inside `exp3c-norm-krt`.
- Two of the changes fall within a minute of an entry in the System log for the display or
  for user input: slow from about 07:27 UTC (entry at 07:27:47) and fast from about 09:18 UTC
  (entry at 09:18:29). That is a lead, not a cause.
- The driver and the sampler saw no foreign compiler, build, KiCad or router in
  `exp1b-clangcl-isa` or `exp3c-norm-krt`, and no CPU time for the other project on this PC.
  Total CPU use was 7% to 11% at each job start and end.
- **The cause is not established.** The level changed inside rounds, not only between them. A
  test that would separate causes: route one board again and again for 30 minutes, and log for
  each run the core it ran on, the CPU frequency, the power plan and the time of the last user
  input.

What this means for the tables below: a range wider than 5% in `exp1b-clangcl-isa` or
`exp3c-norm-krt` mostly means "the three rounds did not run at one speed level", not "the
router is noisy". The median then depends on how many of the three rounds were fast, and that
can differ between two arms of one board. So those medians and ratios are not evidence of
speed. Sessions and expansions are not affected.

### exp2-hoist — hoisting patch on `main` `9557422`, 29 boards

**03:01:56 to 03:50:59 UTC, exit 0** (`2026-11-25/exp2-hoist/`). Routers `clang-base` and
`clang-hoist`, `--threads 32 --large-pages`, 3 rounds, `--require-identical`. Total CPU 20.8%
at the start and 6.2% at the end; no Docker container. The driver saw no foreign compiler,
build, KiCad or router. The sampler saw none in 139 samples; in 5 samples it saw `git`, `gh`,
`bash` or `ssh` processes of another project on this PC, which used 15.0 s of CPU time in
all during the job.

| board | clang-base (s) | clang-hoist (s) | ratio | qualified |
|---|---|---|---|---|
| video | 148.75 [147.79..149.58] | 146.62 [144.29..148.22] | 1.01x | yes |
| ulx3s | 79.95 [78.09..82.39] | 78.07 [76.99..78.41] | 1.02x | **no** (ranges 5.4%, 1.8%) |
| kit-dev-coldfire-xilinx_5213 | 45.19 [44.09..50.44] | 44.88 [43.66..48.87] | 1.01x | **no** (14%, 12%) |
| orangecrab_ext_pll | 39.59 [39.56..44.25] | 38.72 [38.09..41.82] | 1.02x | **no** (12%, 10%) |
| haasoscope_pro_max_test | 34.85 [34.39..37.07] | 33.90 [33.75..36.03] | 1.03x | **no** (8%, 7%) |
| fb_t2q_fresh | 23.57 [23.11..24.14] | 23.72 [23.16..23.91] | 0.99x | yes |
| fb_t2q_human | 20.53 [20.51..22.62] | 21.02 [20.15..21.34] | 0.98x | **no** (10%, 6%) |
| fb_t2q_pairs | 23.48 [22.34..23.81] | 22.46 [22.10..22.85] | 1.04x | **no** (6%, 3%) |
| fb_t2q_pairs2 | 27.73 [26.47..28.49] | 26.64 [25.73..28.13] | 1.04x | **no** (7%, 9%) |

- **Sessions and expansions: identical between the arms on all 29 boards.** No failure.
- **Seconds:** 0.94x to 1.07x over the 29 boards, median 1.01x. Three boards are qualified:
  video 1.01x, StickHub 1.01x and fb_t2q_fresh 0.99x. The other 26 are not.
- What it shows: the hoist does not change the routing, and on the three boards where the
  timing is tight it changes the time by 1% or less. What it does not show: a gain. The larger
  ratios (1.02x to 1.04x) are all on boards with ranges wider than 5%.

### exp1a-msvc-isa — MSVC instruction-set variants, 29 boards

**03:51:12 to 05:55:04 UTC, exit 0** (`2026-11-25/exp1a-msvc-isa/`). Routers `msvc-sse2`
(the anchor), `msvc-avx2`, `msvc-avx512` and `msvc-avx512-vlen256`, `--threads 32
--large-pages`, 3 rounds, `--require-identical`. Total CPU 7.1% at the start and 13.5% at the
end; no Docker container. **The PC slept during round 3**, from 05:21:07 to 05:45:54 UTC (see
above). After the resume the driver saw one foreign `MSBuild` process, at 05:47:00 UTC. The
sampler saw no compiler in 281 samples; in 14 it saw `git`, `bash`, `ssh` or `pwsh` processes
of another project on this PC, which used 126.6 s of CPU time in all during the job.

| board | msvc-sse2 (s) | msvc-avx2 | msvc-avx512 | msvc-avx512-vlen256 |
|---|---|---|---|---|
| video | 152.67 | 150.54, 1.01x | 148.19, 1.03x | 149.89, 1.02x |
| ulx3s | 87.02 | 86.68, 1.00x (void sample) | 84.38, 1.03x, **qualified** | 85.15, 1.02x, **qualified** |
| kit-dev-coldfire-xilinx_5213 | 48.41 | 48.86, 0.99x, **qualified** | 46.84, 1.03x | 47.73, 1.01x |
| orangecrab_ext_pll | 40.78 | 41.01, 0.99x | 41.33, 0.99x | 41.12, 0.99x |
| haasoscope_pro_max_test | 36.10 | 34.53, 1.05x, **qualified** | 36.28, 0.99x, **qualified** | 35.63, 1.01x |
| fb_t2q_* (four boards) | 21.98 to 27.49 | 0.99x to 1.02x | 1.00x to 1.02x | 0.99x to 1.04x |

A ratio is against `msvc-sse2`. A cell without "qualified" has a range wider than 5% in that
arm or in the anchor; `table.md` has every range. No arm is qualified on video: its anchor has
a range of 25%, because one of its three runs came after the resume, at the fast level.

- **Sessions and expansions: identical between the four arms on all 29 boards.** No failure.
- **Seconds, per board:** `msvc-avx2` 0.93x to 1.12x (median 1.01x), qualified on 6 of 29
  boards at 0.95x to 1.05x. `msvc-avx512` 0.93x to 1.05x (median 1.01x), qualified on 6 at
  0.99x to 1.04x. `msvc-avx512-vlen256` 0.95x to 1.11x (median 1.01x), qualified on 5 at 0.97x
  to 1.03x.
- **Seconds, round totals:** rounds 1 and 2 ran before the sleep and at one speed level. The
  total over 29 boards was 512, 502, 509 and 502 s in round 1 and 510, 504, 498 and 504 s in
  round 2 (in the order of the table). So the four builds are at most 2% apart.
- What it shows: the instruction set does not change the routing, and with MSVC it changes the
  time by about 2% or less on the corpus total. What it does not show: which variant is
  fastest. No variant leads on the qualified boards (each has ratios on both sides of 1.00x).

### exp1b-clangcl-isa — clang-cl variants against the MSVC SSE2 anchor, 29 boards

**06:46:47 to 08:59:37 UTC, exit 0** (`2026-11-25/exp1b-clangcl-isa/`). Routers `msvc-sse2`
(the anchor), `clangcl-sse2`, `clangcl-avx2`, `clangcl-avx512`, `clangcl-avx512-vlen256` and
`clangcl-znver5`, `--threads 32 --large-pages`, 3 rounds, `--require-identical`. Total CPU 7.1%
at the start and 11.3% at the end; no Docker container. The driver saw no foreign compiler,
build, KiCad or router. The sampler saw none in 376 samples, and no process of another
project. No CPU time was recorded for that project.

**No board is qualified in any arm: 0 of 29.** Round 1 ran at the fast level and rounds 2 and
3 mostly at the slow one (2,248 s against 2,835 s and 2,871 s; see above). So almost every
range is 20% to 30% wide.

| board | msvc-sse2 (s) | clangcl-sse2 | clangcl-avx2 | clangcl-avx512 | clangcl-avx512-vlen256 | clangcl-znver5 |
|---|---|---|---|---|---|---|
| video | 143.82 | 113.58, 1.27x | 121.76, 1.18x | 143.32, 1.00x | 142.39, 1.01x | 141.09, 1.02x |
| ulx3s | 82.38 | 80.47, 1.02x | 79.28, 1.04x | 79.25, 1.04x | 79.55, 1.04x | 79.26, 1.04x |
| kit-dev-coldfire-xilinx_5213 | 45.56 | 45.57, 1.00x | 45.66, 1.00x | 44.75, 1.02x | 45.11, 1.01x | 44.27, 1.03x |
| orangecrab_ext_pll | 40.16 | 40.19, 1.00x | 39.89, 1.01x | 39.28, 1.02x | 39.91, 1.01x | 39.40, 1.02x |
| haasoscope_pro_max_test | 34.95 | 35.59, 0.98x | 35.59, 0.98x | 35.56, 0.98x | 34.58, 1.01x | 35.03, 1.00x |
| fb_t2q_* (four boards) | 21.23 to 27.02 | 0.99x to 1.00x | 1.03x to 1.05x | 1.03x | 1.02x to 1.04x | 1.03x to 1.05x |

None of these cells is qualified. The 1.27x and 1.18x on video are not a compiler effect: two
of the three video runs of `clangcl-sse2` were at the fast level, against one of `msvc-sse2`.

- **Sessions and expansions: identical between the six arms on all 29 boards.** No failure.
  So a clang-cl build and an MSVC build of the same source give the same routing.
- **Seconds, per board:** `clangcl-sse2` 0.91x to 1.27x (median 1.00x), `clangcl-avx2` 0.95x
  to 1.18x (1.02x), `clangcl-avx512` 0.88x to 1.14x (1.03x), `clangcl-avx512-vlen256` 0.92x to
  1.10x (1.02x), `clangcl-znver5` 0.91x to 1.13x (1.03x). None counts.
- **Seconds, round totals over 29 boards,** in the order of the table: round 1 (all fast)
  389, 379, 382, 364, 369, 364 s; round 2 (its first two runs fast, the rest slow) 492, 454, 457, 480, 477,
  475 s; round 3 (all slow) 486, 484, 478, 476, 478, 470 s. In rounds 1 and 3
  each clang-cl build is 0% to 7% faster than the anchor: `clangcl-sse2` 1.03x and 1.00x,
  `clangcl-avx2` 1.02x and 1.02x, `clangcl-avx512` 1.07x and 1.02x, `clangcl-avx512-vlen256`
  1.05x and 1.02x, `clangcl-znver5` 1.07x and 1.03x.
- What it shows: identical routing across compilers and instruction sets, and no clang-cl
  build slower than MSVC SSE2 on a round total. What it does not show: a speed gain. The round
  totals point to a few percent, but they are not qualified, and the two clean rounds disagree
  on the size. This job needs a repeat at one speed level before a build is chosen.

### exp3c-norm-krt — `#42` `norm()` on the 21 KRT boards

**08:59:51 to 09:44:45 UTC, exit 0** (`2026-11-25/exp3c-norm-krt/`). Routers `pre42-hypot`
(`d662942`) and `pr42-sqrt` (`ccb96d9`), `--threads 32`, 3 rounds, `--require-identical`. Total
CPU 9.1% at the start and 8.5% at the end; no Docker container. The driver saw no foreign
compiler, build, KiCad or router. The sampler saw none in 127 samples, and no process of
another project. No CPU time was recorded for that project.

| board | pre42-hypot (s) | pr42-sqrt (s) | ratio | qualified |
|---|---|---|---|---|
| ulx3s | 144.04 [115.33..145.02] | 143.14 [142.85..145.03] | 1.01x | **no** (ranges 21%, 1.5%) |
| haasoscope_pro_max_test | 76.78 [59.34..81.27] | 76.75 [59.48..81.38] | 1.00x | **no** (29%, 29%) |
| orangecrab_ext_pll | 57.95 [46.12..58.50] | 57.54 [45.71..57.88] | 1.01x | **no** (21%, 21%) |
| fb_t2q_fresh | 27.90 [27.89..37.16] | 27.41 [27.33..37.29] | 1.02x | **no** (33%, 36%) |
| fb_t2q_human | 28.78 [28.72..39.53] | 28.92 [28.31..39.21] | 0.99x | **no** (38%, 38%) |
| fb_t2q_pairs | 28.71 [28.27..38.91] | 28.25 [27.44..38.02] | 1.02x | **no** (37%, 38%) |
| fb_t2q_pairs2 | 27.11 [26.40..35.85] | 26.44 [26.10..34.72] | 1.02x | **no** (35%, 33%) |
| tigard | 20.69 [16.26..20.74] | 19.82 [15.77..19.97] | 1.04x | **no** (22%, 21%) |

- **Sessions and expansions: identical between the arms on all 21 boards.** No failure. With
  the exp3b repeat, `#42` now gives identical sessions on all 29 boards.
- **Seconds:** 0.93x to 1.07x over the 21 boards, median 1.02x. **One board of 21 is
  qualified:** watchy, 1.04x. The speed level changed inside the rounds (round totals 976, 787
  and 898 s), so 20 boards have ranges of 13% to 39%.
- Against the exp3b repeat (1.02x to 1.05x on five qualified demos): the one qualified KRT
  board agrees with it, and the median of the others points the same way. That is one more
  qualified board, not a confirmation on the KRT corpus.
- What it shows: `#42` does not change the routing of any KRT board. What it does not show:
  its effect on the time of the large KRT boards. That needs a repeat at one speed level.

### exp3a third run, 2026-11-25 — SYNTHETIC board

**SYNTHETIC.** The only board is `StickHub-rules-sealed`. It is not a real board. Do not count
it with the 29.

**09:44:59 to 10:22:21 UTC, exit 0** (`2026-11-25/exp3a-norm-sealed/`). Routers `pre42-hypot`
(`d662942`) and `pr42-sqrt` (`ccb96d9`), `--threads 32`, 3 rounds, order rotated,
`--require-identical`. Total CPU 8.4% at the start and 9.0% at the end; no Docker container.
The driver saw no foreign compiler, build, KiCad or router. The sampler saw none in 106
samples, and no process of another project. No CPU time was recorded for that project.

| board | pre42-hypot (s) | pr42-sqrt (s) | ratio | qualified |
|---|---|---|---|---|
| StickHub-rules-sealed | 362.30 [357.06..417.54] | 376.27 [337.70..376.92] | 0.96x | **no** (ranges 17%, 10%) |

The six runs, in the order in which they ran:

| run | round | arm | seconds |
|---|---|---|---|
| 1 | 1 | pre42-hypot | 417.54 |
| 2 | 1 | pr42-sqrt | 376.92 |
| 3 | 2 | pr42-sqrt | 376.27 |
| 4 | 2 | pre42-hypot | 362.30 |
| 5 | 3 | pre42-hypot | 357.06 |
| 6 | 3 | pr42-sqrt | 337.70 |

- **Session and expansions: identical in all six runs** (one SHA-256, 15,662,482 expansions,
  213 of 233 connections). No failure.
- **Seconds: not qualified.** The rounds did not run at one speed. The time fell from one run
  to the next through the whole job, from 417.54 s to 337.70 s (1.24x), whichever arm ran. In
  each round the arm that ran second was the faster one: 1.11x for `pr42-sqrt` in round 1,
  0.96x in round 2 and 1.06x in round 3. So the ratio follows the position in the round, not
  the arm. This is a slow drift, not the step of 1.28x between two levels that the other jobs
  show; its cause is not established either.
- Against the two earlier runs of this job (1.06x and 1.03x, with ranges of 15% to 18%): this
  run gives 0.96x with ranges of 17% and 10%. Three runs give three ratios on both sides of
  1.00x, and none is qualified.
- What it shows: `#42` does not change the routing of this synthetic board. What it does not
  show: any effect of `#42` on its time, in either direction.

## Builds (2026-11-24)

All 13 routers are built in `D:\hr-item32-2026-11-23\builds` (`provenance.json` here has each
SHA-256). The first MSVC build failed: setting `CMAKE_CXX_FLAGS` dropped CMake's default
`/DWIN32 /D_WINDOWS /EHsc /GR`, and C4530 became an error under `/WX`. The manifest now carries
those four flags for the MSVC and clang-cl builds (`7cf72d7`).

## Jobs not run yet

None. The driver ended at 10:22:33 UTC on 2026-11-25, and every job of the plan has run at
least once: `exp3b-norm-demos` (twice), `exp2-hoist`, `exp1a-msvc-isa`, `exp1b-clangcl-isa`,
`exp3c-norm-krt` and `exp3a-norm-sealed` (three times).

Two jobs have no qualified timing and need a repeat at one speed level: `exp1b-clangcl-isa`
(0 of 29 boards) and `exp3c-norm-krt` (1 of 21 boards). A repeat is of no use before the cause
of the two speed levels is known and the PC cannot sleep during a run. Neither repeat is
started; that decision is Lee's.
