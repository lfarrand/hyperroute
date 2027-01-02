<!-- Parallel CLI ultra-fast run trun_a9856c0370424028921e3273bf7c7cf7 (2027-01-02) -->
# KouRoute: Technical Review from 0.2.0 to PR #5

## Executive Summary

- **Release boundary:** The comparison from 0.2.0 to **v0.7.0 contains nine mainline commits**; differential-pair work is a separate, **open PR**, not part of v0.7.0. [1] [3]
- **Distribution and reproducibility:** A local compiler is no longer a prerequisite for the uv installation: the build can fetch `ziglang`. PR #1 also fixes equal-size net ordering across C libraries and adds a Linux/macOS/Windows demo matrix. This removes one reproducibility hazard, not all of them. [5] [7]
- **Large-board completion:** PR #2 combines local pin necking, pruning of apparently unreachable terminals, stronger congestion history and longer per-cycle limits. On the reported **77 × 72 mm, 340-connection** example, two placements became fully connected, but initially retained thermal-relief errors. [8] [8]
- **Thermal repair:** PRs #3 and #4 preserve spoke space and then selectively reroute blockers. On the two reported placements, starved thermals fell **25 → 9 → 0** and **13 → 4 → 0**; the result is not a general guarantee. [11] [12]
- **Power copper is geometric, not electrical design:** `pad_vias` and dual-side `wide` zones can add vias and copper, but neither establishes current capacity, thermal performance or manufacturability. A published example narrowed nominal **2 mm** strips to **0.6–1.7 mm**. [10] [12]
- **PR #5 is promising but constrained:** Coupled pairs and matching run first, with paired vias and escape repair. A four-layer demo passed the reported DRC, but a crowded test with eight pairs left **three connections open**; another left **two starved thermals**. [16] [16]
- **Placement results are useful but not neutral rankings:** The author compared KouRoute with **eight** open placers on three boards. Both KouRoute and PCBCraft produced routable placements on all three under the reported conditions, while PCBCraft was much faster; seed selection, board choice and router choice favor KouRoute in important respects. [24]
- **HyperRoute implication:** Treat these as regression and experiment candidates, not missing-feature claims: the reviewed HyperRoute snapshot already documents neck-down, optional unreachable pruning, thermal-spoke reservation, pair routing, length matching and staged rollback. [28] [28] [28]
- **Acceptance remains a safety boundary:** KouRoute v0.7.0 can exit successfully while reporting non-routing DRC errors, and PR #5 says missed matching targets do not determine exit status. Independently check the full KiCad report, rules, connectivity and physical constraints before accepting output. [26] [18]

## Release History and Distribution

**The meaningful boundary is the tagged release, not the version string alone.** The comparison below covers the requested mainline interval, plus the explicitly separate PR head. SHAs are full commit identifiers; PR rows give the mainline merge commits where applicable. [1] [4]

| Date | Version or change | Commit | Significance |
|---|---|---|---|
| 27 Dec 2026 | 0.2.0 baseline | `10170372f1c07a463fe13bb1a7ac945bcac44322` | Existing routing plus small-part placement; starting point, not a new feature in this interval. [25] |
| 27 Dec | 0.4.0 | `3b072128ec42f09e8e518dca4277617f5a461892` | Large-part placement and wide-copper corridors. [1] |
| 27 Dec | 0.5.0 | `0f6d66d97a04c49f566d581065cfb7c800f243ad` | From-scratch, agent-assisted placement workflow. [1] |
| 28 Dec | 0.5.1 | `a32075a9f33ff3d1be640f4294462c6f3eff0da8` | Fiducials and parts not pulled by nets. [1] |
| 28 Dec | 0.6.0 version commit | `882a47b9ba15e57dcf840482aad312e28f90ac54` | uv/uvx packaging and compiler fallback. [1] |
| 28 Dec | Placement benchmark | `0f4182337668747ef726efe8151b6e1ddb76bc48` | README comparison with eight other placers. [1] |
| 29 Dec | PR #1; **v0.6.0 tag** | `ae001edd2cab927ef7c07bed827ebf43aa9f60f0` | Cross-platform CI and deterministic net-order tie break. The tag points here, **not** at the earlier 0.6.0 version commit. [1] [2] |
| 30 Dec | PR #2 | `d38a03b4bb3e85b99643390ad28c8c06cde61988` | Large two-signal-layer completion. [1] |
| 31 Dec | PR #3 | `2d308bd149923352aaa532f4c607d71146a07432` | Thermal mitigation and pad-via arrays. [1] |
| 31 Dec | PR #4; **v0.7.0 tag** | `fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902` | Dual-side wide copper and targeted thermal repair. The release was published at 23:43:44 UTC. [1] [32] |
| 1 Jan 2027 | Open PR #5 | `91a4a069b6fd67d0711ebc2153bd551d6dbb603a` → `3027efe98c0509d28129931aa09ac533b930fff5` → **`a2cf9da48628bc5e9f8a577e54426362ff34da01`** | Initial pair/matching work; escape-blocking retry; corrected measurements after board reload. It remains unmerged at the requested cutoff. [4] [4] [4] [3] |

