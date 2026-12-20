# Item 149: Unchanged-region repeat-expansion screen (2026-12-20)

**Measurement type:** Functional expansion-count screen in native WSL Ubuntu `ext4` (`clang++-18 -O3`, `--threads 4`, plus `--threads 1` determinism checks). Per `AGENTS.md`, A* expansion counts and `.ses` outputs are machine-independent; this screen makes no wall-time speed claim.

## Scope and method

Each board used its stripped KiCad 10.0.9 demo `.dsn` and project rule options (`tools/kicad_roundtrip.py` `prepare()` and `project_rules()`). Each board ran twice:

1. **Base (default, `--dirty-queue` off):** Measures exact unchanged-region repeat attempts and expansions (`PhaseProfile::dirty_queue`) with no route changes.
2. **Dirty queue (`--dirty-queue`, default `--max-endgame-attempts 6`):** Skips same-regime repeats whose touched coarse `32x32` grid tiles did not bump version since the previous failed search, and bounds attempts per connection.

Recovery phases are `endgame`, `second chance`, `repair`, `cleanup second chance`, and `post-via recovery`. Copper changes during `cleanup` and `reduce_layer_changes` bump the affected coarse tiles before `cleanup second chance` and `post-via recovery`.

## Five-board expansion summary

| Board | Routed | Verifier drops | Base total exp | Base recovery exp | Base endgame+SC exp | Unchanged repeat attempts | Unchanged repeat exp | Share of recovery exp | Share of endgame+SC exp | `--dirty-queue` skipped | `--dirty-queue` recovery exp delta | Base == DQ `.ses` SHA-256 | `1t == 4t` |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `StickHub` | `222/226` | `0` | `8,840,897` | `3,697,355` | `777,233` | `1` | `8,409` | `0.23%` | `1.08%` | `1` | `-8,577` (`-0.23%`) | Yes (`f8c04f4f5d41801b`) | Yes |
| `interf_u` | `198/200` | `0` | `32,889,047` | `11,320,256` | `6,931,657` | `0` | `0` | `0.00%` | `0.00%` | `0` | `0` (`0.00%`) | Yes (`acfec6d2b7447ee7`) | Yes |
| `pic_programmer` | `125/125` | `0` | `3,247,439` | `0` | `0` | `0` | `0` | `0.00%` | `0.00%` | `0` | `0` (`0.00%`) | Yes (`345190042fa4d77b`) | Yes |
| `kit-dev-coldfire-xilinx_5213` | `534/534` | `0` | `251,654,514` | `65,372,252` | `35,556,678` | `2` | `301,866` | `0.46%` | `0.85%` | `2` | `-301,866` (`-0.46%`) | Yes (`4752d06027cb23f6`) | Not run on this board |
| `video` | `1,434/1,458` | `0` | `1,003,230,893` | `204,966,062` | `204,966,062` | `0` | `0` | `0.00%` | `0.00%` | `0` | `0` (`0.00%`) | Yes (`dbdcbfef98067ba8`) | Not run on this board |

Note: `1t == 4t == 16t` byte-identity under `--dirty-queue` is also verified on synthetic congested boards in `tests/test_dirty_region_queue.cpp`.

## Per-phase baseline breakdown

| Board | Phase | Expansions | Attempts | Unchanged repeats | Unchanged repeat exp | Region bumps | Re-queued |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `StickHub` | `endgame` | `37,238` | `4` | `0` | `0` | `6` | `4` |
| `StickHub` | `second chance` | `414,038` | `21` | `1` | `8,409` | `0` | `0` |
| `StickHub` | `repair` | `2,920,122` | `3` | `0` | `0` | `0` | `0` |
| `StickHub` | `cleanup` | `439,741` | `0` | `0` | `0` | `18` | `13` |
| `StickHub` | `cleanup second chance` | `325,957` | `6` | `0` | `0` | `0` | `0` |
| `interf_u` | `endgame` | `2,062,119` | `36` | `0` | `0` | `34` | `11` |
| `interf_u` | `second chance` | `3,637,873` | `26` | `0` | `0` | `8` | `3` |
| `interf_u` | `repair` | `4,388,599` | `3` | `0` | `0` | `1` | `8` |
| `interf_u` | `cleanup` | `2,275,887` | `0` | `0` | `0` | `24` | `2` |
| `interf_u` | `cleanup second chance` | `1,231,665` | `3` | `0` | `0` | `0` | `0` |
| `kit-dev-coldfire-xilinx_5213` | `endgame` | `9,495,025` | `33` | `0` | `0` | `45` | `9` |
| `kit-dev-coldfire-xilinx_5213` | `second chance` | `26,061,653` | `32` | `2` | `301,866` | `2` | `18` |
| `kit-dev-coldfire-xilinx_5213` | `repair` | `29,815,574` | `5` | `0` | `0` | `5` | `7` |
| `kit-dev-coldfire-xilinx_5213` | `cleanup` | `19,268,538` | `0` | `0` | `0` | `68` | `0` |
| `video` | `endgame` | `58,847,548` | `289` | `0` | `0` | `215` | `55` |
| `video` | `second chance` | `134,865,053` | `583` | `0` | `0` | `36` | `89` |
| `video` | `repair` | `0` | `0` | `0` | `0` | `0` | `0` |
| `video` | `cleanup` | `52,971,057` | `0` | `0` | `0` | `154` | `0` |
| `video` | `cleanup second chance` | `7,772,038` | `30` | `0` | `0` | `5` | `6` |
| `video` | `post-via recovery` | `3,481,423` | `22` | `0` | `0` | `4` | `6` |

## Findings

1. **Low unchanged-region repeat share on these five demos (`0.00%` to `0.46%` of recovery expansions, `0.00%` to `1.08%` of endgame+second-chance expansions).** Every value is well below the `20%` gate in Plan Item 149.
2. **Why repeat counts in `connection_attempts` do not equal unchanged-region repeats:**
   - `endgame` (`settle_conflicts`) resolves each conflicting net once and commits or removes copper (`215` bumps on `video`).
   - `second chance` moves across distinct search regimes (`hard seeded` -> `hard whole` -> `penalised seeded` -> `penalised whole`), while `--wide-batch` already limits intra-pass retries to nets overlapped by accepted commits.
   - `cleanup` moves many nets (`154` bumps on `video`, `68` on `kit-dev-coldfire-xilinx_5213`, `24` on `interf_u`, `18` on `StickHub`), bumping coarse tiles before `cleanup second chance`.
   - `repair` already skips unchanged net retries with `repair_waits()`.
3. **Larger-board caveat:** Do not close Item 149 on these five demos alone. On larger boards such as tiled `video` at `4x` and `16x`, local commits touch a smaller fraction of coarse tiles, so unchanged-region repeats can grow. Keep Item 149 `in progress` until Item 148 records all 29 boards plus `4x` and `16x` tiled `video` on Lee's PC, followed by an exclusive Step M2 `video` endgame timing block if the `20%` gate is met.
