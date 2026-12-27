# Item 224. Route identity on 21 consecutive pushes to `main`

**26 December 2026. The checks stay optional.** All seven jobs passed on each push.
The median time for the matrix was more than 900 seconds in both sets of 20 pushes.
The [job records](jobs.csv) give the results and the UTC times for all 147 jobs.

## The two sets of 20 pushes

| Pushes | Passes | Matrix (s) | Compare (s) | Through comparison (s) | Sum of six jobs (s) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 to 20 | 20 | 1013 | 28 | 1049 | 3806.5 |
| 2 to 21 | 20 | 1020 | 28.5 | 1054.5 | 3832.5 |

Each time in this table is a median. For each column, we put the 20 times in order.
The median is the mean of times 10 and 11.
Item 224 requires a median of less than 15 minutes (900 seconds).

- **Matrix** starts when the first of the six parallel `route-identity` jobs starts. It ends when the last job stops.
- **Compare** is the duration of `compare-routes`.
- **Through comparison** includes the matrix, the wait for `compare-routes` and the comparison itself.
- **Sum** includes the duration of each of the six jobs. Parallel jobs count time more than once in this column.

We use the elapsed time for the matrix and the duration of the comparison as separate checks.
The result is the same if the limit includes the wait and the comparison.
These times exclude the previous `kicad-roundtrip` job. They measure CI time only.

The median for each Windows job also exceeds 900 seconds.

| Pushes | Ubuntu 1 (s) | Ubuntu 2 (s) | Windows 1 (s) | Windows 2 (s) | macOS 1 (s) | macOS 2 (s) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 to 20 | 552 | 574 | 955.5 | 909.5 | 508 | 492 |
| 2 to 21 | 552 | 579.5 | 976 | 938.5 | 516 | 515 |

## Source and selection