The repository tag inventory lists **v0.6.0 and v0.7.0**. The earlier numbered milestones above are version commits; the evidence does not establish separate GitHub release tags for them. The 0.6.0 release was published on 29 December. [2] [33]

### Packaging, CI and public reception

`hatch_build.py` probes `$CC`, `cc`, `gcc` and `clang` by attempting a build. If none works, `CustomBuildHook.dependencies()` requests PyPI's `ziglang`; `initialize()` builds the C99 `pfr` and `kpl` executables and packages them in a **platform-specific**, not pure-Python, wheel. “No compiler required” therefore means **no separately preinstalled compiler**, not no compilation or no downloaded compiler. KiCad and uv remain prerequisites for the advertised one-line demo; network access, package provenance and supported platform wheels still matter. [5] [5] [32]

PR #1's `.github/workflows/check.yml` runs self-tests on Ubuntu, macOS and Windows. Its demo jobs use Linux KiCad **8, 9, 10 and 11.0.0-rc1**, plus Apple Silicon macOS, Intel macOS and Windows with **10.0.9**. `tests/demo.sh` installs via uvx and routes the two demo boards and a re-placed four-layer demo. These are valuable interoperability checks, but not large-board or physical-hardware qualification; Windows was Windows Server 2025, not a tested everyday Windows 11 desktop. [6] [6] [34] [24]

Two Japanese launch articles appeared **on the 27 December boundary**: FabScene and HuRoC. They describe the early product and largely report repository claims; their statements about missing pair routing, Windows testing or compiler requirements should not be applied unqualified to PR #5 or later packaging. An English technical discussion, PCB Gen issue #18, independently reports seven synthetic repeatability cases and several integration hazards, but pins the earlier commit `261ca9b577d584bb79dc9a110e74551e1af55938` and did **not** run full native KiCad/CLI or physical qualification. It is counterevidence and a test agenda, not proof that every observation persists in v0.7.0. No additional substantive KouRoute-specific forum review was verified for this period. [30] [31] [27]

## Routing Completion and Repeatability

**The new completion work builds on an existing negotiated-congestion router; it is not a new routing paradigm.** At the 0.2.0 baseline, `export_grid.py` already rasterized board restrictions, `pfr.c` used eight-direction A* and PathFinder-style repeated congestion pricing, multi-terminal nets grew as trees, and the Python side sent candidates through KiCad DRC and repair. The original review itself was not supplied, so these are potentially missed baseline ideas, not a claim about what it actually omitted. [25]

1. **Stable ordering — PR #1.** In `src/pfr.c`, `by_size` sorts small half-perimeter bounding-box nets first, with plane nets treated specially; equal sizes are resolved in original `nets.txt` order rather than leaving ties to `qsort`. `by_failure` uses the same tie-break after its failure priority. Windows self-tests exposed the issue; the two Linux demos retained their prior paths. This is a precise local fix, not a proof of byte-identical output across all compilers and boards. Floating-point evaluation, input ordering, generated UUIDs, thread scheduling, seeds, KiCad fill versions and wall-clock termination can still change artifacts or decisions. [9] [7] [27]

2. **Neck-down — PR #2.** `search` first attempts the normal width. `allow_neck` marks local cells around a blocked terminal where the board's smallest routed-net width can fit. The default `neck_mm` is **1 mm from the pad edge**, can be disabled with zero, and affected net names go into the result. This is narrower only near an otherwise trapped pin, not wholesale narrowing of a power net; nevertheless it also applies to supply and ground nets. Validate both the effective minimum rule and current capacity. A larger global `retry_width` is a different, potentially more invasive choice. [9] [10] [10]

