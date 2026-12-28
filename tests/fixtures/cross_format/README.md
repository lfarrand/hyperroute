# Cross-format test fixtures (`hr_crossfmt_4l`)

**License:** `CC0-1.0` (clean-room authored for HyperRoute Plan Item 168).

The separate [EAGLE board](eagle/offset.brd) and [manifest](eagle/expected_truth.json) for item 492 use the same license.
They cover a mirrored part, a blind via, a polygon and dimensions in millimeters and mils.

Item 168 uses one small 4-layer circuit board (`hr_crossfmt_4l`, 24.0 mm by 16.0 mm) in five formats.

1. `kicad/` - Native KiCad `.kicad_pcb`, `.kicad_pro`, and `.kicad_dru`.
2. `dsn/` - Specctra `.dsn`.
3. `altium/` - Altium `.PrjPcb` and clean-room MS-CFB v3 binary `.PcbDoc`.
4. `allegro/` - Clean-room Cadence Allegro 17.4 binary `.brd` and Extracta `.extracta.txt` supplement.
5. `gerber/` - Gerber RS-274X copper and profile layers, `.gbrjob`, Excellon through and blind drill files, and a declared design supplement JSON (`hr_crossfmt_4l.supplement.json`).

## Design features

Every representation describes the same canonical geometry (micrometres, Y up, layer 0 = top copper):

- **Copper layers (4):** `0` top, `1` inner 1, `2` inner 2, `3` bottom.
- **Board outline:** `[0, 0]` to `[24000, 16000]` um.
- **Interior cutout:** `[10500, 9500]` to `[13500, 12500]` um.
- **Components and operating dissipation (`W`):**
  - `U1` (top, `0.65 W`): 3 top SMD pads (`SIG_A`, `SIG_LOCKED`, `SIG_B`) and 1 plated through-hole pad (`PWR_3V3`).
  - `U2` (bottom, mirrored, `0.25 W`): 2 asymmetric bottom SMD pads (`SIG_A` at `(19500, 4000)` um, `SIG_B` at `(18500, 10000)` um) and 1 plated through-hole pad (`PWR_3V3`).
  - `R1` (top, `0.10 W`): 2 top SMD pads (`SIG_LOCKED`, `PWR_3V3`).
- **Locked copper and blind layer transition:** `SIG_LOCKED` connects `U1-2` to `R1-1` through locked tracks on layer `0` and layer `1` joined by two blind `0..1` vias (`450 um` pad, `200 um` drill).
- **Effective rules:** `Default` (`SIG_A`, `SIG_B`, `SIG_LOCKED`) uses `200 um` width and `200 um` clearance; `Power` (`PWR_3V3`) uses `300 um` width and `250 um` clearance.

## Independent ground truth

`expected_truth.json` records the mathematical specification, pinned SHA-256 file hashes, format revisions, coordinate precision, source-to-canonical ID mappings, exact pad-pair gaps, and format-specific losses. Do not generate it from a reader.
