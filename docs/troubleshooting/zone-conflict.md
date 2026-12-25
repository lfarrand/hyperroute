# Zone conflict

## Evidence

Record the net, layer, outline, priority and pad connection settings of each zone.
Save the filled copper before and after the change. Mark the affected pads, narrow sections and gaps in the return path.

## Probable causes

A zone with higher priority can remove copper from another zone.
Clearance around holes can cut a narrow section. A thermal relief can lose its last spoke.
An old fill can hide the change.

## Safe next step

Refill the zones on a copy in KiCad. Compare the actual copper and the pad contacts on each layer.
Check the return path and the required width. Correct the outline or placement without reducing the clearance.
Refill again and check connectivity and KiCad DRC.