3. **Unreachable-terminal pruning.** `Term.dead` lets `search` avoid repeating a failed search under the negotiated-mode assumption that hard obstacles are fixed, while `route_net` can skip later work on nets with only dead failures. The first search that exceeds `max_expand` returns without marking the terminal dead. However, the later neck-enabled attempts also have expansion limits, so a robust independent implementation should distinguish **exhausted search**, **budget exhaustion** and **proven impossibility** at every attempt, and invalidate cached conclusions when copper, rules, layers or endpoints change. “Not found on this grid” is not a continuous-geometry proof. [9] [9] [9]

4. **Convergence and stopping.** The application default for `router.history` changes from **0.3 to 1.0**, so repeatedly contested cells accumulate cost faster. One cycle's default limit rises **600 → 1,800 seconds**, with `router.patience` **60** and 150 iteration maximum. The time check is between iterations, so it is not a hard deadline. A subtle distinction: the standalone C file still initializes its own history factor to **0.3**; the application passes the configured value to it. Faster negotiation on one board does not establish universally better routes, and wall-clock limits make exact repeatability load-dependent. [8] [10] [9] [35]

PR #2 reports **261 s** and **415 s** for the two large-board placements, both with zero unconnected and zero *routing* errors; it separately reports **25 and 13 starved thermals**. `kouesc_hard` remained clean but changed from **406 s to 443 s** in the reported run. These are author measurements under concurrent load, not controlled speedups. [8]

## Thermal Relief and Targeted Repair

**The important architectural insight is a closed loop between routing geometry and the actual KiCad fill/DRC result.** A legal-looking via near a pad may lie inside the zone's clearance gap; a track can also cut off the copper needed for spokes. PR #3 addresses both before and after routing. [11]

- In `kouroute/export_grid.py`, `export` records thermal relief distances and blocks inappropriate via locations when via-in-pad is disabled. It also writes a soft plane-pad halo into optional `cost.bin`, raising the cost of routes that would crowd spokes. A soft penalty protects opportunity without making every halo an impassable obstacle, but it cannot guarantee a valid fill. [36] [36]
- `kouroute/spokes.py` uses `Spokes` to examine the final filled geometry. `Spokes.mend` can straighten a bent pad-to-via run or add a short track toward available zone copper. `cli.py`'s `mend_spokes` reruns KiCad and rolls back when unconnected, routing or other-error counts worsen. Straightening matters because the implementation notes that KiCad counts a qualifying path differently from an arbitrary bent chain. [37] [26]
- PR #4's `respoke.py` goes further. `plans` proposes a pad-to-via connection and identifies blocking nets; `cli.py`'s `again` removes only those nets, reserves the proposed exit, reroutes and refills. `improve` batches candidates, splits failed batches and retries directions or more neighbors. It normally allows at most **30 attempts** and stops starting new attempts after **1,200 seconds**; an already-started attempt can run longer. [13] [26] [13]

The acceptance rule is more nuanced than “every edit strictly reduces the error count”: `worth` considers unconnected, routing errors, starved thermals and other errors; a same-count result can be kept when the targeted pads are helped without worsening the measured categories. That local trade can be useful, but count-only acceptance can conceal a changed violation identity or an undesirable new failure. HyperRoute should compare **typed violation identities, connectivity partitions and protected-object changes**, not only totals, with atomic rollback. [13]

The reported progression on the large demo was **25 → 9 → 0** starved pads for the original placement and **13 → 4 → 0** for the KouRoute placement. PR #3 increased reported times from **261 to 416 s** and **415 to 449 s**; PR #4's complete runs were **871 s** and **519 s**, respectively. These are two configurations, run once under shared load. The zero is an observed outcome, not a proof that every board can be repaired; a blocked pad may lack legal copper, a via, a valid fill or a tolerable reroute. [11] [12]

## Wide Copper and Via Arrays

**KouRoute explicitly separates generating conductive geometry from proving that the geometry carries the intended current.** `kouroute/wide.py`'s `strips` searches a **0.1 mm grid**, prices narrow space, forms zones and reports the narrowest achieved width. For sequential `wide` entries, later polygons avoid earlier ones; within an entry, several orderings can put unsuccessful nets earlier. This improves feasibility but remains order- and grid-dependent, not a global optimum. [14] [14]

