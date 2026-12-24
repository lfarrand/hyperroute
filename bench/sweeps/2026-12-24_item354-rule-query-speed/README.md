# Item 354. Time of the native rule queries before and after the index

On 24 December 2026, the index of item 354 made a job with `--pcb-in` 3.7 times faster on `tigard` and 2.1 times faster on `watchy`.
`splitflap_driver` with `--pcb-in` and the default route of five boards pass the limit for a slowdown.
All sessions and counts are the same before and after.

**This is a screen of 5 of the 29 boards.** The speedups are for the two boards in the table. They are not a verdict for the other boards.

The PC had an exclusive slot. [results.json](results.json) has each pair of times, the checksums and the limits.

## Result

The ratio is the time after the change divided by the time before it. The interval is a 95% interval of the median ratio. The times are the medians.

| Board | Mode | Before (s) | After (s) | Ratio [interval] | Pairs | Result | Run |
|---|---|---:|---:|---|---:|---|---|
| `tigard` | `--pcb-in` | 20.04 | 5.36 | 0.268 [0.262 to 0.271] | 9 | pass: faster | 1 |
| `watchy` | `--pcb-in` | 10.84 | 5.06 | 0.467 [0.464 to 0.470] | 9 | pass: faster | 1 |
| `splitflap_driver` | `--pcb-in` | 1.19 | 1.18 | 0.991 [0.981 to 1.004] | 18 | pass: not slower | 1 |
| `tigard` | default | 1.29 | 1.30 | 1.013 [0.990 to 1.026] | 18 | pass: not slower | 1 |
| `flat_hierarchy` | default | 1.44 | 1.43 | 0.994 [0.967 to 1.013] | 18 | pass: not slower | 1 |
| `splitflap_driver` | default | 1.19 | 1.20 | 1.006 [0.993 to 1.018] | 40 | pass: not slower | 2 |
| `watchy` | default | 0.70 | 0.69 | 1.003 [0.983 to 1.017] | 40 | pass: not slower | 2 |
| `rp2350_fpga_eensy_prePlane` | default | 12.90 | 13.04 | 1.010 [1.002 to 1.027] | 40 | pass: not slower | 2 |

- **Cost of `--pcb-in` in run 1.** On `tigard`, the job took 15.6 times the default time before the change and 4.1 times after it. On `watchy`, the values are 15.8 and 7.4. On `splitflap_driver`, they are 1.0 and 1.0.
- **`rp2350_fpga_eensy_prePlane`.** Its full interval is above 1.00. A slowdown of approximately 1% is thus possible on this board. The interval ends at 1.027, below the limit of 1.03.
- **Meaning of "not slower".** The interval ends at 1.03 or less. The test does not prove that the speed is equal. The time ranges of the default route overlap, so a difference is not resolved.

## Limits

These limits were written before the first run and did not change.

| Rule | Pass | Fail |
|---|---|---|
| not slower | The interval ends at 1.03 or less | The interval starts above 1.01 |
| faster | The full interval gives a speedup of 1.25 or more, and the time ranges do not overlap | The full interval is below 1.25 |

Each other result is "not resolved". A block is not valid if the times of one program have a spread above 25%.

## Two runs

**Run 1 (07:03 to 07:19 UTC) was not valid as a full test.** Five of its eight blocks passed, and no block failed. Three blocks of the default route gave no result:

| Board | Ratio [interval] | Pairs | Cause |
|---|---|---:|---|
| `splitflap_driver` | 1.014 [0.990 to 1.034] | 18 | The interval was too wide. |
| `watchy` | 1.002 [0.991 to 1.023] | 18 | One program had a spread of 48%. |
| `rp2350_fpga_eensy_prePlane` | 1.019 [0.976 to 1.096] | 9 | The interval was too wide. |

**Run 2 (08:40 to 09:01 UTC) passed.** It had only these three blocks. Before the run, it was fixed as the last one, and its result stands. The pairs of the two runs are not joined.

These rules changed after the result of run 1 was known:

- Each block had 40 pairs. The number came from a simulation with the variation of run 1.
- The script could measure a pair again if Windows programs used more than 6.0 CPUs during it. The times had no part in this decision. Run 2 rejected no pair, so this rule had no effect on the result.

The limit for Windows programs in a full round was 12.0 CPUs in the two runs. Before run 1, the project owner raised it from 2.0, because the usual Windows services alone used more. The largest use of a block in a round was 10.65 CPUs in run 1 and 3.59 CPUs in run 2.

## Work of the default route

The changed code runs only with rules from a board file. The programs were also compared with the instruction counter of the processor, without the kernel. This count did not decide the result.

With one thread, the new program executes 0.006% to 0.014% more instructions on the five boards, and the number of branches is the same to five decimal places.
With four threads, the count of `rp2350_fpga_eensy_prePlane` changes by up to 1.9% between two runs of one program, so it gives no evidence.
More work thus does not explain a slowdown of 1%. The count does not measure the position of the code in memory, the kernel or noise.

## Method

- **Programs:** `2ff82e90` (item 353, [PR #449](https://github.com/lfarrand/hyperroute/pull/449)) and `e358e91b` (item 354, [PR #456](https://github.com/lfarrand/hyperroute/pull/456)). Both are Release builds with Clang 18.1.3 and the same options. The change in the source is the same as in the merge commit `047e8ce5`.
- **Later change:** [PR #457](https://github.com/lfarrand/hyperroute/pull/457) corrected the cell of an obstacle with an extreme clearance. These programs do not have that correction, and it was not timed.
- **Runs:** 4 threads, ordinary pages, one router at a time. Each program had one warm-up run for each block. The order of the two programs changed from pair to pair.
- **Checks:** the power plan was High performance, with AC power and no sleep, before and after each run. No compiler and no other router ran.

Differences from the [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol):

- The programs are Linux programs in WSL2 on the PC. The result is for WSL2 only.
- The script used the run function of `tools/ab_bench.py`, not its command line, because it needed more than one pair in a round.
- There was no `video` calibration block. The interval and the spread limit did that work.
