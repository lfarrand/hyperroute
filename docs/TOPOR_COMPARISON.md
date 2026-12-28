# TopoR: how it works, and what it does that HyperRoute does not

**Lee, 2026-11-23:** investigate <https://t.eremex.com/> in depth, cross-check its features
against HyperRoute, record the gaps, and record whatever can be learned about how it works.
The [audit of 26 December 2026](#the-gaps-numbered) gives the current status of all 15 gaps.
The original comparison below describes HyperRoute at `94b14aa`.
It uses [ARCHITECTURE.md](ARCHITECTURE.md), the README and [USER_GUIDE.md](USER_GUIDE.md).
The TopoR data come from the sources below. We did not run TopoR.

TopoR (Topological Router) is a commercial PCB router by Eremex (Moscow; the developers are in
Saint Petersburg). It is the "TopoR, Allegro/Specctra, Altium" row of
[OTHER_ROUTERS.md](OTHER_ROUTERS.md): not benchmarked here, because it needs a licence.

## The short of it

- **TopoR is a different kind of router.** HyperRoute searches a grid, and what it finds is the
  copper. TopoR first decides only the *topology* of each wire (which obstacles it passes
  between, in which order, on which layer) on a triangulation of the board, and computes
  geometry afterwards as a taut "rubber band": straight tangents joined by arcs round
  obstacles, at any angle. Everything it is known for follows from that split.
- **It optimises a complete board, we complete a legal one.** TopoR connects 100% of the nets
  in seconds, with design-rule violations, and then spends its time removing violations,
  length and vias. A stopped run is a complete board that may break rules. HyperRoute never
  emits copper that breaks a rule and reports what it left open. Neither is a superset of the
  other.
- **The feature gap is wide, and most of it is not the search.** Any-angle and arc geometry,
  several results to choose from, blind and buried vias, differential pairs, delay matching,
  BGA fan-out, pours, pin swapping, placement and moving parts on a routed board. Most of
  these are also on the list made the same day for KiCad Routing Tools
  (`docs/KRT_PARITY.md`, pull request #83, not merged when this was written).
- **Six of its mechanisms are worth a test here**, listed at the end with what each would cost
  and why it might fail. None is measured on this router.
- **Its speed and quality figures are the vendor's.** No independent benchmark of TopoR
  against a router we run was found. The one outside comparison (TopoR against Specctra on one
  board) is from the university that published its developers' textbook.

## What was read, and how far each can be trusted

| Mark | Source | What it is good for |
|---|---|---|
| **[site]** | `t.eremex.com`, `eremex.com` (products, features, autorouting advantages, compatibility, FAQ, downloads, how to buy, version history, the TopoR 7.0 news item), `eremex.ru` (the TopoR page of Delta Design, two lessons dated February 2026), all read 2026-11-23 | What the product claims to do, its prices and versions. Its numbers are advertising |
| **[manual]** | *User Manual TopoR 6.1* (July 2015, 167,000 characters, read through a summariser in two parts) and the table of contents of the 6.3 manual; *TopoR Design Language Reference* 1.1.3 (February 2015), the specification of its open file format | What the options are and what the program stores. The most reliable source for features |
| **[developer]** | O. Polubasov, "Routing in TopoR: a view from inside", *Electronics: Science, Technology, Business* 2010 no. 6; Yu. and S. Popov, "Calculation of the minimum path length wire in the printed wiring topological routing", *Sci. Tech. J. Inf. Technol. Mech. Opt.* 2012 no. 6 (82), read in full; S. and Yu. Popov, "TopoR 5.3: new features", *Electronics: Science, Technology, Business* 2012 no. 2; Luzin and Polubasov on BGA parts, *Sovremennaya Elektronika* 2008 no. 7 (excerpts); S. Sorokin on fan-outs, *Sovremennaya Elektronika* 2018 no. 1 (excerpts); Vorobyova and Knop, "TopoR 6.0", *Sovremennaya Elektronika* 2014 no. 3; the EDN article "Speed and improve PCB routing" (2013) | How it works. Written by the people who built it: accurate about the method, not evidence that the method is better |
| **[user]** | josh.com, "Adventures in autorouting" (2017) and its sequel on pin swapping (2018); a Medium post on routing a KiCad board with TopoR; a mikrocontroller.net thread on Eagle and TopoR (2010 to 2012); the DipTrace tutorial for TopoR 4.3 | How it behaves in someone else's hands |
| **[LETI]** | Sysoev, Sokolov and Tupik, *Izvestiya Vuzov Rossii. Radioelektronika* 2018 no. 6: TopoR against Specctra on one two-sided board | The only comparison found with numbers and a method. Its authors are at the university that published the developers' textbook on TopoR |
| **[secondary]** | Wikipedia's TopoR article; Grokipedia's | Pointers to the sources above. Nothing here rests on them alone |

Not reached: the TopoR 7.0 user guide (behind a login), so 7.0's fan-out and 45° chapters are
known from the news item and the articles only; Polubasov's "Global minimisation of the number
of interlayer vias" (2001) and Polubasov and Petrosyan's paper on choosing variants (2005),
known through his 2010 article; the three *OnBoard Technology* articles (the archive holds
only the magazine's frame); the developers' books (Luzin, Lyachek, Polubasov 2005; with
Petrosyan, BHV 2010); the two videos on eremex.ru (a 10-layer BGA board "in 30 minutes", and
Yandex's talk on the Yandex.Station board). Read through a summariser, not in the original:
the manual, Polubasov's article and the 5.3 article; a detail in those may be the
summariser's wording.

## The product today

- **Standalone TopoR stopped at 7.0.** Released 2018-06-01 **[site]**; the downloads page
  lists build 7.0.18508, and Delta Design's own manual (March 2024) names 7.0.18699 as the
  last standalone build. Wikipedia's "6.3.17875" is older.
- **It lives on inside Delta Design**, Eremex's own CAD, as one of the PCB editor's two routing
  modes since Delta Design 3.0 (2020) **[site]**. Delta Design 4.2 had builds in September and
  October 2026, and TopoR lessons were published in February and September 2026, so the
  router is maintained. A home edition of Delta Design (described April 2026) includes TopoR
  with up to 4 signal layers and through vias only.
- **Price** **[site, t.eremex.com, undated]**: 1,990 USD up to 4 signal layers, 5,990 USD up to
  8, 9,990 USD unlimited (32), each with a year of support. The 6.1 manual also lists 2- and
  16-layer licences.
- **Free versions:** Lite (saves and exports; "125 nets" by two users' recollection, not
  confirmed by any Eremex page read) and a trial or demo. Downloads need a registered login.
- **Windows only.** The FAQ says Lite runs under Wine and that Linux is planned; Delta Design
  4.0 is announced for Windows and Linux.
- **Limits** **[manual]**: 2 to 32 routing layers, 0.1 µm precision.

## What the site claims, line by line

| Claim on t.eremex.com | What stands behind it |
|---|---|
| "Instant routing" of 100% of wires | True by construction: the first pass ignores layers and geometry and allows violations (below). It is a complete *topology*, not a legal board |
| Design time reduced up to 10 times | A customer's letter: two weeks by hand against one hour (20 minutes of autorouting, 40 of editing), 432 vias and 5.11 m against 510 and 6.5 m **[site]**. One board, the vendor's telling |
| Signal delay equalisation alone, in a group, between groups | In the manual: delay rules in ps or ns per signal group, and relations between two objects with a lower and an upper bound **[manual]** |
| Automated fan-out placement, regular and irregular BGA, any angle | New in 7.0 **[site]**; the method is in the 2017 and 2018 articles, not read in full |
| Measuring dielectric permittivity of materials | **Nothing found** in the manual, the version history or the articles. Not explained |
| Real-time design rule check | "Online DRC" in the editor **[manual]** |
| Reduced crosstalk, improved EMC | The argument: no preferred direction per layer, so few long parallel runs, and room to widen gaps. The vendor shows one simulated board "almost 10 times better" **[site]**. No measurement was found, and users on the forum asked for one and got none **[user]** |
| Levelling the thermal resistance across the PCB | **Nothing found.** The manual's thermal settings are the spokes of a pour |
| Reduced risk of desynchronising differential signals | The argument is glass-weave skew: a pair that runs parallel to the weave for centimetres sees two permittivities; any-angle routing rarely does **[site]**. An argument, not a measurement |
| Shorter wires and fewer vias; fewer layers | The vendor's three tests against unnamed routers at the same rules: 1110 vias on 2 layers against 1619 on 8; 2832 against 3932 on 4; 1800 against 3301 on 4 **[site]**. (The same page's text gives 1235 and 1097 for the first board.) A Protel demo board: 2 layers for 8, 1144 vias for 2014 **[developer]** |
| The only autorouter that routes single-layer boards | A one-layer board routed with no jumper "in under a second" where a shape-based router completed 56.3% **[site]** |
| Compatible with SPECCTRA, PADS, P-CAD, Expedition, Eagle, Delta Design; Gerber, DXF, Excellon; an open format | In the manual, with a KiCad chapter (DSN out, session back) and a published XML format **[manual]** |

## How it works

### Two stages

The split is R. Bazilevich's (1970s): a **topological** stage that assigns each wire to wide
regions, fixing only its position relative to its neighbours, and a **metric** stage that
computes shapes under the design rules **[developer, Popov 2012]**. TopoR descends from
FreeStyle Router for DOS (1990s, two layers); work on it began in 1988.

### The model

- The board is cut into triangles by a **Delaunay triangulation**. Its vertices are points on
  what does not move during routing: pads, keepouts, polygons. A shape that is not round gets
  a vertex per corner, and more along long edges **[developer]**.
- A wire is a **sequence of triangulation edges it crosses**, with a layer per segment. No
  coordinates. One topology stands for every geometry that passes the same gaps, which is why
  the search space is far smaller than a geometric router's **[developer, Polubasov 2010]**.
- At most two wires cross at any point: the model's main restriction.

### Initial routing: seconds, complete, illegal

1. Wires are taken one at a time, wider first, shorter first among equals.
2. Each takes the shortest path over the triangulation with the clearances it needs; among
   such paths, the one with the fewest crossings of other wires.
3. **No layers, no vias, no exact geometry.** Wires simply cross.
4. Two repairs lessen the dependence on order: a pair of wires that cross twice is uncrossed
   (which can create new double crossings, so it repeats), and where two pins are declared
   equivalent, their nets are swapped if that removes a crossing. Every wire involved is then
   routed again.
5. Before optimisation, each segment is given a layer so that crossing segments lie on
   different layers. Vias appear where a wire changes layer.

Because this is fast it runs after every edit of the placement, so the designer sees at once
where the board is crowded **[developer]**. This is the "instant routing" of the site.

### Optimisation: descent over topologies

- **A step** rips up one wire and routes it again along a cheaper path. The solution space is
  a graph whose vertices are whole-board topologies and whose edges are such steps.
- **Path cost** is a weighted sum of about a hundred factors. Three are visible (length, layer
  changes, rule violations). The rest price what a path does to *other* wires: crossing a
  segment that has a via, wedging between two segments of another wire, how it meets a planar
  pad or a branch point.
- **The weights are not fixed and not the user's.** TopoR picks them per wire from the state of
  its surroundings and varies them within limits, to widen the choice of reroutes. The article's
  argument: no one cost function suits every board, or every part of one.
- **A separate evaluation function** compares whole boards: total length, violations, vias,
  with constant weights. Descent takes the neighbour that evaluates best, and stops in a local
  minimum.

### Getting out of a local minimum

- **Layer re-assignment as a "tunnel".** A global pass re-layers the segments of the whole
  board without touching any topological path. It cannot make the board worse: the via count
  only falls or stays. It lands the search far from where it stood. For two layers the
  minimum via count is found **exactly**; for more layers the problem is NP-hard and an
  approximate method is used, linear in the number of crossings, on one pair of layers at a
  time.
- Many assignments tie on via count (the article's example: 12 with 3 vias, of which 2 let the
  descent continue), so the tie is broken **at random**.
- It is rationed **by the clock**: TopoR waits at least as long as the last re-layering took
  before the next, so it spends at most about half the time.
- **Surfacing**: one wire, and the wires it crosses, may move to any layer. Other routers use
  this only after routing, to remove vias; TopoR uses it during routing to change the
  situation.
- A counter per wire limits vias bouncing between two wires.
- **Clinches** (since 5.3): a wire wrapped round another net's object, a sign of a local
  minimum that single reroutes cannot leave. Found on the triangulation by four tests: an edge
  joining two objects is crossed by a wire attached to one of them; an edge joins two objects
  of one net, is crossed by other nets, and the joining wire does not follow it; a wire
  crosses one edge more than once; two wires each wrap the other's pin. Removed by the
  cheapest local reroute **[developer]**.
- **Redundant via pairs** (5.3): for two neighbouring vias, test whether pulling aside the
  wires that cross the link between them, and doubling that link on another layer, removes
  one. Reported 5 to 10% fewer vias on the developers' multilayer test boards.

### Several results, not one

- Designers disagree on what a via is worth in millimetres of wire, so TopoR does not ask.
  Two evaluation functions differ only in the price of a via (very cheap, very dear); any
  price in between is a mix. Plot every solution found on those two axes: **only the corners
  of the convex hull are best for some price**. A new solution inside the hull is discarded;
  one on it is kept, and those it displaces are dropped **[developer]**.
- The table of variants shows length, vias, violations, "shrinkages" (places a wire had to be
  narrowed), time, round, and the **range of via prices in mm for which the variant is best**.
  The manual's advice is not to stop before 5 to 10 rounds, and it gives about 25 mm per via
  as the mark of a good result; the LETI paper calls that figure unsupported.
- The optimiser periodically drops its current board and restarts from a variant picked at
  random from the table.
- **Parallelism is between variants**: descents from different variants are independent and
  can run on separate cores **[developer, site]**. Routing across machines on a network was
  announced as planned in 2010 and is still worded as a possibility on the site. No thread
  count, scaling figure or setting was found in the manual.
- The first variant appears after one cycle or 20 seconds. The user decides when to stop.

### The metric stage: a taut string

For each wire, the question is the shortest curve that stays in its topological class and
keeps every clearance **[developer, Popov 2012, read in full]**.

- Every obstacle is reduced to **circles** at triangulation vertices. For a wire `w` passing a
  pad, the circle's radius is the pad's radius, plus the widths of the wires between the pad
  and `w`, plus the clearances between them, plus half of `w`'s width. So the wires nearer the
  pad push the farther ones out, each by its own width and rule.
- The shortest path round a sequence of left and right circles is found by the **funnel
  method**: tangents from the current apex to the next circle on each side narrow a funnel;
  when the right tangent would cut a left circle, the left tangent becomes part of the path
  and the apex moves onto that circle. The result is tangent segments joined by arcs.
- Which pads can influence which wire is found by a wave from each pad across the
  triangulation, absorbing the wires it meets, until widths and clearances can no longer
  enlarge the radius. Before 5.3 TopoR ignored pads far from a wire, and that produced
  violations.
- A wire must not sag between two circles of one long object: the distance to the edge joining
  them is checked as well.
- Cost: O(B F² log(B F)) time and O(B F²) memory, B bends and F pads, the same as Gao et al.
  (1988), but built iteratively.
- **Three shapes** from one topology: arcs, any-angle polylines (arcs approximated), and since
  7.0 a 45° shape, which the vendor says still had defects at release. Switching between them
  recomputes the copper and changes no topology.
- **Minimum and nominal** width and clearance: the minimum is for narrow places, the nominal
  everywhere else. Recomputing shapes with a larger nominal clearance spreads the wires into
  free space with no rerouting.

### After routing: the automatic procedures

Three families, each usable on the whole board or on selected wires **[site, lesson of
2026-02-17]**:
- **shape**: recompute as arcs, any-angle or 45°;
- **relaying**: reroute wires on their layer, or with a change of layer allowed;
- **shifting**: move vias only; vias with rerouting; parts, vias and rerouting. Vias and branch
  points go to computed best positions. Unfixed parts move to clear violations.

Because the topology is kept apart from the geometry, a part can be dragged on a routed board
and the wires follow.

### BGA parts

- For an n by n array with one wire between neighbouring balls, one layer suffices while
  4(n - 1) ≥ (n - 2)², that is up to n = 6 **[developer, 2008]**.
- Routing from the rim inwards loses eight channels with each layer; from the centre outwards
  the count stays constant. The EDN article's example: a 28 by 28 array needs 10 layers one
  way and 7 the other.
- Templates that rush every ball to the rim cost length and vias, and ignore balls of one net
  and unused balls. TopoR routes diagonally, shares one via among up to three balls of a net
  where cells are short, takes the two-pin parts under the component into account (6.1), and can
  put a blind via in the pad (6.0). The 6.1 manual limits the special treatment to rectangular
  arrays; 7.0's fan-outs add staggered and rotated ones.
- **Fan-outs can do harm away from BGAs.** The 2018 article shows a fragment taking over three
  times the area with fan-outs placed first, and recommends them for BGAs and for pins of
  power and ground nets only. The LETI paper found the same with Specctra: fan-outs raised the
  via count.

### Placement

Recursive bisection: the parts are split into groups assigned to halves of the area until each
part has a region, minimising the summed length of the nets' spanning trees; each pass starts
from the last, the best is kept, and the tool is described as suited to boards of medium
density **[site, lesson of 2026-02-19]**. It deletes the existing routing. A user found it does
not consider routing or pin swaps **[user]**.

## What users reported

- A complete board with no violation after about an hour at full CPU, where Electra left 4
  nets open, DipTrace's router 2, and a Freerouting fork ran overnight and left hundreds of
  violations. Complaints: wires meeting pad corners, export settings, and buying it at all
  **[user, josh.com, 2017]**.
- First usable results in 1 to 2 minutes; a 7-hour run improved little over a 30-minute one.
  Leftover markers were clearance warnings, fixed by nudging vias. Several readers disliked
  the look **[user, mikrocontroller.net]**.
- From KiCad: export DSN, route, import the session; pin swapping needed hand edits of the XML
  file and of the schematic afterwards **[user, Medium]**.
- **[LETI]**, example 3 of TopoR Lite's own examples, two-sided: TopoR's variants ran from
  8648 mm with 343 vias to 10626 mm with 212, each found within about 6 minutes. Copper area
  added by routing: 1883 mm² for TopoR, 3007 mm² for Specctra.

## Feature by feature

"Plan" names the item of [PLAN.md](PLAN.md) that holds a gap; "KRT list" means the row exists
on the KiCad Routing Tools page of pull request #83; "none" means nothing holds it.

### Routing engine

| Feature | TopoR | HyperRoute today | Gap, and what holds it |
|---|---|---|---|
| Representation | Topology on a triangulation, geometry computed afterwards | A grid of about a quarter of track plus clearance; the path found is the copper | A different architecture, not a missing option. `docs/research/grok-handover` proposed a topological mode; nothing in the plan |
| Angles | Any angle; arcs; 45° as a third shape | 0°, 45°, 90° on the grid; pull-tight to octilinear segments and 45° doglegs | **Any-angle and arc output.** Plan section 5 lists curved traces as left out on purpose |
| Completion | Always 100% connected; violations counted and worked down | Never a violation; reports what is open and why, pad by pad | The reverse trade. No mode gives a complete draft with its violations marked; `--explain-unrouted` is the nearest |
| Results per run | Several, the convex hull over length and vias, each with the via price it suits | One | **A choice of results.** Kept for later in plan section 5 ("several whole attempts in parallel") |
| Conflicts | Reroute one wire at a time under a perturbed cost; global re-layering; surfacing; clinch removal | Negotiated congestion over all nets, endgame, second chance, rip-up repair of depth 1 | No global layer re-assignment. Plan items 14 and 28 are where it would be tried |
| Vias | Minimised as a primary criterion, exactly for two layers within a topology | A via cost in the search; clean-up reroutes nets with vias | Plan item 16 (interf_u: 59 vias against Freerouting's 48) |
| Determinism | Random tie-breaks, random restarts, a clock-rationed pass, a user who stops it | The same session on every machine, platform and thread count; budgets in expansions | None: this is ours |
| Threads | Independent descents per variant, which can run on separate cores; no figures | Batches of nets within one negotiation, identical output for any thread count | Different use of cores. Theirs buys quality per hour, not time to first result |
| Stop at any time | Yes, with every variant so far | Yes: `--cancel-file`, `--time-limit-s`, the plugin's Cancel | None |
| Part of the board | Nets ticked in a list; "flexible fixing" keeps a net's topology (pad order, layer, vias) while its geometry may still move | `--only-nets`, `--only-parts`, `--reroute-nets`; existing copper is kept rigid and never moved | **Flexible fixing.** Moving neighbours aside is plan item 14 |
| Start from existing routing | "Reuse existing layout", "resume from current configuration" | Incremental routing, `--drop-dangling` | None |
| Single-layer boards | A mode per side that finds a one-layer routing or the fewest and shortest jumpers | [Item 503](USER_GUIDE.md#route-one-copper-side) tries copper alone, then insulated jumpers on either selected side | The search uses specified sites, surface pads and one schematic sheet |
| Rotated parts | Any angle, BGAs included | Read and checked by exact geometry; routed on the grid's eight directions | A pad row at an odd angle meets the grid badly ("no legal grid terminal"). Not measured |

### Geometry and rules

| Feature | TopoR | HyperRoute today | Gap, and what holds it |
|---|---|---|---|
| Width | Minimum and nominal, per net group and layer, priority by order of the rules | Class and per-net widths; `.kicad_dru` floors that only tighten | Per-layer widths; a nominal above the minimum. KRT list |
| Clearance | Minimum and nominal, between net groups, parts, and to the edge (wires and parts apart); widens to nominal where there is room | Class and per-net clearances, board minimums, edge, hole, hole to hole; a 10 µm margin | **Nominal clearance and spreading into free space.** Plan item 16 has "a pass that slides parallel segments apart" |
| Rules by region | Rules per area of the board with priorities (Delta Design) | No | KRT list |
| Neck-down | Automatic narrowing at a narrow pad or a bottleneck, counted per variant as "shrinkages" | `--neckdown-um`: narrow within a zone round the pad, all or nothing | A neck-down in a channel away from a pad; a count of them. Plan item 17 has the taper |
| Teardrops | A setting of the autorouter; written to the file | No | KRT list |
| Pad entry | Wires may meet a pad's rounded or sloped corner (6.2); "connect SMD pads directly"; "do not stretch to a polygonal pad's origin" | A wire ends on a legal grid terminal inside the pad | None as a feature |
| Keepouts | Wires, vias or both, by layer; placement keepouts | `wire_keepout` and `via_keepout` through the harness; keepouts as the DSN carries them | None |
| Layers per net | A rule assigns signal layers to nets | No per-net layer restriction | **Layer restriction per net**; none (KRT list has a per-layer cost) |
| Via type per net | A rule assigns via types to nets; "via on pin" per type | The class's via from the DSN (`use_via`) | Via-in-pad. KRT list |
| Blind and buried vias | Via types with a layer range; routed automatically since 5.3 | Through only | **Partial-span vias.** ROADMAP's "later"; KRT list |
| Rule check | Its own DRC, online and on demand | An exact clearance verifier before the session is written; KiCad's DRC is the referee | None |

### High speed

HyperRoute has none of this ([ARCHITECTURE.md](ARCHITECTURE.md), "Known limitations"; plan
section 5). KRT list holds pairs and length matching.

| Feature | TopoR |
|---|---|
| Signals | A source-to-receiver chain through wires *and series two-pin parts*, found automatically; pin pairs for nets with several receivers; buses found by name |
| Differential pairs | Found by naming rules; routed automatically as "zipped" pairs since 6.0, split automatically where they must part; width and gap per layer from an impedance rule; a mismatch tolerance; vias placed for both wires at a layer change |
| Impedance | A value per signal cluster. The 6.1 manual says it is for reference and is not checked against width |
| Delay rules | Match within a group to a tolerance in ps or ns (delay differs by layer, so length is discouraged); a relation between two objects with lower and upper bounds; an absolute delay; length inside the package can be counted |
| Serpentines | Drawn in a **trapezium of any orientation**, not a rectangle at 45° steps; gap between turns twice the width by default; target reached if there is room, else the longest that fits, with the shortfall reported in ps; automatic for every wire that needs it. Accuracy claimed: 50 nm |

### Packages, power, placement

| Feature | TopoR | HyperRoute today | Gap, and what holds it |
|---|---|---|---|
| BGA escape | Recognised and routed specially; fan-outs before routing since 7.0, staggered and rotated arrays included | `--escape-planner` (off by default): a stub and a through via per pin of a fine-pitch surface part. No ball array in the 8 demos | **A ball-array escape.** Plan item 15; KRT list |
| Plane nets | A net marked "inner plane" gets vias only; a rule assigns plane layers to nets | `--skip-net` with `--plane-fanout-um`: a stub and a via into the pour | None for the vias. Close to the same thing |
| Pours | Creates and fills them: priority, backoff, island removal by area, solid or hatched, thermal spokes (four wanted, a warning if fewer). Wires can be converted to polygons grown to the room available | Creates none; the benchmark strips them | Plan item 17; KRT list |
| Pin swapping | Pins marked equivalent are swapped during routing; an ECO file reports it. Vendor's example: 67 vias and 5.21 m without, 17 and 3.79 m with. Gate swapping is in the file format, marked not supported | No | **Pin swapping.** A session cannot return a changed pad net (KRT list, decision K1) |
| Placement | Automatic, whole board or an area | No | KRT list, decision K2 |
| Moving parts after routing | By hand with wires following; automatically, to clear violations | Parts never move | Needs a writer for part positions (K1) |

### Interfaces

| Feature | TopoR | HyperRoute today | Gap |
|---|---|---|---|
| Input and output | DSN in and session out, at the level of topology and rules; P-CAD, PADS, Expedition, Eagle; its own XML format, published | DSN in, session out; two KiCad plugins that carry the project's rules | None for KiCad |
| KiCad | By hand through DSN and session; arcs are best turned off for export | Plugins, one undo step, a selection, moved parts | None: ours is the closer fit |
| Manufacturing files | Gerber, drill, DXF, BOM | KiCad's job | Not a router's |
| Editor | Manual routing with push, suggested paths, FreeStyle | KiCad's job | Not a router's |
| Platform | Windows | Linux, macOS, Windows | None |
| Command line | None found in the manual | The command line is the product | None |

## The gaps, numbered

### Audit of 26 December 2026

Lee settled [decision 41](PLAN.md#3-decisions-for-lee) on 26 December 2026.
The audit compares the code at `b99eefc9` with items 1 to 414 and the proposed phases BE to BH.
The numbers in the table refer to the [plan](PLAN.md#4-the-items).
All 15 gaps have an item. No TopoR run forms part of this audit.

| Gap | Function | Code and earlier work | Remaining work |
|---|---|---|---|
| 1 | Any-angle tracks and arcs | Items 239 and 244 check geometry and output. Item 242 shortens routes with straight segments. Item 240 closed 241 and 245 without code. | Item 243 adds corner fillets. Item 496 selects tangents and arcs together around obstacles. |
| 2 | Differential pairs | Items 56 to 60 implement coupled routes, paired vias, delay and skew control. Item 368 limits narrow legs. | Item 408 covers delay across series parts. |
| 3 | Delay, length and serpentines | Items 58 to 60 and 69 cover pairs, groups and 45-degree meanders. | Item 497 fits serpentines in a trapezoid at any angle. |
| 4 | Blind, buried and in-pad vias | Item 66 checks via spans, drill pairs and permission for a via in a pad. | No separate item. |
| 5 | Ball grid array escape | Items 15, 55 and 70 cover the escape planner, lanes and dense arrays. | Item 84 covers complete array boards. |
| 6 | Copper pours | Item 68 adds native zones, thermal reliefs and plane connections. | Item 17 remains in progress. Item 237 covers isolated copper islands. |
| 7 | Choice of route by via price | Item 78 selects one portfolio result. | Item 280 lists the Pareto set. Item 498 gives the price intervals and ties on the lower convex hull. |
| 8 | Minimum and nominal clearance and width | Item 16 separates parallel tracks. Item 99 scales clearance by stage. Item 67 resolves rule limits. Item 499 adds [track targets](USER_GUIDE.md#track-widths-and-clearances) and reports each shortfall. | No separate item. |
| 9 | Flexible fixing | Items 6 and 139 protect existing copper. Item 233 removed the trial shove. | Item 500 permits a [single bend move](USER_GUIDE.md#move-one-bend-with-a-topology-lock) through the C++ API. KiCad locks stay rigid. |
| 10 | Pin and gate swaps | Items 65 and 70 cover board edits and the change report. Items 256 and 259 verify swaps of complete gates. Item 400 edits schematics. | Item 260 covers manual back-annotation. Item 501 applies the verified record to the schematic automatically. |
| 11 | Permitted layers for each net | Item 67 restricts layers by net or class. | No separate item. |
| 12 | Complete draft with marked violations | Items 62 and 63 explain open connections and show a route preview. | Item 279 shows one proposal. Item 502 checks all proposals together in a preview without Apply or export. |
| 13 | Automatic jumpers on a single-sided board | Items 67 and 68 cover layer restrictions and plane connections. A track on a second layer requires copper on that side. | Item 503 inserts physical jumpers and checks the circuit with the parts installed. |
| 14 | Teardrops, narrow channels, layer widths and regional rules | Items 67 and 68 cover layer and area rules and width reduction. Item 71 adds teardrops. Item 499 restores nominal width after a narrow channel. | No separate item. |
| 15 | Placement and motion after routing | Items 42 to 49 and 61 cover placement. Items 6 and 7 cover incremental routing. | Item 504 selects a small automatic move and adjusts the attached tracks. |

**Scope of the geometry work.** [Item 240](../bench/sweeps/2026-12-25_item240-free-angle-open/README.md)
examined 794 open connections on 29 boards. No connection required a free angle in either case.
Items 496 and 497 change the geometry of connected nets only.
[The corridor pass](../src/smooth.cpp) and [the length tuner](../src/length_match.cpp) supply the reference results.

**Scope of the route options.** The [portfolio](../src/router_portfolio.cpp) selects one result.
The [clearance report](../src/clearance_metrics.cpp) measures margins.
The [route guard](../src/route_tidy.cpp) protects locked tracks.
Items 498 and 499 use these functions.
Item 500 checks [native track geometry](../src/topology_lock.cpp) separately.

**Scope of the design changes.** The [swap contract](../src/swap_contract.cpp) keeps the terminals of a gate together.
The [change record](../src/swap_change_record.cpp) gives the forward and inverse changes.
The [schematic editor](../src/schematic_writer.cpp) can change a net name.
Item 501 handles a pin change with the same net names.
Items 257, 258, 261 and 262 retain the separate work on assignment and escape.

**Scope of the desktop work.** Phase BE covers manual trace moves and general synchronization.
Phase BF checks the design and assembly. Phase BG shows errors on actual copper.
Phase BH lets the user move a part with its tracks.
Item 504 selects the move automatically. Item 502 shows conflicts between proposed paths.

## What HyperRoute has that TopoR's pages do not claim

Not a comparison of quality, which only a benchmark gives. Copper that is legal whenever it is
emitted, with KiCad's own DRC as referee. The same result on every machine and thread count.
A per-pad answer to why a connection is open. Incremental re-routing of moved parts from
inside KiCad as one undo step. KiCad's custom rules carried into the router. Threads that
shorten one run. A command line, three platforms, and source under the AGPL.

## Ideas from how it works, as hypotheses

None is measured here. Each would be tested like any other candidate: all 8 demos, 0 new DRC,
identical output across thread counts, speed on Lee's PC.

1. **A crossing count as a routability estimate (plan items 11, 15, 38).** TopoR's first pass is
   a shortest path per net over a triangulation with the fewest crossings, in seconds, and its
   crossing count is a lower-bound flavour of "how many vias, how crowded". The crossing count
   of pad orders in [LITERATURE.md](LITERATURE.md)'s escape ideas is the same quantity. *Cost:*
   a triangulation and a per-net path, no geometry. *Test:* does the count per region predict
   where connections stay open on coldfire and video? *Why it might fail:* the bound is loose on
   boards whose trouble is fine-pitch pads, not crossings, which is what the completeness study
   found.
2. **Global layer re-assignment at a stall (plan items 28, 14, 16).** Keep every path's
   projection, re-layer the segments to minimise vias, then negotiate on. Exact for two layers,
   which interf_u has. *Cost:* a crossing graph of the routed board; a solver for two layers.
   *Test:* vias and open connections on every demo against `main`, the two-layer ones first.
   *Why it might fail:* on a grid a segment cannot change layer without a legal via site at each
   end, which the topological model assumes away; and TopoR breaks ties at random, where we need
   a fixed order.
3. **Keep the convex hull over length and vias (items 280 and 498).** Where a phase
   already yields more than one legal board (the escape planner on and off; clean-up before
   and after), report both with the via price at which each wins, in place of one default.
   *Cost:* almost none where the variants exist. *Why it might fail:* it gives the user a
   choice the benchmark cannot score, and more variants than two cost a full run each.
4. **Clinch tests as a clean-up check (plan item 16).** The four tests are properties of a
   finished board on a triangulation: a wire crossing the same gap twice, or wrapping a pad of
   a net it does not serve. *Test:* count them on today's sessions; if there are none, drop
   it. *Why it might fail:* negotiation plus pull-tight may leave none.
5. **A taut-string pass for any-angle output (gap 1).** The funnel method over circles of
   radius "pad plus the wires in between" is a complete recipe for turning a routed topology
   into the shortest legal any-angle geometry, and it is where TopoR's density comes from
   (four wires where an octilinear router fits three, by the EDN article's figure). Our
   pull-tight is its octilinear cousin, one wire at a time. *Cost:* large: a triangulation,
   wires ordered by gap, exact arc geometry, and proof against KiCad's DRC. *Why it might
   fail:* spreading by nominal clearance moves every wire in a channel together, which our
   one-wire-at-a-time verifier does not do; and a session may not carry arcs.
6. **Fan-outs only where they pay (plan items 15 and 29).** Two sources say fan-outs placed
   before routing raise vias and area except at BGAs and power pins. That agrees with item
   29's figures (the planner costs 119 vias on coldfire) and argues for choosing the pins,
   not for the planner by default. *Test:* already item 15's.

**Not for now:** varied cost weights, random tie-breaks and restarts, and any pass rationed by
the clock: each breaks the rule that the same input gives the same session. A seeded generator
and a budget in expansions would be the price of trying any of them.

## Could TopoR be benchmarked?

[Item 505](PLAN.md#4-the-items) covers the separate TopoR Lite comparison on the Windows PC.
The operator must confirm the license and the actual version limits before a run.
The manual gives no command line for this task.
The operator records the stop rule and the selected variant.
KiCad 10.0.9 checks the returned session against the original board.
The report must give a result or an exclusion reason for each of the 29 boards.

## Checks of 23 November 2026

- Checked: each row's HyperRoute column against `ARCHITECTURE.md`'s "Known limitations", the
  README's option table and `src/dsn_reader.cpp` (rotation, `use_via`, no `use_layer`).
- Not checked: any TopoR behaviour, by running it. Whether KiCad imports arcs from a session.
  Whether HyperRoute routes a one-layer board. Whether TopoR's 7.0 manual changes what the 6.1
  manual says. The Lite version's limits.
- The vendor's figures are quoted as the vendor's. Where two of its pages disagree (1110,
  1097 and 1235 vias for one board), all are given.

## Sources

Read on 2026-11-23.

- <https://t.eremex.com/>, <https://www.eremex.com/products/topor/>,
  <https://www.eremex.com/products/topor/features/>,
  <https://www.eremex.com/products/topor/competitiveadvantages/autorouting/>,
  <https://www.eremex.com/products/topor/competitiveadvantages/compatibility/>,
  <https://www.eremex.com/support/faq/>, <https://www.eremex.com/downloads/>,
  <https://www.eremex.com/howtobuy>, <https://www.eremex.com/news/1349.html>,
  <https://www.eremex.com/support/topor-version-history/>
- <https://www.eremex.ru/products/delta-design/topor>,
  <https://www.eremex.ru/knowleage-base/delta-design/lessons/ispolzovanie-avtoprotsedur-v-rezhime-topor/>,
  <https://www.eremex.ru/knowleage-base/lessons/upravlenie-avtorazmeshcheniem-v-rezhime-topor/>,
  <https://www.eremex.ru/society/news/vyshla-beta-versiya-topor-7-0/>
- Manual 6.1: <https://www.eremex.com/support/documentation/461750.pdf>. Format:
  <https://www.eremex.com/support/topor-version-history/Topor_Design_Language_Reference_1.1.3.pdf>
- Polubasov 2010: <https://www.electronics.ru/files/article_pdf/0/article_112_994.pdf>
- Popov and Popov 2012: <https://ntv.ifmo.ru/file/article/3839.pdf>
- TopoR 5.3: <https://www.electronics.ru/files/article_pdf/3/article_3174_794.pdf>
- Luzin and Polubasov 2005: <https://www.electronics.ru/files/article_pdf/0/article_918_375.pdf>
- TopoR 6.0: <https://www.cta.ru/articles/soel/2014/2014-3/3289/>
- Fan-outs, 2018: <https://cloud.cta.ru/iblock/62f/62f766f864f6afdf7dd60fe8b919b975/SE_2018_1.pdf>
- EDN 2013: <http://www.edn.com/design/pc-board/4425712/Speed-and-improve-PCB-routing>
- LETI 2018: <https://cyberleninka.ru/article/n/vybor-ratsionalnoy-protsedury-trassirovki-po-konstruktivnomu-kriteriyu>
- Users: <https://wp.josh.com/2017/10/23/adventures-in-autorouting/>,
  <https://wp.josh.com/2018/02/06/more-adventures-in-auto-routing-the-big-spin-swap/>,
  <https://medium.com/my-life-as-a-tinkerer/using-topor-to-autoroute-a-kicad-pcb-bf5ae47cdc7b>,
  <https://www.mikrocontroller.net/topic/174731>, <https://docslib.org/doc/12041078/topor-tutorial>
- Secondary: <https://en.wikipedia.org/wiki/TopoR>
