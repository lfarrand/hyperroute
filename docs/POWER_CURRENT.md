# Item 17 design draft: from a connection current to evidence on copper

Item 17 needs two answers for each load: what copper to request before search, and what
copper actually carries the load after import and refill. This draft specifies the boundary
between those steps. Decision 38 gives the intended production source of current; item 44
will have to establish the inference against independent board data. A test or an upstream
caller can supply a design current at this boundary today in a worked example. There is no
new board file format, command-line option or router feature here. [Item 17 and decision 38](PLAN.md)

## What the router can identify today

| Existing data | Consequence for item 17 |
| --- | --- |
| `Pad` has `ref`, `pin`, net index and copper shapes. `Net::pads` holds board-local indices. | Identify each endpoint by the exact net name and separate reference and pin strings. Preserve the DSN pin spelling. Resolve to board indices for this run only. |
| `Net::width`, `clearance`, `min_width` and `via` apply to a whole net. `apply_rule_floors` can raise width and clearance. `Layer` holds a name and a power flag. | Keep the class width, hard floor and clearance. A layer name or power flag supplies no copper thickness. |
| `NetPlan::w` drives the per-net search width, obstacle checks and occupancy stamps; neck-down has its own classes. `NetRoute` counts pin-to-tree joins and holds wires and vias per net. | A join number can change with routing order. A finished wire has a width and a layer, but no load identity. The planner and checker need the link from a demand to the copper it traverses. |
| `Plane` holds a net, a layer, an outline and windows. Plane fan-out can send a stub and via into an existing outline. `write_ses` emits wires and vias. | After KiCad refills, read the connected copper, including existing copper that survived routing. An outline, a via inside it, or a completed join count cannot establish a conducting path through the fill. |

See the [board types](../include/kr/board.hpp), [rule floors](../src/board.cpp),
[route results](../include/kr/router.hpp), [search plan](../src/router_internal.hpp),
[grid planning](../src/router_grid.cpp), [SES writer](../src/ses_writer.cpp) and
[KiCad round trip](../tools/kicad_roundtrip.py).

## Input to planning

Start with one declared operating case and one source pad per net. Each demand identifies
that case, the net, the source pad, a distinct sink pad, and either a supplied non-negative,
finite design current in amperes with its provenance and operating conditions, or
`unknown` with a reason. Define the current basis in the case (steady DC in the example).
A supplied zero is a known zero for that case. Missing demand data for another load is
unknown. Reject invalid numbers, duplicate demand keys, ambiguous or missing pads, and pads
outside the named net; report the offending identity. A new board revision must resolve
the identities again.

Associate each source-to-sink demand with its path in a proposed tree. Size a shared edge
for the sum of the demands using it in that case. If any is unknown, the edge's design
current is unknown; report any known subtotal separately. Other branches can still have
known currents. Recompute after any tree change, including repair. For multiple sources,
loops, parallel paths or unestablished simultaneity, mark the affected allocation unresolved
until a supported current-distribution model or an explicit allocation covers it. Never
assign an equal split by counting vias, paths or spokes.

With all currents absent, run today's route path with the same options and require the same
SES bytes. For a partly specified board, use ordinary board rules on an unknown-only branch
and mark its current check unassessed. Where the rule supports sizing for the known subtotal,
retain that width as a lower bound on a shared edge with an unknown contribution. Its total
current remains unassessed. A datasheet
maximum alone supplies no operating case.

## Width, via or pour before search

For a trace, the planner needs a named, versioned width rule accepting the current and its
basis, layer role (outer or inner), finished copper thickness on that layer, allowed
temperature rise and any other conditions required by the rule. Record units, rule domain,
assumptions and source. Preserve supplied copper weight in oz/ft² if that is what the
stack-up gives; converting it to finished µm needs a documented fabrication basis. Missing
stack-up, an unsupported current basis or an out-of-range lookup gives an unresolved width.

For the first trace candidate use the largest of the normal net width (board default when
absent), the matching hard width floor and the rule's required width on that layer. Round
up if a representable manufacturing width is needed. Keep clearance floors in force.
Search, stamping, repair and output must agree on the chosen width. Check every segment,
including neck-downs, against the current requirement and hard floor. Any permitted local
exception needs an agreed width and length rule. A layer change requires a fresh lookup
and a separate via check with actual span, finished hole and barrel plating. The DSN
padstack gives span and copper diameter and may give drill; it supplies no barrel plating.

Compare two explicit candidates before routing: a width-compliant trace tree, and a same-net
pour on a named layer with the stubs and vias still required. Record why each is feasible,
infeasible or unresolved, the connection obligations it serves, and how many trace joins
remain. A low-current many-pad net can save traces. A high-current net may have a legal
trace. If a pour is chosen to save traces, compare against the trace candidate for the same
pads and require fewer joins. The current threshold, admissible layers, local pour versus
whole plane, and selection between feasible candidates still need agreement.

