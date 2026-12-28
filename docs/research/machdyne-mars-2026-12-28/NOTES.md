# Mars source review, 28 December 2026

KiCad 10.0.9 rejected a pair that passed the Mars check. A separate four-pad board shows why
HyperRoute needs two limits. The longest uncoupled run can be less than the total uncoupled length.
Phase BR adds that check, concentric bends and data paths with a signed offset from a strobe.

## Sources and limits

I cloned [machdyne/mars][mars] outside HyperRoute. The only remote branch was `main`.
It had one commit, `599bf51df465e65bcdc58751cec004b280740ed7`, dated 27 December 2026.
The remote had no tags. The package file gives version 0.1.0.

GitHub returned HTTP 403 for the issue and release lists. I did not verify those lists.

The [README][mars] names the [Lone Dynamics Open License][license].
Lone Dynamics Corporation holds the 2026 copyright. The license permits use, modification and redistribution.
Source distributions must retain the copyright notice, conditions and disclaimer.
This review contains no Mars source, boards or images. The proposals specify behavior for independent implementations.

Parallel CLI completed the [request](PROMPT.txt) with the `ultra` processor.
The [run](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028a045484d5ae3c07d) ID was `trun_a9856c0370424028a045484d5ae3c07d`.

The [report](REPORT.md) contains the original text. Git converts the Windows line endings to LF.
The original file had SHA-256 `bc05aeb96e4fcac4f691c5bef5340bef0e3c797fe57ce59a9c664963eee72412`.
The report describes a source review. I ran the tests below separately.

## What the router does

1. [Job and rule selection][job]. Python reads TOML, the board S-expressions, project JSON and a subset of the custom rules.
   Each class uses the first match in sorted net order as its example for rule selection.
   An explicit class width takes precedence over the preferred rule width and the project width.
   Via size and drill can use project values before custom rules.
   A class can therefore hide a difference between two nets. The `info` command lists unused rules.

2. [Grid preparation][prep]. The input unit is mm. Each cell stores the nearest owner and two distances in integer µm.
   The second distance excludes the nearest owner. Both legs of a pair share one owner.
   The fields cover each route layer, all copper together and holes. Separate maps cover edges, exclusions and local widths.
   The router omits copper pours. It does not guarantee clearance after a refill.

3. [Files between stages][files]. Python writes the fields as binary arrays and the grid, classes and terminals as text.
   The C program returns paths with layer and cell indices. The tune stage reads additional length limits from `targets.txt`.
   Python reads the revised paths and writes native tracks, arcs and vias.

4. [Search and negotiation][core]. Weighted A* uses eight directions and through vias.
   The search checks both adjacent cells on a diagonal. Static obstacles stop a move.
   Other routes increase its cost through class occupancy, present congestion and history.
   Pairs get a priority bonus before the span sort. Later passes skip successful objects without conflicts.

   A pass with zero conflict cells can still leave objects without a route. The CLI checks for unrouted objects separately.
   The iteration limit also stops the search. The core writes the last paths.

   The C library supplies random order changes. Equal priorities lack an index tie rule.
   The board writer creates random identifiers. A seed alone cannot guarantee identical output bytes.

5. [Pair geometry][emit]. The grid path represents the center of a pair.
   The search checks side, turn direction and straight sections at vias.
   The emitter offsets a common arc by half the pitch, then connects each leg to its pads and vias.
   The last radius choice in `round_centre` checks available space on the legs without another clearance check.
   A separate check of the final copper is necessary.

6. [Length groups][route]. A pair contributes the mean of its two track lengths.
   The group can name a reference and an offset. The router fixes the initial targets and adds accordion turns on straight runs.
   It measures the arcs again after each pass. The [board check][check] uses the final reference.
   This length excludes via and package delay.

## Independent checks on Windows

