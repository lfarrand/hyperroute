# Cross-format routing and verification without an external editor

HyperRoute reads six board formats without an external editor. Item 168 compares five versions of one four-layer board.
Item 492 uses a separate EAGLE board and an independent manifest.

## Supported versions and feature matrix

| Format | Supported files and revisions | Coordinate unit and precision | Route without editor | Lossless `.ses` output | Per-part power (`W`) | Expected losses |
|---|---|---|---|---|---|---|
| Native KiCad | `.kicad_pcb` (`version 20241229` and KiCad 8/9/10) + companion `.kicad_pro` / `.kicad_dru` | `mm`, `0.001 um`, Y down | Yes (when outline and rules exist) | Yes (when identifiers and via spans are lossless) | Yes (`PowerDissipation` / `FYTA_POWER`, Item 163) | None on complete boards |
| Specctra DSN | `.dsn` (clean-room S-expression reader) | Source unit (`um`, `0.1 um` default), Y up | Yes | Yes | No | `operating_power`, `stackup_materials` |
| Altium | `.PrjPcb` + binary MS-CFB v3/v4 `.PcbDoc` (`PCB 6.0 Binary File`) | `mil` (`0.0001 mil` = `0.00254 um`), Y up | Yes | Yes | Yes (`PowerDissipation`, `FYTA_POWER`, `POWER_W`) | `coordinate_quantization` |
| Cadence Allegro | Binary `.brd` (`16.x`–`23.1`, tested at `17.4`) + optional Extracta `.txt` supplement | Source unit (`mm`, `0.1 um` at accuracy 4), Y up | Yes | Yes | Yes (`POWER_W`, `PowerDissipation`, `FYTA_POWER`) | None on complete boards |
| EAGLE | Local XML board, fixture version 9.6.2 | `mm`, Y up | Only with complete rules and geometry | Subject to the common checks | No | Thermal properties, polygon fill and unsupported constraints |
| Gerber + declared supplement | `.gbrjob` / manifest v1 + RS-274X copper/profile + Excellon drills + declared JSON supplement | `mm` or `in` (`0.001 um` copper, `1.0 um` Excellon drill), Y up | Yes (only when supplement digests, netlist, keepouts, and rules pass) | Yes (when supplement mapping is lossless) | Yes (`part_power_w` in supplement) | `stackup_materials` |
| Raw Gerber (no supplement) | `.gbrjob` / manifest v1 + RS-274X + Excellon drills | `mm` or `in` (`0.001 um` copper, `1.0 um` Excellon drill), Y up | No (inspection-only) | Refused (`ses.inspection_only`) | No | `component_ids`, `locks`, `netlist`, `operating_power`, `rules` |
| EasyEDA Standard PCB JSON | Local Standard PCB `.json` (`docType` `"3"` only; rejects Pro `.epro`/JSON and schematics) | `10 mil` (`0.254 um` at 3 decimals), Y down | Only when outline, local parts, shapes and supported `DRCRULE` are complete; otherwise inspection-only | Only when complete; otherwise refused (`ses.inspection_only` / `ses.unsupported_constraint`) | No | `operating_power`, `stackup_materials`, plus explicit `rules`, `unknown_shapes`, `unresolved_parts` when present |

## What remains inspection-only

- **Raw Gerber and Excellon artwork without a declared supplement** stays inspection-only. HyperRoute extracts surviving copper islands, holes, and physical connected groups, but refuses routing (`input.nets`, `preflight.rules`) and refuses `.ses` output (`ses.inspection_only`).
- **EasyEDA Standard PCB JSON without complete rules or with unknown shapes or unresolved remote library parts** stays inspection-only. HyperRoute never fetches remote libraries over the network, keeps unresolved parts visible in the report, rejects EasyEDA Pro and schematic files before conversion, and refuses routing (`preflight.rules` / `input.geometry`) and `.ses` output (`ses.inspection_only`) until the common contract confirms eligibility.
- **Stale or mismatched supplements** are rejected before routing or `.ses` output. Both Gerber JSON supplements (`source_digests`) and Allegro Extracta supplements (`J!SOURCE_SHA256!`) must match the SHA-256 digest of every pinned primary file, or the tool refuses with `ses.stale_supplement`.
- **Unknown enabled constraints** in `.kicad_dru`, Altium rules, Allegro constraints, or Gerber supplements refuse routing and `.ses` output with `ses.unsupported_constraint`.
- **Lossy mappings and non-Specctra vias** (missing pins, duplicate layer or net names, names with double quotes, or backdrilled vias) refuse `.ses` output (`ses.lossy_mapping`, `ses.invalid_identifier`, or `ses.unsupported_via`).
- **Clearance breaks from format rounding or arc chords** refuse output before writing (`ses.clearance_broken` for Specctra `.ses`, `output.clearance_broken` for native `.kicad_pcb` edits and Gerber checks).
- Fabrication release outputs remain outside the scope of the reader checks.

