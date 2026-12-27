# KouRoute source review, 27 December 2026

KouRoute can run as a separate, headless comparison router. Test its adapter before enabling a
workflow job. Its two demos passed here. They do not establish how it routes the public suites.
The most useful placement result was a warning. A placement with shorter estimated wires and fewer
crossings had more contested cells and used five more vias in the final route.

## What was checked

- [FabScene, 27 December](https://fabscene.com/new/make/kouroute-kicad-autorouter/) reports
  publication on 26 December, the one-command route and DRC, delivery to a separate file, the
  four-layer example and the cost of vias in pads. The author supplied the figures. The article
  describes routing after placement. The source now includes a separate placement command.
- `git ls-remote https://github.com/kouhei1970/KouRoute.git` returned only `HEAD` and
  `refs/heads/main`. Both pointed to [`10170372f1c07a463fe13bb1a7ac945bcac44322`][tree].
  The checkout gave the same ID and a commit time of 13:08:50 UTC on 27 December.
  [The version file][version] says 0.2.0. The first commit, [`225a3de494704e5fe17708e50b811684de281aae`][first],
  says 0.1.0. Neither version was a tag. The [tags page][tags] and [releases page][releases]
  showed no tags, published releases or release assets. The public REST calls returned HTTP 403
  at the rate limit. The ref check and the GitHub pages supplied the evidence.
- HyperRoute base [`59002284c6cc924c28c54bcbd0c85ea4669add48`][base].
  The cross-check used the [plan](../../PLAN.md), [architecture](../../ARCHITECTURE.md),
  [router comparison](../../OTHER_ROUTERS.md), [literature](../../LITERATURE.md),
  [benchmark protocol](../../BENCHMARKS.md) and the source files named below.
- Parallel CLI 1.1.0 ran [the saved prompt](PROMPT.txt) with `research run --processor ultra --text`.
  [Run trun_a9856c03704240288664dd7c1e7d7966](https://platform.parallel.ai/play/deep-research/trun_a9856c03704240288664dd7c1e7d7966)
  completed. [REPORT.md](REPORT.md) has one metadata comment followed by the complete Markdown
  output from `research poll` with LF line endings. The report is secondary evidence.

## Windows checks on the reviewed source

Built both [C99 programs][make] outside HyperRoute with MinGW GCC 16.2.0, `-std=c99 -O2` and
`-lm`. Used Python 3.15.3, NumPy 2.5.5 and `kicad-cli version` 10.0.9. The PC was in use.
These are functional checks. No timing comparison, WSL, editor, SWIG or new package was needed.

For each original example, used `python kouroute route` on a private copy with its own JSON,
an explicit output and `--no-render`. The input board bytes stayed the same. The output project
matched the input project byte for byte. For the third run, used `place --jobs 1` with the same
four-layer JSON and the default six seeds, then `route` on the placed copy. Both SVGs were written.
Ran a separate `kicad-cli pcb drc --refill-zones --all-track-errors --format json` on each output.

| Upstream input | Open before | Open on recheck | Violations on recheck | Track pieces | Vias |
|---|---:|---:|---:|---:|---:|
| demo_2layer | 31 | 0 | 0 | 147 | 17 |
| demo_4layer | 116 | 0 | 0 | 767 | 113 |
| demo_4layer after placement | 116 | 0 | 0 | 787 | 118 |

Track and via counts come from the driver. The two recheck columns come from the fresh KiCad reports.
These are upstream examples with their own settings. The four-layer file requests a GND plane,
outer pours and a narrower retry width for +3V3. This is outside the common benchmark policy.

The placer selected seed 3 for 24 movable parts. It reported no overlap. Its wire estimate fell
from 523.8 to 466.7 and crossings fell from 100 to 62. The input had 9 contested cells.
Seeds 1 through 6 had 28, 45, 20, 43, 31 and 20. All seven trials reported zero blocked connections.
The tool warned that the input looked easier to route. It still wrote a seed. Keep the input in
the candidate set in item 552.

### Two small routing checks

- The upstream `test_board.py` and `test_place.py` passed. [`test_pfr.py`, line 36][wall]
  failed with `AssertionError: the nets should overlap at first`. Recreated its 120 by 80 grid,
  three gaps, 0.05 mm pitch and three equal-size nets in a separate input. Order 1, 2, 3 had
  zero conflict cells on pass 1. Order 2, 1, 3 had 42 on pass 1 and zero on pass 3. An independent
  path check found all endpoints, no wall crossing and centre spacing above 0.2 mm in both cases. The test assumes a particular first pass. The input order matters on this build.
  This does not identify the result of another C library's sort.
- The report asks what happens if one terminal search fails. Ran `pfr --iters 1` on a 9 by 3
  one-layer grid. Pitch was 1, margin 0, track reach 0.1, via reach 0.2 and layer cost 1.
  Every mask started at zero. The wall used owner value -1 in the track mask. One net had single-cell terminals on row 1 at columns 1, 4 and 7, numbered
  from zero. With no wall, the router emitted both links and reported zero failures. With a full
  blocked column at 3, it emitted only the 4 to 7 link and reported one failure. Both processes
  returned 0. [Lines 276 to 287][treeadd] add a failed terminal to the next source set. The
  second path can thus start on a separate island. The failure remains visible. This tests the
  C engine only. It gives no evidence of a false clean result from KiCad.

## Source findings

### Board, rules and user workflow

The [Japanese README][jp], [English README][en] and [build file][make] specify Python 3.8 or
later, NumPy, a C compiler, make and KiCad. The normal build makes `pfr` and `kpl` with the
math library. The [driver][driver] looks for either program with or without the Windows suffix.
It exposes `route`, `place`, `drc` and `render`. There is no DSN or SES step, IPC client,
editor toolbar, interactive selection, undo stack or GPU kernel in this tree. The [agent guide][guide]
describes operator steps. An AI service is not a runtime dependency.

[Board I/O][board] uses a Python S-expression reader. It retains source text around changed
records and makes UUIDs for new objects. It reads project minima, net assignments, patterns,
priority and class defaults. [Settings][config] add layer selection, net patterns, per-net
sizes, skip lists and an optional retry width from cycle 2. The grid builder does not evaluate
the full `.kicad_dru` language. The driver copies the project and custom rules beside each board.
Missing project data can cause a run with defaults. Do not permit this substitution in a comparison.

[The DRC bridge][drc] checks for `--refill-zones` and selects the CLI by capability.
It can fall back to Python with `pcbnew`. The author lists CLI checks on KiCad 10 and an 11
development build, plus the Python path on 7 to 9. Only 10.0.9 was checked here.
The driver requests JSON, millimetres, warnings, errors, all track errors and zone refill.
It saves filled start and final boards. It checks for the report file and reads its lists.
Require a valid process result and complete independent reports in the adapter.

The default output has a different name. The driver rejects the same absolute path string.
It clears all tracks, arcs and vias by default, without a lock exception. `--keep-tracks`
keeps the initial IDs fixed for cleanup. A skip pattern alone cannot protect copper from the
initial clear. Use a fresh directory per run. The driver writes cycle boards, grids, routes,
conflict coordinates, logs, DRC JSON, summary JSON and optional [layer SVGs][render].
Verbose mode prints each iteration. These files aid diagnosis. An interrupted work directory
has no guaranteed final result.

### Grid, search and negotiation

- [The exporter][export] uses a 0.05 mm grid with a 0.02 mm extra margin by default.
  It rasterizes pads, holes, existing copper, graphics, outline edges and keepouts.
  It builds separate track and via owner maps plus a via exclusion map. A wide net checks
  an additional disk around the cell. Same-net items that share cells form one terminal.
  A blocked pad can get a centre-line exit. [The C reader][engine] can also reclaim contested
  terminal cells. A grid path still needs exact checks.
- Configured plane layers normally leave the routing set. The driver adds a missing plane zone.
  Filled polygons set bits in an eight-plane mask. Each eligible terminal searches for a legal
  through via above that net's fill. A plated hole or a via can suppress a fan-out attempt.
  This does not prove a connection to a particular island. Fixed zones can count as copper.
  Other pours can refill around tracks. The driver adds requested final pours after selection.
- [The C search][engine] sorts plane nets first, then by increasing half-perimeter of the
  terminal box. Equal values tie. It grows from the first terminal. It compares the first cell
  of each remaining terminal with sampled tree cells, then searches from the tree to the chosen
  terminal. A* uses eight planar moves, a diagonal corner check, an octile estimate to the
  target box and through-via transitions. The binary heap compares the estimated total cost only.
  Plane search uses a zero distance estimate and an extra goal state.
- For a track step, cost is distance times (layer cost plus cell history) times
  (1 plus present weight times occupancy). Outer and inner defaults are 1.15 and 1.
  A via costs (10 plus mean layer history) times the same form of congestion factor.
  Its occupancy sums the per-layer maxima. Each net contributes once per stamped cell per map.
  The search checks the fixed masks, the landing for a layer change and spacing from other vias of the net.
- The present weight starts at 0.5, grows by 1.5 and stops at 2,000. Track history grows
  by 0.3 per excess claim. A contested via adds 0.3 on each layer. Later passes normally
  retry only failed or conflicting nets. `reroute_all` overrides this. `greedy` instead
  forbids overlap, removes each route on restart and tries failed nets first.
  The best inner score is conflict cells plus 50 per failed connection. The defaults allow
  150 iterations, 6 million expansions per search and a 600 second limit checked between passes.
  The C search is serial. Tied sorts, random output UUIDs and time cutoffs preclude a byte
  identity assumption.
- [Cleanup][clean] matches listed violation types and dangling objects by UUID, excludes fixed
  IDs, removes affected pieces and prunes loose ends. It can repeat six times in a cycle.
  The driver selects by open count, then routing errors. From cycle 3 it removes movable
  non-plane nets near open endpoints. The initial 1 mm radius grows by 0.5 mm on a stall.
  A better candidate resets it. The default limit is eight cycles. The final exit status
  tests opens and the named routing errors only. Other errors and warnings can remain.

### Placement

[The Python front end][place] selects unlocked two-pad surface-mount parts by reference or
footprint. It excludes odd angles and parts with local zones. It keeps the side, supports
quarter turns and refuses existing tracks unless the operator requests their removal.
Mirror detection checks side, footprint, position within 0.08 mm and rotation modulo a half turn.
It forms complete pairs or groups of four about selected axes. An incomplete match can leave
a part on its own. This is a geometric heuristic. It cannot certify electrical symmetry.

[The C placer][placer] uses simulated annealing. It moves, turns and exchanges groups. It uses
a Prim tree with octile distances and a side-change cost, crossing counts, gaps, alignment,
IC escape space, nearest supply capacitors and excess distance to a partner. It spreads edge
demand over boxes and charges for pad and via space on 1 mm tiles. It updates affected nets
and finishes with a search for free positions. The Python code estimates capacity from board
area, layers and fixed copper. It can infer supplies from planes, plus signs and bypass capacitors.

The front end can run independent seeds and trials in a thread pool. It tries the input and
eligible candidates with eight routing passes at 0.1 mm, with a 90 second inner time limit.
The trial uses board outlines in place of real zone fills. It uses the last logged conflict
count plus 200 times the failed count plus five times the placement distance penalty.
It prefers seeds without hard errors. If none qualify, it can still write a placement and
signal overlap. It ranks the seeds only. The input supplies a comparison. Never promote
trial copper or use the trial as a DRC result.

### What the author measured

[The README][en] reports 116 opens reduced to zero on a 34 by 26 mm four-layer demo in about
four seconds. The author attributes the demo times to KiCad 7.0.11. The six-layer
`kouesc_hard` comparison used KouRoute 0.1.0 and KiCad 10.0.8. The uniform 0.1 mm case gave
zero opens for KouRoute and Freerouting and two for KiCad Routing Tools. Of 740 KouRoute vias,
410 were in pads. Freerouting had 499 vias, none in pads. The layout had already been improved
with KouRoute. The wider-track run stopped Freerouting at a time limit. Do not rank routers
from these data. The separate placement example reports 211 moved parts and 765 to 645 vias.
The author reports no powered hardware check. The motor board lacks its high-current copper.

The stated limits include through vias only, no pair routing, length matching, current sizing
or automatic thermal via arrays, and no support for scaled footprints or copper ellipses.
I found no bus ordering, impedance, skew or return-path solver in the route code.
Treat support for imported partial-span vias and unusual pad stacks as unverified.

## Which ideas change the HyperRoute plan

The item numbers below refer to the [base plan and the new proposals](../../PLAN.md#4-the-items).
An earlier item can cover part of a method even if the option is off by default.

| KouRoute feature | HyperRoute evidence and decision |
|---|---|
| A*, heap, grid, disks, history and selective retries | Items 9, 10, 12, 13 and 28 and [router_search.cpp][search] cover these. Retain the exact checks, safety margins, stable ties and expansion budgets. Avoid a new pitch or weight sweep. |
| Plane-first ordering, sampled nearest tree and retries of failed nets first | Item 33 measured pin order. [The current search][search] caches Prim distances. Keep Prim. On long nets with hundreds of pads, first measure how often a tree sample changes the choice and what the distance scan costs. Use the greedy restart and full reroute as external controls in 547. Compare opens and work at equal limits before a new internal variant under 135. |
| Track and via occupancy, different layer prices | Items 66, 87 and 98 cover spans and cost policies. The normal via transition in [router_search.cpp][search] prices the landing cell with the larger occupancy. Test history across the span separately in **549**. |
| Plane mask, drops, fixed zones, fills and new pours | Items 17, 68, 94, 237 and 448 already cover this space. [Plane fan-out](../../ARCHITECTURE.md) searches to a legal via in a pour. Keep the island and refill checks on split planes, especially on high-layer power boards. |
| Board reader, project classes, patterns, retry width and pad escape | Items 56, 67, 70, 90, 164, 385 and 499 cover native data, local necks and limits. A narrow retry must meet all rule and electrical floors. Do not copy the contested-cell exception. |
| Kept or skipped nets, deletion by DRC identity, expanding rip-up near opens | Items 6, 14, 53, 108, 122, 236 and 275 cover selection, blockers and disagreement reports. **548** uses fresh KiCad object identities after refill. Compare a bounded local retry with a wider window on crowded pin fields. Reject arbitrary whole-net deletion. |
| No special pair, bus, tuning, via protection or current engine | Retain items 49, 55 to 60, 66, 70, 131, 189, 190 and 267. In **547**, disclose via-in-pad use and unsupported electrical constraints separately from completion. |
| Headless route, logs, JSON, side-by-side SVGs, generated work directory and agent instructions | The CLI, [user guide](../../USER_GUIDE.md), items 63, 85, 86, 171, 276 and 277 already support inspection, review, recovery or a richer editor flow. The outside process belongs in **547**. |
| Location of disputes as negotiation proceeds | [The author's illustration][method] compares passes. The C program saves a conflict file with its best route. HyperRoute stores counts, boxes and hashes in [router_negotiate.cpp][neg]. Items 28, 85, 209, 279 and 502 do not give an offline sequence of exact conflict positions. Add **553**. |
| Annealing, turning and swapping small parts, alignment, proximity and supply inference | Items 46, 102, 125, 195, 299, 302, 328, 336, 348, 350, 376, 464 and 468 already specify placement, legality or rules. Use the same input poses and limits to compare candidate generators under **552**. |
| Simultaneous reflected moves | A row or a shared board side leaves position and pad roles open. Add explicit two- and four-part reflection constraints in **550**. |
| Capacity after subtracting pad and via demand | Item 11 acts during routing. [Placement evaluation][eval] uses a wire demand estimate. Test mobile pad demand and distinct legal via sites in **551**. |
| Coarse negotiated trial for several placements | Items 49, 61 and 178 evaluate real routes. [The placement loop][loop] can route held copper. **552** tests how well a short trial selects candidates before a full route. Include dense layouts where proxies disagree. |

Phase BN, wave 55, covers items 547 to 553. Item 509 concerns side relations.
Item 550 checks reflection within a side.

## External benchmark decision

**Feasible as a separate process.** [The registry][registry] already builds external routers,
records the revision and provides a native GridLess adapter. [The round trip][round] accepts
`{pcb}` and `{pcb_out}` and can score a usable file from a template after a nonzero exit.
[The benchmark][bench] loads the manifest. [The workflow][workflow] has a router matrix, a second
router list in the summary job and a 1,200 second per-board cap. There is no KouRoute entry.

1. Update the external checkout to its latest revision before a block. Record that SHA, compiler,
   Python, NumPy, KiCad, settings and file hashes. Build outside HyperRoute. Disable network access
   for the actual runs. Use a fresh private directory and invoke the Python driver by absolute path
   with `route {pcb} -o {pcb_out} --no-render`. Use a separate work directory for each attempt.
2. Stage the matching project and custom rules beside the stripped board. Keep a separate trusted
   copy. Compare before and after. Keep the original placements, restrictions, widths, via policy
   and pour treatment. Disallow added zones and retry widths unless equivalent rules apply to
   all arms. Use `--keep-tracks` for protected inputs and test preservation. Exclude incompatible
   cases explicitly. Keep placement outside the route comparison.
3. Enforce the limit on the entire process tree including KiCad. Keep exit code, logs, complete
   result, final DRC and raw output. Reject stale or incomplete files. A timeout without a
   final board is unscored. Distinguish a valid partial result from a failed launch or check.
   KouRoute includes internal DRC work in its process. Shared runner seconds give no speed result.
4. Check the original and returned board with the same KiCad 10.0.9 rules and refill policy.
   Verify protected objects, outlines, pad groups, net membership, new findings by identity,
   track length and vias in pads. Flag a truncated report. Require zero new violations.
   Compare repeated canonical copper hashes and scores with the item 238 helpers. Preserve
   raw hashes as well. A change of UUID alone can change a file hash.
5. Start with the 8 installed demos and 21 KRT boards. Give each board a row. Check build,
   missing-input and partial-output classification before enabling both workflow lists.
   Separately fetch and validate [the 19 complex boards][complex] against their [manifest][manifest]
   and [source records][sources]. They span 4 to 12 layers. Check Git LFS objects, byte counts,
   hashes, licences and project files before routing. Use separate jobs or shards only after
   measuring peak memory and whole-job limits. No complex board is a substitute for a KRT board.

**Size check.** [The C allocations][engine] on a platform with 4-byte floats and ints and
2-byte shorts require about `(44 × routing layers + 26) × columns × rows` bytes for the named
dense arrays. This includes the extra plane goal layer. It excludes heap growth, paths, Python
and KiCad. At 0.05 mm, a 300 by 200 mm rectangle with 12 routing layers gives about 12.4 GiB
before those extras. Check peak memory, the 32 routing layer limit, eight plane bits, signed
16-bit owner IDs and the two-billion-state bound before a complex run. The exporter allocates
before the C guard. Record the first limit reached. Do not silently coarsen the grid.

## Limits of the Parallel report and licence

The source checks confirm the revision, architecture, principal defaults and DRC loop. The
three-terminal experiment above tests one hypothesis. The report could not identify the complex
corpus. It exists in this base at [bench/corpus/complex][complex]. The report's moving benchmark
figures, author timings, other platforms, hardware results and performance on our suites were
not verified here. Its suggested 80% threshold has no authority in this repository. A run records
the version it used. Future comparisons must refresh the external tool. The new items are
proposals. No adapter, default, gate or benchmark record changed.

The [MIT licence][mit] names こうへい (Kouhei), copyright 2026. MIT permits inclusion in an
AGPL-3.0-or-later project if the required copyright and permission notice accompanies copies
or substantial portions. The combined covered work remains subject to [HyperRoute's licence][agpl].
Keep this study at the level of observable behaviour, published algorithms and independently
written fixtures. No upstream implementation, boards or tests were imported. Run the separate
executable for comparison. Do not infer redistribution rights for board data from the program
licence. The [README][en] identifies separate KiCad library terms for the hard example and GPL
terms for KiCad itself.

[tree]: https://github.com/kouhei1970/KouRoute/tree/10170372f1c07a463fe13bb1a7ac945bcac44322
[first]: https://github.com/kouhei1970/KouRoute/commit/225a3de494704e5fe17708e50b811684de281aae
[tags]: https://github.com/kouhei1970/KouRoute/tags
[releases]: https://github.com/kouhei1970/KouRoute/releases
[base]: https://github.com/lfarrand/hyperroute/tree/59002284c6cc924c28c54bcbd0c85ea4669add48
[version]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/__init__.py
[make]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/Makefile
[wall]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/tests/test_pfr.py#L17-L55
[treeadd]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/src/pfr.c#L276-L287
[jp]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/README.md
[en]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/README.en.md
[driver]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/cli.py
[guide]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/AGENTS.md
[board]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/board.py
[config]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/config.py
[drc]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/drc.py
[render]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/render.py
[export]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/export_grid.py
[engine]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/src/pfr.c
[clean]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/clean.py
[place]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/kouroute/place.py
[placer]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/src/kpl.c
[method]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/docs/how-it-works.md
[mit]: https://github.com/kouhei1970/KouRoute/blob/10170372f1c07a463fe13bb1a7ac945bcac44322/LICENSE
[search]: ../../../src/router_search.cpp
[neg]: ../../../src/router_negotiate.cpp
[eval]: ../../../tools/placement_eval.py
[loop]: ../../../src/place_route_loop.cpp
[registry]: ../../../tools/other_routers.py
[round]: ../../../tools/kicad_roundtrip.py
[bench]: ../../../tools/bench.py
[workflow]: ../../../.github/workflows/benchmark.yml
[complex]: ../../../bench/corpus/complex/README.md
[manifest]: ../../../bench/corpus/complex/corpus.json
[sources]: ../../../bench/corpus/complex/sources.json
[agpl]: ../../../LICENSE
