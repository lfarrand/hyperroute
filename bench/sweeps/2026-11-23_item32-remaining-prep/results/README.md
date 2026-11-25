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

02:02:36 to 02:58:02 UTC, exit 0. Routers `pre42-hypot` (`d662942`) and `pr42-sqrt`
(`ccb96d9`), `--threads 32`, 3 rounds, `--require-identical`. Total CPU 12% at the start,
12% at the end; no Docker container.

**The machine was not idle.** Foreign load seen during the job:

- `clang++` processes at about 02:13 and 02:25 UTC (round 1). Not from this job. Small test
  programs in a Temp folder were compiled from 02:04 to 02:14; the source of the 02:25 burst
  was not found.
- A compile job of another project (`g++`, `cc1plus`, about half a core) from about 02:32 to
  02:35:40 UTC, during round 2. The coordinator measured it; this driver's 20 s sampler saw
  none of it after 02:35:54.

| board | pre42-hypot (s) | pr42-sqrt (s) | ratio | qualified |
|---|---|---|---|---|
| StickHub | 9.04 [8.96..9.07] | 8.38 [8.30..8.50] | 1.08x | yes (ranges under 5%) |
| complex_hierarchy | 1.34 [1.26..1.43] | 1.27 [1.21..1.34] | 1.06x | **no** (ranges 13%, 10%) |
| ecc83-pp | 0.14 [0.13..0.17] | 0.16 [0.13..0.17] | 0.86x | **no** (ranges 30%, 22%) |
| interf_u | 17.40 [17.01..17.40] | 17.58 [17.58..18.05] | 0.99x | yes |
| kit-dev-coldfire-xilinx_5213 | 144.72 [142.00..144.72] | 142.23 [141.16..142.30] | 1.02x | yes |
| multichannel_mixer-unrouted | 2.54 [2.53..2.55] | 2.42 [2.17..2.56] | 1.05x | **no** (range 16%) |
| pic_programmer | 3.87 [3.76..4.00] | 3.71 [3.57..3.82] | 1.04x | **no** (ranges 6%, 7%) |
| video | 375.67 [373.11..381.94] | 371.78 [367.37..378.68] | 1.01x | yes |

- **Sessions: byte-identical between the arms on all 8 boards** (SHA-256 and expansions the
  same). No failure, no difference.
- **Seconds:** on the two large boards `#42` is 1.02x (coldfire) and 1.01x (video), with narrow
  ranges, and on StickHub 1.08x. interf_u is 0.99x. The ratios on the four small boards are
  not qualified: their ranges are wider than 5%. Read together: `#42` does not make the demos
  slower, and on the large boards it gains 1 to 2%.

### Driver fault, 02:58 to 02:59 UTC

After exp3b the driver's `$w = Waiting` overwrote `$W` (PowerShell names ignore case), so the
next jobs got an empty work root. `exp2-hoist` and `exp1a-msvc-isa` ended in about 10 s with
exit 1 and nothing routed; `exp1b-clangcl-isa` was stopped as it started. Nothing was written
outside the work root and nothing was filed. `drive-state.jsonl` marks the three as not run.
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
