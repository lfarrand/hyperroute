# Fabrication and assembly drawings

Build the `kr_fab_drawings` target. Run it with a saved board, a template and a new
directory. To update the drawings, add the record of the approved set as the last
argument. Keep the template with that set. Edit the template to change a note.

```sh
f=tests/fixtures/fab_drawings
build/kr_fab_drawings "$f/four.kicad_pcb" "$f/kr_drawing.json" first
build/kr_fab_drawings revised.kicad_pcb "$f/kr_drawing.json" next first/drawing.json
```

The command reads local files only. It writes one SVG per sheet, the same sheets
in `drawings.pdf` and the record in `drawing.json`. It refuses an existing output
directory. Exit code 0 means the drawing checks passed. Code 1 means the input
or output failed. Discard any partial output. Code 2 means every sheet is marked
**BLOCKED**. See `issues` in the record. Do not release that set.

## Template version 1

Start with the [example](../tests/fixtures/fab_drawings/kr_drawing.json). All fields
are required. Use empty lists for optional notes and annotations, and empty objects
for rules that do not apply. Use printable ASCII for text. The checker and both
writers use the same stroke font.

| Field | Meaning |
|---|---|
| `schema_version` | Use the integer 1. |
| `sheet_mm` | Width (297 to 1189) and height (210 to 841) in mm. |
| `title`, `variant` | Drawing title and exact board variant name. An empty name selects the base assembly. The board title block supplies the revision. |
| `viewports` | Put `outline`, `drill`, `top` and `bottom` in the required order. The bottom view reverses X. |
| `tables` | Put `drills`, `stackup`, `impedance` and `bom` in the required order. Tables follow views. |
| `notes`, `revisions` | Lists of fabrication instructions and revision history lines. The last section numbers the instructions and adds the current board revision. |
| `tolerance_mm` | Symmetric tolerance for each of `PTH` and `NPTH`. A missing tolerance shows as unknown. |
| `impedance_ohm` | Map exact net names to positive single-ended targets in ohms. The exporter reads each actual segment and arc width. It lists the model and estimate for each layer and width. |
| `dimensions` | List of objects with a unique `id`, an `axis` of `x` or `y`, and two datum names, `from` and `to`. Values are absolute distances along that axis. |
| `callouts` | List of objects with a unique `id`, an `anchor` datum name and `text`. Use dimensions for measurements. Free text stays as supplied. |

Use `left` and `right` for the board X limits and `top` and `bottom` for Y.
For an object use `via:UUID`, `pad:UUID` (drilled pad), `part:UUID`, or
`edge:UUID:start`, `edge:UUID:end` or `edge:UUID:center` for a saved point
on a board edge. Replace UUID with the object's saved UUID. Do not use the
tool number, pad number or reference as an identity. A part note follows the
part to its assembly face. Other notes appear on the outline.

## Review an update

The record gives the exact SHA-256 of the board and template. The title block
uses the board input SHA-256 after sorting the via records and the pad records
within each footprint. This keeps the sheet bytes stable when holes change
order. The record keeps the approved revision, variant and board digest.
`bindings` gives the source objects. `labels` gives the printed values.
`items` hashes each group of strokes by sheet and object. `changed` names
added, changed and removed groups, including title and input changes.
Use a trusted record. The hashes do not certify approval.

The exporter calculates every value from the current board. It blocks a lost
part, a missing datum or a changed annotation binding. It never searches for
the nearest hole. To change a binding on purpose, review a new first set.
The board needs closed supported edges, component body graphics on the correct
fabrication face and a physical stackup. The ply sum includes the specified
mask thicknesses. The section bands are schematic. The solver assumes solid
adjacent return planes and omits solder mask. It does not verify return
continuity or certify impedance. The BOM lists each component and its fit
state, including exclusions.

The drill chart counts each round hole or straight slot once. The spokes on
the map identify the tool in the chart. Use at most 255 different tools.
Secondary drilling and unsupported shapes require separate review. A missing
glyph, a text collision or a mark outside the sheet blocks release. Increase
the sheet size or shorten the text as necessary.

The synthetic four- and six-layer fixtures include the drill files from
KiCad 10.0.9. To reproduce them, copy each board to a temporary directory
and run `kicad-cli pcb export drill --excellon-separate-th` there. The
fixtures omit the date and generator comments.