I built the C core with MinGW GCC 16.2.0 at `-O3` and set `MARSCORE` to the executable.
I used the KiCad Python 3.11.18 interpreter with NumPy 2.4.6, Shapely 2.1.2 and pytest 9.2.0.
Both `kicad-cli version` and `pcbnew.GetBuildVersion()` gave 10.0.9.
The [demo generator][demo] writes board format 20221018. The README lists KiCad 7 to 9.
These checks do not establish support for native KiCad 10 input or performance on production boards.

I kept the project and rule files under each board name.
I ran `kicad-cli pcb drc --format json` on each input and output.
Each input and output had ten library warnings. The table excludes those warnings.
Open counts include nets outside the job. Each pair counts as one routing object.

| Case | Mars result | Open connections before and after | New KiCad findings |
|---|---|---|---|
| [One byte][test], 1.5 mm tolerance | 10 of 10 objects. The check passed with 183 arcs. | 134 to 122 | One `track_dangling` warning on the F.Cu arc of `/D0`. |
| [Two bytes][example], 2 mm tolerance | 19 of 19 objects. The check passed with 318 arcs. | 127 to 105 | Two `track_dangling` warnings on `/D1` and `/D14`. One `diff_pair_uncoupled_length_too_long` error on `/DQS1`. |

Nine upstream tests passed. The live KiCad test failed on `/D0`.
KiCad read the arc start at the via center and its end at the next track start.

The warning alone does not prove a physical break. The Mars connectivity check compares pad components.
It does not check every track end. The upstream test also excludes the uncoupled length error.

On the larger board, `mars info` gave a 0.15 mm data width outside U1 and 0.10 mm inside.
The pair width was 0.11 mm and the gap was 0.125 mm.
The largest data errors were 1.24 mm and 1.29 mm. The maximum pair skew was 0.023 mm.
Mars gave 2.09 mm of uncoupled length for `/DQS1`. KiCad gave 6.8778 mm against a 6 mm limit.

I repeated both jobs on the same inputs. Each repeat gave the same open count, affected nets and rule results.
The board files differed. After I excluded the `tstamp` and `uuid` fields, each pair of files had identical text.
This comparison covers one Windows build only.

### Why the checks differ

[Mars][check] subtracts the sum of overlaps from the positive leg length.
It checks parallel segments and concentric arcs on the same layer at the specified pitch.
It reports a statistic. This value cannot fail the Mars check.

[KiCad 10.0.9][drc] groups copper by pair and rule. It checks projected segments and arcs, obstacles and gap limits.
It subtracts the credited overlap on the negative leg from the longer leg length.
The [arc check][arcs] restricts center separation. The [projection test][radius] also limits the radius difference.

### Separate runs at the ends of a track

I made a separate board with four 0.2 mm round pads and two 0.2 mm tracks on F.Cu.
The positive track ran from (10, 10) to (20, 10) mm.
The negative track ran from (11, 10.5) to (19, 10.5) mm.
The rule permitted a gap of 0.29 to 0.31 mm. Each uncovered end was 1 mm long.

KiCad reported 2.0000 mm at a 1.5 mm limit. It accepted a 2 mm limit.
Both runs had zero open connections and one unrelated library warning.
This test isolates the total from the longest run without arcs. I did not run HyperRoute on this board.

### Concentric arcs at the radius limit

I replaced the two tracks with concentric quarter circles on F.Cu. The negative leg was on the outside.
Each track was 0.2 mm wide. The center distance was 0.5 mm and the edge gap was 0.3 mm.
The gap limits stayed at 0.29 and 0.31 mm. I set the maximum uncoupled length to 0.05 mm.

| Inner and outer radii (mm) | Mars uncoupled length on the positive leg (mm) | KiCad 10.0.9 result |
|---|---|---|
| 0.4 and 0.9 | 0.0000 | Fail. KiCad counted the full outer arc of 1.4137 mm. |
| 0.5 and 1.0 | 0.0000 | Pass |
| 0.6 and 1.1 | 0.0000 | Pass |

I used the Mars `_coupled` function on the two arcs in each file. KiCad reported no open connections.
The [KiCad projection test][radius] excludes a pair if the radius difference exceeds half the larger radius.
Equality passes this test. Other checks can still exclude the pair.

