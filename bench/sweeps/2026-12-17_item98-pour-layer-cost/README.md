# Item 98. Track cost on inner layers with copper pours

The reference commit is `8f44be78`. Use KiCad 10.0.9 and ordinary pages on Lee's PC.
The PC is in use. These checks give no speed result.

## Checks

1. Compare the default session with the reference session for each of the 8 demos and 21 KRT boards.
2. Compare the connection counts and the new DRC violations with and without `--pour-layer-cost`.
3. Keep the same input, project rules and manual layer costs for each pair.
4. Check the input for pours. If the harness removes them, identify that run as a check of the inactive option.
5. Use a separate input with pours to check that the cost changes a route.

The route share of a layer is its new track length divided by the total new track length.
The inner share includes all layers between the two outer layers. The lengths exclude vias and fixed copper.
The reference route uses the same board without the automatic cost.
