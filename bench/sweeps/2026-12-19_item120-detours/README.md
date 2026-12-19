# Item 120. Direct copper paths on 29 saved boards

This is an offline calibration. No board was routed for this record.

[spread.json](spread.json) gives the input file names and SHA-256 values for each board.
It gives the sample size, median, nearest-rank 95th percentile and maximum for each measure.
The pooled rows weight each measured connection equally. They do not weight each board equally.

| Copper | Pad pairs | Paths | Defined ratios | Ratio median | Ratio p95 | Ratio max | Via median | Via p95 | Via max | Flagged |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Designer | 7707 | 2743 | 2718 | 1.0675 | 2.6763 | 13.5976 | 0 | 2 | 7 | 191 |
| Saved HyperRoute control | 7707 | 6468 | 6442 | 0.8775 | 3.0798 | 123.1324 | 0 | 2 | 14 | 537 |

Round the two designer p95 values up to whole numbers. Flag a ratio above 3 or more
than 2 vias. These limits select paths for review. They are not design rules.

## Inputs and limits

- Designer input means the published copper as supplied. Use the KiCad 10.0.9 demos
  and the KRT files at `345e854065459c87177bf5655d20284677697cb6`. Use the wired
  `multichannel_mixer` as the designer copy for `multichannel_mixer-unrouted`.
- The saved HyperRoute boards are the control arm of the PR 112 experiment in
  `D:/hr-analysis/pr112-soft29-359b866`. All 29 routed board hashes match
  `manifest.sha256`. The archive receipt identifies `evidence.zip` by SHA-256
  `4939da4d0d68ea8aeef86ed8f05abe47397b2756b5c8c12279d81f5c5baf9ef2`.
- Follow direct contacts. Exclude zones. A path can cross a pad without adding track.
  Thus a ratio can be less than one. Exclude missing paths from length and via statistics.
  Exclude zero airlines from ratios only. Retain all measured zeros. Fifteen designer
  inputs and one control input have no defined ratios. Do not treat these as zero.
- Each copy uses its own pad positions. The two samples are not matched pairs.
  A tree edge can be open even if the router joined other pads on that net.
  These numbers give no completion, DRC, speed or retry result for the new code.

## Repeat the offline calculation on Windows

Run from the repository root with the extracted archive and the KiCad 10.0.9 demos.

```powershell
python bench/sweeps/2026-12-19_item120-detours/survey.py D:/hr-analysis/pr112-soft29-359b866 "C:/Program Files/KiCad/10.0/share/kicad/demos" spread.json
```

## Remaining check on the PC

Reserve the router slot. Confirm KiCad CLI and pcbnew 10.0.9. Use one release binary.
Run the following commands in order. Set `$router` to that binary and `$out` to a new
external output folder. Use ordinary pages. Record the machine and build settings.
Keep both sets of reports and the native DRC results.

```powershell
python tools/bench.py --router $router --demos --out "$out/demo-base" --json "$out/demo-base.json"
python tools/bench.py --router $router --demos --out "$out/demo-retry" --json "$out/demo-retry.json" -- --detour-retry
python tools/bench.py --router $router --boards bench/corpus/krt --out "$out/krt-base" --json "$out/krt-base.json"
python tools/bench.py --router $router --boards bench/corpus/krt --out "$out/krt-retry" --json "$out/krt-retry.json" -- --detour-retry
```

Compare the same pad pairs on each board. Check that the retry improves flagged paths.
Require zero lost connections and zero new KiCad violations on every board.
Check the session hashes at one and multiple threads before closing item 120.