PR #4 adds `side: both`: a route can change between front and back, with overlapping patches at transitions. `padvias.stitch` examines actual same-net overlaps, tests candidate via grids at **0.75 mm pitch** and keeps the densest of nine offsets that satisfy its checks. Pad placement is allowed only when `via_in_pad` is enabled. `cli.py`'s `add_wide` can now draw configured wide zones even for a route-only workflow; this is a behavior change for users who previously supplied `wide` but did not call `place`. [15] [12]

Separately, PR #3's opt-in `pad_vias` invokes `padvias.add` and `pattern` before signal routing. It targets eligible large, undrilled, single-side pads on configured **plane nets**, using pad-local axes and checking the via disk and obstacles across layers. Defaults are **2.0 mm minimum pad size** and **1.2 mm pitch**; it is not a blanket thermal-via generator for arbitrary nets. A demo reported **17 vias in one pad** at 1 mm pitch. Filled/capped via-in-pad requirements, solder wicking, drill spacing, resin, copper thickness and assembler constraints require explicit review. [15] [10] [11]

For fixed KouESC placement, twelve FET-to-sense connections and the battery input routed with zero reported opens/errors, but the nominal **4 mm** entry narrowed to **3.4 mm** at the transition. With large parts also moved and 25 strips, the nominal **2 mm** sense connections narrowed to **0.6–1.7 mm** and had **one to four vias**. Keeping the original placement while adding the motor-side strips left **two opens** after **1,159 s**. Moreover, placement does **not** reserve corridors for `side: both`. These observations argue for explicit minimum-width and via-count constraints, achieved-versus-requested reporting, and electrical/thermal review rather than treating a DRC-clean zone as a power sign-off. [12]

## Differential Pairs and Length Matching

**PR #5 is a staged, geometry-aware experiment, not a released or impedance-aware high-speed router.** At `a2cf9da48628bc5e9f8a577e54426362ff34da01`, `pairs.py`'s `prepare` and `ports` identify configured pair members, pull width/gap/via-gap from KiCad net classes unless overridden, enforce applicable floors, and identify paired endpoint ports. Pairs or matched nets with existing retained tracks are not simply overwritten. [19] [18]

In `src/pfr.c`, `pair_astar` searches a **centerline state** that includes direction and which conductor is on which side; the two offset traces are checked at each step. The coarser pair lattice leaves room for 45-degree bends. `spread` widens the pair to the needed via separation for a synchronized layer change and closes it again. When endpoint pin order is reversed or no coupled escape fits, the end can be left for individual routing, including an underpass. These choices protect geometric pairing, but a fallback escape can reduce coupled length, alter return paths and add vias. [38] [38] [38] [17]

`pairs.route` runs pairs and named matching-group nets **before general routing**, checks candidate pair copper with KiCad, and retries failed pairs around accepted ones. `cli.py`'s `closed` makes an additional search for other pads trapped by the early pair geometry; up to three outer attempts add those pads to a repelling guard and retain the best candidate by the number still shut in. The resulting pair/matched copper is held fixed during later ordinary routing. This can improve pin escape while still reserving too much scarce space for the rest of a dense board. [19] [19] [35] [35]

`tune.py` measures copper connectivity with `Lengths` and places controlled bends in available space. `tune` first lengthens **whole pairs or single nets across a group**, then adjusts the shorter member for intra-pair skew; `tune_all` can restore untuned copper if the DRC reports routing errors. Measurements run pad-center to pad-center and include estimated via depth. When a complete stackup is absent, the implementation falls back to board thickness and evenly spaced layers. Equal millimeters are not equal propagation delay across different dielectric/layer environments, and the implementation does not calculate impedance. [20] [19] [20] [18]

Evidence and limitations are specific:

- `tests/test_pairs.py` includes synthetic bends, a paired layer-transition fence, reversed pins and a save/reload measurement check. The final PR commit addresses that last case. [21] [4]
- The author reports a four-layer demo with **seven pairs and two matching groups**, zero opens/errors in KiCad **7.0.11 and 10.0.9**. `examples/demo_pairs.kicad_dru` includes a **0.149 mm minimum pair-gap** rule and **0.3 mm maximum camera-net skew** rule; the PR reports DRC verification of the camera group. This does not mean arbitrary `.kicad_dru` constraints are modeled during search. [16] [22] [24]
- On the crowded **77 × 72 mm, two-signal-layer, 340-connection** board, three test pairs gave zero opens and pair skew below **0.01 mm**, but **two starved thermals** remained. Eight pairs plus matching six nets left **three opens** in a stopped run. The baseline without pairs reached zero thermals in about **19 minutes**. [16]
- `Report.measure` exposes lengths, skew, side-by-side fraction and via counts. A missed match target is visible in the report but **does not by itself make the exit code fail**. No real-signal validation is reported. Do not interpret numerical length agreement as SI, timing or fabrication qualification. [19] [18] [16]

