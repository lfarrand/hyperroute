# Specctra DSN Parser – Clean-Room Guidance

## Minimal Viable Subset
A clean-room parser needs to handle:
- `structure` section (layers, board outline)
- `library` section (padstacks, especially via padstacks)
- `network` section (nets)
- `placement` section (components)

## Key Behavioral References (do not copy source)
- Layer order is physical top-to-bottom via `CuStack()`.
- Via padstacks contain one `CIRCLE` per layer in the span.
- Padstack name format: `Via[top-bot]_diam:drill_um`.
- Via type is inferred from min/max layer indices of shapes.
- SES via entries reference padstacks by name only.

## Integration Plan
Implement the parser in `kr-router/src/board_io.cpp`. Store a via padstack table (name + span + diameter + drill) so the SES writer can reuse existing names for the MVP through-via path.
