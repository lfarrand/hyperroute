# Item 969. Planar pin fields and curved buses

## Scope

This is a functional screen. The M1 Max Mac was in use. The results
give no speed comparison. The control was Item 890 at
`cfe1c08a7bd530d31a83ae06b9f82f135a4f7e2e`. The test used
`86e543ed6b2ded8289da866c6758f179b2015ad8` with `--topological-cdt`.
Both used the Release CPU router with ordinary pages.

The grid supplies the fallback. Each replacement starts with a cut
search. A group can change only if all its new routes pass. The router
can try a smaller group after a refusal. The arc chain approximates a
smooth Euler bend. Each native arc has constant curvature. The curvature
changes at the joins.

## Native KiCad 10.0.9 fixtures

The [boards and DRC reports](fixtures/) use 0.2 mm tracks, 0.2 mm
clearance and 0.6 mm round obstacles at a nominal 1 mm pitch. The obstacles are
unconnected surface pads. Both terminals of each net are on F.Cu.
The two-layer board permits a via detour. The field has 27 obstacles.
Its first row is 0.09 mm closer to the next row to clear the board edge.
The bus has 24. Its two lanes share five cuts.

| Fixture | Default connected | CDT connected | Default vias | CDT vias | Native arcs | DRC violations | Opens |
|---|---:|---:|---:|---:|---:|---:|---:|
| [Pin field](fixtures/field.kicad_pcb) | 1/1 | 1/1 | 2 | 0 | 16 | 0 | 0 |
| [Curved bus](fixtures/bus.kicad_pcb) | 2/2 | 2/2 | 2 | 0 | 16 | 0 | 0 |

The C++ tests check the sign of the exact circle predicate, including a
tie at the limits of the coordinate type. A cut with a shortfall of 1 nm
stops the search before the first fit. A separate two-lane test rejects
the full group and permits a single lane to retry. The bend tests check
the direction error at each join against 0.0002 and each curvature
ratio against 3 with a tolerance of 0.1. The CPU verifier checks the
clearances. `copper_connected()` checks the pads.

For each fixture, the CLI produced identical board and session bytes in
three runs with one thread and three with four threads. The native board
from the C++ test also matched the CLI output. KiCad checked both files
with all track errors enabled.

| Board | Native SHA-256 | Session SHA-256 |
|---|---|---|
| field | `4e5595b14143009109190580ab8f6f13d7ea914da58b56e77e3ab150065e0c6d` | `39b5cdec2f5e6eab6d792ac43224df3026bb3cc14b894572e65777a239d948d7` |
| bus | `0af38fdf2e6b7dbdab163994e39c445134f93b18985d770e977e48fbc98cf577` | `4fd18863b1376fcf33e6cdae40a4bbb87f2f9c3005aeb1e652d756c4d5419d92` |

To repeat the check, set `TESTS` and `ROUTER` to the Catch2 and CLI
executables. Set `KPY` to KiCad's Python. Put `kicad-cli` on the path.
Use a separate output directory for each test build.

```sh
export KR_CDT_FIXTURES="$(mktemp -d)"
"$TESTS" '[cdt969]'
"$KPY" bench/sweeps/2027-01-01_item969-cdt-curvilinear/check.py "$ROUTER" "$KR_CDT_FIXTURES"
```

## All 29 boards

The screen used `tools/bench.py`, four threads, the eight demo paths
from the local KiCad demo tree and all 21 files under `bench/corpus/krt`.
It stripped existing tracks, vias and pours. It applied the same project
rules to both runs. KiCad's bundled Python 3.9.13 exported and scored the
boards with `KR_NO_SWIG=0`. A temporary copy of
`tools/drc_physical_compare.py` used deferred annotations for Python 3.9.
Each DSN identified KiCad 10.0.9. All DSN bytes after the first line
matched between runs. The first line contains the output path.

[Screen data](screen.json) gives the rules, DSN body hashes, session
hashes, expansion counts, connection counts, via counts, accepted nets,
arcs and cut refusals. The expansion count is for the grid router.
Each refusal counts one traversal attempt. The KiCad connection count
excludes off-board pads. The session uses chords for the arcs.