## Placement and Benchmark Evidence

**The 0.4–0.5.1 changes extend the existing annealer into a more complete placement workflow, but the result is still a heuristic candidate for human review.** `place.py` selects movable small or explicitly named `large` parts; `src/kpl.c` uses simulated annealing, rectangular part/pin models, hard and soft masks, and mirrored groups. A large-part move can carry nearby related small parts. When at least four large parts are mixed with small ones, `problem` prepares a large-only stage and `anneal` tries four large-only candidates per seed before the full placement. [23] [39] [23] [23]

The objective already included wire length, crossings, congestion, decoupler proximity, pin escape and `near` goals at 0.2.0. The upgrade adds large-part handling and single-side wide-copper corridor considerations: `kpl.c`'s `strips` approximates a shortest tree between relevant pins and scores obstructions; `wide.py` later draws the actual zones. `place.py` tries multiple seeds, runs eight coarse-grid routing rounds on eligible candidates and ranks them with `difficulty`, incorporating blocked connections, congestion, missed proximity, short-net and wide-strip penalties. Coarse trial routing is a useful routability proxy, not a substitute for final DRC. [25] [39] [23]

Version 0.5.0 adds explicit `at` positions for connectors and holes, `kouroute parts` and pad listings, reference-annotated SVGs and an `AGENTS.md` workflow for starting with a heap outside the outline. The agent can formulate constraints and inspect the picture; it does not turn an annealer into an electrically knowledgeable designer. The project says the end-to-end agent-assisted example was one **34 × 26 mm, 37-part** board; connector orientation still needed human checking. Placement does not flip sides or use arbitrary rotations. [1] [40] [41] [24]

Version 0.5.1's `is_mark`, `set_marks` and `corner_spot` identify global fiducials, place two on a diagonal or three near separate corners when feasible, and preserve locked or explicitly positioned marks. Local fiducials are treated differently; `marks: stay` supports marks deliberately left on a frame. Other off-board parts must be explicitly placed or selected for placement, and unpulled movable parts are kept in the board model. Recognizing an assembly feature by name/property is helpful but can misclassify unusual libraries; a mechanical check remains necessary. [1] [23] [23]

### The eight-tool comparison

The author used the four-layer **34 × 26 mm demo, 29 movable parts**; **46 × 46 mm Tigard, 73**; and a **90 × 80 mm large demo, 86 parts and two signal layers**. The table reports placement times in that order and a compact reading of the published outcomes. “Open/DRC/vias/mm” refers to KiCad 10.0.8 measurements after routing, not a placement-only quality score. The separate published routed example is **76.7 × 72 mm**; do not conflate those dimensions. [24] [24] [24]

| Placer | Approximate placement seconds | Reported result or limitation |
|---|---:|---|
| KouRoute 0.5.1 | 8 / 38 / 185–295 | Six internal trials; three large-demo placements routed cleanly by Freerouting. |
| PCBCraft 0.1.12 | 2 / 10 / 2 | Routable on all three; three non-routing marks remained off-board on the large demo. |
| KiCadRoutingTools `1dc0899` | 56 / 182 / 374 | Tigard was shorter than KouRoute; one of three large-demo runs had one open. |
| CadMust-Neo `bbed168` | 13 / 39 / 51 | Tigard pad overlaps in two of three placements; one large-demo route had one open and one error. |
| kicad-tools 0.39.0 | 600 / 600 / 600 | Stopped at 600 seconds; small demo had 10 opens and 14 errors, Tigard overlaps. |
| Open Auto Router `a8b0501` | 12 / 27 / 45 | Small demo retained opens; one Tigard run did not finish in seven minutes. |
| Place and Route Plugin 0.4.0 | — / — / 90 | Did not fit the two small boards; its placement is intended for its own router. |
| atoplace `722be5a` | 14 / 30 / 24 | Off-board parts on the two small boards; early-stage tool. |
| pyplacer `34baa02` | 233 / >900 / >900 | Small-demo overlap; two larger placements exceeded 15 minutes. |

