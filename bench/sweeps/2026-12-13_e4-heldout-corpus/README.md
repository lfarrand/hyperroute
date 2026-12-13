# Held-out native KiCad corpus baseline evaluation (2026-12-13, Step E4 / Plan item 54)

Baseline frozen-placement evaluation of HyperRoute on the 17-board held-out native KiCad corpus
([`bench/corpus/heldout/`](../../corpus/heldout/README.md)): 8 verified permissively licensed real
PCBWorld D3 boards (`real/`) plus 9 deterministic controlled-difficulty synthetic KiCad 10 boards
(`synthetic/`), kept completely disjoint from both existing gates (the 8 KiCad demos and the 21
boards of `bench/corpus/krt/`).

## Provenance

- **Corpus:** `bench/corpus/heldout/manifest.json` (17 boards; 0 exact or near duplicates against
  all 8 KiCad 10.0.8 demos and all 21 `bench/corpus/krt/` boards)
- **Router:** HyperRoute `0.1.0` built from `origin/main` commit `25380761` (Clang 24.0.0, Release,
  `--threads 4`, `--route-timeout 600`)
- **Verifier / Scorer:** KiCad `10.0.8` via `tools/heldout_corpus.py evaluate` and
  `tools/connectivity_score.py` (Plan item 50 / Step E1)
- **Raw machine-readable output:** [`scores.json`](scores.json)
- **Timing disclaimer:** **Wall-clock times are NOT speed evidence.** Other parallel agents were
  active on the machine during this run; all comparisons here use machine-independent deterministic
  routing metrics (whole-board clean pass, whole-net clean connectivity, independent clean pad
  connections, opens, shorts, new KiCad DRC violations, vias, wire length, missing outputs, and
  expansion work).

## Summary