## Evidence after routing and refill

For each demand keep its key, case, supplied current or unknown reason, chosen candidate
and rule inputs. Follow it from source copper to sink copper. Record any isolated pad.
For each limiting feature include its layer or span, location, demands using it, current to
check, required value, observed geometry and applicable rule. Bind the observations to the board
revision, imported session and refill used; replacing any of them invalidates that evidence. For example:

| Feature | Evidence needed |
| --- | --- |
| Trace, including a neck-down or fan-out stub | Width and extent on the imported board, layer thickness and the applicable width requirement. Report the smallest observed width per connection and per power net, and each local shortfall against that layer's requirement. |
| Via or via group | Padstack and span, finished barrel geometry and the applicable capacity criterion. Parallel barrels need justified load sharing. |
| Pad connection | Solid contact or the actual connected thermal spokes after refill, including their widths and thickness. Count only spokes reached on the conducting path. |
| Pour neck | A cut across the connected filled region between source and loads, its location, conducting width and thickness, and the demands crossing it. A hole or a stranded island contributes no width. A deficient cut can establish a shortfall. Passing one cut leaves other paths and necks to check. |

Keep the measurements of successive features separate. Compare each with its own criterion;
a wide pour cannot compensate for a narrow stub or an inadequate barrel in series.
A disconnected path or demonstrated shortfall fails. A missing criterion, unresolved load
split or unavailable refill geometry leaves the electrical check unassessed. Credit a pass
only for a connected path with every required comparison satisfied. Record refill connectivity,
new KiCad DRC violations and current adequacy independently.

## Worked example (synthetic, steady DC)

On net `RAIL`, source J1 pin 1 feeds U1 pin 1 and U2 pin 1 through one shared trunk and
two taps. Both specified loads run together. For this arithmetic example alone, stipulate
one outer layer of finished 35 µm copper and a lookup returning 200, 400 and 600 µm at
0.30, 0.90 and 1.20 A respectively. These three entries are fixture inputs with no thermal
or ampacity claim. The nominal class width is 150 µm. A matching hard width floor raises it to 250 µm.

| Copper | Current | Requested width | Example observation |
| --- | ---: | ---: | --- |
| Tap to U1 | 0.30 A | 250 µm | A 250 µm trace meets the example width. |
| Tap to U2 | 0.90 A | 400 µm | A 350 µm stub is 50 µm short. |
| Shared trunk | 1.20 A | 600 µm | A 600 µm trace meets the example width. |

The same tree served through a pour still needs a check at the shared cut. A single filled
neck measuring 500 µm across and 35 µm thick has 0.0175 mm² of cross-section. The full
1.20 A crosses it. That area is a measurement; the example has no pour-capacity rule.
The neck stays unassessed even if all three pads connect. If the 350 µm stub is
also on the chosen path to U2, its trace-width shortfall still fails that path.

Run the arithmetic with `python -m doctest docs/POWER_CURRENT.md` from the repository root.
The last two cases exercise a supplied zero and an absent load on the same trunk.

```pycon
>>> loads_mA = (300, 900)
>>> def trunk_mA(loads):
...     return None if None in loads else sum(loads)
>>> trunk_mA(loads_mA)
1200
>>> lookup_um = {300: 200, 900: 400, 1200: 600}
>>> [max(150, 250, lookup_um[i]) for i in (*loads_mA, trunk_mA(loads_mA))]
[250, 400, 600]
>>> 400 - 350
50
>>> from decimal import Decimal
>>> Decimal(500 * 35) / (1000 * 1000)  # square micrometres to square millimetres
Decimal('0.0175')
>>> trunk_mA((300, 0))
300
>>> trunk_mA((300, None)) is None
True

```

## Decisions and evidence needed to ship

- Agree which operating cases and current bases the planner must cover, and what to do with
  unresolved shared paths. Item 44 needs independently known connection currents to judge
  its eventual producer. The fixture supplies its two loads directly.
- Agree a width rule and its domain, layer stack-up and finished-copper tolerances, permitted
  temperature rise, treatment of short necks, and via capacity and sharing criteria. These
  are inputs to a sizing decision.
- Agree how to rank trace and pour candidates, how zones are produced and refilled, and how to
  assess spoke groups and cuts through a mesh. Board evidence must identify source and load
  locations, fabrication geometry, and the filled copper carrying each stated load.
- Item 17's qualification still needs Lee's boards: the disposition of each demand and power
  net after refill, zero isolated pour pads, zero new DRC violations, and adequate copper for
  every specified current. The worked example exercises accounting and units only.