## EAGLE XML boards

Use a local XML document with one `eagle/drawing/board`. HyperRoute rejects legacy EAGLE binaries, DTDs, external resources and supplements.
Allegro uses the same `.brd` extension. The file contents select the reader.

The reader maps active copper layers 1 to 16 in numerical order. The outline must have one closed loop of straight wires on layer 20.
Local packages can contain rectangular SMD pads and round or square plated pads with explicit diameters.
The reader applies part and pad rotations, reflections and translations. It reads signal contacts, straight tracks, circular vias and polygon boundaries.

Coordinates use millimeters. Dimensions can also have an `mm` or `mil` suffix. For routing, supply these parameters in `designrules`.

- `layerSetup` must agree with the active layers. Use one list such as `(1*2+15*16)`.
- `msWidth` sets the minimum track width.
- `mdWireWire`, `mdWirePad`, `mdWireVia` and `mdSmdWire` set track clearances. The largest copper clearance applies to all nets.
- `mdCopperDimension` sets the minimum distance from copper to the edge.

Only class 0 without overrides can route. The reader supplies no template for new vias.
Automatic diameters, partial vias without drill pair rules, unknown constraints and polygons without actual fill prevent routing.
The report identifies the source objects in `expected_losses` and the applicable restrictions in `route_refusals`.

Use this command to compare the independent fixture with its manifest.

```bash
hyperroute --input tests/fixtures/cross_format/eagle/offset.brd \
  --truth-manifest tests/fixtures/cross_format/eagle/expected_truth.json \
  --cross-format-report eagle.json
```

## Repeatable headless commands

Build `hyperroute` and run each format without KiCad or any vendor tool:

```bash
# Native KiCad (.kicad_pcb + .kicad_pro + .kicad_dru)
hyperroute --input tests/fixtures/cross_format/kicad/hr_crossfmt_4l.kicad_pcb \
  --truth-manifest tests/fixtures/cross_format/expected_truth.json \
  --cross-format-report out/kicad.json --output out/kicad.ses

# Specctra DSN
hyperroute --input tests/fixtures/cross_format/dsn/hr_crossfmt_4l.dsn \
  --truth-manifest tests/fixtures/cross_format/expected_truth.json \
  --cross-format-report out/dsn.json --output out/dsn.ses

# Altium (.PrjPcb + .PcbDoc)
hyperroute --input tests/fixtures/cross_format/altium/hr_crossfmt_4l.PrjPcb \
  --truth-manifest tests/fixtures/cross_format/expected_truth.json \
  --cross-format-report out/altium.json --output out/altium.ses

# Cadence Allegro (.brd + Extracta supplement)
hyperroute --input tests/fixtures/cross_format/allegro/hr_crossfmt_4l.brd \
  --input-supplement tests/fixtures/cross_format/allegro/hr_crossfmt_4l.extracta.txt \
  --truth-manifest tests/fixtures/cross_format/expected_truth.json \
  --cross-format-report out/allegro.json --output out/allegro.ses

# Gerber + declared design supplement
hyperroute --input tests/fixtures/cross_format/gerber/hr_crossfmt_4l.gbrjob \
  --input-supplement tests/fixtures/cross_format/gerber/hr_crossfmt_4l.supplement.json \
  --truth-manifest tests/fixtures/cross_format/expected_truth.json \
  --cross-format-report out/gerber_sup.json --output out/gerber_sup.ses

# Raw Gerber (inspection-only; omit --output to inspect, or pass --output to verify refusal)
hyperroute --input tests/fixtures/cross_format/gerber/hr_crossfmt_4l.gbrjob \
  --truth-manifest tests/fixtures/cross_format/expected_truth.json \
  --cross-format-report out/gerber_raw.json
```