The four-layer demo favored its creator; KouRoute selected among six candidates using its own router, and several competitors were run near defaults. On small boards, random tools generally got three attempts selected by **KouRoute-routed** opens, errors and length, while KouRoute, kicad-tools and atoplace had one outer run. The large-demo comparison uses Freerouting because KouRoute 0.5.1 did not finish under default settings; PR #2 subsequently improved that case. **55 fiducial-clearance errors** across three competitors were excluded because the clearance did not carry through the Freerouting exchange. Shared-machine timing, differing timeouts, selective seed reporting, existing-error subtraction and plugin-specific workflows further limit inference. A short trace total on an incomplete route is not automatically better. Use this as a reproducible hypothesis set, not a general ranking. [24] [24]

## Synthesis

**For HyperRoute, prioritize controlled comparisons and verification over importing an algorithm wholesale.** The comparison below uses the documented HyperRoute snapshot at `cc7cdce8fad4ddb34684054ab7da03299c839f65`; it is a capability comparison, not an independent validation of HyperRoute's claims. The KouRoute findings are conceptual descriptions only, not implementation code. [28]

| Dimension | What HyperRoute already documents | Recommended clean-room evaluation |
|---|---|---|
| Escape and determinism | `--neckdown-um`, effective width floors, optional `--prune-unroutable`, pass rollback and deterministic staged routing. | Test narrow-power-pin escapes against class and project minima; compare explicit stable net keys across OS/libc; separate proof, search budget and geometry-version invalidation. Preserve deterministic work limits independently of elapsed-time watchdogs. [28] [28] |
| Planes and thermal repair | Plane fanout, thermal-spoke reservation, refill checks and optional thermal-gap relaxation. | A/B test a **soft spoke-opportunity cost** and DRC-guided local blocker repair against existing options. Keep rules unchanged unless explicitly authorized; compare violation identities, connectivity and retained copper, not just aggregate counts. [28] [13] |
| Pairs and matching | A staged `diff_pairs` / `length_match` pipeline and native pair inspection/tuning. | Add or reuse original synthetic fixtures for paired-via fanout, reversed pin order, reload-stable measurement and a pair that traps a third net. Report coupling, unpaired escape, via count, skew and failed targets separately; do not infer SI from length alone. [28] [28] [21] |
| Placement and power | Placement trials, closed-loop placement and power-plane options. | Benchmark large-part-first trials, single-side corridor reservation and fiducial containment against existing placement on held-out boards. Gate wide-copper proposals on explicit current, thermal, via and manufacturing requirements rather than accepting any geometrically valid narrowing. [28] [28] [12] |
| Preservation and acceptance | Native input verification, incremental routing and optional complete-only output. | Keep immutable source snapshots, protected copper/locks, explicit rule provenance and atomic candidate rollback. Require independent native KiCad DRC plus connectivity and manufacturing checks; an internal clean verdict can still leave KiCad DRC unchecked. [28] [28] [28] [28] |

**Scaling and limits:** Dense raster state grows approximately with board area times routing layers divided by the square of grid spacing; halving grid pitch therefore costs roughly four times the cells before search overhead. KouRoute's implementation caps routing layers at **32** and configured plane nets at **eight**; PR #5's pair state adds orientation/polarity dimensions and rejects an excessively large pair grid. Coarsening may make fine-pitch channels disappear, while more layers, nets, pads and DRC/refill cycles raise memory and runtime. The cited large-board results cover only a few placements; they do not establish behavior on substantially larger or high-layer-count production boards. [9] [10] [38] [29]

**Decision:** Use KouRoute's improvements as testable designs for escape preservation, local thermal repair and transparent placement scoring. Promote a HyperRoute change only if it improves a predeclared, independently checked corpus without regressions in completion, typed DRC, repeatability, protected geometry or physical-design constraints. DRC-clean is necessary but not sufficient: neither the reported KouRoute boards nor PR #5's real signals have been physically qualified. [29] [16]

## References

