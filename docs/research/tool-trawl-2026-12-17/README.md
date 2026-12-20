# FYTA and Sculta follow-up, 17 December 2026

**Read a part's declared operating loss and read boards directly.** A designer can specify a
load without editing a parts catalogue. A board can be inspected even if a particular operation
needs more information. A plotted island of copper tells us what was made. It cannot establish
what the designer meant to connect.

[Phase W in the plan](../../PLAN.md#163-read-operating-dissipation-from-footprint-fields) starts
at 163. Decision 43 records Lee's requests. The remaining details are proposals for implementation.
No router feature is delivered by this review.

| Evidence | What it covers |
|---|---|
| [FYTA](FYTA.md) and [300-file inventory](FYTA-SCOPE.md) | Importers, thermal paths, viewer, performance decisions, checks, ten study files and their missing values. |
| [Sculta](SCULTA.md) and [151-file focus inventory](SCULTA-SCOPE.md) | Print diagnostics, mesh operations, STEP, API state, benchmark limitations, all 99 Tear scripts under `tests/`. |
| [Recount and experiment records](sculta-evidence.json) | Release sizes, published timings and stress data, permutation examples, local WASM export lengths and the refusal. |
| [Plan review by phase](PLAN-COVERAGE.md) | How earlier work limits or supplies the new tasks, including decisions and deferred work. |

The [previous notes](../tool-trawl-2026-12-16/FYTA.md) describe a smaller review.
The direct-reader exclusion and the decision to defer explicit cooling contacts have changed.
Sculta's 1.2 MB figure does occur in launch material. STEP also has an import path.
Each report distinguishes a search or inventory from direct code review. Neither source tree
was copied into HyperRoute.

## Design inputs

| Source | A reader must preserve | What to do on incomplete input |
|---|---|---|
| Footprint (163) | Original field, placed reference, variant, units, selected and displaced values. `500 mW` becomes `0.5 W`. | An explicit zero suppresses device heat. Absent fields retain the legacy path. Invalid or conflicting declarations require correction. |
| Altium (165) | Native compound streams, layer-specific pads, origin, split planes, applicable constraints and component parameters. | Report the unsupported stream or rule. Require board and variant selection where ambiguous. |
| Allegro (166) | Native database revision, units and axes, padstacks, antipads, fixed copper, drill spans and available constraints. | Identify the dialect by contents. An ASCII Extracta report does not qualify native binary support. |
| Gerber and drills (167) | Registration, units and precision, ordered polarity, apertures, islands, attributes, slots and plating. | Inspect artwork independently of design intent. Require authoritative supplements for routing and compare physical connectivity with an independent netlist in 147. |

**Shared work.** Item 164 exposes facts and operation-specific refusals. It extends the current
board and rule interfaces. The readers run in parallel after 164. Item 168 compares independent
reference facts, including power, on equivalent designs and demonstrates a complete route without
an editor. Keep the same net, pad, layer and coordinate mapping through verification. Silent
conversion through KiCad would lose the ability to say which original features were dropped.

**Format sources.** Parallel search supplied the following references. They inform the fixtures
and safety checks. They do not establish that a particular decoder supports every revision.

- [KiCad Altium format notes](https://dev-docs.kicad.org/en/import-formats/altium)
  describe compound streams. [Altium design variants](https://www.altium.com/documentation/altium-designer/design-variants-ad?space=nexus&version=1.0)
  document fitted and alternate parts. Keep board geometry and assembly choices distinct.
- [Cadence layout extraction](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/extracting-layout-data)
  describes extracting layout data. [KiCad Allegro notes](https://dev-docs.kicad.org/en/import-formats/allegro/index.html)
  describe the binary database. The [KiCad PCB manual](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html)
  also lists Eagle input. A `.brd` extension alone is insufficient.
- Ucamco publishes the [Gerber layer specification](https://www.ucamco.com/files/downloads/file_en/554/gerber-layer-format-specification-revision-2026-05_en.pdf?eac6410808ad1d0b3f977429ddaab7d0),
  [Gerber Job format](https://www.ucamco.com/en/gerber/gerber-job-file) and
  [XNC drill specification](https://www.ucamco.com/files/downloads/file_en/452/xnc-format-specification-revision-2021-11_en.pdf?2ccd0fdd6dd78e87ed52185bbd06038b). Its
  [demo](https://www.ucamco.com/en/gerber/demo-1) is a candidate cross-check after review of reuse rights.

## What the thermal evidence supports

At [HyperRoute d9895e06](https://github.com/lfarrand/hyperroute/tree/d9895e060829a1481be46ae3a8d89a67087a26ce),
`placement_io.cpp:1279–1316` collects properties. `place_route_loop.cpp:488–551` merges
a cached maximum and inferred power, then accepts caller overrides. Lines 1846–1882 pass
only positive values into region scoring. Lines 1277–1302 omit a zero-power source unless
a limit calls for a probe. `thermal_placement.cpp:1038,1070,1148–1149,1266–1272` and
`thermal_dc.cpp:1584–1626` consume the resolved power. I found no path from an operating-watts
field into that merge. Correct handling of zero must start before any positive-only filter.

[PR #137](https://github.com/lfarrand/hyperroute/pull/137) proposed a FieldCraft experiment
and explicitly listed it as unrun. [PR #234](https://github.com/lfarrand/hyperroute/pull/234)
recorded internal checks and deferred the independent solver and routed-demo resource results.
Search of the tracked tree, thermal file history and relevant commit messages found no numerical
HyperRoute comparison against an independent thermal solver. FieldCraft references in the meander
tools concern signal integrity. This cannot rule out unpublished or untracked evidence. Keep
the implemented solver's historical closeout and make the missing comparison explicit in 150.

The [study table](FYTA.md#what-the-ten-study-files-show) illustrates why item 155 records
local errors and stop reasons. In one published FYTA case the average cube error was −2.66%
while the top face was +19.76%. For fifteen powered parts the reported mean absolute error
rose from 2.62 K to 4.47 K on a finer grid. A fitted point belongs to calibration. An independent
numerical comparison tests equations. Only held-out measurements test physical accuracy.
These data have not been reproduced with HyperRoute. No full airflow solver is proposed.

## What actually depends on hash order

**Sculta.** In the STEP colour reducer, three values within a chain of tolerances can leave
one or two retained colours. In printability checks the first qualifying plateau can change the
reported location. The [source traces](SCULTA.md#two-order-dependent-reports) and
[permutations](sculta-evidence.json) establish order sensitivity of these algorithms. They
do not demonstrate run-to-run variation from a native executable. A final sort cannot restore
a colour that a prior reduction discarded.

**HyperRoute.** I followed unordered maps and sets in `src` and `include` into their consumers,
including the `EscalatedNetFloorMap` alias. The earlier line count alone cannot show a defect.

| Path at d9895e06 | Result of the trace |
|---|---|
| `src/router.cpp:677–697,2073–2095` → `src/live_view.cpp:732–745` | Each non-root component emits one airline from `comp_rep`. The JSON writer uses vector order. Both intermediate and final snapshots expose map order. |
| `src/router.cpp:389–398,1694–1706` | Both escalation paths sort the names before reporting them. |
| `src/gpu_mis.cpp:1356–1375` | Each net's members are sorted independently. Subsequent lookups use its key. |
| `src/router_repair.cpp:1953–1988`, `src/router_internal.hpp:2522–2532`, `src/search_memo.hpp:19,145` | Restoration writes each saved cell once. Counts and additive grid stamps do not select a first winner. No output-order dependence was established here. |

**Reproduction.** On Windows with MinGW GCC 16.2.0, C++20, `-O1 -ffp-contract=off`, an
isolated harness used `LiveAirline` (`include/kr/live_view.hpp:44–47`), the final component
loop (`src/router.cpp:2073–2095`) and `write_num` and the JSON array loop
(`src/live_view.cpp:229–240,733–745`). Supply net 0, pad indices 0–4, each its own root,
pad coordinates `(1000 × index, 500)` µm, no copper. In the second run call
`comp_rep.rehash(2)` immediately after construction, before the same insertions.

| Bucket layout | Source X coordinates as serialized, µm | Destination |
|---|---|---|
| Default | 4000, 3000, 2000, 1000 | (0, 500) |
| Two requested initially | 4000, 3000, 1000, 2000 | (0, 500) |

The four records agree after sorting. This was an isolated test of production loop bodies with
synthetic inputs. It establishes a viewer ordering issue, with no demonstrated change to copper,
counts or SES. Item 144 adds a full-path check. Item 114 asks a different question about changing
the input order itself.

## Local Sculta WebAssembly checks

The tracked [module](https://github.com/wrong-nebula/sculta/blob/bdf85539a2b458ba50e2acd92ec8a15d3bbc048b/wasm/sculta.wasm)
was 1,897,143 bytes. Node v26.15.0 verified the import table was empty. For each attempt
instantiate the module without imports, start a new session, pass UTF-8 with `sculta_alloc`,
call `sculta_session_eval` in Pipe dialect (0), check `sculta_result_is_err` and copy result
bytes before freeing buffers or starting another call. No downloaded native executable ran.

- **Original cases.** For each integer width from 6 through 13 evaluate
  `plate = box(width, 5, 0.8) | cut(cyl(0.7, 2))` with the number substituted, strict mode on.
  Export the default part using `sculta_session_export` with size 64 in GLB, binary STL and STEP.
  Check GLB magic and declared length, STL facet count versus length and STEP end marker.
  All 24 shape/format groups matched byte for byte in four fresh instances each (96 exports).
- **Published file cases.** Take the 8 `bench/csg/*.sculta`, 22 `tests/e2e/fixtures/*.sculta`
  and 1 `examples/**/*.sculta` files. Repeat each three times per mode. Strict Pipe uses
  `sculta_session_export_scene`. Non-strict Pipe uses the default-part GLB path. In each mode
  30 scripts produced byte-identical GLBs across repetitions. `invalid_syntax.sculta` failed
  all six attempts at line 2 as expected. Count it as a refusal. Compare within each mode only.
- **Independent generated cases.** Seed 163 generated 512 rectangular plates with an offset
  cylindrical through-hole. Each strict-mode case produced identical binary STLs on two fresh
  instances. A separate reader checked finite vertices, nonzero edges and exactly two uses in
  opposite directions per edge. All 512 passed. Integrate oriented triangles as signed tetrahedra
  and compare the absolute volume to `(width × height − πr²) × thickness`. The worst relative
  difference was 0.10843%, below the 1% screening threshold. These conditions alone cannot rule
  out self-intersections. [Replay instructions and generator](WASM-CHECK.md).

These checks cover fresh instances in one runtime. They do not demonstrate geometric correctness,
native/WASM equality, cross-platform determinism, speed, or a successful upstream fuzz campaign.
See the [Sculta evidence review](SCULTA.md) for the different workloads and skipped tests.
