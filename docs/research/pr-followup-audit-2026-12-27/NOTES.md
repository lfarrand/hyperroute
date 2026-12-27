# Pull Request Follow-Up Audit (2026-12-27)

## Scope and pull request counts

This audit inspects all pull requests on `lfarrand/hyperroute` across every status (open, draft, merged, and closed).
The base commit for verification is `29207c079` (after Merge Train 20, with plan items 1 to 505 in `docs/PLAN.md`).
All KiCad references use KiCad 10.0.9.

Paginated GitHub API queries (`repos/lfarrand/hyperroute/pulls?state=all&per_page=100`) returned **467 pull requests** from `#1` to `#470` with zero missed pages.
Three numbers in `1..470` are not pull requests:
- `#139` is a closed GitHub issue (`Bound clearance memory and finish DSN limit tests and drill diagnostics after #138`).
- `#350` and `#354` return HTTP 404 from the GitHub API.

| Range | Total PRs | Merged | Closed (non-draft) | Closed (draft) | Open (draft) | Open (ready) | Prior audit coverage |
|---|---:|---:|---:|---:|---:|---:|---|
| `#1` to `#252` | 251 | 247 | 2 | 2 | 0 | 0 | Phase R (items 88 to 97) and Phase X (items 172 to 183) |
| `#253` to `#265` | 13 | 13 | 0 | 0 | 0 | 0 | Phase X (items 172 to 183) |
| `#266` to `#470` | 203 | 139 | 48 | 9 | 6 | 1 | Full detail audit in this pass |
| **Total (`#1` to `#470`)** | **467** | **399** | **50** | **11** | **6** | **1** | **All 467 PRs inspected** |

## Summary of extracted follow-ups and dispositions

This audit extracted **112 distinct follow-up, defect, deferred-check, and extra-work records** from PR descriptions across `#1` to `#470` (excluding routine CI-wait notes and already-satisfied merge-order notes).
Each record was checked against live source files on `29207c079` and against plan items `1` to `505` plus decisions `1` to `50`:

| Disposition | Count | Description |
|---|---:|---|
| Already implemented | 33 | Fixed or wired in current `src/`, `tools/`, `tests/`, `.github/workflows/`, or Merge Train 21 |
| Already tracked | 31 | Covered by an existing open or in-progress item in `1` to `505` (or Decision 9) |
| Already implemented / tracked | 9 | One part is already implemented and the remainder is tracked in items `1` to `505` |
| Superseded / closed | 6 | Closed by a Kill criterion, Section 5 no-go, bounded input limit, or out-of-repo rule |
| **Genuine unaddressed gap** | **33** | **Grouped into 12 new plan items in Phase BL (items `525` to `536`, Wave 53)** |
| **Total extracted records** | **112** | **79 already covered and 33 genuine unaddressed gaps** |




## 1. Open and closed-unmerged pull requests (68 PRs)

### Open pull requests (7)

| PR | State | Branch | Item | Verified disposition |
|---|---|---|---|---|
| `#288` | Open draft | `item-94-escape-lane-guard` | 94 | Already tracked in item `94` (`in progress`). Partial code landed in Train 20; board checks and exclusive PC timing remain in item `94`. |
| `#289` | Open draft | `item-84-gpu2-exit-connections` | 84 | Already tracked in item `84` (`in progress`). Partial code landed in Train 20; exclusive PC comparison and real carriers remain in item `84`. |
| `#290` | Open draft | `item-96-solver-accuracy` | 96 | Already tracked in item `96` (`in progress`). Partial code landed in Train 20; exclusive timing and remaining solver checks remain in item `96`. |
| `#297` | Open draft | `item-81-mc9-fragment-repair` | 81 | Already tracked in item `81` (`in progress`). Partial code landed in Train 20; 4x/8x losses and 1.5x exclusive PC test remain in item `81`. |
| `#317` | Open draft | `item-123-estimate` | 123 | Already tracked in item `123` (`in progress`). Exclusive PC 1 s limit check and peak-RAM comparison remain in items `123` and `292`. |
| `#382` | Open draft | `item-95-large-board-scaling` | 95 | Already tracked in item `95` (`in progress`). Conflict resolution, 29-board KiCad 10.0.9 check, and exclusive M2 timing remain in item `95`. |
| `#465` | Open ready | `item-296-apple-timing-protocol` | 296 | Already tracked in item `296` (`in progress`). Awaits Lee review; M5 Max calibration spread failures on 8 KRT boards belong to item `296`. |

### Closed without direct merge (61)

