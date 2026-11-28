# Can earlier negotiation batches hide the selected search time?

One worker executing the selected suffixes at their recorded scalar speed misses the negotiation target on all six StudyPC trials, even with fourteen batches of perfect lookahead. The lower bound is 54.556–58.569 s against phase targets of 36.796–39.622 s. With four workers and two batches of lookahead, the bound leaves 4.205–4.510 s exposed beyond the master thread’s other negotiation work. At four batches it leaves 0.070–0.128 s. Those smaller figures show where to test a scheduling policy. They require valid inputs at early issue and impose no cost for preparing them. [All 432 comparisons](seed_negotiation_deadlines.csv)

## What one worker and additional workers can cover

Each cell gives the range of exposed negotiation seconds across the six trials. Workers execute at the original scalar speed. The master still pays every scalar prefix, all unselected windows and other phase work. A distance of zero lets workers start at the beginning of the current batch. A distance of two also permits issue from the start of the second preceding batch in the same pass.

| Workers beside master | Current batch | One earlier | Two earlier | Four earlier | Eight earlier | Fourteen earlier |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 35.160–37.563 | 34.844–37.224 | 34.777–37.149 | 34.712–37.080 | 34.686–37.037 | 34.658–36.982 |
| 2 | 31.906–34.116 | 12.374–13.187 | 9.531–10.129 | 8.602–9.190 | 8.448–9.023 | 8.436–9.006 |
| 4 | 31.863–34.074 | 11.756–12.533 | 4.205–4.510 | 0.070–0.128 | 0 | 0 |
| 7 | 31.863–34.074 | 11.756–12.533 | 4.205–4.510 | 0.044–0.099 | 0 | 0 |

At scalar speed no worker count in the table can halve negotiation with current-batch issue. Two workers at distance one cross that phase threshold in the optimistic model. Even at distance fourteen, two workers miss the whole-process target on every trial when all other selected suffixes are free. Four workers at distance two are the smallest tested crew and earliest tested issue to survive that whole-process screen at scalar speed. If one worker instead executes each suffix three times faster, its exposed time at distances zero, two and fourteen is 1.305–1.553 s, 0.362–0.622 s and 0.087–0.225 s respectively. All six then survive the negotiation and free-other-suffix whole-process screens. Identifying a real worker able to supply that rate within its deadline remains necessary. [Calculation](seed_negotiation_deadlines.py)

## What still has to happen outside negotiation

These figures grant complete concealment of negotiation suffixes and a separate 2× improvement to block-grid work. The second whole-process column charges every selected suffix outside negotiation at one third of its measured exclusive time. The final column gives the amount by which second chance alone misses its own half-phase target at that speed.

| StudyPC reference | Negotiation target (s) | Master negotiation work (s) | Whole, other suffixes free (s) | Whole, other suffixes at 3× (s) | Second-chance shortfall at 3× (s) |
|---|---:|---:|---:|---:|---:|
| HIP 1 | 39.414 | 21.788 | 37.474 | 43.896 | 0.110 |
| CPU 1 | 39.164 | 21.383 | 36.590 | 43.125 | 0.073 |
| CPU 2 | 39.622 | 21.587 | 36.822 | 43.298 | 0.120 |
| HIP 2 | 37.779 | 20.694 | 35.133 | 41.321 | 0.110 |
| HIP 3 | 37.211 | 20.339 | 34.562 | 40.628 | 0.103 |
| CPU 3 | 36.796 | 19.898 | 34.801 | 41.327 | 0.018 |

The whole limit is 41.997 s. Earlier negotiation issue alone leaves deficits of 1.899, 1.128 and 1.301 s in HIP 1, CPU 1 and CPU 2 when the other suffixes run at 3×. The other three whole-process rows leave 0.670–1.369 s for exposed negotiation, integration and all model error. All six still require additional second-chance savings. [Original allowances and measured suffix clocks](seed_deep_transfer.csv)

## Calculation and verification

The archived batch trace supplies only membership, net order and pass boundaries. All 19,225 negotiation windows occur in the 2,619 recorded batches. The reader reconciles phase, net, ordinal and pop count with the scalar oracle, then checks each of the 6,276 selected exclusive suffix costs against all six StudyPC clocks. CPU and HIP identify the reference route supplying the time. No new hardware trial contributed seconds to this table. [Batch topology](../indexed-search/video-batches.md) · [Clock verification](seed_clock_coverage.py) · [Four-mode selector](seed_deep_selection.md)

Let batch index `j` start at zero in each pass. With horizon `H`, its earliest issue time is the ordered finish of batch `j−H−1`, or pass start if that batch does not exist. The finish of `j` must allow (1) the previous finish plus this batch’s master service, (2) time since issue for the longest sequential chain of selected suffixes of one net in this batch, and (3) enough worker time for the service of every consecutive group of batches ending at `j`, starting when its first member becomes eligible. The reader takes the maximum of these three lower bounds. A prefix sum and running maximum account for all consecutive groups in linear time. Each new pass resets the horizon. Its final lower bound must also cover all measured nonselected pass wall time, which gives unlocated overhead the best possible overlap within that pass.

The calculation grants the workers their exact future inputs and selection decisions, including the checkpoint produced by the master’s first 8,192 expansions. It charges zero worker prefix reconstruction, contention, preparation, validation, invalidated work or handback. A zero in the table means the necessary timing constraints permit the work to be hidden. Establishing that a worker can finish at demand requires the issue, input revision, publication and ordered acceptance of each actual unit. The separate second-chance producer uses net/pass units and a different issue distance. [Archived second-chance deadlines](seed_deep_lookahead.md)

Run `python3 -B -m unittest -v seed_negotiation_deadlines_test` in this directory. It compares the linear recurrence with independent interval enumeration on 6,144 combinations, checks pass resets and serial net chains, and reconstructs the filed CSV byte for byte. Run `python3 -B seed_negotiation_deadlines.py` to write the table to standard output. [Tests](seed_negotiation_deadlines_test.py)
