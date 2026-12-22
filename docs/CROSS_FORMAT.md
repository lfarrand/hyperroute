# Cross-format routing and verification without an external editor

HyperRoute reads, checks, and routes circuit boards from five design formats without KiCad or any vendor EDA program installed. Plan Item 168 verifies that all five representations of the same 4-layer board (`tests/fixtures/cross_format/`, `CC0-1.0`) agree on canonical geometry, pad groups, clearances, effective design rules, blind and through via spans, locked copper, and per-part operating power (`W`).

## Supported versions and feature matrix

| Format | Supported files and revisions | Coordinate unit and precision | Route without editor | Lossless `.ses` output | Per-part power (`W`) | Expected losses |
|---|---|---|---|---|---|---|
| Native KiCad | `.kicad_pcb` (`version 20241229` and KiCad 8/9/10) + companion `.kicad_pro` / `.kicad_dru` | `mm`, `0.001 um`, Y down | Yes (when outline and rules exist) | Yes (when identifiers and via spans are lossless) | Yes (`PowerDissipation` / `FYTA_POWER`, Item 163) | None on complete boards |
| Specctra DSN | `.dsn` (clean-room S-expression reader) | Source unit (`um`, `0.1 um` default), Y up | Yes | Yes | No | `operating_power`, `stackup_materials` |
| Altium | `.PrjPcb` + binary MS-CFB v3/v4 `.PcbDoc` (`PCB 6.0 Binary File`) | `mil` (`0.0001 mil` = `0.00254 um`), Y up | Yes | Yes | Yes (`PowerDissipation`, `FYTA_POWER`, `POWER_W`) | `coordinate_quantization` |
| Cadence Allegro | Binary `.brd` (`16.x`–`23.1`, tested at `17.4`) + optional Extracta `.txt` supplement | Source unit (`mm`, `0.1 um` at accuracy 4), Y up | Yes | Yes | Yes (`POWER_W`, `PowerDissipation`, `FYTA_POWER`) | None on complete boards |
| Gerber + declared supplement | `.gbrjob` / manifest v1 + RS-274X copper/profile + Excellon drills + declared JSON supplement | `mm` or `in` (`0.001 um` copper, `1.0 um` Excellon drill), Y up | Yes (only when supplement digests, netlist, keepouts, and rules pass) | Yes (when supplement mapping is lossless) | Yes (`part_power_w` in supplement) | `stackup_materials` |
| Raw Gerber (no supplement) | `.gbrjob` / manifest v1 + RS-274X + Excellon drills | `mm` or `in` (`0.001 um` copper, `1.0 um` Excellon drill), Y up | No (inspection-only) | Refused (`ses.inspection_only`) | No | `component_ids`, `locks`, `netlist`, `operating_power`, `rules` |

## What remains inspection-only

- **Raw Gerber and Excellon artwork without a declared supplement** stays inspection-only. HyperRoute extracts surviving copper islands, holes, and physical connected groups, but refuses routing (`input.nets`, `preflight.rules`) and refuses `.ses` output (`ses.inspection_only`).
- **Stale or mismatched supplements** are rejected before routing or `.ses` output. Both Gerber JSON supplements (`source_digests`) and Allegro Extracta supplements (`J!SOURCE_SHA256!`) must match the SHA-256 digest of every pinned primary file, or the tool refuses with `ses.stale_supplement`.
- **Unknown enabled constraints** in `.kicad_dru`, Altium rules, Allegro constraints, or Gerber supplements refuse routing and `.ses` output with `ses.unsupported_constraint`.
- **Lossy mappings and non-Specctra vias** (missing pins, duplicate layer or net names, names with double quotes, or backdrilled vias) refuse `.ses` output (`ses.lossy_mapping`, `ses.invalid_identifier`, or `ses.unsupported_via`).
- **Native Altium and Allegro writers and fabrication release outputs** are outside the scope of this reader and verification item.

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

## Unavailable external checks

The CI and headless suite runs with zero external editor installations. The following external vendor checks are unavailable and are not claimed:

- Live Altium Designer DRC and native `.PcbDoc` write-back verification.
- Live Cadence Allegro PCB Editor DRC and native `.brd` write-back verification.
- Independent third-party CAM Gerber manufacturing sign-off.

KiCad 10.0.9 DRC regression checks on the 29-board corpus remain the separate control for existing DSN and KiCad paths.
