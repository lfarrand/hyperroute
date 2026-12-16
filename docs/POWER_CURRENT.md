# Item 17 design draft: from a connection current to evidence on copper

Item 17 asks what copper a load needs before search and what copper carries it after refill.
Decision 38 and item 44 cover the intended production source of current. This contract
starts where a caller supplies a current for a declared operating case. The worked cases
are public, synthetic inputs. Lee settled the v1 automatic-planes and current-sizing
contract on 2026-12-15, closing Step `W1`. [Plan](PLAN.md)

## Settled contract (Lee, 2026-12-15 — closes Step W1)

Lee locked four v1 decisions governing Automatic Power Planes (`Items 17, 65 [zone slice], 68`)
and current-driven copper sizing:

1. **Trigger:** Opt-in `--auto-planes` (auto-detects power/`GND` rails and high-current or
   high-fanout nets, plus explicit `--plane NET:LAYER` overrides; writes native `.kicad_pcb`
   zones; default 29-board DSN/SES baselines remain byte-identical).
2. **Topologies (v1):** Whole-board planes, multi-net split planes on inner layers, and local
   power pours (for example a solid `GND` plane on `In1.Cu` and split `3.3V`/`5V`/`12V`
   regions on `In2.Cu`), with signal routing avoiding thermal-spoke keepouts around
   plane-connected pads.
3. **Sizing & Copper Weight:** Geometric/rail-driven plane selection first (rail class, fanout,
   and width floor plus explicit overrides) paired with **IPC-2152** current sizing when
   currents are supplied (`10 °C` default temperature rise; per-layer copper thickness read
   from native `KiCadStackup::copper_layers[i].thickness_um` — e.g. `2 oz = 70 µm` — falling
   back to `1 oz` outer / `0.5 oz` inner only when the stackup omits copper weight and flagging
   the fallback explicitly; per-connection or per-net current supported).
4. **Emission & Verification:** Native KiCad `(zone ...)` outlines with thermal reliefs (and a
   solid-connect option for high-current pads), off-layer pad taps via short stubs and power
   vias (with optional hierarchical shared plane-via clustering `--plane-share R` for
   low-current pads, respecting per-pad IPC-2152 ampacity; `--plane-solid-nets` controls KiCad
   zone pad-connection style only and does not disable `--plane-share`), and automated KiCad
   `10.0.8` zone refill and DRC verification (`0` isolated or starved pads, `0` new DRC,
   auditing thermal spokes, vias, and pour necks).
5. **Production Hardening (PR 3, `P0-1`–`P2-7`):**
   - **Post-route pour-island flood-fill & automatic bridge stitching (`P0-1`):** Every emitted
     zone is rasterized against surviving foreign copper, drills, keepouts, sibling zones, and
     thermal-relief moats, unioned across layers using span-aware via connectivity and exact
     copper intersection, and deterministically bridged (1-via cross-layer, 1-layer/2-layer
     octilinear A* tracks, or last-resort via-in-same-net-SMD-pad stitch, each verified against
     `verify_routes()` with rollback). Nets with any unbridged pad island are marked incomplete.
   - **Disjoint multi-rail splits & soft inner split-plane transit (`P0-2`, `P0-3`):** Split
     outlines strictly forbid eroded clearance-buffer re-fill and open enclosed holes via a
     pad-avoiding slit so surrounded rails are preserved; dedicated whole-board reference planes
     (such as `GND` on `In1.Cu`) remain track-free (`WireKeepout`), while inner split/local
     layers accept bounded soft-penalized escape routing verified afterward by `P0-1`, and tiny
     scattered auto-split slivers are left to trace routing.
   - **Pre-flight starved-thermal solid upgrade (`P1-4`):** Direct thermal-relief pads with
     `< 2` unobstructed cardinal spokes reaching the main connected pour body are upgraded to
     lossless per-pad `(zone_connect 2)` overrides disambiguated by physical pad position.
   - **Safe 2-layer `--auto-planes` outer `GND` pour (`P2-7`):** On 2-layer boards,
     `--auto-planes` attempts an automatic `B.Cu` `GND` pour gated on `>= 25%` surviving
     coverage and `0` unbridged `P0-1` islands, cleanly rolling back to normal trace routing
     (and stripping unsafe pours on early stop/cancellation) otherwise.

## Identify terminals before assigning current

Bind a demand to a board revision, operating case, load identifier, net and two terminals.
Keep reference and pin as separate strings. Preserve the raw DSN net name and map it
uniquely to the native net on this board, accounting for KiCad escapes such as
`{slash}` (see `plain_net_name`). Reject collisions, ambiguous bindings and wrong-net
endpoints. Board indices, routing order and SES wire identifiers are local to a run.