- **Execution & missing outputs:** `17/17` boards completed (`0` missing outputs, `0` reconciliation
  discrepancies against KiCad's own connectivity & DRC counts, `17/17` pad identities preserved).
- **Zero new KiCad DRC violations:** `0` new DRC violations on every board (`0/17`).
- **Whole-board clean pass:** `14/17` (`82.35%`) — `6/8` real (`75.0%`), `8/9` synthetic (`88.89%`).
- **Whole-net clean completion:** `429/441` (`97.28%`) — `233/239` real (`97.49%`), `196/202`
  synthetic (`97.03%`).
- **Independent clean pad connections:** `1,070/1,082` (`98.89%`) — `670/676` real (`99.11%`),
  `400/406` synthetic (`98.52%`).
- **Copper & work:** `649` vias, `10,605.1 mm` total wire length, `276,815,887` expansions.
- **Partial-connectivity headroom:** Three boards leave genuine DRC-clean headroom without any
  violations: `swd_uart` (`7/8` nets, `10/11` conns), `a123_bcm` (`54/59` nets, `157/162` conns),
  and `synth_2l_high_bga` (`30/36` nets, `54/60` conns).
- **Missing-output accounting:** Verified live in `tests/python/test_heldout_corpus.py` via
  `evaluate_board_entry(..., simulate_missing=True)` on KiCad 10.0.8 — a missing session is scored
  explicitly as `execution_status="missing_session"` (`0/N` clean nets, `0/M` clean connections,
  `whole_board_clean_pass=false`) against the full baseline denominator rather than being dropped.

## Per-board results

| board | origin | strata | status | clean pass | clean nets | nets % | clean conns | conns % | opens | new DRC | vias | wire (mm) | expansions |
|---|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `tepmachcha` | real | 2L/low/standard-tht | ok | yes | 9/9 | 100.0 | 12/12 | 100.0 | 0 | 0 | 0 | 185.1 | 476,200 |
| `swd_uart` | real | 2L/medium/standard-tht | ok | no | 7/8 | 87.5 | 10/11 | 90.9 | 1 | 0 | 1 | 90.4 | 669,881 |
| `gamelights_leds` | real | 2L/high/standard-tht | ok | yes | 15/15 | 100.0 | 29/29 | 100.0 | 0 | 0 | 10 | 132.9 | 172,662 |
| `mavbridge` | real | 2L/high/standard-tht | ok | yes | 20/20 | 100.0 | 64/64 | 100.0 | 0 | 0 | 23 | 386.1 | 1,297,134 |
| `fan_controller` | real | 2L/high/fine-pitch-smd | ok | yes | 37/37 | 100.0 | 115/115 | 100.0 | 0 | 0 | 31 | 620.0 | 2,675,370 |
| `tinytracker_ub` | real | 4L/high/fine-pitch-smd | ok | yes | 42/42 | 100.0 | 159/159 | 100.0 | 0 | 0 | 36 | 349.3 | 3,015,674 |
| `a123_bcm` | real | 4L/high/fine-pitch-smd | ok | no | 54/59 | 91.5 | 157/162 | 96.9 | 5 | 0 | 40 | 1217.2 | 6,037,476 |
| `rxadc_14` | real | 4L/high/dense-bga-like | ok | yes | 49/49 | 100.0 | 124/124 | 100.0 | 0 | 0 | 22 | 447.4 | 2,644,207 |
| `synth_2l_low_tht` | synthetic | 2L/low/standard-tht | ok | yes | 8/8 | 100.0 | 16/16 | 100.0 | 0 | 0 | 2 | 280.8 | 1,127,270 |
| `synth_2l_med_fine` | synthetic | 2L/medium/fine-pitch-smd | ok | yes | 32/32 | 100.0 | 48/48 | 100.0 | 0 | 0 | 86 | 973.0 | 22,686,831 |
| `synth_2l_high_bga` | synthetic | 2L/high/dense-bga-like | ok | no | 30/36 | 83.3 | 54/60 | 90.0 | 6 | 0 | 156 | 1093.5 | 148,589,392 |
| `synth_4l_low_fine` | synthetic | 4L/low/fine-pitch-smd | ok | yes | 16/16 | 100.0 | 16/16 | 100.0 | 0 | 0 | 16 | 314.2 | 2,638,564 |
| `synth_4l_med_bga` | synthetic | 4L/medium/dense-bga-like | ok | yes | 36/36 | 100.0 | 36/36 | 100.0 | 0 | 0 | 61 | 664.2 | 31,988,353 |
| `synth_4l_high_tht` | synthetic | 4L/high/standard-tht | ok | yes | 12/12 | 100.0 | 84/84 | 100.0 | 0 | 0 | 1 | 1000.2 | 2,961,458 |
| `synth_6l_low_bga` | synthetic | 6L/low/dense-bga-like | ok | yes | 20/20 | 100.0 | 20/20 | 100.0 | 0 | 0 | 22 | 375.9 | 6,482,298 |
| `synth_6l_med_tht` | synthetic | 6L/medium/standard-tht | ok | yes | 10/10 | 100.0 | 30/30 | 100.0 | 0 | 0 | 0 | 452.9 | 2,646,073 |
| `synth_6l_high_fine` | synthetic | 6L/high/fine-pitch-smd | ok | yes | 32/32 | 100.0 | 96/96 | 100.0 | 0 | 0 | 142 | 2022.0 | 40,707,044 |
| **Total (17 boards)** | all | all | 17/17 ok | **14/17 (82.3%)** | **429/441** | **97.3** | **1070/1082** | **98.9** | **12** | **0** | **649** | **10605.1** | **276,815,887** |

### Breakdown by stratum

| axis | stratum | boards | clean pass | missing | clean nets | clean conns | new DRC | vias | wire (mm) | expansions |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| origin | `real` | 8 | 6/8 | 0 | 233/239 (97.5%) | 670/676 (99.1%) | 0 | 163 | 3428.4 | 16,988,604 |
| origin | `synthetic` | 9 | 8/9 | 0 | 196/202 (97.0%) | 400/406 (98.5%) | 0 | 486 | 7176.7 | 259,827,283 |
| layer_count | `2L` | 8 | 6/8 | 0 | 158/165 (95.8%) | 348/355 (98.0%) | 0 | 309 | 3761.8 | 177,694,740 |
| layer_count | `4L` | 6 | 5/6 | 0 | 209/214 (97.7%) | 576/581 (99.1%) | 0 | 176 | 3992.5 | 49,285,732 |
| layer_count | `6L` | 3 | 3/3 | 0 | 62/62 (100.0%) | 146/146 (100.0%) | 0 | 164 | 2850.8 | 49,835,415 |
| density | `high` | 9 | 7/9 | 0 | 291/302 (96.4%) | 882/893 (98.8%) | 0 | 461 | 7268.6 | 208,100,417 |
| density | `low` | 4 | 4/4 | 0 | 53/53 (100.0%) | 64/64 (100.0%) | 0 | 40 | 1156.0 | 10,724,332 |
| density | `medium` | 4 | 3/4 | 0 | 85/86 (98.8%) | 124/125 (99.2%) | 0 | 148 | 2180.5 | 57,991,138 |
| pad_access | `dense-bga-like` | 4 | 3/4 | 0 | 135/141 (95.7%) | 234/240 (97.5%) | 0 | 261 | 2581.0 | 189,704,250 |
| pad_access | `fine-pitch-smd` | 6 | 5/6 | 0 | 213/218 (97.7%) | 591/596 (99.2%) | 0 | 351 | 5495.7 | 77,760,959 |
| pad_access | `standard-tht` | 7 | 6/7 | 0 | 81/82 (98.8%) | 245/246 (99.6%) | 0 | 37 | 2528.4 | 9,350,678 |

## Reproduction

```bash
python3 tools/heldout_corpus.py validate bench/corpus/heldout \
    --references krt_21=bench/corpus/krt --check-demos

python3 tools/heldout_corpus.py evaluate \
    --corpus bench/corpus/heldout \
    --router build/hyperroute \
    --out /tmp/heldout-out \
    --threads 4 \
    --route-timeout 600 \
    --router-commit 25380761 \
    --kicad-version 10.0.8 \
    --json bench/sweeps/2026-12-13_e4-heldout-corpus/scores.json
```