- **PR `#41`** (closed draft, `hypot` change A): Superseded by PR `#42` (change B, merged) and item `10` (`done 2026-11-22`).
- **PR `#59`** (closed, `segments_intersect` symmetry and tests): Already implemented in `src/geometry.cpp` (origin symmetry comment and fix) and items `97` and `143` (`done`).
- **PR `#60`** (closed, `ctest --parallel 8` in coverage job): Already implemented in `.github/workflows/ci.yml` (PR `#61` and PR `#202`).
- **PR `#129`** (closed draft, GPU and ray-tracing research): Superseded by Decision 44, Decision 45, and Phase AC (items `206` to `217`).
- **PR `#287`** (closed draft, item 41 off-grid tracks): Landed via Merge Train 10 (`#460`); remaining open demo connections stay tracked in item `41` (`in progress`) and Decision 33.
- **PR `#319`** (closed draft, item 133 external suites): Landed via Merge Train 9 (`#458`); item `133` is `done 2026-12-23`. Optional `zap25` set and busy-PC `amiga2000` repeat were explicitly optional exclusions.
- **PR `#324`, `#325`, `#326`, `#327`, `#385`** (closed, items 142, 144, 146, 148, 139): Landed via Merge Trains 1, 6, and 10 (`#431`, `#438`, `#460`). Items `144` and `146` remain `in progress` pending post-merge CI runs on `main`.
- **PR `#336`, `#384`, `#387`, `#388`, `#393`** (closed drafts, items 171, 135, 92, 83, 137): Partial implementations landed via Merge Train 19 (`#470`). Items `171`, `135`, `92`, `83`, and `137` stay `in progress` with their open gates recorded in `docs/PLAN.md`.
- **PR `#383`** (closed draft, item 149 versioned dirty queue): Superseded and closed at Kill criterion on `2026-12-24` (0% endgame repeats on 29 boards; Section 5 of `docs/PLAN.md`).
- **PR `#404` to `#430`, `#432`, `#437`, `#440` to `#447`, `#449`, `#452` to `#457`, `#459`** (43 closed PRs): Individual item branches landed via Merge Trains 1 to 12 (`#431`, `#433`, `#434`, `#435`, `#436`, `#438`, `#448`, `#450`, `#458`, `#460`, `#461`, `#462`). Every follow-up note inside their descriptions is audited individually in Section 2 below.

## 2. Detailed follow-up ledger for PRs `#253` to `#470`

