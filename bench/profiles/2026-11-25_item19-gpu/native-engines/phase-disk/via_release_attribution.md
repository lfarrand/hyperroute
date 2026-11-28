# Backward via-mask release attribution on 29 boards

The release checks provide phase shares and negotiation iteration counts for all 29 boards. Thirteen boards performed zero second-chance searches. On the single HIP check of StickHub, 40 negotiation iterations used 75.35% of in-router time and second chance used 0.20%. On video, 15 iterations used 64.86% and second chance used 18.75%. These figures describe where the checked routes spent time. Estimating a release timing difference requires the interleaved control and candidate runs. [All 29 phase profiles](via_release_attribution.csv) · [StudyPC verification archive](studypc-via-lanes-checks.zip)

The CSV has one row per board and measure. It retains each named release phase, grouping the numbered negotiation passes. The check phase percentage divides by that board’s reported in-router seconds. Work columns give the searches, expansions and coarse expansions for that phase. Each row also carries the board’s iteration count, route-wide via checks and native HIP price batches and values consumed during verification. These board-level values repeat across rows. “Static build” measures router setup work. A recorded zero means the counter existed and measured zero. A blank means the source supplied no measurement for the cell.

Only video has a matched diagnostic capture of backward activity. Second chance made 459 block activation calls, including 456 nonempty builds, and 80 fine activation calls. The mask skipped 62,166,375 of 198,993,109 original second-chance cell visits. Negotiation had zero backward activations in that capture. The release reports contain no per-build visit counts or separate backward activation clocks. The diagnostic columns therefore remain blank for the other 28 boards. Multiplying phase seconds by video’s skip fraction would assign a cost per visit that the captures never measured. [Per-build evidence and six diagnostic clock bounds](via_mask_attribution.md) · [Activation counts](m4-activation-stages.zip)

## Reproduce the join

Run these from the directory containing this note. The first command reproduces the checked profile. The test reopens both suites of the published terminal-box archive and exercises all 348 rows, including synthetic overlap and unknown statuses. Its timing values serve solely as parser and arithmetic fixtures. The production join requires the pinned via-mask executable.

```sh
python3 -B via_release_attribution.py > via_release_attribution.csv
python3 -B -m unittest -v via_release_attribution_test
```

After item 1 has qualified its complete StudyPC journal, use its verified timing directory and the per-trial overlap assessment.

```sh
python3 -B via_release_attribution.py --timings /path/to/verified/timings \
  --audit /path/to/overlap.csv > via_release_attribution_ranges.csv
```

The timing directory contains the original `settings.json`, `runs.jsonl` and adjacent per-trial JSON reports. The overlap CSV columns are `journal_sha256,board,round,mode,status,evidence`. Each of the 348 keys needs one status (`clean`, `overlap` or `unknown`), a reference to the host observation or its coverage gap, and the SHA-256 of the complete unmodified journal bytes. The known ulx3s round-two CPU control carries `overlap`. Item 1 owns verification of each saved session, actual device log, image, input rules and import. The join checks executable and module identities, board and arm order, per-trial report identity, large pages, recorded scalar session and DSN digests, and the entire logical report against the verified check archive.

The resulting rows join the check profile to each same-engine control/candidate comparison. Minimum, median and maximum use the clean trials for each arm. Phase shares use each trial’s own whole-process time. Summing negotiation and second chance within the trial preserves their covariance. Paired savings are control seconds minus candidate seconds for the same board, engine and round. A pair requires both observations to be clean. Every range carries its sample count, including zero. Below three clean pairs the figures remain descriptive. With three clean pairs the relation records whether the observed arm ranges overlap, including when they touch.

The “whole outside endgame, second chance and cleanup” row subtracts those three named phases from the same trial’s process time. It shows how much of a paired whole-process change occurred elsewhere, including negotiation, process startup, other phases and unaccounted time. Within the three named phases the release clocks still include forward search and other work. Phase differences cannot isolate time saved by the mask.

## What remains for item 32

Once all 348 via-mask trials and their item 1 overlap assessments are available, generate the joined ranges and read each board’s CPU and HIP comparisons alongside its actual iterations, phase work and phase shares. Report the magnitude and range of the paired whole-process difference, the portion outside the three named phases, the video diagnostic context and variation the evidence cannot explain. Retain overlaps and coverage gaps in the timing record. The known ulx3s overlap leaves at most two clean CPU pairs from the original three rounds. An isolated three-pair CPU comparison for that board would require a clean replacement under the same interleaved protocol. The checked profile publishes no release speed verdict. [Generator](via_release_attribution.py) · [Offline tests](via_release_attribution_test.py)
