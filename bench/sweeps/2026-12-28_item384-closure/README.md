# Item 384. Board readers and DSN export

Work started on 28 December 2026. The checks continued on 29 December.
The base was `0f631677a`. The change was `627728d52`.
The Linux host `ub-1` was in use. KiCad CLI and pcbnew used version 10.0.9.
This is a check of geometry, connectivity and DRC. It makes no speed claim.

## Seven faults

The [live test](../../../tests/python/test_kicad_roundtrip.py) uses one board for
each case below. It runs each board through the native CLI, the Python DSN
export without SWIG and the KiCad DSN export with SWIG. KiCad checked all
51 outputs. The two exports agreed in all 17 comparisons with
`tools/dsn_compare.py`. This comparison uses geometry and rules. The two
exporters can spell a name differently.

All 16 positive cases had zero errors and zero opens on each path.
The last case is a negative control. It had zero errors and one open on each path.

| Fault | Check and result |
| --- | --- |
| Open outline | A gap of 10,000 nm closed on all paths. At 10,001 nm the native CLI stops and gives the position of the break. This preserves the native requirement for a closed board. The DSN readers warn and retain the cutout inside an open outer edge. |
| Class members | A version 2 member list gave SIG a width of 400 µm and a clearance of 350 µm despite a conflicting pattern. The native test also checks a direct assignment. |
| Trapezoid | The wide end stayed on the correct side at 0, 90, 180 and 270 degrees on F.Cu and B.Cu. |
| Custom pad | The pad had a filled polygon with a stroke of 0 or 0.3 mm. The bounding boxes agreed in both cases. |
| Missing reference | Two empty references and two equal references retained all four terminals. KiCad connected all three links. The native reader uses pad indices. The SWIG exporter restores the original names after export. |
| Openings and holes | A 0.2 mm track passed through a 0.8 mm gap between bare holes. It passed between plated pads with a gap of 0.55 mm and mask expansion of 0.2 mm when the project ignored bridges. |
| Track arc | The locked semicircle stayed in place. The track on the other net went around it. The two exporters and native input use chords. A KiCad DSN alone has no arc data. |

For the negative control the project treats a mask bridge as an error.
At the base commit the native path routed the track and KiCad found **two mask
bridges**. With the change, no path puts a track through that gap.

The native reader now uses the mask openings of graphics even without
temporary zones. It applies the board expansion to a graphic that has no
local margin. It keeps the exemption for the only exposed net, observes
footprint permission and project severity, and checks pad openings and
untented vias. The size of a bare hole still sets the track limit.
The rotated B.Mask line test checks a 50 µm expansion. KiCad found a
bridge at 25 µm and none at 75 µm from the line end.

The input records, arc chords, trapezoid corners, custom pad strokes and
project member lists already existed at the base. Both Python exporters
already applied the mask and hole corrections. No exporter change was needed.

## External examples

The [source record](../2026-12-23_item133-external-suites/README.md) lists
the public suites. The exact revisions are in [results.json](results.json).
No external board is included here.

For all 22 old projects the two DSN class tables agreed on width and
clearance for 2,639 nets. Two projects use different overbar notation.
The comparison normalized that notation and checked for duplicate names.
The native model also resolved the same dimensions for all 2,639 names
when given each project's settings. This check isolates the net rules.
A full import of the SWIG DSN for `duckyb__eternal-keypad__eternal-keypad`
stopped at an ambiguous custom pad, `ProMicro1-22`. Its class table was
checked directly. This result does not certify that pad.

Both DSN readers put all 428 pads of WibblyGhost and all 90 pads of
Little Big Scroll on the board. The native reader stopped at the open
edges near (17.8, 23.375) mm and (80.65, 47.7804) mm respectively.
The DSN route command refused WibblyGhost because it cannot enforce the
conditional track widths, spacing and hole clearances. The check of the
original fault used the pad positions in both exports. No rule was removed
to obtain a route.

The table gives the round-trip score as connections made over connections
required. It excludes connections already made by the input copper.
The first run kept the pours, as in item 133. A second run removed them.
The new errors are differences against each input by KiCad item identity.
The two runs use different copper and can have different totals.
The JSON gives the count method and the router's own counts separately.

