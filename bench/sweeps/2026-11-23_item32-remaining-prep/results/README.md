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

## Builds (2026-11-24)

All 13 routers are built in `D:\hr-item32-2026-11-23\builds` (`provenance.json` here has each
SHA-256). The first MSVC build failed: setting `CMAKE_CXX_FLAGS` dropped CMake's default
`/DWIN32 /D_WINDOWS /EHsc /GR`, and C4530 became an error under `/WX`. The manifest now carries
those four flags for the MSVC and clang-cl builds (`7cf72d7`).

## Jobs not run yet

`exp3b-norm-demos`, `exp2-hoist`, `exp1a-msvc-isa`, `exp1b-clangcl-isa`, `exp3c-norm-krt` (in the
order planned: shortest first, the 21 KRT boards on old routers last). They wait because
`D:\hr-pc-qualification\request-pr100-records.json` asks for the PC (PR #100's timed records).
The coordinator will hand the PC back after that. Routers are built, so each job needs only
`launch_item32.cmd run --work-root D:\hr-item32-2026-11-23 --job <id>` inside one hidden console,
under a reservation file written first and released after.
