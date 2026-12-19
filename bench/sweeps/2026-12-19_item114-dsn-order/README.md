# Item 114. Check the effect of DSN declaration order

Keep the DSN and the project rules for each of the eight KiCad demos.
Use the same router, options and thread count for each run. Change only
the order of the direct `net` lists in `network` and the direct `component`
lists in `placement`. Keep each list intact. This keeps the order of the
pins in a net and the order of the places in a component.

Record the seed and the SHA-256 of each input and session. For each board,
give the minimum and maximum of these three router results.

| Quantity | Field in the router report |
| --- | --- |
| Routed connections | `connections_routed` |
| Vias | `copper_audit.vias` |
| Track length in mm | `copper_audit.track_mm` |

A change between different inputs is a measurement. The separate determinism
check still requires identical sessions and work counts for the same input.
These counts do not show KiCad connectivity, DRC results or speed.

The eight-board sweep needs the serial router slot. No results are recorded yet.
