# Historical reverse-only paths

The [case ledger](historical-cases.tsv) identifies all 35 default-settings explanations in the
[22 November archive](../2026-11-22_completeness-gaps/README.md). Video has 29, including 22
at tight-pitch pads. Coldfire has six, all at tight-pitch U102 pads. A row is keyed by board,
net and pad. Its cause and evidence fields follow the `reverse-only`, `shown` classification
in [item 38](https://github.com/lfarrand/hyperroute/pull/101). The current-main recount belongs
to that PR. These 35 rows describe router revision `a29d38c`.

## What the archive shows

The raw inputs were committed by [PR #76](https://github.com/lfarrand/hyperroute/pull/76) in
`acb4abe63357d3ac8410501b17a7cde41c27b3f5`. For each board, join
`runs/default_<board>.route.json` to `causes/<board>.causes.json` on net and pad.
The selection is zero `conflict_cells` and positive `reverse_cells`. The pad coordinates are
in the router's DSN coordinate system. In this class the router leaves the diagnostic position
at the pad centre. Pitch and gap come from the archived classifier's pad geometry. Its
tight-pitch label is an inference about fit. A blocker triple gives its net name, the forward
count and its reverse count. The reverse count measures grid vertices, not physical overlaps.

All 35 rows have a path length and via count. None records the path's ordered vertices, layer
changes, via sites or local widths. The 42 files in the PR #76 sweep contain no SES, DSN,
native board or per-trial DRC report. The router's historical
[explanation code](https://github.com/lfarrand/hyperroute/blob/a29d38c58318d6814f2a03d45ea0eb0301c253a4/src/router.cpp#L463-L470)
discards the searched path after computing its summary. The archived zero-error KiCad scores
apply only to the accepted baseline copper. A later item 24 routed session also contains
accepted copper. It cannot supply the missing trial geometry.

## Native replay

The [isolated hosted run](https://github.com/lfarrand/hyperroute/actions/runs/45242528651)
rebuilds the recorded revision against KiCad 10.0.8 and its matching demo package. Its
[workflow](https://github.com/lfarrand/hyperroute/blob/8f310d3/.github/workflows/item40-historical-evidence.yml)
runs the default diagnostic independently for each board. The [historical instrumentation](capture.patch)
retains the candidate found by the original search. It uses the historical wire emitter,
including layer transitions and neck widths, and writes each candidate into its own copy of the
final session. The ordinary session is the control. There are no changes to production code.

[The judge](judge.py) checks the complete archived unrouted details, grid, counts, searches
and expansions before admitting a replay. It imports the control and each trial separately.
Every import receives the matching project's `.kicad_pro` and its `.kicad_dru` if present.
It checks their digests, baseline copper, baseline opens and zero baseline errors.
KiCad's native error-level DRC measures the increase in violations. The open count is recorded
separately, because a clearance-clean path may miss the tree after final smoothing. A drop in
board-wide opens measures connectivity across the board. It does not identify every pad in a
changed connected component. The association to the original geometry is **ambiguous** for
every row: multiple geometries can share the archived summaries. Each native verdict applies
to the exact saved reconstruction identified by its session digest.

The hosted job archives the router-created sessions, raw native reports and file hashes. Demo
boards and project files come from the pinned KiCad package. No KRT corpus file is needed.
While native reports are pending, both clean and refused counts are unknown. Item 40 remains open.

## Independent checks

From the repository root, the archive and session-restoration tests run without KiCad.

```sh
python3 tests/python/test_reverse_path_evidence.py -v
```

For a completed hosted board artifact, extract its inner `.tar.xz`. Its `evidence/` directory
contains the baseline SES, the saved trial additions in `judgments.json`, and the raw reports.
First run the [artifact audit](audit.py) against the extracted top-level directory. A partial
artifact is diagnostic only. The audit requires the original-size set of distinct cases, files
and pad identities, checks every restored SES against its independently staged copy, and
parses the copper by net. For each addition it checks the via count and the wire length
within the quantization error of the historical SES and the report. Each verdict records
the digests of its raw native report, session and both control files.

```sh
python3 bench/sweeps/2026-11-23_item40-reverse-paths/audit.py video /path/to/extracted /tmp/video-verdicts.json
```

The additions restore the complete adjudicated trial byte for byte. To repeat a single
judgment, use KiCad 10.0.8, its matching demo package and a new output directory. The
following command imports saved copper and runs DRC without starting the router.

```sh
PYTHONPATH="$PWD/tools" /usr/bin/python3 bench/sweeps/2026-11-23_item40-reverse-paths/recheck.py \
  /usr/share/kicad/demos/video/video.kicad_pcb /path/to/evidence /tmp/check-video-u23-3 \
  --net '+5V' --pad U23-3
```