| # | Source PR | Extracted follow-up or defect | Verified codebase / plan check | Disposition | Target |
|---|---|---|---|---|---|
| 1 | `#253`, `#256`, `#257` | Reconcile sprint closeouts for items 1 to 87 | Reconciled in PR `#259` and `tools/plan_graph.py` (item `219`) | Already implemented | PR `#259`, item `219` |
| 2 | `#254`, `#255` | Promote `--wide-batch` and `--escape-planner` closeouts | Reconciled in PR `#259`; items `15` and `64` are `done` | Already implemented | PR `#259` |
| 3 | `#258`, `#259` | Reconcile `ab_bench.py --pin-main-cpu` with MC8 CCD masks | Fixed in item `89` (`done 2026-12-17`) | Already implemented | Item `89` |
| 4 | `#258`, `#259` | Audit `orangecrab` `-8` under `--prune-unroutable`, drop `--via-renegotiate`, check `--pass-rollback` | Covered by item `94` (`in progress`) and items `134`/`135` (`in progress`) | Already tracked | Items `94`, `135` |
| 5 | `#259` | Windows `live_view` Slowloris test deadline flake | Fixed in item `97` (`done 2026-12-18`) | Already implemented | Item `97` |
| 6 | `#260`, `#264` | Keep soft keep-away partners out of wide-batch waves; apply Decision 42 to KiCad releases | Data race fixed in PR `#264`; KiCad 11 held in item `162` (`in progress`) | Already implemented / tracked | PR `#264`, item `162` |
| 7 | `#261`, `#266` | Run full gate and 6-ZIP release dry run before tagging v0.2 | Tracked in items `7`, `20`, `137`, `316` (`in progress`) | Already tracked | Items `20`, `137`, `316` |
| 8 | `#262`, `#267`, `#297` | MC9 deferred wave losses, portal fragment joins, and 1.5x exclusive PC timing | Tracked in item `81` (`in progress`) | Already tracked | Item `81` |
| 9 | `#263`, `#274`, `#287` | Remaining open demo connections (`video`, `StickHub`, `interf_u`) and Glasgow `+3V3` | Glasgow fixed in item `172` (`done 2026-12-17`); remaining opens in item `41` (`in progress`) and items `227`–`237` | Already tracked | Items `41`, `230`–`237` |
| 10 | `#269` | `tools/bench_history.py` `parallel` column can exceed 100% | Historical finding on `29207c079`; already fixed in Merge Train 21 at commit `9748fad99a56e0bf0ddc2bf46383f1c7c72c4362` (`tools/bench_history.py`, lines 215 to 216) | Already implemented | Train 21 (`9748fad99`) |
| 11 | `#269` | Tools tests emit unclosed-file `ResourceWarning`s | Still unaddressed in `tests/python/test_tools.py` | **Genuine unaddressed gap** | **Item 535** |
| 12 | `#270` | `kicad_noswig.py` curve approximation and KiCad 11 matrix | Curves fixed in items `371`, `377`, `394` (`done`); KiCad 11 in items `136` (`done`), `162` (`in progress`), `311` (`open`) | Already implemented / tracked | Items `162`, `311`, `377` |
| 13 | `#271` | MC10 Track A exclusive PC AMD uProf IBS measurements | Tracked in items `82` (`in progress`) and `298` (`open`) | Already tracked | Items `82`, `298` |
| 14 | `#273`, `#289` | GPU2 multi-BGA real carriers and exclusive Step M2 comparison | Tracked in item `84` (`in progress`) | Already tracked | Item `84` |
| 15 | `#276`, `#290` | Thermal multigrid accuracy, exclusive profiling, and motor calibration | Tracked in item `96` (`in progress`) | Already tracked | Item `96` |
| 16 | `#278`, `#288` | Negotiable escape-lane losses on 6 boards and exclusive M2 timing | Tracked in item `94` (`in progress`) | Already tracked | Item `94` |
| 17 | `#280`, `#296`, `#386` | Keep `--pour-layer-cost` off until power-pour island bridging closes `coldfire`/`video` opens | Tracked in item `17` (`in progress`) and item `237` (`open`) | Already tracked | Items `17`, `237` |
| 18 | `#284`, `#293` | Copperhead microboard rounded pad corners and group spread | Implemented in PR `#293` (item `105`, `done 2026-12-19`) | Already implemented | PR `#293` |
| 19 | `#285`, `#286` | Verify benchmark-results branch publish and visible Windows editor check | Benchmark workflow active; live Windows editor check in items `7` and `92` (`in progress`) | Already tracked | Items `7`, `92` |
| 20 | `#292` | Curved or recessed board-edge connector placement | Implemented in item `305` (`done 2026-12-25`) | Already implemented | Item `305` |
| 21 | `#301` | Exact open count when `kicad-cli` hits 499-entry DRC limit | Implemented in item `222` (`done 2026-12-22`) | Already implemented | Item `222` |
| 22 | `#303` | Declaration-order determinism sweeps on native `.kicad_pcb` inputs | Implemented in item `309` (`done 2026-12-25`) | Already implemented | Item `309` |
| 23 | `#306` | Connect Item 163 footprint power fields to `--dc-cases` (`117-after-163.patch`) | Verified implemented in `src/dc_cases.cpp` (`resolve_operating_power`) | Already implemented | `src/dc_cases.cpp` |
| 24 | `#307` | Tune region classifier on calibration split against frozen verification split | Implemented in item `301` (`done 2026-12-25`, 98.5% agreement) | Already implemented | Item `301` |
| 25 | `#314` | Verify both affected net trees in KiCad 10.0.9 for Step K2 branch repair | Tracked in item `41` (`in progress`) and item `230` (`open`) | Already tracked | Items `41`, `230` |
| 26 | `#315` | Re-test `--shove` with independent shove budget on large boards | Tested and removed at Kill gate in item `233` (`done 2026-12-25`, Section 5) | Superseded / Kill gate | Item `233` |
| 27 | `#316`, `#384` | Complete 29-board portfolio evaluation, PC timing, and 17-board held-out check | Tracked in item `135` (`in progress`) | Already tracked | Item `135` |
| 28 | `#317` | Check 1 s limit in exclusive PC slot and compare memory model with full-route peaks | Tracked in items `123` (`in progress`) and `292` (`open`) | Already tracked | Items `123`, `292` |
| 29 | `#318` | Fix 4 rejected large-board sessions and run uncapped large boards | Four sessions fixed in item `231` (`done 2026-12-22`); uncapped runs in item `232` (`open`) | Already implemented / tracked | Items `231`, `232` |
| 30 | `#321` | Exact-arc contact check and stitching capacitor reactance in return-path audit | Implemented in item `308` (`done 2026-12-25`) | Already implemented | Item `308` |
| 31 | `#322` | Measure arc-to-chord discretization error in KiCad board reader | Implemented in item `315` (`done 2026-12-22`) | Already implemented | Item `315` |
| 32 | `#323` | Physical stackup delay model for pin-pair audit; `pin_constraints` in IPC plugin | Stackup delay done in item `312` (`done 2026-12-25`); `pin_constraints` wired in `kicad_plugin/hyperroute_ipc/plugin_tabs.py` (Train 19) | Already implemented | Item `312`, `plugin_tabs.py` |
| 33 | `#324` | No check examines minimum width of a surface/rotated pad (`docs/AUDIT_COVERAGE.md`) | Verified open in `docs/AUDIT_COVERAGE.md` (row 5) and `src/fab_profile_audit.cpp` | **Genuine unaddressed gap** | **Item 531** |
| 34 | `#325` | Run `route-identity` and `compare-routes` on `main` and decide required status | Tracked in item `144` (`in progress`) | Already tracked | Item `144` |
| 35 | `#326` | Run all four `quality.yml` jobs (including `mutation`) on `main` and inspect SARIF | Tracked in item `146` (`in progress`) | Already tracked | Item `146` |
| 36 | `#328` | Remove duplicate `import re` in `tools/part_data_fetch.py` | Verified single `import re` at line 28 of `tools/part_data_fetch.py` | Already implemented | `tools/part_data_fetch.py` |
| 37 | `#335` | Isolate shared Python process-global SWIG-free reader state across test modules | Fixed in item `223` (`done 2026-12-22`, per-caller reader) | Already implemented | Item `223` |
| 38 | `#336`, `#387` | Visible Windows KiCad editor Apply, Discard, Cancel, and single-Undo checks | Tracked in items `7`, `92`, `171` (`in progress`) | Already tracked | Items `7`, `92`, `171` |
| 39 | `#340` | Wire `--profile-corridors` into `--wide-batch` negotiation path | Implemented in item `291` (`in progress`, awaiting exclusive PC timing) | Already tracked | Item `291` |
| 40 | `#344` | KiCad 11 DRC identity diffs, Windows vs WSL `rp2350` diff, headless selection/Undo | Tracked in items `162` (`in progress`), `311` (`open`), `92` (`in progress`) | Already tracked | Items `92`, `162`, `311` |
| 41 | `#348` | Run continuous pad-access audit on large-board corpus before reopening item 128 | Covered by item `232` (`open`) and item `229` (`done`) | Already tracked | Item `232` |
| 42 | `#353` | Confirm `referee.py` / `same_rules_drc.py` flags against unlicensed `ai-pcb-layout-boards` | Third-party unlicensed repo; external operator caveat only | Superseded / out of repo | Item `184` |
| 43 | `#356`, `#368`, `#373` | Document `referee.*`, `ses.*`, and hole-to-copper codes in `docs/USER_GUIDE.md` | Implemented in item `221` (`done 2026-12-22`, 295+ codes checked by `tools/check_findings.py`) | Already implemented | Item `221` |
| 44 | `#357` | Exclusive-slot check of `--gpuroute-backend hip` on ROCm host | Tracked in item `289` (`open`, PC cross-router comparison) | Already tracked | Item `289` |
| 45 | `#360` | Measure per-cluster expansion limits for `--bus-lane-orders` on large boards | Implemented in item `293` (`done 2026-12-26`, Merge Train 20) | Already implemented | Item `293` |
| 46 | `#366`, `#421` | `run_second_checker()` in `tools/fab_output_check.py` returns `"verdict": "pass"` after running only `--version` / `-v` | Verified live in `tools/fab_output_check.py` (lines 1572 to 1602): never runs a netlist cross-check | **Genuine unaddressed gap** | **Item 525** |
| 47 | `#367` | Connect Phase Z electrical solvers (items 192, 193, 194, 196) to `ElectricalIntentInputs` | Verified in `src/finding_witness.cpp` and `src/audit_report.cpp`: `ElectricalIntentInputs` is never populated | **Genuine unaddressed gap** | **Item 530** |
| 48 | `#368` | Add native Altium `.PcbDoc` and Cadence Allegro `.brd` writers for bidirectional export | Verified absent across `src/` and items `1` to `505` (item `313` covers `.ses` import only) | **Genuine unaddressed gap** | **Item 536** |
| 49 | `#369` | Join adjacent collinear equal-width pieces across polyline boundaries in `--widen-kept` | Verified in `src/widen_kept.cpp` (lines 1000 to 1024): splits within one polyline only | **Genuine unaddressed gap** | **Item 534** |
| 50 | `#370` | Add end-to-end CLI `--pcb-in`/`--pcb-out` unit test for `thermal_pad_overrides` | Existing C++ tests cover checkpoint serialization (`tests/test_native_checkpoint.cpp`), `PlaceRouteLoop` write-back (`tests/test_place_route_loop.cpp`), and DSN CLI JSON key output (`tests/test_power_planes.cpp`), but no end-to-end CLI `--pcb-in`/`--pcb-out` round-trip test exercises `thermal_pad_overrides` | **Genuine unaddressed gap** | **Item 535** |
| 51 | `#373` | Live `gerbonara` differential area check on real boards | Verified `gerbonara` live execution remains untested in CI / PC | **Genuine unaddressed gap** | **Item 525** |
| 52 | `#374` | Improve placer legalization on curved/dense boards (`StickHub`) and calibrate inferred weights | Legalization fixed in item `299` (`done 2026-12-22`); weight calibration in item `300` (`open`) | Already implemented / tracked | Items `299`, `300` |
| 53 | `#375` | Update `KICAD10_MAX_SCHEMATIC_VERSION` when Decision 42 moves to KiCad 11 | Tracked in item `162` (`in progress`, held by Decision 42) | Already tracked | Item `162` |
| 54 | `#376`, `#378` | Investigate 17.7 K underestimate on SO-8 1s0p; add forced-air validation fixtures | SO-8 tracked in item `303` (`in progress`); forced-air completed in item `304` (`done 2026-12-25`) | Already implemented / tracked | Items `303`, `304` |
| 55 | `#377` | 3D field-solver calibration for commutation-loop partial inductance | Completed and closed at Kill gate in item `307` (`done 2026-12-25`) | Superseded / Kill gate | Item `307` |
| 56 | `#380` | Wire `FloorplanSpec::part_rules` into analytical placer attraction forces | Implemented in item `302` (`done 2026-12-26`) | Already implemented | Item `302` |
| 57 | `#382` | Complete Item 95 merge, 29-board DRC, and exclusive M2 timings | Tracked in item `95` (`in progress`) | Already tracked | Item `95` |
| 58 | `#388` | Run exclusive-PC M2 Kill-gate A/B for GPU MIS Phase 2 (`--gpu-mis`) | Tracked in item `83` (`in progress`) | Already tracked | Item `83` |
| 59 | `#389` | Optimize per-edge `DruRuleEngine` evaluation on dense boards; fix `kicad_noswig.py` rotated `B.Cu` / NPTH slots | `DruRuleEngine` cost tracked in item `290` (`open`); `kicad_noswig.py` fixed in items `223`, `371`, `384` | Already implemented / tracked | Items `223`, `290`, `371`, `384` |
| 60 | `#391`, `#392` | Forced-airflow heatsink curves and wake/blockage modeling | Forced-air evaluated and marked unvalidated in item `304` (`done 2026-12-25`); single-part flat-plate error exceeded 15% | Superseded / closed | Item `304` |
| 61 | `#393`, `#417` | Trusted signing dry run, PCM install check, and signed release manifests / JSON statements | Tracked in items `137` (`in progress`) and `316` (`in progress`) | Already tracked | Items `137`, `316` |
| 62 | `#399` | MPS 11 mm creepage scope, 302 pour opens, and independent load/thermal data | Creepage covered by items `246`–`253` (`done`); pours in item `17` (`in progress`); data in items `177`, `179` (`done`) | Already implemented / tracked | Items `17`, `246`–`253` |
| 63 | `#402` | Name hosts for Intel Arc B580 and NVIDIA GPU speed measurements | Tracked in items `212`, `213`, `216` (`open`) | Already tracked | Items `212`, `213`, `216` |
| 64 | `#404`, `#431` | `bind_drive()` in `src/pin_voltage_limits.cpp` accepts multi-pin resistor arrays; no copper continuity check; one-sided limits stay `unassessed`; requires a DC load in case | Verified live in `src/pin_voltage_limits.cpp` (lines 112 to 140) and `src/dc_cases.cpp` | **Genuine unaddressed gap** | **Item 528** |
| 65 | `#406` | Add `wave_replay` test exercising a kept backward heuristic (`kept_backward`) | Verified no test in `tests/` replays a kept backward heuristic | **Genuine unaddressed gap** | **Item 535** |
| 66 | `#409`, `#410`, `#415`, `#422`, `#426` | Add `test_designer_replay`, `test_review_record`, `test_bypass_refill`, `test_reduce_case`, `test_via_protection` to `ci.yml` coverage step | Verified all five are present in `.github/workflows/ci.yml` (item `393`, `done 2026-12-25`) | Already implemented | `.github/workflows/ci.yml`, item `393` |
| 67 | `#410` | `glasgow_revC` gave `drc-failed` from audit while KiCad reported 0 new violations | Hollowed keepout cutout fixed in item `326` (`done 2026-12-23`); common-edge zone keepout covered in Item 526 | Already implemented / tracked | Item `326`, **Item 526** |
| 68 | `#413`, `#434` | Verify `protection_checks` on a real board with a series protection switch; align `"REF.PIN"` vs `{"ref", "pin"}` selector syntax with `pin_voltage_states` | Verified in `src/protection_audit.cpp` and `src/pin_voltage_limits.cpp` | **Genuine unaddressed gap** | **Item 528** |
| 69 | `#418` | Replace IPC-2152 default via current limits with coupon data; fix fixed `/tmp` test dirs | Coupon study completed in item `254` (`done 2026-12-25`); `git grep` shows no live tests writing fixed `/tmp` paths | Already implemented | Item `254` |
| 70 | `#418` | Check PTH component hole barrels, optional copper-filled vias, and optional strict exit / return-net `V_min` gate for over-limit vias | Verified absent in `src/via_current.cpp` and `src/dc_cases.cpp` | **Genuine unaddressed gap** | **Item 533** |
| 71 | `#419` | Mask-opening pad without copper gets no keepout | Fixed in item `353` (`done 2026-12-24`) and tracked in item `384` (`in progress`) | Already implemented / tracked | Items `353`, `384` |
| 72 | `#420`, `#431` | Enable `-Wall -Wextra` on `kr_tests` (~524 GCC 13/14 warnings + Clang `-Wshorten-64-to-32` / `-Wmissing-field-initializers`) | Verified in `CMakeLists.txt` and `tests/CMakeLists.txt`: warning flags apply to `kr_core` and `hyperroute-gui` only | **Genuine unaddressed gap** | **Item 535** |
| 73 | `#424` | `src/insulation.cpp` skips copper graphics (`gr_line`, `gr_rect`, `gr_poly`) and chamfered/trapezoid pads, marking every domain pair `unknown` | Verified live in `src/insulation.cpp` (lines 417 to 426) | **Genuine unaddressed gap** | **Item 531** |
| 74 | `#426` | `src/board_audit.cpp` still treats vias without `(tenting ...)` as open on both faces; IPC plugin replaces vias without protection type | Verified live in `src/board_audit.cpp` (lines 4525 to 4552) and `kicad_plugin/hyperroute_ipc/hr_kicad.py` | **Genuine unaddressed gap** | **Item 527** |
| 75 | `#427`, `#436` | Fab audit of `jetson-agx-thor-baseboard` exceeds 25 min; `vme-wren` primitive cap and `RoyalBlue54L-Feather` drill diameter rejected | Verified unaddressed in `src/fab_profile_audit.cpp` and `src/gerber_reader.cpp` | **Genuine unaddressed gap** | **Item 531** |
| 76 | `#429` | SWIG-free reader ignores rule-area cutouts and default via tenting | Fixed in items `326` (`done 2026-12-23`) and `327` (`done 2026-12-25`) | Already implemented | Items `326`, `327` |
| 77 | `#435`, `#436` | `ResetUuid` loop in `kicad_roundtrip.py`; `via_protection_findings` in `review_record.py`; `a.type` in `sort_findings()`; `test_insulation.cpp` mode `100644`; `has_point()`/`has_number()` in `insulation.cpp` | Verified all five are already implemented on `29207c079` | Already implemented | Train 5 / `src/` / `tools/` |
| 78 | `#437` | `experiments/native_gpu/metal.mm` uses macOS 15-deprecated `fastMathEnabled` | Verified live at `experiments/native_gpu/metal.mm` line 70 | **Genuine unaddressed gap** | **Item 535** |
| 79 | `#438` | Missing SPDX header in `bench/sweeps/2026-12-23_item210-metal-m5-max/probe.mm` and stale line citation in `docs/AUDIT_COVERAGE.md` | Verified both live on `29207c079` | **Genuine unaddressed gap** | **Item 535** |
| 80 | `#441` | `attach_to_pin` uses first matching pad for pass/fail while measuring nearest pad on multi-pad nets | Verified live in `src/copperhead_parity.cpp` (lines 620 to 641) | **Genuine unaddressed gap** | **Item 530** |
| 81 | `#443` | `tools/board_fact_verify.py` `(net "GND")`, zone split, and outline arcs | Fixed in item `389` (`done 2026-12-24`) | Already implemented | Item `389` |
| 82 | `#443` | C++ `read_zone_rings()` skips outer-polygon arcs; `dru:keepout:zone` false violation on common edge; adjacent cutouts and no-courtyard footprint keepouts; `verify_power_refill.py` and `visual_report.py` ignore zone cutouts | Verified live in `src/kicad_pcb.cpp` (line 3574), `src/audit_report.cpp` (lines 488 to 526), `tools/verify_power_refill.py` (line 535), and `tools/visual_report.py` (line 836) | **Genuine unaddressed gap** | **Item 526** |
| 83 | `#443` | SWIG-free DSN `smd_smd` clearance and `glasgow_revC` round mask openings | Tracked in item `384` (`in progress`, mask-opening keepouts) | Already tracked | Item `384` |
| 84 | `#444` | Bezier curves in `Edge.Cuts` outline reader | Implemented in item `377` (`done 2026-12-24`, Merge Train 9) | Already implemented | Item `377` |
| 85 | `#445` | Unreadable `.kicad_pro` file (mode `000`) silently treated as absent with no message | Verified live in `src/dru_rules.cpp` (line 956) and `src/cli.cpp` (line 2944) | **Genuine unaddressed gap** | **Item 529** |
| 86 | `#452` | Open-pin audit uses board DNP instead of assembly variant, skips typed pads without pad numbers, and cannot run ERC on external sub-sheets outside project folder | Verified live in `src/open_pin_audit.cpp` (lines 59 to 61) | **Genuine unaddressed gap** | **Item 529** |
| 87 | `#454` | `tests/live_scene.mjs` and `tests/live_scene_motion.mjs` do not run in CI | Verified absent from `.github/workflows/ci.yml` | **Genuine unaddressed gap** | **Item 535** |
| 88 | `#456` | `--net-width-um` causes `GridRouter::build_class_tests()` to build one dense array per width class | Verified live in `src/router_grid.cpp` (line 3435) | **Genuine unaddressed gap** | **Item 532** |
| 89 | `#459` | Pair search single coarse grid on large boards; skipped-net count mismatch on non-native plans | Fixed in items `386` and `387` (`done 2026-12-24`) | Already implemented | Items `386`, `387` |
| 90 | `#461`, `#462` | Train 11–12 review notes: `finding_page.cpp` zero-character UTF-8 division, `finding_order.cpp` `NaN`/`isfinite` guard, distinct touching-copper code, sub-20 µm narrow-track gap edge case, kept-copper piece sorting, and 4 surviving mutation tests | Verified live in `src/finding_page.cpp` (line 317) and `src/finding_order.cpp` (lines 33 to 63) | **Genuine unaddressed gap** | **Item 530** |
| 91 | `#464`, `#466`, `#467`, `#468`, `#470` | Partial integrations kept `in progress` across Merge Trains 14 to 19 (`83`, `92`, `135`, `137`, `171`, `260`, `263`, `286`, `287`, `291`, `303`, `313`, `316`, `321`, `323`, `335`, `384`, `402`, `409`) | Every partial item is already tracked as `in progress` in `docs/PLAN.md` | Already tracked | Items `83`..`409` |