On `/DQS1`, ten arc pairs that Mars counted exceeded this ratio.
They contributed 2.9074 mm of overlap on the negative leg.
If I exclude them from the Mars overlap on that leg, I get 5.0831 mm of uncoupled length.
This accounts for part of the difference. It does not explain the full 6.8778 mm that KiCad reported.

### A separate check of the reference calculation

I called `group_targets` with a 10 mm reference and data lengths of 10.8 and 11.5 mm.
The offset was +1 mm and the tolerance was 0.2 mm.
Mars selected a 10.4 mm reference target and an 11.4 mm data target.
A 10.3 mm reference already admits 11.5 mm at the upper limit.
Item 571 uses the smallest necessary increase and requires permission to change the reference.
The calculation alone does not show that a board has space for the extra length.

## Check of the Parallel report

The reference numbers below refer to the [report](REPORT.md).
The source agrees with the main conclusions. These details limit their use.

- **Input and local rules [1–12, 30].** Both Git dates give 14:43:07 UTC.
  The job accepts absolute paths and resolves relative paths from its directory.
  The board uses mm and positive Y points down. By default, Mars removes segments, arcs and vias of selected routing objects.
  It saves the output before the CLI check.

  In `mars/rules.py`, `load_dru` accepts type terms but does not retain them for `applies`.
  The value lookup ignores the layer and treats A and B alike.
  A recognized condition can contain an unused constraint without an alert.

  The job reference describes a preferred gap. The code also accepts a minimum gap.
  A courtyard minimum can set a single track width. The grid export keeps the pair width constant.

- **Grid and hardware [4, 5, 8, 9, 28].** The two-byte job produced a grid of 1401 × 1201 cells on three layers.
  The six binary files totaled 74,034,444 bytes. Distances use 16 bits, owners use 32 bits and masks use 8 bits.
  NumPy writes native data and C reads it directly. The files specify no byte order.
  The nearest copper fields round distances to µm and stop at 65,535 µm.

  The C reader permits 16 classes, 16 layers and seven explicit zones.
  Bit 7 in the exclusion mask also controls vias. Layer index 7 therefore shares a bit with vias.
  Higher layer indices have no independent bit. The declared limit does not establish correct exclusions on 16 layers.

  The Makefile selects the native CPU. The core needs no GPU.
  The README gives about 110 MB for the demo core. I did not measure peak memory.

  For this grid and two active classes, `load` and `alloc_work` request 124 bytes per cell for the main arrays.
  This gives 208,642,524 bytes of allocated space. Resident memory can differ.

- **Search [8, 9, 26].** The core uses an octile estimate with weight 1.15 and a nominal via cost of 1.5 mm.
  The initial margin is 8 mm in whole cells. A retry covers the grid interior.
  The next terminal is the nearest unused terminal to the first one.
  The core tries straight and diagonal shortcuts. It stops a search above 40 million heap entries.

  Disk sizes use the higher class clearance and applicable hole limits.
  Present cost starts at 0.5 and grows by a factor of 1.35 per pass.
  The history increment is 0.4. The default seed is 1 and the default limit is 60 passes.
  The job reads `max_vias`. The core does not enforce it.

- **Pairs [8–10, 14–19].** Mars groups pads by footprint and selects the nearest unused mate.
  The launch test prefers the less crowded side. The core marks the space for the pad connections.
  It checks straight runs at a pair via and permits vias at ball centers.
  It checks polarity at two terminals but accepts an indeterminate side. It does not swap the legs.

  The geometry code shares straight lengths between adjacent fillets. A corner can remain if a radius does not fit.
  The small single-track fallback also lacks a final clearance test.

  At a 0.235 mm pitch, the ideal quarter-circle length difference is 0.235 × π/2 mm, or 0.3691 mm.
  The checker uses a default skew limit of 1 mm.
  The default tune limit is four passes. The two-byte example sets three.

