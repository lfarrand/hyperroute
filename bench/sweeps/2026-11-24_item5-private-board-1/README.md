# Lee's first private board, 2026-11-24 (item 5, roadmap step 31)

This is the first private board tried for item 5. Neither variant passed. The board's rule
requires fewer than 103 open connections, zero DRC findings and both core islands intact.
The private board and raw reports stay on Lee's PC.

## Conditions

The trial used HyperRoute `d9a879a`, KiCad 10.0.8 and the project's own trial harness on Lee's
32-thread PC. Variant A kept selected fixed copper. Variant B also kept escape copper.
Each configuration ran once under a wall-clock limit. At the start and end of the five routes,
2 to 8 other containers were running and total CPU use ranged from 65% to 99%. These conditions
apply to every November 24 result below. Counts from a run that hit its limit depend on timing.

## Results

HyperRoute counted 1,421 connections to route. KiCad counted open connections after session
import and zone refill. The two tools count differently. Findings are KiCad's DRC findings,
excluding open connections and schematic parity. New vias are the routed total less the kept
total. Round trip covers export, routing, import and refill. Times are rounded to seconds.

| Variant | Limit (s) | Routed / 1,421 | Open | DRC findings | New vias | Expansions (billions) | Router (s) | Round trip (s) |
|---|---:|---:|---:|---|---:|---:|---:|---:|
| A | 600 | 1,065 | 358 | 0 | 547 | 1.85 | 605 | 617 |
| A | 1,800 | 1,112 | 309 | 0 | 590 | 5.44 | 1,568 | 1,582 |
| A, escape planner | 600 | 1,068 | 357 | 37 dangling vias | 615 | 1.92 | 608 | 620 |
| B | 600 | 1,044 | 400 | 162 dangling vias, 21 dangling tracks | 345 | 1.89 | 619 | 633 |
| B | 1,800 | 1,198 | 247 | 123 dangling vias, 21 dangling tracks | 481 | 5.65 | 1,639 | 1,652 |

All three 600 s runs hit their limit. Both 1,800 s runs finished before theirs. Their router
reports record 22 passes without progress for A and 28 for B. Every run cut at least one core
island. Every run preserved all kept tracks and vias and had zero schematic parity findings.

In B at the longer limit, 73 of 144 findings match the prepared board one to one by kind and
position within 1 µm. These comprise 21 dangling tracks and 52 dangling vias. The other 71
were dangling-via flags on kept vias. Why KiCad first flagged those 71 after routing is **unknown**.

In a separate five-net probe, four nets gained copper. The trial author's inspection found
contact with a kept via on all four. The harness scored zero joins. Its test needs a new track
end within 1 µm of a kept via centre **or a kept track end**. It also rejects a join if a new
track end meets an escaped pad. Contact inside a via pad can miss the endpoint test.

## Earlier comparison

The private project's November 18 verification report gives these figures for its two-core
cloud run of HyperRoute `d51f4a7`. They are historical reported observations. The machine and time limits affect
how much work finishes, so these trials cannot establish a speed change or isolate the effect
of a router change.

| Run | Open | DRC findings | Core islands whole | Round trip (s) |
|---|---:|---|---|---:|
| A, 600 s limit | 670 | 3 dangling tracks | yes | 650 |
| A, 1,800 s limit | 533 | 2 clearance, 2 mask bridge, 2 dangling tracks | no | 1,848 |
| Project's control router | 103 | 0 | yes | 6,009 |

The earlier trial reported that B could not run through the kept escapes. The new probe
demonstrates a join on four nets. It does not establish that every kept escape can be used.

## Where the router lost connections

Each column counts nets by the first reason in the router report for that loaded run.

| First reason | A 600 | A 1,800 | A planner 600 | B 600 | B 1,800 |
|---|---:|---:|---:|---:|---:|
| Other nets blocked the route | 45 | 168 | 87 | 43 | 68 |
| Time limit | 121 | 0 | 73 | 83 | 0 |
| Verifier removed the net for via-hole spacing | 41 | 34 | 37 | 20 | 21 |
| No path even without other nets | 2 | 3 | 5 | 32 | 37 |
| No legal grid terminal | 9 | 9 | 9 | 9 | 9 |

The verifier cited a pour net in 38 of 41 removals for A at 600 s and 33 of 34 for A at
1,800 s. For A with the planner the share was 33 of 37. For B it was 16 of 20 and 12 of 21.
The trial applied a 500 µm hole-to-hole floor to all holes. Test whether the search and verifier
apply that floor consistently near existing vias. The trial did not measure how many connections
a fix would recover.

All five reports give one worker. In automatic mode HyperRoute starts with the hardware
thread count (32 here). On this 59-million-node grid, the default 2,048 MiB scratch budget
limits the number of search contexts to one. The calculation reserves 14 bytes per node
before dividing the remaining budget by the estimated cost per context. See
`src/router_search.cpp` and `include/kr/router.hpp`. No larger-budget run was made.

## Open features at `d9a879a`

- The project needs a hole-to-hole floor for different nets only. The round-trip tool can
  import an unconditional hole-to-hole floor. Its conditional rule path does not carry this
  rule. See `tools/kicad_roundtrip.py` and `include/kr/router.hpp`.
- A net-specific keep-out on a single layer would let the board protect its core islands.
  The `Keepout` type in `include/kr/board.hpp` has a layer and a kind but no net selector.
- HyperRoute lacks differential-pair routing and length matching. Keeping existing pair
  copper let this trial run without testing either feature.
- Congestion remains in scope for items 14, 15 and 39. Worker memory falls under items 12
  and 31. The trial leaves board selection and publication permission under item 5 open.