The [workflow at activation](https://github.com/lfarrand/hyperroute/blob/107efbb9bebcaf6d54651d30525855e01b24b853/.github/workflows/ci.yml)
first ran the matrix on `main` at `107efbb9b`.
The [previous push](https://github.com/lfarrand/hyperroute/actions/runs/51174314786) had no matrix.
[Run 50555563374](https://github.com/lfarrand/hyperroute/actions/runs/50555563374) was for pull request 325.
It is outside the count.

We used the GitHub Actions API with `branch=main` and `event=push`.
From activation through `3fbd1cfd2`, all 21 push heads had one run of `.github/workflows/ci.yml` each.
We checked all attempts with `runs/{run_id}/jobs?filter=all`.
Each run had one attempt. No route job was missing. GitHub did not skip or cancel a route job.

GitHub gave push 18 the result `cancelled`.
Only [the fuzz job](https://github.com/lfarrand/hyperroute/actions/runs/51861775955/job/160338191972) stopped early.
All seven route jobs passed. Push 18 counts in both sets.
If all CI jobs must pass, the longest sequence is 17 pushes and the current sequence is 3.

## Results by push

The UTC column gives the day in December 2026 and the time when GitHub created the run.
The CI column gives the result of the full workflow.
Every job time in the table has the result `success`.
U, W and M identify `ubuntu-latest`, `windows-latest` and `macos-latest`.
The number after each letter is the hash salt. All durations are in seconds.

| Push | Run | UTC | Head | CI | U1 | U2 | W1 | W2 | M1 | M2 | Compare | Matrix | Through comparison | Sum |
| ---: | --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | [51197771449](https://github.com/lfarrand/hyperroute/actions/runs/51197771449) | 22 23:28 | `107efbb9b` | success | 583 | 532 | 946 | 613 | 407 | 355 | 23 | 948 | 978 | 3436 |
| 2 | [51224570216](https://github.com/lfarrand/hyperroute/actions/runs/51224570216) | 23 02:05 | `2008e9010` | success | 600 | 579 | 1009 | 630 | 381 | 510 | 28 | 1009 | 1045 | 3709 |
| 3 | [51231814058](https://github.com/lfarrand/hyperroute/actions/runs/51231814058) | 23 02:49 | `50cb49738` | success | 436 | 410 | 987 | 646 | 518 | 338 | 30 | 987 | 1024 | 3335 |
| 4 | [51243578187](https://github.com/lfarrand/hyperroute/actions/runs/51243578187) | 23 04:05 | `99e13dbdb` | success | 487 | 415 | 656 | 689 | 522 | 445 | 34 | 689 | 738 | 3214 |
| 5 | [51264189003](https://github.com/lfarrand/hyperroute/actions/runs/51264189003) | 23 06:16 | `30abf17ce` | success | 575 | 569 | 1007 | 931 | 444 | 413 | 24 | 1007 | 1038 | 3939 |
| 6 | [51300784926](https://github.com/lfarrand/hyperroute/actions/runs/51300784926) | 23 09:42 | `b8e9b19e5` | success | 444 | 590 | 656 | 1026 | 475 | 555 | 22 | 1026 | 1056 | 3746 |
| 7 | [51308260682](https://github.com/lfarrand/hyperroute/actions/runs/51308260682) | 23 10:21 | `dd72f691d` | success | 403 | 406 | 965 | 1092 | 445 | 319 | 35 | 1093 | 1152 | 3630 |
| 8 | [51370520069](https://github.com/lfarrand/hyperroute/actions/runs/51370520069) | 23 15:35 | `55e431881` | success | 502 | 604 | 1013 | 682 | 461 | 461 | 24 | 1014 | 1045 | 3723 |
| 9 | [51412751157](https://github.com/lfarrand/hyperroute/actions/runs/51412751157) | 23 18:57 | `8e971e1e7` | success | 493 | 497 | 792 | 798 | 514 | 398 | 33 | 798 | 853 | 3492 |
| 10 | [51440513426](https://github.com/lfarrand/hyperroute/actions/runs/51440513426) | 23 21:19 | `dcdaee337` | success | 586 | 588 | 811 | 946 | 429 | 474 | 23 | 948 | 979 | 3834 |
| 11 | [51498127333](https://github.com/lfarrand/hyperroute/actions/runs/51498127333) | 24 03:11 | `ca6278a21` | success | 529 | 465 | 852 | 1056 | 409 | 520 | 32 | 1057 | 1097 | 3831 |
| 12 | [51538739608](https://github.com/lfarrand/hyperroute/actions/runs/51538739608) | 24 07:45 | `8014f3786` | success | 597 | 477 | 1059 | 1008 | 526 | 460 | 29 | 1059 | 1096 | 4127 |
| 13 | [51572284290](https://github.com/lfarrand/hyperroute/actions/runs/51572284290) | 24 11:08 | `be97fdadd` | success | 640 | 580 | 688 | 852 | 502 | 520 | 21 | 852 | 879 | 3782 |
| 14 | [51586056408](https://github.com/lfarrand/hyperroute/actions/runs/51586056408) | 24 12:34 | `c1cbf41b0` | success | 479 | 456 | 873 | 823 | 403 | 623 | 23 | 873 | 903 | 3657 |
| 15 | [51768074820](https://github.com/lfarrand/hyperroute/actions/runs/51768074820) | 25 10:08 | `3d8fec021` | success | 529 | 670 | 1093 | 735 | 548 | 449 | 42 | 1093 | 1143 | 4024 |
| 16 | [51809215295](https://github.com/lfarrand/hyperroute/actions/runs/51809215295) | 25 15:45 | `6bd19235e` | success | 510 | 461 | 911 | 1148 | 536 | 590 | 22 | 1148 | 1176 | 4156 |
| 17 | [51834227712](https://github.com/lfarrand/hyperroute/actions/runs/51834227712) | 25 19:09 | `dcdda265e` | success | 699 | 764 | 1016 | 981 | 704 | 570 | 28 | 1269 | 1396 | 4734 |
| 18 | [51861775955](https://github.com/lfarrand/hyperroute/actions/runs/51861775955) | 25 23:06 | `6d53097ab` | cancelled | 749 | 811 | 897 | 1012 | 612 | 678 | 33 | 1012 | 1053 | 4759 |
| 19 | [51922889285](https://github.com/lfarrand/hyperroute/actions/runs/51922889285) | 26 08:38 | `b99eefc90` | success | 906 | 663 | 1341 | 888 | 617 | 663 | 29 | 1342 | 1610 | 5078 |
| 20 | [51948907868](https://github.com/lfarrand/hyperroute/actions/runs/51948907868) | 26 12:38 | `7684f177a` | success | 738 | 591 | 1093 | 1060 | 538 | 652 | 27 | 1093 | 1127 | 4672 |
| 21 | [51966323254](https://github.com/lfarrand/hyperroute/actions/runs/51966323254) | 26 15:12 | `3fbd1cfd2` | success | 870 | 859 | 1463 | 1240 | 518 | 605 | 43 | 1463 | 1514 | 5555 |