## 3. Re-audit of PRs `#1` to `#252` (checking past Phase R and Phase X)

Phase R (PR `#253`, items `88` to `97`) and Phase X (PR `#266`, items `172` to `183`) already recovered the main pre-ship follow-ups from PRs `#1` to `#265`.
Re-scanning all 251 PRs from `#1` to `#252` against live code on `29207c079` found 21 residual follow-up items; 13 are already implemented, tracked, or superseded, and 8 remain genuinely unaddressed:

| # | Source PR | Extracted follow-up or defect | Verified codebase / plan check | Disposition | Target |
|---|---|---|---|---|---|
| 92 | `#17` | `--drop-dangling` pour crossing when neither endpoint lies inside pour | Fixed in `src/existing.cpp` (line 1322 comment and crossing check) | Already implemented | `src/existing.cpp` |
| 93 | `#26` | `SpatialIndex` allocates up to 96 MB (~0.4 s) for a single far-off track on a tiny board; size bucket table by item count | Verified in `src/obstacles.cpp` (lines 1318 to 1336): `bucket_grid` still sizes by bounding box | **Genuine unaddressed gap** | **Item 532** |
| 94 | `#31` | `tools/incremental_check.py` keeps a duplicate regex SES parser instead of reusing `tools/session_copper.py` | Verified live in `tools/incremental_check.py` (lines 147 to 187) | **Genuine unaddressed gap** | **Item 535** |
| 95 | `#31` | Raise CI Python coverage floor from 80% to 90% (Decision 9) | Tracked in Decision 9 (`docs/PLAN.md`, awaits Lee) | Already tracked | Decision 9 |
| 96 | `#38` | `tests/python/test_briefs.py` checks lane item sets but not lane item order | Verified in `tests/python/test_briefs.py` (`lane_problems` compares `frozenset`) | **Genuine unaddressed gap** | **Item 535** |
| 97 | `#42` | `dist_point_segment` dot-product overflow near `1e155` | Input lengths bounded to `2^31 - 1` nm in PR `#138`; `orient` scaled in `src/geometry.cpp` | Superseded / bounded | PR `#138` |
| 98 | `#59` | `segments_intersect` endpoint-order asymmetry at tolerance edge | Fixed in `src/geometry.cpp` (line 194) | Already implemented | `src/geometry.cpp` |
| 99 | `#153` | Pass `refill` through to `kicad_roundtrip.run()` in `tools/paired_bench.py` | Verified implemented in `tools/paired_bench.py` (line 1026) | Already implemented | `tools/paired_bench.py` |
| 100 | `#156` | `docs/DEVELOPMENT_DASHBOARD.md` still linked `docs/NEXT_50.html` | Verified fixed in `docs/DEVELOPMENT_DASHBOARD.md` (line 3) | Already implemented | `docs/DEVELOPMENT_DASHBOARD.md` |
| 101 | `#158` | Enforce paired-via mirroring in `DiffPairStrategy::LeadAndFollow` (`src/diff_pair_router.cpp`) | Verified unaddressed in `src/diff_pair_router.cpp` | **Genuine unaddressed gap** | **Item 534** |
| 102 | `#165` | Expose `PageStats` / `first_refusal` diagnostics on `kr::LargePagesReport` for C++ library callers | Verified `LargePagesReport` in `include/kr/router.hpp` (line 1079) lacks `first_refusal`; only `src/cli.cpp` reads `PageStats` | **Genuine unaddressed gap** | **Item 534** |
| 103 | `#170` | Outer-layer solder-mask conformal correction and 3D via barrel parasitic delay | Covered by item `408` (`open`, pin-pair and via barrel delay) | Already tracked | Item `408` |
| 104 | `#172` | Live `focus_finding` / `select_pad_by_uuid` in `hr_kicad.py` | Verified implemented in `kicad_plugin/hyperroute_ipc/hr_kicad.py` (lines 887 and 1017) | Already implemented | `hr_kicad.py` |
| 105 | `#173` | Distribute differential-pair skew compensation across multiple consecutive straight spans | Verified in `src/diff_pair_tuner.cpp` (lines 1244 to 1249): single-span deficit only | **Genuine unaddressed gap** | **Item 534** |
| 106 | `#208` | Optional IPC-2152 adjacent-plane thermal-coupling modifiers using `KiCadStackup::dielectrics_between()` | Verified commented in `include/kr/current_sizing.hpp` (line 219) but not applied in sizing | **Genuine unaddressed gap** | **Item 533** |
| 107 | `#225` | Outer-layer starved-thermal local clearance relaxation before solid-connect fallback | Verified unaddressed in `src/power_planes.cpp` | **Genuine unaddressed gap** | **Item 533** |
| 108 | `#234`, `#244` | Diagonal-angle min-cut projection and multigrid preconditioning; empirical Green correction | Tracked in item `96` (`in progress`) | Already tracked | Item `96` |
| 109 | `#250` | Retain pre-global movable mask in `src/placer.cpp` for `PlacerMode::Missing`; add parallel via-stitching escalation | Both verified implemented (`staged_reference` in `src/placer.cpp` line 7179; `escalate_parallel_transition_vias` in `src/place_route_loop.cpp` line 2172) | Already implemented | `src/placer.cpp`, `src/place_route_loop.cpp` |
| 110 | `#251` | Add `--place`, `--bus-corridors`, and `--guide-layer` to `PluginTabSettings` | Verified implemented in `kicad_plugin/hyperroute_ipc/plugin_tabs.py` (lines 389 to 393) | Already implemented | `plugin_tabs.py` |
| 111 | `#232`, `#245` | Share read-only `CoarseHeuristic` tables and deduplicate `RepairOverlay` helpers | Tracked in item `95` (`in progress`, PR `#382`) | Already tracked | Item `95` |
| 112 | `#238` | Forward zone/keepout polygons in zero-SWIG `placement_eval.py` DSN bridge | Superseded by `tools/kicad_noswig.py` (items `223`, `326`, `371`, `384`) | Superseded | Items `223`, `326` |

