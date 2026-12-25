# Open connection

## Evidence

Record the two pads, the net and the layers. Save the unconnected items from KiCad DRC.
For a pair or a channel, trace each leg separately. Check the pad numbers against the schematic.

## Probable causes

A trace can stop short of a pad. A via can stop on the wrong layer.
A zone can lose contact after a refill. An unused pin can be open by design.

## Safe next step

Check the intended connection first. Do not bridge a gap on the basis of a net name alone.
On a copy, repair the missing contact. Refill the zones and run KiCad DRC again.
Check that the two pads connect and that no other nets join.