Each command checks:

1. Pinned file SHA-256 hashes, format revision, unit, precision, and source-to-canonical ID mappings against `expected_truth.json`.
2. Canonical geometry at source precision: 4 copper layers, board outline, interior cutout, bottom-side mirrored `U2` pads, exact pad-pair gaps, effective rules, locked `SIG_LOCKED` copper, blind `0..1` via spans, and per-part watts (`W`).
3. Headless routing, preserved locked copper, exact clearance verification (`verify_routes`), independent copper connectivity (`check_copper_connected`), and lossless `.ses` write and re-read net and layer identity (`verify_ses_roundtrip`).

## Return a routed session to Altium Designer and Cadence Allegro

Before you import a routed `.ses` file into Altium Designer or Cadence Allegro, run the deterministic target compatibility check (Plan Item 313):

```bash
hyperroute --input out/altium.ses --check-ses-target altium --report out/altium_compat.json
hyperroute --input out/allegro.ses --check-ses-target allegro --report out/allegro_compat.json
```

The checker verifies every session section, unit, padstack shape, via span, wire primitive, layer name, and net or padstack identifier against the documented import list of the target tool:

- **Altium Designer (`altium`):** accepts `(session ...)`, `(base_design ...)`, `(routes ...)` with `um`/`mm`/`mil`/`inch` resolution, standard parser metadata, centered uniform circular through or contiguous blind padstacks (`(attach off)`), straight `(wire (path ...))` tracks, declared `(via ...)` instances, and Altium layer names (`TopLayer`, `MidLayer1..30`, `InternalPlane1..16`, `BottomLayer`). Reports dropped or rejected sections (`placement`, `was_is`, `keepout`, `class`, `teardrop`), `(polyline_path ...)`, wire `(type ...)`, curved or area wires (`arc`, `curve`, `polygon`, `window`), buried-only or non-contiguous or non-circular padstacks, and invalid identifiers with exit code `3`.
- **Cadence Allegro / OrCAD (`allegro`):** accepts the route-only `specctra_in` subset with `um`/`mm`/`cm`/`mil`/`inch` resolution, centered uniform circular multi-layer padstacks matching `PADPATH` identifiers, `(wire (path ...))` or `(wire (polyline_path ...))`, standard wire `(type ...)` qualifiers, declared `(via ...)` instances, and uppercase ASCII ETCH subclass names (`[A-Z][A-Z0-9_-]*`). Reports dropped sections (`placement`, `was_is`, `keepout`, `class`, `teardrop`), curved or area wires, unsupported padstacks or extensions, and net or padstack names with `/` or invalid delimiters with exit code `3`.