- **Tools and evidence [2, 4, 13, 16–29].** The generator uses a 12 × 12 array at 1 mm pitch with 0.45 mm pads.
  It adds a connector, capacitors and mounting holes. The job uses 0.45 mm vias with 0.20 mm drills.
  The package requires Python 3.11 or later, NumPy and Shapely. Matplotlib is optional.

  Shapely uses sampled arcs for distance checks. The check omits filled zones.
  The KiCad test skips without `pcbnew`. The CLI path in `mars/kicad_drc.py` requests schematic parity.
  It accepts a report if the file exists. It requests neither a refill nor a violation exit code.

  The [KiCad manual][manual] confirms the board minimums and separate physical clearance and creepage rules.
  The local CLI lists the refill, save and severity options. The clearance test below confirmed exit code 5.

### Three additional tests

- **Clearance.** I changed the four-pad board to two independent nets with a 0.7 mm copper gap.
  I set both the job and KiCad clearance to 0.8 mm. Mars passed the board.
  The copper loop in `mars/check.py` skips distances above 0.6 mm.
  KiCad reported one clearance error and returned 5 with `--refill-zones --severity-error --exit-code-violations`.

- **Width.** I passed a straight line from X = 10 to 35 mm to `Emitter.to_tracks` with the demo data class.
  At Y = 32 mm the line crossed the U1 courtyard. Mars gave the entire line a width of 0.10 mm.
  At Y = 42 mm it gave the line a width of 0.15 mm.
  The checker also takes the minimum for the whole shape. This test isolates the emitter from the search.

- **Completion.** I set the job clearance to 0.15 mm and enclosed one destination in a track and via keepout.
  Only F.Cu was available. The core reported zero conflicts and one failure.
  Mars wrote the one successful route, reported the open net and returned 1.
  This test checks completion only. The KiCad project still had its 0.8 mm rule.

## Comparison with HyperRoute

I checked the item table and all 568 numbered sections at `4257e46dcfbfdc5b0a95c62ee4dc4e519a0afe04`.
I searched all 437 tracked files in `src`, `include` and `tools` for each mechanism and its related terms.
I checked the nearest matches against the implementations. The [plan](../../PLAN.md) now assigns three differences to Phase BR.

| Decision | Evidence at the base revision |
|---|---|
| **569, Wave 13**. Separate the KiCad total from the longest run. | `src/diff_pair_inspector.cpp` lines 1457–1485 and 2405–2446 give both rules one run limit. Items 56–58 and 368 cover runs. Item 138 measures route quality in `src/route_quality.cpp` and `tools/route_quality.py`. Items 189, 338, 374 and 447 cover launches, parallel spans, rule input and pair names. None enforces this separate total. |
| **570, Wave 14**. Make two tangent arcs with a common center. | Item 57 uses mitered bends. Item 90 reads arcs. Item 243 skips pairs in `src/smooth.cpp` lines 2799–2812. Items 244 and 315 check conversion. Item 496 protects pairs. Items 497 and 534 address meanders, vias and skew. |
| **571, Wave 15**. Specify a signed offset from the measured strobe. | `include/kr/length_match.hpp` and `src/length_match.cpp` lines 4011–4025 and 4088–4089 support pair means and fixed or longest targets. Items 59, 60, 69, 141, 312, 366 and 408 cover meanders, delay, branches and named paths. None gives the group an adjustable reference with this offset. |

### Decisions on the six proposed experiments

