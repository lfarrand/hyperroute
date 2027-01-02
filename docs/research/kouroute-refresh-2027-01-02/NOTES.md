# KouRoute refresh review, 2 January 2027

**Scope:** Clean-room technical refresh of [`kouhei1970/KouRoute`](https://github.com/kouhei1970/KouRoute)
from the [27 December 2026 baseline](../kouroute-2026-12-27/NOTES.md) (`0.2.0`, commit
[`10170372f1c07a463fe13bb1a7ac945bcac44322`][base_kr]) through release **`v0.7.0`**
([`fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902`][v070], published 31 December 2026 at 23:43:44 UTC)
and open **PR `#5`** ([`a2cf9da48628bc5e9f8a577e54426362ff34da01`][pr5_head], 1 January 2027),
cross-checked against HyperRoute `648bc8bb8` (Items `1` to `1102`, Waves `1` to `93`).

**Bottom line:** Between `0.2.0` and `v0.7.0` + PR `#5`, KouRoute advanced rapidly across nine
mainline commits (`0.4.0`, `0.5.0`, `0.5.1`, `v0.6.0`, `v0.7.0`) plus one active differential-pair
branch. Most low-level engine upgrades (stable tie-breaking, local pin neck-down, unreachable-terminal
pruning, pre-route thermal-spoke protection, coupled differential pairs, single-ended/bus length
matching) are already implemented or planned in HyperRoute (`1–1102`). Six genuinely novel,
high-value clean-room gaps remain and are added as **Wave 94 (Items `1103` to `1108`)**:
post-route starved-thermal spoke straightening and targeted blocker rip-up (`1103`), oriented
thermal/current via-array synthesis on large exposed plane pads (`1104`), general obstacle-avoiding
variable-width and dual-side high-current copper corridors with phase-optimized overlap via stitching
(`1105`), pre-routed differential-pair escape-trap detection and guard-halo re-routing (`1106`),
automatic board-level global-fiducial corner placement and unpulled-part outline containment (`1107`),
and a KouRoute `v0.7.0`+ router refresh paired with a fair head-to-head open-source placer referee
(`1108`).

## 1. Evidence and provenance

- **Prior baseline:** [`docs/research/kouroute-2026-12-27/NOTES.md`](../kouroute-2026-12-27/NOTES.md)
  reviewed commit `10170372f` (`0.2.0`, 27 December 2026, before any tags or releases existed) and
  produced Phase BN (Items `547–553`, all now done). Item `547` subsequently benchmarked KouRoute
  `0.6.0` (`0f4182337`) on 48 public boards on 28–29 December 2026
  ([sweep record](../../../bench/sweeps/2026-12-28_item547-kouroute/README.md)).
- **Parallel CLI deep research:** Ran [`PROMPT.txt`](PROMPT.txt) via `parallel-cli research run
  --processor ultra-fast --text` (run ID `trun_a9856c0370424028921e3273bf7c7cf7`, completed in
  2 m 02 s; verbatim report preserved in [`REPORT.md`](REPORT.md)) plus an advanced web search
  (`search_a0b7afcb613d982c5ce217d0e18d9f04`) covering post-Dec-26 articles, discussions, and
  benchmarks.
- **Direct GitHub primary-source verification (2 January 2027):** Verified repository metadata,
  tags (`v0.6.0`, `v0.7.0`), release notes, all 9 mainline commits (`10170372f...fe06d8e1f`),
  PRs `#1` to `#5`, and conceptual module behavior across `README.en.md`, `docs/how-it-works.md`,
  `docs/settings.md`, `AGENTS.md`, `hatch_build.py`, `src/pfr.c`, `src/kpl.c`, `kouroute/cli.py`,
  `kouroute/export_grid.py`, `kouroute/place.py`, `kouroute/spokes.py`, `kouroute/respoke.py`,
  `kouroute/padvias.py`, `kouroute/wide.py`, `kouroute/pairs.py`, and `kouroute/tune.py`.
- **HyperRoute comparison base:** Commit `648bc8bb8` (Items `1` to `1102`, including Wave 92
  `1098–1100` and Wave 93 `1101–1102`), inspecting [PLAN.md](../../PLAN.md),
  [ARCHITECTURE.md](../../ARCHITECTURE.md), [OTHER_ROUTERS.md](../../OTHER_ROUTERS.md),
  `src/router_negotiate.cpp`, `include/kr/zone_refiller.hpp`, `src/zone_refiller.cpp`,
  `include/kr/drc_refill_repair.hpp`, `include/kr/power_stage_pours.hpp`,
  `include/kr/diff_pair_router.hpp`, `src/placer.cpp`, `src/power_planes.cpp`, `src/rf_copper.cpp`,
  `src/hdi_via_templates.cpp`, and `tools/kouroute_bench.py`.
- **Clean-room boundary:** MIT-licensed upstream (`kouhei1970/KouRoute`, copyright 2026 Kouhei).
  Zero upstream code, fixtures, or board data were imported. All proposed HyperRoute items describe
  independent, deterministic C++/Python clean-room designs verified against KiCad `10.0.9`.

## 2. What changed in KouRoute since 27 December 2026

| Date (UTC) | Milestone / PR | Commit | Verified conceptual changes |
|---|---|---|---|
| 2026-12-27 | `0.2.0` baseline | `10170372f` | Small-part placement + PathFinder router (covered in 27 Dec review). |
| 2026-12-27 | `0.4.0` | `3b072128e` | Large-part (`large`) two-stage SA placement (when `>= 4` large parts, runs 4 large-only trials per seed first); `apart` and `short` placement objectives; single-side `wide` copper corridor reservation in `kpl.c` and obstacle-avoiding variable-width zone synthesis in `wide.py`. |
| 2026-12-27 | `0.5.0` | `0f6d66d97` | From-scratch placement starting from an off-board heap; explicit `at` coordinate/angle anchors for connectors and holes; `kouroute parts [--pads]` inspection CLI; reference-annotated placement SVGs; expanded `AGENTS.md` agent workflow. |
| 2026-12-28 | `0.5.1` | `a32075a9f` | Automatic board-level global fiducial (`is_mark` / `set_marks`) placement 4 mm inside board corners before general placement (2 marks on a diagonal, 3 at non-collinear corners; `pad_prop_fiducial_loc` excluded; `"marks": "stay"` option for frame fiducials); unpulled movable parts kept inside the outline; custom pad clearance honoured on unnetted fiducial pads. |
| 2026-12-28 | `0.6.0` commit | `882a47b9b` | `pyproject.toml` + `hatch_build.py` packaging for one-line `uvx ... kouroute demo`; probes `$CC`/`cc`/`gcc`/`clang` and falls back to PyPI `ziglang` if no local C compiler exists. |
| 2026-12-28 | Placement study | `0f4182337` | Published comparison of KouRoute `0.5.1` vs. 8 open-source placers (`PCBCraft 0.1.12`, `KiCadRoutingTools`, `CadMust-Neo`, `kicad-tools 0.39.0`, `OpenAutoRouter`, `Place and Route Plugin 0.4.0`, `atoplace`, `pyplacer`) across 3 boards (`demo_4layer`, `Tigard`, 90×80 mm large demo). |
| 2026-12-29 | PR `#1` / **`v0.6.0`** | `ae001edd2` | Deterministic equal-size tie-breaking in `src/pfr.c` (`by_size`, `by_failure` fall back to `nets.txt` order across OS/libc `qsort`); cross-platform CI matrix (`.github/workflows/check.yml`) on Linux KiCad 8/9/10/11-rc1, macOS Apple/Intel, and Windows Server 2025 KiCad `10.0.9`. |
| 2026-12-30 | PR `#2` | `d38a03b4b` | Large 2-signal-layer board completion (`77×72 mm`, 340 connections): automatic local pin neck-down (`neck_mm`, default 1 mm from pad edge, emitted as `N` polylines and reported per net), unreachable-terminal pruning (`Term.dead`), default `router.history` raised `0.3 → 1.0`, per-cycle time limit `600 → 1800 s`, stagnation `router.patience = 60`. Closed opens on two placements (`261 s`, `415 s`) but left `25` and `13` `starved_thermal` errors. |
| 2026-12-31 | PR `#3` | `2d308bd14` | Starved-thermal mitigation + `pad_vias`: vias pushed outside zone thermal-relief gap when `via_in_pad` is off; soft plane-pad halo cost in `cost.bin` (`ROUND_PADS = 1.0`); post-route `spokes.py` straightens bent pad-to-via runs and injects shortest unobstructed radial stubs into adjacent zone copper (reducing `starved_thermal` `25 → 9` and `13 → 4`); opt-in `pad_vias` (`padvias.py`) stamps pad-axis-aligned via arrays inside large undrilled plane pads (`min_size = 2.0 mm`, `pitch = 1.2 mm`). |
| 2026-12-31 | PR `#4` / **`v0.7.0`** | `fe06d8e1f` | Dual-side high-current copper (`wide` `"side": "both"`): `wide.py` routes strips across `F.Cu` and `B.Cu` with overlap patches, sequential multi-rule polygon avoidance, and 4-pass pinched-net reordering; `padvias.stitch` places 0.75 mm stitching vias across `F.Cu ∩ B.Cu` overlaps using a 9-offset phase search maximizing legal via count (`via_in_pad`-safe); `cli.py` now draws `wide` zones in route-only mode too. Added `respoke.py`: for pads still encircled after `spokes.py`, picks a minimum-blocker pad-to-via spoke corridor, rips up only blocking movable non-plane nets, reserves the corridor, re-routes blockers, and verifies with KiCad DRC (driving `starved_thermal` `9 → 0` and `4 → 0` on the two reported placements). |
| 2027-01-01 | Open PR `#5` | `91a4a069b` → `3027efe98` → `a2cf9da48` | Experimental coupled differential-pair routing (`pairs.py`, `pair_astar` in `src/pfr.c`) and meander length matching (`tune.py`): routes pairs and matched groups first, widens for synchronized paired vias (`spread`), falls back to single-ended escape on reversed pin order, adds `closed()` escape-trap detection + `guard` halo re-routing when frozen pairs seal off non-pair IC pads (`3027efe98`), matches inter-pair/group and intra-pair lengths with pad-center-to-pad-center + via-barrel measurement, and fixes length measurement stability after board save/reload (`a2cf9da48`). |

## 3. Deep engineering analysis of new KouRoute mechanisms

### 3.1 Post-route starved-thermal remediation (`spokes.py` + `respoke.py`)
- **Why pre-route protection alone can still leave `starved_thermal`:** Even with thermal-spoke
  corridor protection (`export_grid.py` relief halo; HyperRoute Item `848` `--protect-thermal-spokes`
  and Wave 93 Item `1102`), dense 2-signal-layer boards and multi-segment grid exits still produce
  two distinct post-refill failures:
  1. **Bent exit runs:** A multi-segment pad-to-via exit leaves the pad at a jog; KiCad's thermal
     spoke counter requires a continuous straight radial connection crossing the thermal relief gap
     into zone copper. Pulling the bent pad-to-via chain into one straight segment (when exact
     clearances permit) recovers a counted spoke with zero rerouting.
  2. **Encircled pads:** Foreign tracks wrap around the thermal-gap perimeter, blocking all
     remaining spoke directions. `respoke.py` evaluates candidate radial segments to existing or
     fresh same-net vias just outside the relief gap, scores each by the count of distinct movable
     blocking nets (`len(block)` + tie-break), temporarily rips up *only* those blockers, reserves
     the spoke+via halo, and re-routes the ripped-up nets.
- **KouRoute limitation to avoid:** `respoke.py` uses a 1,200 s wall-clock stop and count-only
  `worth` acceptance (which can mask a violation identity swap). HyperRoute's clean-room version
  (Item **`1103`**) must use deterministic attempt/expansion budgets, typed KiCad DRC identity
  comparison (zero new violations, zero lost connected pad groups), and atomic rollback.

### 3.2 Oriented thermal/current via arrays on large exposed pads (`padvias.py`)
- **Mechanism:** Before signal routing, selects large undrilled single-side pads on plane nets
  (`min_size >= 2.0 mm`), transforms the pad polygon into its own local `(u, v)` principal axes,
  places a centered grid at configured pitch (`1.2 mm` default), filters every site so the entire
  via annular ring stays inside the pad polygon and clears opposite-side pads, drills, keepouts,
  and routing rules across every copper layer, and stamps those vias as fixed copper.
- **KouRoute limitation to avoid:** KouRoute explicitly does *not* compute current capacity,
  thermal resistance, or solder-wicking / VIPPO fabrication requirements. HyperRoute's clean-room
  version (Item **`1104`**) integrates IPC-2152 via-array current/thermal sizing (`via_current.cpp`),
  explicit VIPPO / solder-mask-dam / wicking manufacturing disclosures, and opt-in plane/power-pad
  targeting.

### 3.3 General obstacle-avoiding variable-width & dual-side high-current copper (`wide.py` + `padvias.stitch`)
- **Mechanism:** Rather than restricting wide copper to fixed buck-converter roles (`SW`/`VIN`/`VOUT`,
  HyperRoute Item `192`), `wide.py` takes arbitrary `(nets, parts, width, side, clearance)` rules,
  precomputes clearance masks across 8 progressively narrower half-width levels, runs a Dijkstra
  pathfinder that penalizes narrow clearance levels (so the strip stays full width where open and
  necks smoothly only through unavoidable bottlenecks), converts rasterized copper to simplified
  Douglas-Peucker KiCad zones, re-orders pinched nets first across up to 4 passes, and makes later
  rules avoid earlier wide zones. With `"side": "both"`, the search can transition between `F.Cu`
  and `B.Cu` (paying a fixed side-change penalty and avoiding pads unless `via_in_pad` is enabled),
  producing overlapping copper patches that `padvias.stitch` populates with vias by testing 9
  sub-pitch `(x, y)` grid phase offsets (`3 × 3`) to maximize legal stitching via density.
- **KouRoute limitation to avoid:** On `kouesc_hard`, 2 mm target strips narrowed silently to
  `0.6–1.7 mm` with `1–4` vias without checking whether that satisfied load current, and placement
  did not reserve dual-side transition zones. HyperRoute's clean-room version (Item **`1105`**)
  enforces explicit minimum-neck and IPC-2152 transfer-via ampacity floors (failing/reporting any
  strip that falls below electrical requirements) and adds placement-stage dual-side corridor
  reservation.

### 3.4 Pre-routed differential-pair escape-trap detection & guard-halo re-routing (PR `#5`)
- **Mechanism:** Both HyperRoute (`src/diff_pair_router.cpp`, Item `57`) and KouRoute PR `#5`
  route differential pairs before general nets and keep them frozen. On crowded 2-signal-layer
  boards, an early pair routinely sweeps across neighbouring IC pads and seals off their only
  escape route. KouRoute commit `3027efe98` detects newly trapped non-pair pads (`closed()`),
  accumulates them into a repelling `guard` list, and re-routes the pairs outside a guard halo
  around those pads (bounded iterations, retaining the candidate with the fewest trapped non-pair
  pads). Commit `a2cf9da48` also fixed a subtle bug where measured pair lengths drifted after
  saving and reloading the `.kicad_pcb`.
- **KouRoute limitation to avoid:** PR `#5` uses geometric mm-only lengths without layer velocity,
  impedance calculation, or exit-code failure on missed skew targets. HyperRoute already has
  stackup-aware delay/impedance/skew checking (`58`, `59`, `60`, `69`, `851`, `877`), so Item
  **`1106`** cleanly adds deterministic non-pair escape-trap probing, guard-halo pair re-routing,
  and save/reload length-invariance verification on top of HyperRoute's existing high-fidelity
  differential router.

### 3.5 Board-level global-fiducial corner placement & unpulled-part containment (`0.5.1`)
- **Mechanism:** Global assembly fiducials have no electrical net, so wirelength-driven placers
  (analytical or SA) have zero force pulling them onto the board — KouRoute's 8-tool comparison
  showed `PCBCraft` leaving all 3 fiducials off-board across all 3 runs, and showed 55 fiducial
  copper-clearance DRC violations when custom pad clearances were dropped during DSN exchange.
  KouRoute `0.5.1` detects global fiducials (`pad_prop_fiducial_glob`, excluding IC-local
  `pad_prop_fiducial_loc`), places 2 on a diagonal or 3 at non-collinear corners with a 4 mm rail
  inset before general placement, constrains all other unpulled movable parts inside the outline,
  and stamps custom fiducial pad clearance into the routing grid.
- **Comparison with HyperRoute Item `268`:** Item `268` reserves *panel* rails and *panel*
  fiducials from an explicit panel profile (`--panel-profile`). It does not auto-place board-level
  global fiducials during full-board placement, prevent zero-net parts from stranding outside
  `Edge.Cuts`, or verify custom fiducial pad clearances survive DSN/native routing intact. Item
  **`1107`** closes that gap cleanly.

### 3.6 External router refresh (`v0.7.0`+) and fair multi-placer benchmark
- **KouRoute router delta since Item `547`:** Item `547` benchmarked KouRoute `0.6.0` (`0f4182337`)
  on 48 public boards, hitting 8 double timeouts (`90 s` cap) and 2 fixed-object rejections
  (teardrop zone edits on `complex_hierarchy` and `flat_hierarchy`). `v0.7.0` changed `history`
  (`0.3 → 1.0`), added `neck_mm`, `Term.dead`, `patience`, and `spokes`/`respoke`, and PR `#5`
  adds pairs/matching. Re-evaluating `v0.7.0`+ under the same strict KiCad `10.0.9` referee
  checks whether completion improved without relaxing protected-object or DRC gates.
- **Open-source placer landscape:** KouRoute's `0f4182337` study is the first public multi-tool
  benchmark comparing 9 open KiCad placers (`KouRoute`, `PCBCraft`, `KiCadRoutingTools`,
  `CadMust-Neo`, `kicad-tools`, `OpenAutoRouter`, `Place and Route Plugin`, `atoplace`, `pyplacer`)
  by actually routing every output and judging via KiCad DRC. However, its protocol favored KouRoute
  (using KouRoute's own demo, 6 internal seeds vs. 1–3, and excluding 55 fiducial-clearance errors).
  HyperRoute has no external multi-placer referee benchmark yet (`tools/placement_eval.py` evaluates
  HyperRoute alone). Item **`1108`** refreshes `tools/kouroute_bench.py` for `v0.7.0`+ and adds a
  fair, symmetric multi-placer referee harness using identical locked anchors, strict fiducial/rule
  enforcement, and independent KiCad `10.0.9` scoring.

## 4. Deduplication matrix against HyperRoute (`Items 1–1102`)

| KouRoute feature (`0.4.0`–`v0.7.0` & PR `#5`) | HyperRoute status (`Items 1–1102`) | Decision |
|---|---|---|
| Deterministic `qsort` tie-breaking on equal-size nets (PR `#1`, `ae001edd2`) | Standing gate (`AGENTS.md`, `test_golden.cpp`, Item `144`); node-index deterministic ties | **Already covered** |
| Cross-platform CI demo matrix Linux/macOS/Windows (PR `#1`, `ae001edd2`) | `.github/workflows/ci.yml`, `full-gate.yml`, `release.yml`, Items `137`, `144`, `220`, `224` | **Already covered** |
| `uv`/`uvx` + PyPI `ziglang` build hook (`0.6.0`, `882a47b9b`) | HyperRoute ships prebuilt native C++ CLI/GUI/PCM zips for all 3 OSes (Item `137`); no runtime compiler or 500 MB cache needed | **Rejected (N/A)** |
| Automatic local pin neck-down (`neck_mm`, PR `#2`, `d38a03b4b`) | `--neckdown-um`, Items `499`, `860` (`--max-neck-mm`), `877` (diff-pair neck-down), `1102` (power tapering + neck-down) | **Already covered** |
| Unreachable-terminal pruning (`Term.dead`, PR `#2`, `d38a03b4b`) | Already in `src/router_negotiate.cpp` (`st.unreachable`), Item `580`, and Item `853` (mid-search reachability abort) | **Already covered** |
| Wall-clock time limit (`1800 s`), `history=1.0`, `patience=60` (PR `#2`) | Wall-clock cutoffs violate determinism (`AGENTS.md`); negotiation schedules belong under Items `135`, `225`, `549` | **Rejected (wall-clock)** / **Covered (`135`, `225`)** |
| Pre-route thermal-spoke protection & relief-gap via exclusion (PR `#3`, `2d308bd14`) | Implemented in Item `848` (`--protect-thermal-spokes`, `src/zone_refiller.cpp`) and extended in Wave 93 Item `1102` | **Already covered (`848`, `1102`)** |
| Post-route `starved_thermal` spoke straightening, radial stub insertion, and targeted blocker rip-up (`spokes.py` + `respoke.py`, PR `#3` & `#4`) | Pre-route protection (`848`, `1102`) and violation deletion (`548`) do not straighten bent pad-to-via exits, inject radial stubs, or rip up minimum blockers around encircled plane pads | **Add — Item `1103` (Wave 94)** |
| Oriented via-array synthesis inside large exposed plane pads (`pad_vias`, PR `#3`, `2d308bd14`) | `power_planes.cpp`, `rf_copper.cpp` (`611`), `hdi_via_templates.cpp` (`882`) lack automatic pad-local thermal/current via arrays on exposed pads with IPC-2152 sizing & VIPPO disclosure | **Add — Item `1104` (Wave 94)** |
| General obstacle-avoiding variable-width & dual-side (`F.Cu`/`B.Cu`) high-current copper corridors + 9-phase overlap via stitching + placement corridor reservation (`0.4.0`, PR `#4`) | Item `192` (`power_stage_pours.cpp`) is fixed-role buck families (`SW`/`VIN`/`VOUT`) with single anchor clusters; Item `237` bridges islands; no general dual-side variable-width corridor + phase-maximized overlap stitcher | **Add — Item `1105` (Wave 94)** |
| Coupled pair centerline routing, paired vias, reversed-pin fallback, single/pair meanders (PR `#5`, `91a4a069b`) | Covered at higher EM/delay fidelity by Items `57`, `58`, `59`, `60`, `69`, `90`, `189`, `570`, `575`, `851`, `877` | **Already covered** |
| Pre-routed diff-pair escape-trap detection (`closed()`), guard-halo pair re-routing, and reload-stable length measurement (PR `#5`, `3027efe98`, `a2cf9da48`) | `src/diff_pair_router.cpp` freezes pairs before general routing without probing whether frozen pairs shut in adjacent non-pair pads or re-routing pairs outside a guard halo | **Add — Item `1106` (Wave 94)** |
| Large-part-first two-stage SA placement, `at`/`apart`/`short` constraints, heap-to-route agent workflow (`0.4.0`, `0.5.0`) | Covered by HyperRoute placer, floorplan/keepout/region rules, schematic-driven placement, and local AI workspace (`46`, `47`, `102`, `103`, `178`, `302`, `467`, `550–552`, `920`, `1038`) | **Already covered** |
| Board-level global-fiducial corner placement (`pad_prop_fiducial_glob`), unpulled-part outline containment, and fiducial clearance enforcement (`0.5.1`, `a32075a9f`) | Item `268` reserves explicit *panel* profiles; does not auto-place board-level global fiducials at corners, keep zero-net parts inside `Edge.Cuts`, or guard custom fiducial pad clearances in DSN/native routing | **Add — Item `1107` (Wave 94)** |
| KouRoute `v0.7.0`+ router refresh and head-to-head open-source placer referee benchmark (`0f4182337`, `fe06d8e1f`) | Item `547` tested `0.6.0` only; no external multi-placer benchmark harness compares HyperRoute's placer against `PCBCraft`, `KouRoute place`, and `KiCadRoutingTools` under a neutral KiCad `10.0.9` judge | **Add — Item `1108` (Wave 94)** |
| Count-only DRC acceptance (`worth` in `respoke.py`); exit-0 despite non-routing DRC errors or missed length-match targets | Violates HyperRoute's zero-new-DRC-by-identity and explicit electrical sign-off gates (`AGENTS.md`, `1061`, `1095`) | **Explicitly rejected** |
| Geometric-only wide strips and pad vias without current/thermal/VIPPO verification | KouRoute narrows 2 mm strips to 0.6 mm and adds open pad vias without ampacity/wicking checks; HyperRoute requires IPC-2152 and explicit manufacturing disclosure | **Rejected as-is** (upgraded with IPC-2152 & disclosure in `1104`, `1105`) |

[base_kr]: https://github.com/kouhei1970/KouRoute/tree/10170372f1c07a463fe13bb1a7ac945bcac44322
[v070]: https://github.com/kouhei1970/KouRoute/tree/fe06d8e1f7b2ee1f320a697cab5be3c50c1c5902
[pr5_head]: https://github.com/kouhei1970/KouRoute/tree/a2cf9da48628bc5e9f8a577e54426362ff34da01
