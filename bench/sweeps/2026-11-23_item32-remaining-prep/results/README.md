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

## Jobs not run yet

`exp1a-msvc-isa`, `exp1b-clangcl-isa`, `exp2-hoist`, `exp3b-norm-demos`, `exp3c-norm-krt`. They
wait for a quiet slot: no reservation held in `D:\hr-pc-qualification` and no other
`hyperroute.exe`, `kicad-cli.exe`, `cl.exe`, `clang-cl.exe` or `ninja.exe` running.

Checked 2026-11-24 about 19:30 local time: no reservation in `D:\hr-pc-qualification` holds the
slot, but two other `hyperroute.exe` (PIDs 95916 and 77332, another agent's five-board KRT routing
comparison) were running, and two `cl.exe` builds a few minutes before. Not quiet, so nothing was
started. Launch path when it is quiet, one job at a time, each under its own reservation file:
`bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd run --job <id>`, after
`build` (the 11 other routers are not built yet). Write the job's reservation first and release
it after the `.exit` file appears.
