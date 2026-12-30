---
name: hyperroute-board-prep
description: Prepare a local KiCad project for a reproducible offline HyperRoute run.
---

# Prepare the board offline

1. Work on a local copy. Keep the matching project, custom rules, schematic and libraries beside the board. Preserve the original and record input hashes with `sha256sum`.
2. Verify `kicad-cli version` reports KiCad 10.0.9. Check the outline, stackup, net classes, via spans, pair spacing, locked copper and tuned paths. Stop if rules or footprints are missing.
3. Capture the baseline with `kicad-cli pcb drc --refill-zones --all-track-errors --format json --output before.json board.kicad_pcb`. Record unconnected pads separately from violations.
4. Run `hyperroute --audit-board --pcb-in board.kicad_pcb --audit-json audit.json`. Review unread rules and unresolved findings with the board owner. Treat unknown checks as unresolved.
5. Export board.dsn from that same board in KiCad. Confirm the units, layers and nets agree. Reserve new paths for `--pcb-out` and `--report`, then hand the local copy and baseline to route sign-off.