## 4. New plan items added in Phase BL (Wave 53, items 525 to 536)

1. **525** — Replace the version-only second-checker pass in `tools/fab_output_check.py` with a real netlist check and live `gerbonara` check (`#366`, `#373`, `#421`).
2. **526** — Read outer-polygon arcs in KiCad zones, fix common-edge rule-area and cutout checks, and read zone cutouts in Python tools (`#427`, `#443`).
3. **527** — Use KiCad 10.0.9 default via tenting in `src/board_audit.cpp` and preserve via protection types in the IPC plugin (`#426`).
4. **528** — Restrict pull-up drive checks to two-pad resistors, check copper continuity, allow one-sided voltage limits, and align pin selectors (`#404`, `#413`, `#431`, `#434`).
5. **529** — Refuse unreadable `.kicad_pro` files and fix variant DNP, nameless typed pads, and external sub-sheets in the open-pin audit (`#445`, `#452`).
6. **530** — Populate `ElectricalIntentInputs` from Phase Z solvers and fix finding labels, ordering guards, `attach_to_pin`, and Train 11–12 review items (`#367`, `#441`, `#461`, `#462`).
7. **531** — Measure copper drawings and chamfered or trapezoid pads in insulation checks, speed up large-board Gerber audits, and add surface-pad width checks (`#324`, `#424`, `#427`, `#436`).
8. **532** — Replace per-width dense static arrays in `build_class_tests()` and size `SpatialIndex` buckets by item count (`#26`, `#456`).
9. **533** — Add PTH barrel current checks, optional strict via-current verdicts, adjacent-plane IPC-2152 modifiers, and outer-layer thermal clearance relaxation (`#208`, `#225`, `#418`).
10. **534** — Join collinear segments in `--widen-kept`, mirror paired vias in `LeadAndFollow`, allow multi-span skew tuning, and expose `PageStats` on `LargePagesReport` (`#158`, `#165`, `#173`, `#369`).
11. **535** — Enable `-Wall -Wextra` on C++ tests, fix macOS Metal deprecation, wire browser 3D tests in CI, and fix test tooling hygiene (`#31`, `#38`, `#269`, `#370`, `#406`, `#420`, `#431`, `#437`, `#438`, `#454`).
12. **536** — Write routed copper directly to native Altium `.PcbDoc` and Cadence Allegro `.brd` files (`#368`).
