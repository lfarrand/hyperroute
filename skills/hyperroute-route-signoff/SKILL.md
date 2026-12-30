---
name: hyperroute-route-signoff
description: Route a prepared local board offline and verify the delivered copper in KiCad.
---

# Sign off the routed copy offline

1. Check the saved input hashes and baseline. Keep the matching project rules available for the output board under its new basename. Stop if an output path already exists.
2. Run `hyperroute --input board.dsn --pcb-in board.kicad_pcb --output routed.ses --pcb-out routed.kicad_pcb --report route.json`. Inspect exit status, open connections, warnings, length targets, protected nets and changed copper. Hold partial or unknown results for review.
3. Run `hyperroute --audit-board --pcb-in routed.kicad_pcb --audit-json after-audit.json`. Compare unresolved rules and findings against the input audit.
4. Require KiCad 10.0.9 for DRC sign-off. Check `kicad-cli version`, then run `kicad-cli pcb drc --refill-zones --all-track-errors --format json --output after.json routed.kicad_pcb`. Compare individual violations and unconnected endpoints with before.json. Reject new violations, missing connections and unreviewed exceptions.
5. Reopen the copy in KiCad and inspect the changed nets and zone fills. Record local file hashes, commands, reviewer and disposition. Keep the original unchanged.