A logical pin can have several physical contacts. For example, the reader can bind
Q1 pin 2 to both `2@1` and `2@2`. Keep the logical demand once and enumerate the
contacts. Bind each to native pad evidence on that revision (for example a unique native
pad ID verified against its reference, number, layer and position). Never replicate or
divide the pin current automatically. If the mapping or contact allocation is ambiguous,
record which checks remain unresolved. Rebind after a board change.
[Board types](../include/kr/board.hpp) · [DSN reader](../src/dsn_reader.cpp)

For every assessed net and case, reconcile the native/DSN pad inventory, including missing
network pins, before reporting any net-wide result.

| Terminal or input | Required disposition |
| --- | --- |
| Reference terminal | Identify the single distributing or collecting terminal and its direction. Account for each physical contact. |
| On-board non-root pad | Record supplied current, explicit zero, documented non-load for this case, or unknown with reason. An unlisted pad defaults to unknown. A test point or capacitor designation alone establishes no case-specific exemption. A non-load pad still has its ordinary connectivity obligation. |
| Outside, across the edge, or in a cutout (`PadPlace`) | List the pad and its placement classification even though routing counts exclude it. Reject a demand on it. Any exclusion from the electrical case needs an explicit reason. |
| Named pin in `Board::pins_not_found`, or missing from the native mapping | List net and pin. Reject a demand on the missing endpoint. Without an independently justified exclusion, the net inventory is incomplete and cannot pass. |
| Invalid supplied value or identity | Reject negative or non-finite magnitudes, self-connections and duplicate demand keys. Report the supplied identity and reason. Retain every rejection. A net or loop containing a rejected demand cannot pass. |

## Supply, return and operating cases

Declare the root of a tree independently of conventional current direction. On a supply
tree current leaves the single source and flows toward its loads. On a return tree the load
return pads inject current and it flows toward the single collector. Pair the supply and
return terminals of each load by load ID and case, using the actual circuit connections.
An omitted return leaves that loop unassessed. A shared return can carry contributions
from several rails. Declare their directions and concurrency before combining them.
Opposing flows, multiple feeds or collectors, meshes and parallel paths need a justified
allocation or distribution model.

Each supplied value records magnitude in amperes, current basis, provenance, and whether
it is a case value or a justified bound. Each case states which demands can run together,
their directions, and the operating and thermal conditions. On a unique tree path sum
magnitudes exactly only for simultaneous, compatible, same-direction steady DC. For a
known allocation an unknown contributor taints the edges it traverses. Keep the known
subtotal as a lower bound on demand there. If the unknown path cannot be bounded locally,
all potentially shared edges remain unassessed. A datasheet maximum alone supplies no load.

For uncertain simultaneity, item 44 may eventually supply compatible upper bounds.
Their sum can be used as a labelled conservative bound when an agreed rule supports that
interpretation. It supplies no exact operating current. Keep peak, average, RMS and DC
distinct. Pulsed loads, reversals and rapidly alternating modes need waveform, duty,
relative timing and a rule valid for their joint thermal exposure. Leave the affected
check unresolved while those inputs are missing.

For mutually exclusive cases that can each be evaluated as steady states, compute the
width requirement of each physical edge in each case under that case's conditions. Select
the largest required **width**, retaining the governing case. Apply the same all-cases
check to each via and pour using its own criterion. A known case can establish a minimum
or a failure. An unknown case prevents an overall pass. With no currents at all, use the
existing route and options and require byte-identical SES. On a partly specified board an
unknown branch retains ordinary board rules and any justified floor from known demand.

## Width, via or pour before search

A trace-width result names the rule and version, valid range, layer role, ambient
temperature, allowed rise and applicable thermal environment. Record the evidence and
units for the **finished** copper on each layer, including fabrication tolerances and etch
profile. Starting foil weight (oz/ft²), a CAD stack-up default and a nominal rectangle
alone provide no guaranteed finished cross-section. Record the source and conservative
geometry the rule accepts. Unsupported conditions, missing fabrication data or a lookup
outside its domain leave the width requirement unresolved.

Take the largest of nominal net width (board default if absent), all applicable hard
width floors and the electrical width envelope. Choose the smallest permitted manufacturing
width at or above it that is also representable at the SES resolution. For SES alone this
is the exact ceiling of required µm times `Board::units_per_um()` in integer ticks.
Verify the encoded ticks satisfy the floor. The existing writer uses `llround`. Select
the representable width **before** search and use it for clearance, stamping, repair and
export. Verify the imported native width too. Re-evaluate on every layer change. A stepped
neck-down needs an agreed local width and maximum length and must satisfy the hard floors.

