# Historical reverse-only paths

The [case ledger](historical-cases.tsv) identifies all 35 default-settings explanations in the
[22 November archive](../2026-11-22_completeness-gaps/README.md). Video has 29, including 22
at tight-pitch pads. Coldfire has six, all at tight-pitch U102 pads. A row is keyed by board,
net and pad. Its cause and evidence fields follow the `reverse-only`, `shown` classification
in [item 38](https://github.com/lfarrand/hyperroute/pull/101). The current-main recount belongs
to that PR. These 35 historical rows describe router revision `a29d38c`.

On 23 November the eight fresh gap reports in [PC record 0007](https://github.com/lfarrand/hyperroute/tree/5e30a6723f2dbe4a10403704068e4a89b1e05bb7/bench/sweeps/2026-11-23_item38-gap-report)
(executable built from `9557422`, router sources equivalent to `5e8046b`)
identified the same 29 video and six coldfire pads, and zero reverse-only pads on the other
six demos. Joining by board, net and pad matched all 35 positions, lengths, via counts,
forward/reverse counts and blocker lists. Each also matched a KiCad open edge in the fresh
classification. This compares diagnostic records across revisions. It cannot establish the
original search geometry. The eight gap files used in this comparison matched the eight in
the published capture archive (SHA-256 `98372175585b7c57e7e61ecb55ec68e8d13aa9eb4df7381058f0c551ab31d046`).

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

The [raw search capture](https://github.com/lfarrand/hyperroute/actions/runs/45249188364)
rebuilds the recorded revision against KiCad 10.0.8 and its matching demo package. Its
[workflow](https://github.com/lfarrand/hyperroute/blob/a88de9a277d85f70eb09094020da0846fa2677ef/.github/workflows/item40-historical-evidence.yml)
runs the default diagnostic independently for each board. The [historical instrumentation](capture.patch)
retains the ordered grid nodes and pad/tree terminal membership directly from the original search.
Each node records grid position, layer, quantized SES coordinates, outgoing width, and junction
status. Each case also records its layer names and via stack. It uses the historical wire emitter,
including layer transitions and neck widths, and writes each candidate into its own copy of the
final session. The ordinary session is the control. The capture worker predates the per-layer
via fix. Its verdicts are excluded.

The [completed verification-only run](https://github.com/lfarrand/hyperroute/actions/runs/45264714645)
at verifier revision `df41e77` (`evidence/item40-native-recheck`, jobs
`138008459205` coldfire, `138008459828` video, `138040785130` `all-35`) authenticated the
capture commit and GitHub artifact digests from `45249188364`, passed the live KiCad 10.0.8
four-layer via regression (`KR_REQUIRE_LIVE=1`), reused the immutable ordered search records,
routed DSNs and per-trial sessions without invoking a router, re-exported and checked the
installed demos, verified byte-identical canonical native `.kicad_pcb` hashes across all 70
control/candidate re-imports, and passed all three jobs. Its authenticated GitHub archives are
preserved byte-for-byte in [verified-capture](verified-capture/sources.json)
([coldfire](verified-capture/board-kit-dev-coldfire-xilinx_5213.zip),
[video](verified-capture/board-video.zip), [all-35 archive](verified-capture/all-35.zip), and
[audited aggregate](verified-capture/all-35.json)).

### Verification failure analysis (`45268188457`) and instrumentation repair

A subsequent verification push at `458ff87` ([run 45268188457](https://github.com/lfarrand/hyperroute/actions/runs/45268188457))
failed in **Step 6 (`Exercise the paired native via regression`)** on both
`board (video)` (job `138020605296`) and `board (kit-dev-coldfire-xilinx_5213)` (job `138020605619`)
before Step 7 (`Verify original inputs and rejudge the saved search sessions`) or `all-35`
(job `138064785202`) ran. Its failure diagnostics artifacts (`diagnostics-video` `14867552454`,
`diagnostics-kit-dev-coldfire-xilinx_5213` `14869681263`) contain only an empty directory.
Separating the failure modes shows:

1. **Execution failure (`45268188457`):** commit `458ff87` ported `audit.py` and `recheck.py` from
   PR commit `5784208` (renaming `violation_items` to `drc_findings` and requiring
   `coordinate_units == "mm"`) without updating `tests/python/test_reverse_path_evidence.py`,
   producing `AttributeError: module 'recheck' has no attribute 'violation_items'` and
   `ValueError: independent native rechecks failed: {'trial-1': 'unexpected native DRC coordinate units'}`.
2. **Legitimate physical difference (none):** across all 70 primary/independent native DRC pairs
   (35 controls and 35 candidates) in completed run `45264714645`, every canonical native
   `.kicad_pcb` SHA-256 matches byte-for-byte (`b2e5219f009bb1df...` on all six coldfire controls,
   `d32b950a815dbdb3...` on all 29 video controls, 35/35 distinct candidate hashes), every
   `coordinate_units` is `"mm"`, every violation entry matches identically (`0/70` mismatches),
   every open-connection count matches (`0/70` mismatches), and every `Pad` / `PTH pad` endpoint
   matches identically (`0/70` mismatches).
3. **Over-strict policy rejection (`5784208`'s `drc_findings`):** even on byte-identical
   `.kicad_pcb` files, KiCad 10.0.8's `kicad-cli pcb drc` chooses different `Track` or `Via`
   representatives on the same routed copper island across runs when reporting a `Pad`–`Track`/`Via`
   `unconnected_items` ratline (affecting 4/6 coldfire controls and 4/6 candidates, 9 entries;
   29/29 video controls and 28/29 candidates, 221 entries). Representative examples from
   `45264714645`: on identical coldfire `control.kicad_pcb` (`b2e5219f...`), `Pad 29 [/UTXD2]`
   paired with `Track [/UTXD2] on B.Cu, length 3.5560 mm` (`128.8627, 97.4513`) in primary DRC
   and `Track [/UTXD2] on B.Cu, length 4.9092 mm` (`125.3913, 93.98`) in independent DRC; on
   identical video `control.kicad_pcb` (`d32b950a...`), `Pad 20 [+5V]` paired with
   `Track [+5V] on B.Cu` (`147.5921, 111.5786`) in primary DRC, `Track [+5V] on top_copper`
   (`147.6829, 111.6693`) in `trial-1` control DRC, and `Via [+5V] on top_copper - B.Cu`
   (`147.5921, 111.5786`) in `trial-2` control DRC. All 230/230 differing entries (9/9 coldfire,
   221/221 video) resolve to the exact same connected SES copper island on the same net.

`recheck.py` and `audit.py` now construct deterministic connected copper islands from each
verified session (`copper_islands`) and resolve only `Track` and `Via` endpoints inside
`unconnected_items` to their unique verified island anchor while still validating UUID syntax,
exact item keys, exact `Pad` endpoints, `coordinate_units == "mm"`, multiplicity, and verbatim
`violations`. Running the repaired `aggregate.py` against the authenticated `45264714645` board
archives passes all 35 cases (all 6,618 open entries and all 70 violation sets) and reproduces
`verified-capture/all-35.json` identically.

### Admitted 35-case native classification (diagnostic-matched reconstructions)

Original historical path vertices remain unavailable (`ambiguous: original vertices unavailable`);
each verdict below applies to the exact diagnostic-matched reconstruction identified by its
session SHA-256 in [verified-capture/all-35.json](verified-capture/all-35.json):

| Board | Cases | Native clean | Native refused | Tight-pitch (clean / refused) | Non-tight-pitch (clean / refused) | Refused DRC error totals |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| `video` | 29 | 7 | 22 | 22 (5 / 17) | 7 (2 / 5) | 42 `clearance`, 38 `shorting_items`, 4 `tracks_crossing` |
| `kit-dev-coldfire-xilinx_5213` | 6 | 1 | 5 | 6 (1 / 5) | 0 (0 / 0) | 5 `clearance`, 4 `shorting_items` |
| **Total** | **35** | **8** | **27** | **28 (6 / 22)** | **7 (2 / 5)** | **47 `clearance`, 42 `shorting_items`, 4 `tracks_crossing`** |

- **Native clean reconstructions (8):** on `video`, `+5V` `U23-3`, `/buspci.sch/P_SERR#` `U11-26`,
  `/TVB2` `U9-63`, `/TVB1` `U9-62`, `/TVG4` `U10-70`, `/BE-3` `U23-35`, and `/ADR6` `U23-39`
  (each 0 DRC errors, opens 111 to 110); on `kit-dev-coldfire-xilinx_5213`, `/UTXD2` `U102-29`
  (0 DRC errors, opens 18 to 17).
- **Native refused reconstructions (27):** on `video`, 22 cases (5 `clearance`-only, 6
  `shorting_items`-only, 9 `clearance` + `shorting_items`, 1 `shorting_items` + `tracks_crossing`,
  1 all three; opens 111 to 110 on 21 cases and 111 to 109 on `/TVB3` `U22-95`); on
  `kit-dev-coldfire-xilinx_5213`, 5 cases (1 `clearance`-only on `/AN4` `U102-54`, 4 `clearance` +
  `shorting_items`; opens 18 to 17 on all 5).
- Item 40 remains **open**: these results show that 27 of the 35 reverse-only reconstructions
  represent real KiCad DRC violations while 8 are clean, guiding the conflict-test fix and routing
  gates that remain to be built and measured.

The raw capture completed both searches and primary DRC passes. Its re-import step failed on
coldfire's first candidate (score mismatch) and video's third candidate (violation-item mismatch).
Both failed jobs uploaded complete raw search inputs. The [artifact manifest](raw-capture/sources.json)
identifies the byte-for-byte GitHub archives for [coldfire](raw-capture/kit-dev-coldfire-xilinx_5213.zip)
and [video](raw-capture/video.zip). Each includes the demo package copyright notice.
The old primary DRC counts are diagnostic only.

KiCad assigns new UUIDs to tracks and vias during each session import. The two independent saved
control files for each demo have different bytes; sorting their native route records and assigning
IDs derived from their unchanged contents makes the corresponding boards byte-identical.
[Native ID normalization](native_ids.py) operates only on disposable imported boards. It
rejects referenced route IDs and collisions, preserves duplicate geometry, and leaves the
immutable SES, DSN, static native records and project rules untouched. The judge and recheck
must now obtain the same complete native file hash before comparing native errors. Physical
item UUIDs and positions must agree on every violation; the description of a two-net short can
name the same two nets in either order. Every unconnected entry must also match in millimetre
units and multiplicity, with exact `Pad` endpoints and verified connected SES copper-island
anchors for `Track` and `Via` endpoints. All cases share one verified control hash.
A failed native command is recorded per case and the remaining cases still run.

[The judge](judge.py) checks the complete archived unrouted details, grid, counts, searches
and expansions before admitting a replay. It imports the control and each trial separately.
Every import receives the matching project's `.kicad_pro` and its `.kicad_dru` if present.
It checks their digests against the independently staged pre-route input manifest. It also checks
baseline copper, baseline opens and zero baseline errors. For each trial it compares the physical
KiCad copper across **all nets** against control plus the saved search geometry, in integer
nanometres. Copper on an unrelated or unnamed net must also match. The rest of the native
board, including footprint pads, zones and keepouts, is checked separately.
It checks segment ends, layer and width, and each via position, layer span, diameter and drill.
Collinear split segments compare as the same physical interval. Each via contributes its
centered circular land on **every spanned copper layer**, its drill size and start/end layers.
The native checker rejects unsupported hole shapes, extra drills, conditional annuli, offsets
and post-machining. The four-layer native regression checks an ordinary through-via and a
B.Cu-only diameter change that removes the sole native clearance error. The judge binds the session,
search trace, control and raw DRC report digests when it records a verdict.
KiCad's native error-level DRC measures the increase in violations. The open count is recorded
separately, because a clearance-clean path may miss the tree after final smoothing. A drop in
board-wide opens measures connectivity across the board. It does not identify every pad in a
changed connected component. The association to the original geometry is **ambiguous** for
every row: multiple geometries can share the archived summaries. Each native verdict applies
to the exact saved reconstruction identified by its session digest.

The first two jobs were cancelled while queued. Review reproduced partial and displaced imports,
loss of another net’s copper and coordinated changes to evidence. The final workflow independently
exports each pinned demo again and re-imports every control and candidate before publishing
verdicts. It checks the physical board and the native violation items on each re-import.
[First review](https://github.com/lfarrand/hyperroute/pull/105#pullrequestreview-6027802983),
[second review](https://github.com/lfarrand/hyperroute/pull/105#pullrequestreview-6028025503), and
[per-layer via and DSN receipt reproduction](https://github.com/lfarrand/hyperroute/pull/105#pullrequestreview-6028223250).

The hosted job archives the actual routed DSN, an independent native export, router-created
sessions, raw native reports from both passes, case receipts, and file hashes. Each receipt preserves
the exact export header and raw digest. The explicitly named owner of the staged fresh DSN
must match its full file digest, and the other case exports are reconstructed from their own
headers and the verified common body. A DSN export
contains its output path in the first `(pcb ...` line. The comparison validates that line and
its board filename, then requires every subsequent byte to match. Demo
boards and project files come from the pinned KiCad package. No KRT corpus file is needed.
The completed `45264714645` handoffs and `all-35.json` (8 clean, 27 refused) are archived in
[verified-capture](verified-capture/sources.json) and re-audited by `test_reverse_path_evidence.py`.
Item 40 remains open until its conflict-test fix and routing gates are built and measured.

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
the digests of its raw native report, session, control files and independent re-import receipt. The
audit rejects missing re-imports, changed off-net copper, and changed native violation items even
when the first report’s digest and counts were updated together.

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

## Board and population admission

A board audit can admit all 29 video trials or all six coldfire trials. Its output alone describes
only that board. The [population audit](aggregate.py) reopens both complete handoffs, rechecks
their native receipts, and requires the exact 35 board/net/pad keys from the historical ledger
before it writes any combined clean/refused count. Point it at a directory containing the two
extracted board directories, named `video` and `kit-dev-coldfire-xilinx_5213`.

```sh
python3 bench/sweeps/2026-11-23_item40-reverse-paths/aggregate.py /path/to/both-boards /tmp/all-35.json
```
