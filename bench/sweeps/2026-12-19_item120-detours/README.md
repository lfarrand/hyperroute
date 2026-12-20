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

## WSL verification on a synthetic 2-layer board (2026-12-20)

This check ran in native WSL Ubuntu `ext4` after merging `origin/main` (`e59f0390`).
It used `clang++-18` (18.1.3), Release mode, `-DKR_WERROR=ON -DKR_COVERAGE=ON`,
four build jobs, and KiCad `10.0.9` (`pcbnew` and `/usr/bin/kicad-cli`).
It built `origin/main` (`e59f0390`) in a separate folder for exact `.ses` comparison.

- Build and tests: `hyperroute` and `kr_tests` built with zero warnings.
  Catch2 `[detour]`, `[cli]`, `[item120]`, `[router]` and `[golden]` passed
  (`331` base cases plus `[cli][item120]`: `81` cases / `2,170` assertions in
  `[detour],[cli],[item120],[golden]`). Python checks (`test_briefs.py`,
  `test_dev_dashboard.py`, `test_tools.py`, `check_options.py`, `check_version.py --sources`)
  all passed.
- Changed-line coverage: `llvm-cov-18` measured `290/292` (`99.3%`) across
  `src/cli.cpp` (`44/44`, `100.0%`), `src/router.cpp` (`178/180`, `98.9%`) and
  `src/router_cleanup.cpp` (`68/68`, `100.0%`). Python `trace` measured `70/70`
  (`100.0%`) on `tools/compare_routes.py`.
- Synthetic 2-layer board (`SIG`, `REF1`, `REF2`, `20 mm x 16 mm`, `F.Cu` and `B.Cu`
  keepouts):
  - Default mode (`--threads 1` and `--threads 4`) produced the same `.ses` bytes as
    `origin/main` (`36cb45082e420d3582d1b56f86d76e758c62ddec1164ce80c98dc9255aebe059`).
    `SIG` routed `23.925483 mm` over a `6.000000 mm` airline (ratio `3.987581`,
    `2` vias, flagged). KiCad `10.0.9` `ImportSpecctraSES` and
    `kicad-cli pcb drc --severity-all` reported `0` violations and `0` open connections.
  - `--detour-retry` (`--threads 1` and `--threads 4`) produced identical `.ses` bytes
    (`ff30d585f10596b333c2790f52f62415ee35e79712e75d668472de5b35b35f91`) and identical
    `--report` detour metrics. `SIG` improved to `6.000000 mm` and `0` vias (ratio
    `1.000000`, not flagged). `REF1` and `REF2` did not change (`1.2 mm`, `0` vias).
    `copper_connected()`, `verify_routes()`, `tools/compare_routes.py --detours`, and
    KiCad `10.0.9` DRC confirmed `0` violations and `0` open connections.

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
