# Item 395. Track ends after route tidy

The check ran on 26 and 27 December 2026. KiCad 10.0.9 found no new DRC errors and no open track ends after the change.
Each net kept the same number of open connections as the route without `--route-tidy`.
The 8 demos and 21 KRT boards gave these totals.

| Escape lanes | Open track ends before | Open track ends after | Open connections before and after | Edits before | Edits after |
| --- | ---: | ---: | ---: | ---: | ---: |
| Off | 3 | 0 | 834 | 4,036 | 4,036 |
| On | 7 | 0 | 825 | 3,735 | 3,730 |

Without lanes, the old router left one open track end each on `flat_hierarchy`, `kit-dev-coldfire-xilinx_5213` and `rp2350_fpga_eensy_prePlane`.
With lanes, KiCad found two on the ColdFire board and one on each of the other two boards.
It also found one each on `interf_u`, `lvds_converter_dualclk` and `orangecrab_ext_pll` with lanes.

Without lanes, the session for `orangecrab_ext_pll` also changed.
The new check rejected six more pad entry edits on that board. The router still made 127 edits.
KiCad reported no open track end in either session.
On the ColdFire board without lanes, KiCad reported one open via before and after the change, also with route tidy off.

## Arc contacts

The unit tests check an overlap of 1 µm, edge contact, a branch across an arc and a branch on a different layer.
They also check an open arc end, an arc between two straight tracks and a junction of two arcs.
The base accepted the four faults. The new router rejected all four and accepted the three legal contacts.

On the synthetic board from `tests/python/test_arc_fillets.py`, `--arc-fillets` alone gave identical board and session files before and after the change.
With `--route-tidy` and `--arc-fillets`, the router made eight pad entry edits and two arcs.
One and four threads gave identical board and session files.
KiCad found no DRC errors, open connections or open track ends on the native board or after session import.

## Method

The PC was in use. This check gives no speed result.
The old router used commit `3fbd1cfd`. The new router used the same source with the Item 395 change.
GCC 13.3 built both versions on Ubuntu 24.04 in WSL2. Both versions used ordinary pages.

For each board, `tools/kicad_roundtrip.py` removed the tracks and pours and exported one DSN with `pcbnew` 10.0.9.
Both versions used the same DSN and project rules.
The check used four threads with each combination of `--route-tidy` and `--escape-lanes`.
The new router also ran with one thread for each mode with `--route-tidy`.

The check compared each imported session with the board without tracks or pours.
It used the DRC error report for new errors and the report for all severities for `track_dangling` and `via_dangling`.
The check reused the DRC result for identical sessions.
All 58 sessions without route tidy matched the old sessions byte for byte.
All 58 sessions with route tidy matched between one and four threads.
The expansion count and the router connection count stayed the same in each mode.

## Data

[The results](results.json) give the counts and SHA-256 values for each board.
`plain` excludes escape lanes. `lanes` includes them.
The last digit of a session name gives the thread count. The name includes `tidy` when the option is on.

Each list of three counts gives the old route without tidy, the old route with tidy and the new route with tidy.
The two edit counts give the old and new totals with tidy on.
The two `refused` counts give the number of edits that failed the connectivity check before and after the change.
