# Blocked pad entry

## Evidence

Record the pad number, layer, pad shape and track width.
Keep the clearance, hole sizes, keepouts and the nearest copper on each permitted layer.
Read the result of --explain-unrouted for this pad.

## Probable causes

The track and its clearance can be wider than the gap.
A hole or a keepout can block the only exit. A via in the pad can require a process that the fabricator does not offer.

## Safe next step

On a copy, show the track clearance in KiCad. Try an exit on a permitted layer.
Keep the hole and copper limits. If the exit is too narrow, review the placement.
Run KiCad DRC and check the connection at the pad.