| Experiment in the report | Decision |
|---|---|
| 1. Two owners | Keep this as a possible filter in item 532. I gave `Field.add` four foreign distances with nearer copper on the same net. Both input orders converted 199, 199.6, 200 and 201 µm to 199, 200, 200 and 201 µm. Item 143 can check the lost distinction at the 200 µm limit. |
| 2. Local width | Use the courtyard test for item 499. That item restores nominal width after a narrow channel. Items 67 and 374 cover the rules. `src/obstacles.cpp` checks an area minimum on a segment. This check alone does not split the segment. |
| 3. Launch direction | The Mars search stores one cost per cell and layer. Different arrivals can have different legal exits. The joint search in `src/diff_pair_router.cpp` already separates direction and side in its state. Items 57, 368 and 534 cover transitions. The report gives no demonstrated HyperRoute failure. |
| 4. Concentric bends | Keep item 570. Add the radius test to item 569. A constant gap alone does not establish that KiCad credits the bend. |
| 5. Strobe | Keep item 571. For the proposed 10 and 15 mm values at ±1 mm, `group_targets` selected 14.5 mm. A 14 mm reference suffices. Neither value proves that the copper fits. |
| 6. Completion and replay | Item 491 covers output refusal. Items 144 and 224 cover route identity. `tools/route_identity.py` compares artifacts across systems. The proposed 100 repeats per system are a test suggestion. I repeated each demo once on Windows. |

The report gives no additional plan item. Use expansion budgets for comparisons and check every new KiCad violation.
The proposed time limit and error-only threshold do not replace the project gates.

### Existing work and rejected alternatives

- Items 1, 8, 11, 28 and 87 cover search and negotiation in `src/router_search.cpp` and `src/router_negotiate.cpp`.
  The design names PathFinder. [McMurchie and Ebeling, 1995][paper] give the original reference.
  The multilevel MARS reference in item 31 gives no evidence of a link to this project.
  I found no separate hardware design or companion solver in the repository.

- Items 10, 212 and 532 cover clearance maps and memory use in `src/router_grid.cpp`.
  The distance to the second owner can serve as a filter for item 532.
  Rounded cell distances cannot prove exact clearance along an edge. No separate speed claim or item follows.

- Items 56, 65, 67, 72, 174, 275, 351 and 374 cover native input, rule coverage and selected jobs.
  Keep the rule floors in `src/kicad_pcb.cpp` and the plan in `src/routing_plan.cpp`.
  A TOML reader and a second binary grid format add no new routing operation.

- Items 55, 57, 66, 70, 128, 267, 363, 368, 386 and 534 cover pad access, pair launches, via policy and local widths.
  Keep the checks in `src/diff_pair_router.cpp` and `src/via_spans.cpp`.
  A single wide via envelope can exclude space between the actual holes.

- Items 16, 139, 242 and 243 cover shortcuts and fillets in `src/smooth.cpp`.
  Items 356, 365, 386, 395, 448 and 548 cover movable fills, open ends and repair after a refill.
  Do not omit locked fills or accept an unchecked radius.

- Items 50, 108, 143, 186 and 491 cover connectivity, independent checks and output control.
  Keep `src/verify.cpp` and `tools/kicad_roundtrip.py` as independent checks.
  The two synthetic jobs give no basis for a general router comparison or a new benchmark adapter.

[mars]: https://github.com/machdyne/mars/tree/599bf51df465e65bcdc58751cec004b280740ed7

[license]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/LICENSE.md

[job]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/job.py#L181-L241

[prep]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/prep.py#L51-L73

[files]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/docs/design.md#file-formats-between-the-stages

[core]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/core/marscore.c#L568-L602

[emit]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/emit.py#L212-L317

[route]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/route.py#L45-L103

[check]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/check.py#L200-L291

[demo]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/examples/gen_demo.py

[test]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/tests/test_demo.py

[example]: https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/examples/demo.toml

[drc]: https://gitlab.com/kicad/code/kicad/-/blob/dbb37d93a26b6d60541c95be4c5ef2bf992c1ab3/pcbnew/drc/drc_test_provider_diff_pair_coupling.cpp#L576-673

[arcs]: https://gitlab.com/kicad/code/kicad/-/blob/dbb37d93a26b6d60541c95be4c5ef2bf992c1ab3/pcbnew/drc/drc_test_provider_diff_pair_coupling.cpp#L392-485

[radius]: https://gitlab.com/kicad/code/kicad/-/blob/dbb37d93a26b6d60541c95be4c5ef2bf992c1ab3/pcbnew/drc/drc_test_provider_diff_pair_coupling.cpp#L108-124

[paper]: https://doi.org/10.1145/201310.201328

[manual]: https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