| Board | Connections | Default routed | CDT routed | Default vias | CDT vias | Accepted nets | Arcs |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20 | 20 | 20 | 0 | 0 | 0 | 0 |
| `interf_u` | 200 | 198 | 198 | 86 | 86 | 0 | 0 |
| `pic_programmer` | 125 | 125 | 125 | 4 | 4 | 0 | 0 |
| `StickHub` | 226 | 222 | 222 | 50 | 50 | 0 | 0 |
| `multichannel_mixer-unrouted` | 160 | 160 | 160 | 38 | 38 | 1 | 4 |
| `complex_hierarchy` | 112 | 112 | 112 | 1 | 1 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534 | 534 | 534 | 359 | 359 | 0 | 0 |
| `video` | 1458 | 1434 | 1434 | 927 | 927 | 0 | 0 |
| `cap_chain` | 4 | 4 | 4 | 0 | 0 | 0 | 0 |
| `esp_prog` | 46 | 45 | 45 | 14 | 14 | 0 | 0 |
| `fb_t2q_fresh` | 139 | 115 | 115 | 124 | 124 | 1 | 16 |
| `fb_t2q_human` | 139 | 118 | 118 | 115 | 115 | 1 | 32 |
| `fb_t2q_pairs` | 139 | 115 | 115 | 124 | 124 | 1 | 16 |
| `fb_t2q_pairs2` | 139 | 118 | 118 | 103 | 103 | 0 | 0 |
| `flat_hierarchy` | 127 | 127 | 127 | 2 | 2 | 0 | 0 |
| `glasgow_revC` | 811 | 739 | 739 | 266 | 266 | 0 | 0 |
| `haasoscope_pro_max_test` | 544 | 336 | 336 | 173 | 173 | 0 | 0 |
| `lvds_converter_dualclk` | 54 | 54 | 54 | 17 | 17 | 0 | 0 |
| `orangecrab_ext_pll` | 735 | 542 | 542 | 124 | 124 | 0 | 0 |
| `qfn_csi_underpad_diff` | 4 | 4 | 4 | 3 | 3 | 0 | 0 |
| `qfn_diffpair_escape` | 1 | 1 | 1 | 0 | 0 | 0 | 0 |
| `qfn_interior_pads` | 3 | 3 | 3 | 0 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 227 | 179 | 179 | 79 | 79 | 0 | 0 |
| `sonde_u` | 66 | 66 | 66 | 3 | 3 | 0 | 0 |
| `splitflap_driver` | 201 | 201 | 201 | 96 | 95 | 2 | 28 |
| `tigard` | 290 | 290 | 290 | 108 | 108 | 0 | 0 |
| `ulx3s` | 827 | 689 | 689 | 256 | 256 | 0 | 0 |
| `watchy` | 192 | 178 | 178 | 73 | 73 | 0 | 0 |
| Total | 7523 | 6729 | 6729 | 3145 | 3144 | 6 | 96 |

### Reading the result

The pass removed one via on `splitflap_driver`. It kept all 201
connections on that board. No board lost or gained a connection. The
number of open connections in the two suites stayed at 794. The
four `fb_t2q_*` entries share a design. Count them as four board
files. Do not treat them as four independent designs.

Five board sessions changed. On each of those inputs a second run of
the test binary with the option off matched the control session byte
for byte. The three golden sessions also passed. The other 24 sessions
matched the control with the option on.

### KiCad checks

The physical comparison between the two routed boards was clean on
27 boards. This includes all five changed sessions. On `glasgow_revC`
and `ulx3s`, KiCad capped the footprint library warnings. The full
comparison is unknown for those two boards. Their session bytes
matched. A second DRC run with only errors and all track errors enabled
found the same physical errors in both arms. The counts were 74 on
`glasgow_revC` and 283 on `ulx3s`.

The comparison to the stripped input is a separate check. Six stripped
inputs reached the KiCad limit of 499 listed opens. See
`input_comparison` and `capped_types` in the data. The control and
the test had the same additional warnings on `kit-dev-coldfire-xilinx_5213`
(one dangling via and five track centring warnings) and `video` (two
track centring warnings). The connection totals use the KiCad connectivity
model. They do not use the length of the DRC list.

### Native export on real boards

For the five changed sessions, run the same CLI with the same input
DSN and rules. Add `--pcb-in` with the stripped KiCad file and
`--pcb-out` with a new file. Copy the project rules beside the output.
Run `kicad-cli pcb drc --refill-zones --format json` and compare the
physical findings with the routed control. Read the vias and arcs
with `pcbnew`. Count opens with
`kicad_roundtrip.unconnected_count(..., refill=True)`.

All five native boards passed the physical comparison. Their sessions
matched the screen bytes. The mixer and `splitflap_driver` had zero
opens. The three DDR3 boards kept the same 24, 21 and 24 opens as the
control. On each of these five inputs, three runs with one thread and
three runs with four threads gave identical native board and session
bytes. The `native` entries in the data include the board hashes.

### Verification

The Release CLI and GUI built with warnings as errors. GCC 16.2 compiled
the changed C++ files. The Release and ASan/UBSan test runs each passed
157 cases with 19,893 assertions. The Apple linker warned about the size
of the unwind table in the debug sanitizer build. LLVM covered 623 of
628 changed production lines (99.2%). The option, finding, version,
brief, GUI parity and HIG checks passed.

Before release, check the remaining opens and the two capped warning
reports. The search limits can exclude large pin fields. A true
continuous curvature requirement needs a curve representation that
can vary the radius along a section.
