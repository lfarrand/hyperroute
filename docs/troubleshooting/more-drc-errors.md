# More DRC errors

## Evidence

Keep the original project and the candidate in separate directories.
Use the same KiCad version, project rules and zone refill procedure for both.
Compare the reports by rule, object and position. For an audit finding, record the measured value and the limit.

## Probable causes

The candidate can have a new clearance error. The project rules or the zone fills can also differ.
A fabrication, assembly or electrical check can report a problem that KiCad DRC does not test.

## Safe next step

Locate each new error on the copy. Check the limit against the design and the fabrication process.
Correct the cause and repeat the applicable check. Run KiCad DRC again and check connectivity.
Keep the original if any new error remains.