1. *Comparing 10170372f...fe06d8e1f · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/compare/10170372f...fe06d8e1f
2. *api.github.com*. https://api.github.com/repos/kouhei1970/KouRoute/tags?per_page=100
3. *api.github.com*. https://api.github.com/repos/kouhei1970/KouRoute/pulls/5
4. *Comparing fe06d8e1f...a2cf9da48 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/compare/fe06d8e1f...a2cf9da48
5. *KouRoute/hatch_build.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/hatch_build.py
6. *KouRoute/.github/workflows/check.yml at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/.github/workflows/check.yml
7. *見本の配線をLinux、macOS、Windowsで自動的に試す by kouhei1970 · Pull Request #1 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/pull/1
8. *信号2層の大きな基板を、標準の設定で最後まで配線する by kouhei1970 · Pull Request #2 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/pull/2
9. *KouRoute/src/pfr.c at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/src/pfr.c
10. *KouRoute/docs/settings.md at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/docs/settings.md
11. *面とパッドをつなぐ線が足りないエラーを減らし、大きなパッドにビアを並べる設定を足す by kouhei1970 · Pull Request #3 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/pull/3
12. *太い銅箔を表と裏にまたがって描けるようにし、面への線が足りないエラーを0にする by kouhei1970 · Pull Request #4 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/pull/4
13. *KouRoute/kouroute/respoke.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/kouroute/respoke.py
14. *KouRoute/kouroute/wide.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/kouroute/wide.py
15. *KouRoute/kouroute/padvias.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/kouroute/padvias.py
16. *差動ペアを2本並べて引き、長さをそろえる by kouhei1970 · Pull Request #5 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/pull/5
17. *KouRoute/docs/how-it-works.md at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/docs/how-it-works.md
18. *KouRoute/docs/settings.md at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/docs/settings.md
19. *KouRoute/kouroute/pairs.py at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/kouroute/pairs.py
20. *KouRoute/kouroute/tune.py at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/kouroute/tune.py
21. *KouRoute/tests/test_pairs.py at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/tests/test_pairs.py
22. *KouRoute/examples/demo_pairs.kicad_dru at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/examples/demo_pairs.kicad_dru
23. *KouRoute/kouroute/place.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/kouroute/place.py
24. *KouRoute/README.en.md at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/README.en.md
25. *KouRoute/README.en.md at 10170372f1c07a463fe13bb1a7ac945bcac44322 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/10170372f/README.en.md
26. *KouRoute/kouroute/cli.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/kouroute/cli.py
27. *Evaluate KouRoute as a routing reference for PCB Gen · Issue #18 · Takazudo/zudo-pcb-gen · GitHub*. https://github.com/Takazudo/zudo-pcb-gen/issues/18
28. *hyperroute/README.md at cc7cdce8fad4ddb34684054ab7da03299c839f65 · lfarrand/hyperroute · GitHub*. https://github.com/lfarrand/hyperroute/blob/cc7cdce8fad4ddb34684054ab7da03299c839f65/README.md
29. *GitHub - kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute
30. *KiCadの基板を命令1つで自動配線するツールを個人が公開 - FabScene（ファブシーン）*. https://fabscene.com/new/make/kouroute-kicad-autorouter
31. *配線はAIに、確かめるのは人に。KiCadの配線からDRCまで命令1つで進める「KouRoute」が公開 | HuRoC*. https://media.huroc.org/articles/kouroute-kicad-autorouter-drc
32. *Release KouRoute 0.7.0 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/releases/tag/v0.7.0
33. *api.github.com*. https://api.github.com/repos/kouhei1970/KouRoute/releases?per_page=100
34. *KouRoute/tests/demo.sh at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/tests/demo.sh
35. *KouRoute/kouroute/cli.py at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/kouroute/cli.py
36. *KouRoute/kouroute/export_grid.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/kouroute/export_grid.py
37. *KouRoute/kouroute/spokes.py at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/kouroute/spokes.py
38. *KouRoute/src/pfr.c at a2cf9da48628bc5e9f8a577e54426362ff34da01 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/a2cf9da48/src/pfr.c
39. *KouRoute/src/kpl.c at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/src/kpl.c
40. *KouRoute/AGENTS.md at fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902 · kouhei1970/KouRoute · GitHub*. https://github.com/kouhei1970/KouRoute/blob/fe06d8e1f/AGENTS.md
41. *GitHub - myamazum/KouRoute: Experimental integration combining KouRoute with KiCadRoutingTools for automated PCB routing. · GitHub*. https://github.com/myamazum/KouRoute
