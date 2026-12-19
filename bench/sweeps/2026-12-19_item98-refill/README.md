# Item 98. Open connections after a zone refill

I used KiCad 10.0.9 on Windows and the four saved boards from the
[18 December tests](../2026-12-18_item98-pour-layer-cost/README.md).
All four session files and all four DRC reports matched the saved SHA-256 values.
I refilled each board in memory and built the connectivity data again.
I did not run the router.

## Video with the option on

The saved board gave 11 open connections before a new refill. After refill, it gave 18.
Use the second count. The saved fill does not include all changes to the tracks and vias.

On `/X_IRQ`, pad 11 of U24 has no track. The other two pads are connected.
The router reported the missing connection before KiCad filled the zones.
The message about space does not identify a track that blocks the pad.

On `+5V`, four pads have no connection to a zone or a via.
They are L2-1, U22-12, U22-89 and U24-60. The router reported all four.
The other pads form four separate groups. Each group connects to zone copper.
Three connections are necessary to join those groups. This gives seven opens in all.
A via inside a zone outline does not prove a connection to the rest of the plane.