| Board | Pours kept | New errors | Pours removed | New errors |
| --- | ---: | --- | ---: | --- |
| D3 0077 | 19/19 | 0 | 19/19 | 0 |
| D3 0078 | 15/15 | 0 | 15/15 | 0 |
| D3 0093 | 21/21 | 0 | 21/21 | 0 |
| TelemetryGroundstationMB | 196/222 | 17 starved thermal | 340/348 | 0 |
| Little Big Scroll | 24/30 | 7 copper edge clearance, 8 starved thermal | 58/58 | 17 copper edge clearance |
| Piantor | 40/48 | 5 starved thermal | 91/99 | 0 |
| Piantor eaa4ba | 47/48 | 4 starved thermal | 93/99 | 0 |
| Corax | 305/311 | 2 starved thermal | 312/312 | 0 |
| Corax 5db1e9 | 296/302 | 0 | 303/303 | 0 |
| Mantis | 294/294 | 0 | 304/304 | 0 |
| Ghoul | 304/377 | 48 starved thermal | 525/531 | 0 |

The new errors on these public boards are at thermal reliefs or the
broken board edge. No new short circuit, track-to-pad clearance error,
hole clearance error or solder mask bridge remained. This does not make
every public board ready for manufacture.

D3 0077 had 23 of 23 connections in the router report and 19 of 19 in
the round-trip score. On Piantor without pours the router made 131 of
139 connections. The earlier 139 of 139 run without SWIG had 45 clearance
errors in the PWR class. With the correct class, KiCad found no error
and eight opens. A diagnostic copy without the 268 unnamed hole circles
kept all 134 physical pad records. It gave the same session bytes and the
same eight opens. The circles did not cause the missing connections.
The diagnostic did not change the exporter or the benchmark inputs.

## Benchmarks

The default SWIG export and the default route ran twice on each of the
eight demos and 21 KRT boards. Each run used the same relative output name,
project flags and suite settings. All 29 DSNs and 29 sessions matched byte
for byte. Routed counts, expansion counts and KiCad scores matched. No board
had a new KiCad violation on either run. A separate pair of SWIG-free exports
gave equal SHA-256 values on all 29 boards. Session comparisons use the
default SWIG path.

On `ulx3s`, the raw native model and both DSN readers gave 50 µm for tracks
and vias on all eight mask lines. Two are on F.Mask and six are on B.Mask.
The DSN uses the track gap for a via when no higher via gap is present.

## Verification

- GCC 13 and 15, Release with `-O3 -Werror`. Both builds passed
  `[board_input],[native_board],[golden]` with 850 assertions in 48 cases.
- MSVC 19.52 compiled both changed C++ files with `/W4 /WX` on Windows.
  The C++ tests ran on Linux. Clang-tidy 18.1.8 found no project warnings.
- LLVM 21 counted 138 of 138 changed executable lines in
  `src/native_board_model.cpp` and 668 of 675 lines in that file overall.
  The changed-line count excludes test code.
- All 87 Python tests passed, including the live packaging check,
  `test_briefs`, `test_reproducible_release` and the reader tests.
- `ci_regression.py` and `determinism.py` passed all eight cases. These
  cover five demo boards and three copies with changed project rules.
- `check_version.py --sources`, `check_local_paths.py` and
  `git diff --check` passed. The changed files use LF. There are no new
  source path macros or non-ASCII test names.

## Replay

Use KiCad 10.0.9 with pcbnew. Set `KR_ROUTER` to the Release executable.
Run the two revisions in separate build directories. Keep each relative
output directory name the same, because the DSN includes its file name.
Run the suites one at a time.

```sh
KR_REQUIRE_LIVE=1 python3 -m unittest tests.python.test_kicad_roundtrip
KR_NO_SWIG=0 python3 tools/bench.py --demos --router "$KR_ROUTER" --out ../demos --json ../demos.json --route-timeout 3600 --timeout 4200
KR_NO_SWIG=0 python3 tools/bench.py --boards bench/corpus/krt --router "$KR_ROUTER" --out ../krt --json ../krt.json --route-timeout 3600 --timeout 4200
```

For the independent SWIG-free check, call `kicad_roundtrip.prepare` with
`BoardReader(no_swig=True)`, directory `free`, and the manifest pour setting.
For the public examples, use the revisions in [results.json](results.json)
and the preparation and staging functions in `tools/external_bench.py`.
Run `kicad_roundtrip.run` with four threads and the SWIG-free reader.
Compare routed and input KiCad errors by item identity. For the outline
check, count each DSN pad whose `Board::pad_place` is not `OnBoard`.