Today's `NetPlan::w` is net-wide. Emission uses that width and the narrow fallback
`w_def_`; neck-down is unavailable when `Net::min_width` exceeds that fallback. Each net
selects one via padstack. Branch/layer widths, via arrays and mixed local pour/trace trees
need new planning support. Existing plane fan-out acts on a skipped net with a plane and
can place a stub and one via per eligible off-plane pad. Same-layer pad membership does not
prove a connection to fill. [Grid planner](../src/router_grid.cpp) ·
[Internal plan](../src/router_internal.hpp) · [Emission](../src/router.cpp) ·
[SES writer](../src/ses_writer.cpp)

Compare the trace tree with a pour candidate on a named layer, including every remaining
stub, landing and via. Record the served pads, required widths, remaining trace joins and
why each candidate is feasible, infeasible or unresolved. A pour chosen to save traces
must reduce joins for the same pad obligations. Reserve room for thermal spokes and apply
the governing clearance to neighbouring tracks, including high-voltage classes. Refill can
remove a spoke or narrow a neck to maintain that clearance. The DSN/floor translator
covers a subset of native rules. For example, an unconditional custom track-width minimum
is reported as unapplied, and a translated class floor has no layer selector. Retain rule
notes and check native rules under the board's project. [Rule floors](../src/board.cpp) ·
[KiCad harness](../tools/kicad_roundtrip.py)

Tie every demand to the actual copper it traverses, including retained copper. A pin-to-tree
join count in `NetRoute` carries no such mapping. Re-evaluate paths, allocations, widths and
clearances after repair, cleanup, smoothing, or incremental reuse changes geometry or
topology. If widening would invalidate clearance, discard that candidate and replan within
a deterministic budget, or report it unresolved. Never credit an unchecked in-place widening.
[Route results](../include/kr/router.hpp)

## What the refilled board can prove

The batch `import_ses` saves the imported board before refill. A DRC run using
`--refill-zones` or an in-memory `ZONE_FILLER` call alone leaves no saved refill evidence.
For qualification, bind the input board, SES, KiCad version, applicable project and custom
rules (including file hashes or explicit absence), case and sizing inputs to a **saved
native refilled board**. Reload that artifact and inspect its actual fill, pads, tracks and
vias. Score connectivity and DRC under the same rules and fill; a different refill
invalidates the evidence. SES contains wires and vias and cannot create the proposed zones.

Report each limiting feature's location, layer or conducting span, participating loads,
case, required value, observed geometry and criterion. Keep successive restrictions separate.

| Feature | What to inspect after refill |
| --- | --- |
| Trace or stub | Follow the imported path. Report the narrowest width per connection and power net, and each local shortfall against its layer and case requirement. Include taper length and retained copper. |
| Via and landings | Identify entry, exits and current in each conducting barrel interval. A full through-padstack span can exceed the interval carrying current. Check finished hole, minimum barrel plating, interval length, pads and connected landing copper at every transfer, including necks left by antipads and clearance. The DSN diameter and optional drill parsed from a name give neither finished-hole evidence nor plating. Parallel barrels need a supported split or conservative bound. |
| Thermal spokes | Identify connected spokes that join the pad to the served region, their widths, lengths and finished sections. Remove isolated spokes from the cut. An asymmetric approach can concentrate current in one spoke. |
| Pour neck | Identify a cut separating specified injections and withdrawals. Include *every* connected path crossing it, including other layers and vias where applicable. Record lengths, sections and which loads must cross. Exclude voids and islands. A narrow strip on one side of a hole alone cannot establish a whole-net bottleneck. |

A disconnected required path fails connectivity. A measured geometric violation of a
required minimum fails that rule. An electrical shortfall is established if a justified
**upper bound** on the aggregate capacity of an unavoidable cut falls below the known
demand (or a documented design requirement). This works for a spoke group, a via transfer
or a pour neck without assigning an equal share. A conservative estimate of *guaranteed*
capacity below demand alone establishes insufficient evidence of adequacy, not an upper
bound on actual capacity.

Adequate total area, a passing minimum cut and clean DRC cannot establish an electrical
pass for a mesh. Unequal path resistance, current crowding at entries and local heating
can govern. An affirmative result needs connectivity and a check of every series feature
in every required case, using a rule valid for a unique strip, an agreed conservative
bound covering the worst admissible sharing, or a qualified distribution and thermal
assessment with the actual terminals and fabrication inputs. A future item 45 DC solution
would still need an applicable acceptance criterion. Report failure for an established
shortfall, unassessed for missing evidence, and the separate connectivity, DRC and electrical
results. A failed feature remains visible even if other features are unassessed.

## Worked cases (public synthetic inputs)