See [Return a routed session to Altium Designer and Cadence Allegro](USER_GUIDE.md#return-a-routed-session-to-altium-designer-and-cadence-allegro) for the documented vendor menu paths, the full feature matrix, and the step-by-step import and post-import DRC verification procedures.

## Write native copper to a copy (item 536)

Include `kr/native_copper_writer.hpp`. The opt-in C++ function `kr::write_native_copper(source, board, route)` returns a binary image.
Use the original bytes and the unchanged board from `read_altium_input` or `read_allegro_input`.
Route that board, then pass its `RouteResult`. To save a copy, call
`kr::write_native_copper_file(destination, source, board, route)`. The function writes a temporary
file in the destination directory. It closes the file before it creates a hard link at the new path.
Use a filesystem that supports hard links. An existing file or link stays unchanged. A refusal
leaves no partial file at the destination. The CLI and the Specctra session writer do not call this function.

| Input | Write limits |
|---|---|
| Altium `.PcbDoc` | PCB 6.0 binary, version 6.21. MS-CFB v3 or v4 with one FAT sector, a 4096-byte stream cutoff and fully assigned sectors. Regular streams and multiple MiniFAT sectors are supported. Only known sections with plain directory metadata are accepted. Track, arc and via bodies use 33, 45 and 31 bytes. Dimensions and positions must fit the 0.00254 µm grid. |
| Allegro `.brd` | The reader's `ALGR` layout, minor version 1, in either byte order. The supported revision tags are 16.0, 16.2, 16.3, 16.5, 16.6, 17.2, 17.4, 22.1 and 23.1. The string table, object directory and payloads must be contiguous. Use an existing via padstack. All positions and widths must fit the source database units. |

The primary readers require binary boards. Altium ASCII property records inside CFB streams
stay intact. A standalone ASCII board, a project file or an Extracta report cannot serve as the
source board. Extracta is a read-only supplement.

The writer appends tracks, circular arcs and vias. It checks the source digest and rejects supplements,
project variants and removal of old copper. Altium stream contents stay intact except for the new copper
and its record counts. The CFB directory and allocation tables can move. Allegro keeps the original
string table, directory entries and object payloads. The header points to the extended tables and lists.

The reader opens the result in memory. The writer checks the new geometry, pad connectivity on each
changed net, and clearance against existing and new copper. The verifier uses the reader's arc chords.
A refusal throws `std::invalid_argument` and returns no bytes. The codes use the `native.` prefix.

| Code after the prefix | Cause |
|---|---|
| `source_mismatch`, `unsupported_format`, `unsupported_input` | The bytes, input scope or board mapping do not match, or the primary reader cannot use this board. |
| `unsupported_section`, `unsupported_record`, `unsupported_layer` | The layout, flags, record size or layer cannot be written safely. |
| `unsupported_edit`, `ambiguous_id` | The route removes copper or an old ID would bind to a new object. |
| `capacity`, `precision_loss` | The file exceeds the writer limit or a value cannot fit the native grid. |
| `invalid_track`, `invalid_arc`, `invalid_via` | A primitive is degenerate or has an invalid layer or padstack. |
| `readback_mismatch`, `disconnected`, `clearance_broken` | The decoded result fails the geometry, connectivity or clearance check. |
| `output_exists`, `output_io` | The destination exists or the filesystem cannot publish the copy. |

The automated tests use the CC0 boards under `tests/fixtures/cross_format` and synthetic variants.
These clean-room layouts have not been verified in a licensed editor. For each vendor, open the copy
in the same editor version used for the original. Reject any repair prompt. Compare footprints,
nets, rules and locked copper with the original. Check the new arc direction and via span, run
connectivity and DRC, save a separate copy and reopen it. Record the editor build, file hashes,
object counts and DRC differences alongside the item 313 import results.

## Unavailable external checks

The CI and headless suite runs with zero external editor installations. The following external vendor checks are unavailable and are not claimed:

- Live Altium Designer Specctra import (`File > Import > Specctra Design` / `.rte`), DRC, and native `.PcbDoc` write-back verification.
- Live Cadence Allegro PCB Editor Specctra import (`File > Import > Router` / `specctra_in`), DRC, and native `.brd` write-back verification.
- Independent third-party CAM Gerber manufacturing sign-off.

KiCad 10.0.9 DRC regression checks on the 29-board corpus remain the separate control for existing DSN and KiCad paths.

## Free-angle copper across output formats (Plan item 244)

A deterministic fixture tests free-angle segments and circular arcs across each output format (`make_free_angle_format_fixture()` in `src/cross_format.cpp`, `tests/test_free_angle_formats.cpp`, and `tests/python/test_free_angle_formats.py`). The fixture puts ten non-45° segments (`7.0°`, `13.5°`, `22.5°`, `31.7°`, `58.3°`, `71.2°`, `103.6°`, `127.4°`, `153.8°`, and `168.1°`) and three circular arcs (radius `0.8 mm`, `2.5 mm`, and `12.0 mm`) on `F.Cu` at `200 um` track width, each beside a foreign-net neighbor at a `150 um` clearance limit plus a known margin.

HyperRoute writes the fixture to each format, reads the output back, and compares endpoints, arc shape, and exact clearance against the source with the integer geometry tests of Item 239 (`include/kr/exact_geometry.hpp`). Live KiCad 10.0.9 checks also import the `.ses` file, run DRC on the native and imported `.kicad_pcb` boards, and export Gerber files at precision 6 and precision 5 for `gerber_reader` read-back.

| Output format | Coordinate step (`um`) | Native arcs | Largest endpoint error (`um`) | Largest arc error (`um`) | Largest clearance loss (`um`) | Changes geometry `> 1 um` | Writer refusal behavior |
|---|---|---|---|---|---|---|---|
| KiCad board (`.kicad_pcb`, `1 nm`) | `0.001` | Yes (`arc`) | `0.000635` | `0.000595` | `0.000615` | No | Refuses (`output.clearance_broken`) when `1 nm` rounding breaks `enforce_min_clearance_um` |
| Gerber RS-274X (`4.6`, KiCad 10.0.9 default) | `0.001` | Yes (`G75` + `G02`/`G03`) | `0.000635` | `0.199735` (reader `0.2 um` sagitta) | `0.193528` | No | Refuses (`output.clearance_broken`) when read-back breaks clearance |
| Gerber RS-274X (`4.5`) | `0.010` | Yes (`G75` + `G02`/`G03`) | `0.006288` | `0.208378` (reader `0.2 um` sagitta) | `0.188025` | No | Refuses (`output.clearance_broken`) when read-back breaks clearance |
| Specctra session (`.ses`, `um 10`, KiCad default) | `0.100` | No (chords `<= 0.5 um`) | `0.063655` | `0.541494` | `0.489987` | No | Refuses (`ses.clearance_broken`) when rounding or arc chords break clearance |
| Gerber RS-274X (`4.3`) | `1.000` | Yes (`G75` + `G02`/`G03`) | `0.627464` | `0.732290` | `0.723296` | No | Refuses (`output.clearance_broken`) when read-back breaks clearance |
| Specctra session (`.ses`, `um 1`) | `1.000` | No (chords `<= 0.5 um`) | `0.627464` | `1.021832` | `1.025020` | **Yes (`> 1 um`)** | Refuses (`ses.clearance_broken`) when rounding or arc chords break clearance |
| Specctra session (`.ses`, `mil 10`) | `2.540` | No (chords `<= 0.5 um`) | `1.759941` | `1.503058` | `2.898844` | **Yes (`> 1 um`)** | Refuses (`ses.clearance_broken`) when rounding or arc chords break clearance |
| Gerber RS-274X (`4.2`) | `10.000` | Yes (`G75` + `G02`/`G03`) | `5.863908` | `5.762164` | `6.375551` | **Yes (`> 1 um`)** | Refuses (`output.clearance_broken`) when read-back breaks clearance |

### Notes on arc fidelity and refusal

- **Native `.kicad_pcb` (`1 nm`)** keeps endpoints and native `(arc ...)` geometry within `0.001 um`. Only a sub-nanometre margin (`0.0001 um`) fails `1 nm` rounding; `KiCadPcb::write_with_edits()` refuses that edit with `output.clearance_broken` when `enforce_min_clearance_um` is set.
- **Gerber RS-274X (`4.6` and `4.5`)** writes native `G75` + `G02`/`G03` circular arcs in KiCad 10.0.9. The file coordinates stay within `0.001 um` (`4.6`) or `0.008 um` (`4.5`). The `~0.20 um` arc error in the table comes from polygon discretization (`kArcSagittaUm = 0.2 um`) in `src/gerber_reader.cpp`.
- **Specctra `.ses`** has no native arc record. `write_ses_with_arcs()` replaces each arc with chords bounded to `kArcChordErrorUm = 0.5 um` (Item 315). Because chords bow toward the arc center, a `0.20 um` inner clearance margin passes native KiCad 10.0.9 DRC with zero violations, is refused before writing by `write_ses_with_arcs()` with `ses.clearance_broken` (using exact integer checks, stricter than KiCad's internal sub-micrometre DRC tolerance), and fails live KiCad 10.0.9 DRC with clearance violations if imported unchecked from a coarse `.ses` format (`mil 10`).
- **Formats above `1 um`**: Specctra `.ses` at `(resolution um 1)` or `(resolution mil 10)`, and Gerber RS-274X at `4.2` (`10 um`), change geometry or clearance by more than `1 um`. Use native `.kicad_pcb` or Gerber `4.6` for tight free-angle copper and arcs.
