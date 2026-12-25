# Changed nets after import

## Evidence

Keep the source project, the export, the session and the imported board.
Compare the reference and pad number of each net member. Keep the list of approved pin swaps.
Check for changes to pad geometry, drills, layers and part positions.
Run --pcb-in candidate.kicad_pcb --verify-against-input original.kicad_pcb with HyperRoute.

## Probable causes

A session can belong to an earlier board. A conversion can lose a pad or change a pin assignment.
A name change alone does not show that a connection changed.

## Safe next step

Stop work on the imported copy. Check each added or missing connection against the schematic.
Export again from the correct revision and import the matching session into a fresh copy.
Repeat the comparison and KiCad DRC. Do not accept an unexplained change.