J1 pin 1 supplies U1 and U2 on `RAIL`. In case **both**, the two steady DC loads draw
0.30 and 0.90 A together. Their return pads inject the same currents on `RET`, a separate
tree collected at J1 pin 2. Both trunks carry 1.20 A in their respective directions.
Omitting the return mapping leaves the load-loop check unassessed even if its supply passes.

For the width arithmetic only, stipulate one outer layer with a rectangular finished
35 µm section, nominal width 150 µm, a hard 250 µm floor, and the lookup below. At zero
the fixture requests no *additional* electrical width. These entries are synthetic.

| Copper in case **both** | Demand | Lookup | Requested | Observation |
| --- | ---: | ---: | ---: | --- |
| Tap to U1 | 0.30 A | 200 µm | 250 µm | A 250 µm trace meets this width. |
| Tap to U2 | 0.90 A | 400 µm | 400 µm | A 350 µm stub falls short by 50 µm. |
| Shared trunk | 1.20 A | 600 µm | 600 µm | A 600 µm trace meets this width. |

An apparent pair of 0.30 A and 0.90 A on a bipolar return with opposing directions falls
outside this sum. A pair of pulse-average readings also lacks the waveforms needed for a
thermal check. Neither case inherits the 1.20 A steady-DC result.

If **only U1** and **only U2** are instead the complete, mutually exclusive steady cases,
the trunk needs 400 µm under that same lookup. If U2 is unknown while U1 draws 0.30 A,
the trunk has a 250 µm known floor and no final electrical width. An unlisted third pad
has that same unknown disposition until classified, including on the return. An explicitly
excluded test point needs a case-specific non-load reason. A named missing return pin
rejects the demand even if the router reports every attempted join complete.

A 500 µm-wide obligatory pour neck in the ideal rectangular section has 0.0175 mm² of
copper. Its area alone gives no ampacity. For a *separate* synthetic cut example, stipulate
that two parallel bridges are the only crossing and have independently justified capacity
upper bounds of 0.40 and 0.50 A. Together they cannot serve 1.20 A. At 0.80 A those same
upper bounds leave sharing and adequacy unassessed. Likewise, if a through via connects
four layers but all current leaves at the second, check the first-to-second interval and
its landings. A second exit with unknown current split leaves the affected intervals
unassessed.

Run `python -m doctest docs/POWER_CURRENT.md` from the repository root. The example uses
integer mA for exact arithmetic (1 A = 1000 mA) and integer µm unless indicated.

```pycon
>>> from decimal import Decimal
>>> from fractions import Fraction
>>> from math import ceil
>>> both = tuple(int(Decimal(a) * 1000) for a in ("0.30", "0.90"))
>>> def edge_mA(loads):
...     subtotal = sum(i for i in loads if i is not None)
...     return subtotal, None if None in loads else subtotal
>>> edge_mA(both)  # same-direction supply tree or return tree, each checked separately
(1200, 1200)
>>> lookup_um = {0: 0, 300: 200, 900: 400, 1200: 600}
>>> def width_um(i):
...     return max(150, 250, lookup_um[i])
>>> [width_um(i) for i in (*both, edge_mA(both)[1])]
[250, 400, 600]
>>> width_um(900) - 350
50
>>> exclusive = [width_um(edge_mA(case)[1]) for case in [(300, 0), (0, 900)]]
>>> exclusive, max(exclusive)
([250, 400], 400)
>>> width_um(0)
250
>>> known, total = edge_mA((300, None))
>>> width_um(known), total
(250, None)
>>> tick_um = Fraction(1, 10)
>>> required_um = Fraction("250.04")
>>> nearest, upward = round(required_um / tick_um), ceil(required_um / tick_um)
>>> nearest * tick_um < required_um <= upward * tick_um, upward
(True, 2501)
>>> Decimal(500 * 35) / (1000 * 1000)
Decimal('0.0175')
>>> capacity_upper_mA = 400 + 500
>>> [capacity_upper_mA < demand for demand in (1200, 800)]
[True, False]

```

## Inputs still needed

Step `W1`'s v1 design choices (trigger, topologies, IPC-2152 sizing & stackup copper weight,
and native zone emission & refill verification) are now settled above (Lee, 2026-12-15). For
real-board qualification (`W4`/`W5`), Lee or the board designer still supplies per-board
operating cases, concurrent loads, supply and return terminals, direction, timing, and
treatment of unknowns, while the fabricator or board specification supplies finished copper
and hole/plating limits wherever they tighten beyond stackup nominal thickness. Item 17 stays
open until the per-connection and per-net checks hold on Lee's boards after refill, with zero
isolated pour pads and zero new DRC violations.
