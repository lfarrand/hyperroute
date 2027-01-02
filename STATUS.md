# HyperRoute: status

**2 January 2027. Wave 103, [item 1126](docs/PLAN.md#1126-check-exclusive-resumes-and-every-worker-report-in-the-ray-query-benchmark) is open.** The experimental ray-query benchmark can reuse rows without process checks and miss a later worker failure. The review of [PR #133](https://github.com/lfarrand/hyperroute/pull/133) identified both cases. Offline tests reproduced them at `7a7d54835`.

**2 January 2027 · Wave 102 (item 1125 open) — Publication-grade split thermal overview, hotspot inset and boundary-bracket GUI view.** Added [item 1125](docs/PLAN.md#1125-split-thermal-overview-synchronized-hotspot-inset-boundary-bracket-table-and-publication-figure-export-in-the-gui) to build a synchronized `(a) Top view` + `(b) PCB view` thermal inspector in the GUI with a draggable zoom ROI box, silkscreen-preserving translucent thermal overlays, non-overlapping leader-line temperature badges (`Q8 99 °C`, `RT1 85 °C`), paired free-air vs. insulated-underside simulated temperature brackets alongside optional user-entered bench measurements, and one-click SVG/PNG/PDF publication figure export.

**2 January 2027. Item 1124 is open (Wave 101).** Re-auditing merged PR `#178` (`14817dfb3`, Step R3) with its originating owner confirmed that Screen 3 (contested-exit guarded clean-trunk retention, verdict `prototype`, `13.30%` of 8-demo expansions) was never tracked in `docs/PLAN.md` or implemented in `src/router_endgame.cpp` / `src/router_negotiate.cpp`, while `passes >= 2` negotiation still accounts for `67.5%` of 8-demo expansions in `pc/0038`. Added [item 1124](docs/PLAN.md#1124-re-screen-and-qualify-contested-exit-guarded-clean-trunk-retention-in-negotiation) with a Stage 1 re-screen kill gate on current defaults before prototyping and exclusive StudyPC M2 qualification.

**2 January 2027 · Wave 100 (item 1123 open) — Opt-in remote AI model web API.** Added [item 1123](docs/PLAN.md#1123-opt-in-remote-ai-model-web-api-gateway-paid-tier-metering-and-privacy-gated-hyperroute-client) to provide an explicitly opt-in, zero-data-retention OpenAI-compatible HTTPS API gateway and privacy-gated HyperRoute client so users without sufficient local GPU VRAM can access HyperRoute's trained models on paid Cloud Starter/Pro/Hybrid/Team plans while keeping HyperRoute 100% local-only and air-gapped by default.

**2 January 2027. Items 1121 and 1122 are open.** Re-auditing merged PR `#214` (`d42d1d19`, item 67 PR 1) with its originating owner confirmed 27 live unfixed review defects in `src/dru_rules.cpp` omitted from the 2026-12-28 audit. Added [item 1121](docs/PLAN.md#1121-harden-kicad_dru-parser-rule-resolution-keepouts-mask-ownership-and-fingerprint) for the 18 parser, rule-resolution, keepout, mask-ownership and fingerprint defects and [item 1122](docs/PLAN.md#1122-harden-kelvin-star-point-routing-audit-and-disclosed-escalation-ladder) for the 9 Kelvin star-point audit and disclosed escalation ladder defects.

**2 January 2027 · Wave 98 (items 1119 and 1120 open) — Local AI commercial model licensing & hybrid post-quantum signing.** Lee approved keeping HyperRoute's engine, GUI, and KiCad plugin 100% FOSS (`AGPL-3.0-or-later`) with unrestricted BYOM, shipping one free prior-round Community Lite (`1.7B`/`4B`) model, and licensing commercial HyperRoute Local AI model packs (`.hrpack` GGUF/MLX/ONNX) with JetBrains-style annual perpetual fallback plus an optional monthly tier. Added [item 1119](docs/PLAN.md#1119-offline-ed25519-local-ai-model-licensing-krai_license-hrpack-tier-gating-community-lite--byom-freedom-and-perpetual-fallback) for `kr::ai_license` offline Ed25519 `.hrlic` validation and `.hrpack` tier gating, and [item 1120](docs/PLAN.md#1120-hybrid-post-quantum-signing-ed25519--ml-dsa-65-fips-204-for-hrpack-bundles-and-hrlic-licenses) for Hybrid `Ed25519 + ML-DSA-65` (NIST FIPS 204) post-quantum signing on `.hrpack` and `.hrlic`.

**2 January 2027. Items 1116, 1117 and 1118 are open.** The [GPU escape macro check](docs/PLAN.md#1116-qualify-gpu-escape-macros-on-29-boards-and-large-multi-bga-carriers) qualifies or retires `--gpu-escape-macros` across all 29 boards and the ColdFire planner gate and measures end-to-end `KR_GPU_ESCAPE_MACROS=ON` at `>= 1M+` candidates on StudyPC. The [thermal phase profile](docs/PLAN.md#1117-profile-thermal-and-dc-solver-phases-and-small-grid-threading-on-studypc) adds separate assembly, solve and report timings plus small-grid serial-vs-parallel crossover measurements on StudyPC. The [motor-driver classifier](docs/PLAN.md#1118-close-production-motor-driver-region-and-net-role-classification) closes production region grouping and net roles on `splitflap_driver`, `motor_hbridge` and `Buildbotics`.

**2 January 2027. Items 1114 and 1115 are open.** The [estimator check](docs/PLAN.md#1114-verify-estimator-latency-and-predictions-on-independent-boards) needs the full command time on an exclusive PC and predictions for independent board families. The [Copperhead replay](docs/PLAN.md#1115-trace-the-dangling-vcc-track-in-the-copperhead-replay) must explain the VCC warning in the item 105 session and check the current route.

**2 January 2027 · KouRoute v0.7.0 + PR #5 clean-room refresh (Wave 94, items 1103 to 1108 open).** Reviewed [`kouhei1970/KouRoute`](https://github.com/kouhei1970/KouRoute) from `0.2.0` (`10170372f`) through `v0.7.0` (`fe06d8e1f`) and open PR `#5` (`a2cf9da48`) with Parallel CLI (`trun_a9856c0370424028921e3273bf7c7cf7`) against items `1` to `1102` ([notes](docs/research/kouroute-refresh-2027-01-02/NOTES.md)). Added six deduplicated clean-room items in Wave 94: post-route starved-thermal spoke straightening and targeted blocker rip-up (`1103`), oriented IPC-2152 via arrays on large exposed plane pads (`1104`), general variable-width dual-side high-current copper corridors with phase-optimized overlap stitching (`1105`), pre-routed differential-pair escape-trap detection and guard-halo re-routing (`1106`), board-level global-fiducial corner placement and unpulled-part outline containment (`1107`), and a KouRoute `v0.7.0`+ router refresh with a neutral multi-placer KiCad `10.0.9` referee (`1108`).

**2 January 2027 · Merge Train 32 Wave 11 candidate (items 847, 963, 964, and 1048 done, plus PR-steward plan updates for items 1061 and 1085–1097).** Closed reopened item **847** with the `Board` fixed-cut pre-check before subdivision and SQP legalization (`include/kr/copper_legalize.hpp`, `include/kr/cut_capacity.hpp`, `src/copper_legalize.cpp`, `src/cut_capacity.cpp`, `src/router_repair.cpp`, `src/cli.cpp`, `tests/test_copper_legalize.cpp`, including item 846 optional `cut_overfull_count` telemetry and first-stop/deadline handling); completed Phase DE items **963** signed offline `.hrcrate` archives, deterministic `hr.lock` resolution, and 5-domain pre-layout composition proofs (`include/kr/circuit_crate.hpp`, `src/circuit_crate.cpp`, `tests/test_circuit_crate.cpp`, `tests/test_hw_fw_fpga_cosynth.cpp`, `.github/scripts/offline.py`) and **964** deterministic offline `hyperroute merge-driver` 3-way KiCad AST/copper merging and physical regression bisection (`include/kr/semantic_merge_driver.hpp`, `src/semantic_merge_driver.cpp`, `src/cli.cpp`, `src/gui_options.cpp`, `tests/test_semantic_merge_driver.cpp`); and completed Phase DV item **1048** unified dockable multi-window desktop workspace on Dear ImGui `v1.91.9-docking` with split Schematic/2D/3D tabs, searchable multi-project sidebar, consolidated right inspector, and Altium-style default menus, hotkeys, and saturated layer palette (`src/gui_desktop.hpp`, `src/gui_desktop.cpp`, `src/gui_app.cpp`, `src/gui_keymap.cpp`, `src/gui_main.cpp`, `src/gui_schematic_view.cpp`, `src/gui_theme.cpp`, `tests/test_gui_workspace.cpp`).

**2 January 2027. Items 1095 to 1097 are open.** In simulated runs, the [layout adapter](docs/PLAN.md#1095-check-the-reported-drc-counts-before-accepting-a-layout) accepted two filtered violations. The [gpuroute report](docs/PLAN.md#1096-verify-the-backend-and-library-used-by-gpuroute) kept a HIP library hash after CPU fallback. The [connector review](docs/PLAN.md#1097-review-polarity-labels-on-fine-pitch-connectors) keeps the 0.5 mm limit.

**2 January 2027. Item 1094 is open.** The [Gerbonara area check](docs/PLAN.md#1094-require-a-copper-layer-comparison-before-gerbonara-can-report-a-pass) reported a pass with zero copper layers in two simulated cases. The live check still needs public KiCad 10.0.9 plots, Gerbonara and KLayout.

**2 January 2027. Items 1092 and 1093 are open.** The [four-layer pour check](docs/PLAN.md#1092-check-pour-bridges-on-the-four-layer-pico-ice-board-at-full-budget) needs a full-budget comparison with one and four threads. The [thermal check](docs/PLAN.md#1093-measure-multigrid-resources-on-a-large-multilayer-board) compares sublayer caps of 0 and 3 on StudyPC.

**2 January 2027. Item 1091 is open.** In a 29-board check on shared ub-1, the variant portfolio gained one connection on `ulx3s`. StudyPC compared both settings on seven demos. The [full PC comparison](docs/PLAN.md#1091-compare-the-variant-portfolio-with-the-default-on-all-29-boards) must include `video` and all 21 KRT boards. The option stays off by default. The retired boards stay closed.

**2 January 2027. Item 1061 remains open.** With simulated CLI reports, the reader counted a missing list of open connections as zero. Check the [total and on-board counts](docs/PLAN.md#1061-check-physical-drc-evidence-in-every-result-reader-and-before-apply) separately. Live KiCad verification remains open.

**2 January 2027. Item 1090 is open.** In a Python test, reversing two DRC entries changed the [open connection comparison](docs/PLAN.md#1090-compare-open-connections-independently-of-zone-fill-order) from two unexplained differences to none. Check all eight orders of entries and zone fills.

**2 January 2027. Item 1089 is open.** KiCad 10.0.9 reported a short between two pads with one number and different nets. A cached build with local changes returned 0. Repeat the [pad checks](docs/PLAN.md#1089-check-two-nets-on-one-pad-number-in-the-board-audit) on a clean revision.

**2 January 2027. Items 1086 to 1088 are open.** Synthetic checks reproduced a missing cutout in a placement DSN and a zero-height rotated square. The converter reports and the viewer export under a wrapper need investigation. The original owners could not confirm these cases. See [the checks](docs/PLAN.md#follow-up-checks-for-placement-power-and-the-viewer-items-1086-to-1088).

**1 January 2027. Item 1085 is open.** The [PR 480](https://github.com/lfarrand/hyperroute/pull/480) adapter exports PyPEEC results for one mesh. The local viewer cannot read its current maps. Connect the viewer and check two mesh sizes before reporting a pass.

**1 January 2027 · Item 847 reopened.** The board path still needs the cut check before item 846 runs SQP. The Slot 5 audit measurements remain valid.

**1 January 2027 · Analog IC design.** [Items 1073 to 1084](docs/PLAN.md#analog-ic-design-from-schematic-to-tapeout-items-1073-to-1084) are open. Start with process kit validation. PCB checks do not qualify a chip for manufacture.

**1 January 2027 · Supply chain logistics.** [Items 1062 to 1072](docs/PLAN.md#supply-chain-logistics-items-1062-to-1072) are open. Start with local build demand and authorised quotations. Keep supplier checks optional and require engineering approval for substitutes.

**1 January 2027 · Items 744 and 846.** The combined code now rejects rescue tracks across a missing foil. Both publication paths passed the regional regression. The 48 selected native tests include the golden sessions. Keep [#516](https://github.com/lfarrand/hyperroute/pull/516) in draft. The separate correction for cancellation and deadlines still needs a test with the combined code.

**1 January 2027 · PR audit through [#518](https://github.com/lfarrand/hyperroute/pull/518).** The inventory contains 514 descriptions across all states. Item 1061 tracks consistent physical DRC evidence in result readers and the IPC editor. The current DRC failures still block #518. Item 830 stays open until the full CLI uses the selected backend and records fallbacks. Lee kept the CPU as the default. The M5 worker will test larger GPU workloads and reduce synchronisation overhead.

**1 January 2027 · Items 1056 to 1060.** Track the four pending desktop changes and investigate reducing full EM solves from six to at most four for the same 96 geometries (item 1060). The 24× target is unverified.

**1 January 2027 · [StudyPC Slot 5B](bench/sweeps/2027-01-01_studypc-exclusive-m2-slot5b/README.md).** Item 867 closes Phase CT (7 of 7), bringing the plan to 892 of 1,055 done. The slowest of 3,600 measured 3D drag updates took 1.0134 ms. Item 745 detected the seeded delay but still needs individual probe checks. The combined item 853 options lost one KiCad connection each on interf_u and coldfire. Item 998 matched sessions and expansions on 19 boards. Git activity limits the timing evidence and a Codex CPU burst stopped recalibration.

**1 January 2027 · Merge Train 32 Wave 10C-1 (7 completed items: 855, 856, 904, 913, 920, 961, and 973 -> 891 / 1,055 done; Phase DV items 1048–1055 and Decisions 55–56 added).** Wave 10C-1 advances the plan to **1,055 items** with **891 done** (`84.45%`) and **164 not done**: Phase CS items **855** exact dual-LP weighted HPWL placement lower bound, `--roles-from` fixed-role vs free-role A/B placement comparison under KiCad `10.0.9`, and finite-pose local group certifier (`include/kr/placement_compare.hpp`, `src/placement_compare.cpp`, `src/placement_lower_bound.cpp`, `src/placement_closure.cpp`) and **856** opt-in deterministic UCB1 bandit placement routability closure loop (`--place-closure`, `--closure-prior`, `--decap-hold-mm`, `--decap-standoff-mm`), dynamic decoupling hinge, and movable footprint-owned keepouts (`include/kr/placement_closure.hpp`, `src/placement_closure.cpp`, `src/place_route_loop.cpp`, `src/placement_io.cpp`, `2/2` incomplete base fixtures plus `closure-box` closed with `0` new KiCad `10.0.9` DRC violations and `1t == 4t` in [bench/sweeps/2027-01-01_item856-placement-closure/README.md](bench/sweeps/2027-01-01_item856-placement-closure/README.md)); Phase CX items **904** Option A (approved by Lee on `2027-01-01`) inner `power`-layer automatic routing protection by default, outer power-layer reporting in `notes`, plan `"power_layer_allowlist"` grants, and opt-in `--protect-outer-power-layers` (`include/kr/power_layer_route_guard.hpp`, `src/power_layer_route_guard.cpp`, `29/29` benchmark sessions byte-identical at `6,729/7,523` and `5,007,410,822` expansions with `0` new KiCad `10.0.9` DRC violations in [bench/sweeps/2027-01-01_item904-power-layer-guard/README.md](bench/sweeps/2027-01-01_item904-power-layer-guard/README.md)) and **913** resumable state-verified 9-step First-Board and offline RC-filter SPICE quick-start tutorials inside the setup wizard (`include/kr/gui_tutorial_engine.hpp`, `src/gui_tutorial_engine.cpp`, `src/gui_onboarding_wizard.cpp`, `0` network calls); Phase DA item **920** streaming `hyperroute-ai-worker` NDJSON token and live tool-progress pills, instant `Esc`/Stop cancellation preserving verified net-check citations and cancelling sandboxed `ngspice` (`include/kr/external_spice_adapter.hpp`, `src/external_spice_adapter.cpp`), and speculative hover Ghost Diff pre-computation (`src/ai_native_worker_main.cpp`, `src/gui_ai_worker.cpp`, `src/gui_local_ai_panel.cpp`, keeping Item `815` Ghost Review and Item `906` SPICE sandbox intact); Phase DE item **961** physical-noise-aware firmware activity and precision ADC quiet-window co-scheduler verified against native SPICE (`include/kr/adc_quiet_scheduler.hpp`, `src/adc_quiet_scheduler.cpp`, `>= 12 dB` sampling error reduction, `1t == 4t`); and Phase DH item **973** proof-carrying IEEE 1149.1/1149.6 boundary-scan and ICT vector generator certifying contention-free drive transitions, actuator safety, and fail-closed masking of unknown BSDL cells (`include/kr/boundary_scan_ict_proof.hpp`, `src/boundary_scan_ict_proof.cpp`, `src/bsdl.cpp`, `src/hw_fw_fpga_cosynth.cpp`). Also adds Lee's `2027-01-01` desktop UX audit items **1048 to 1055** (**Wave 73 / Phase DV**, `status: open`) plus **Decisions 55 and 56** (Altium-style default hotkeys, menus, and saturated layer palette with KiCad and HyperRoute Classic presets selectable; explicit off-by-default BYO-key frontier LLM adapter gated by consent and Item `893` redaction), opens `KR_CDT_FIXTURES` output files in binary mode for cross-platform LF parity in `tests/test_topological_cdt_router.cpp`, and synchronizes all six new CLI/GUI options (`--protect-outer-power-layers`, `--roles-from`, `--place-closure`, `--closure-prior`, `--decap-hold-mm`, `--decap-standoff-mm`) across `src/gui_options.cpp`, `docs/CLI_USER_GUIDE.md`/`.pdf` (`457` CLI options), and `docs/GUI_USER_GUIDE.md`/`.pdf` (`449` GUI settings).

**1 January 2027 · Merge Train 32 Wave 10B (7 completed items: 876, 878, 882, 887, 890, 894, and 969 -> 884 / 1,047 done).** Wave 10B advances the plan to **1,047 items** with **884 done** (`84.43%`): Phase CV items **876** rolling-window dynamic differential phase checker and live four-bar in-canvas timing/phase routing HUD (`include/kr/phase_path.hpp`, `include/kr/dynamic_phase_hud.hpp`, `src/dynamic_phase_hud.cpp`, `<= 0.317 ms` max across `258` cursor previews `< 2 ms`, `1t == 4t`, `0` live KiCad `10.0.9` DRC violations), **878** deterministic multi-threaded incremental dynamic copper shape healing and per-instance voiding/thermal overrides (`include/kr/incremental_copper_healer.hpp`, `src/incremental_copper_healer.cpp`, `src/zone_sweep.hpp`, `2.7906 ms` median / `3.6053 ms` max across `162` four-worker updates on Apple M4 Pro `< 16 ms` in [bench/sweeps/2027-01-01_item878-incremental-copper-m4pro/README.md](bench/sweeps/2027-01-01_item878-incremental-copper-m4pro/README.md), exact item `848` full-refill parity, `0` live KiCad `10.0.9` DRC violations), **882** interactive multi-layer HDI via-structure templates (`HDI Auto`, `HDI Stack`, `HDI Stagger`, `VIPPO`, `HDI Pair`) and dynamic layer-pair switching constraints (`include/kr/hdi_via_templates.hpp`, `src/hdi_via_templates.cpp`, 8/10/12-layer HDI builds, single-step Undo/Redo, `0` live KiCad `10.0.9` DRC violations), and **887** opt-in local-LAN simultaneous multi-user co-routing and dynamic copper convergence (`include/kr/lan_corouting.hpp`, `src/lan_corouting.cpp`, `src/concurrent_lan_session.cpp`, `0` sockets by default under `[offline887]`, `127.0.0.1`/RFC1918 interface policy, live cursors, transactional locks, arbitrary arrival-order SHA-256 convergence, `0` live KiCad `10.0.9` DRC violations; multi-seat tests ran over authenticated encrypted TCP loopback); Phase CW items **890** topological Sketch Router unequal-pitch BGA unpack, crossover untangling, exact half-nm obstacle hug/weave, and branching multi-trunk Sketch Planner (`include/kr/topological_sketch_router.hpp`, `src/topological_sketch_router.cpp`, `src/scribble_trunk_router.cpp`, 16-net and 32-net breakout sketches, `1t == 4t`, `0` live KiCad `10.0.9` DRC violations) and **894** unified opt-in local-LAN concurrent Schematic + Constraint Matrix + PCB Layout session engine (`include/kr/lan_unified_codesign.hpp`, `src/lan_unified_codesign.cpp`, cross-domain conflict resolver, 10 mm strip concurrent per-region DFM, atomic multi-file save/rollback, `0` sockets by default, `0` live KiCad `10.0.9` ERC/DRC/parity violations; multi-seat tests ran over authenticated encrypted TCP loopback); and Phase DF item **969** opt-in Constrained Delaunay rubber-band topological autorouter and checked native KiCad arc realization (`--topological-cdt`, default OFF; `include/kr/topological_cdt_router.hpp`, `src/topological_cdt_router.cpp`, `2 -> 0` vias and `16` arcs with `0` KiCad `10.0.9` DRC violations on both `field` and `bus` fixtures, `6,729/7,523` retained and `3,145 -> 3,144` vias across the 29-board screen in [bench/sweeps/2027-01-01_item969-cdt-curvilinear/README.md](bench/sweeps/2027-01-01_item969-cdt-curvilinear/README.md), default sessions byte-identical; operating limit: native constant-radius arcs approximate Euler bends so curvature changes at arc joins). Synchronizes `--topological-cdt` across `src/gui_options.cpp`, `docs/CLI_USER_GUIDE.md`/`.pdf` (`451` CLI options), and `docs/GUI_USER_GUIDE.md`/`.pdf` (`443` GUI settings), and restores `test_native_checkpoint.cpp` teardrop-zone matching after item `862` plus Windows `KR_SOURCE_DIR` reproducibility in `test_gui_onboarding_wizard.cpp`.

**1 January 2027 · Merge Train 32 Wave 10A (6 completed items: 852, 918, 960, 962, 971, and 982 -> 877 / 1,047 done, plus PR workflow concurrency).** Wave 10A advances the plan to **1,047 items** with **877 done** (`83.76%`): Phase CS item **852** read-only `--diagnose-opens` counterfactual copper-removal and first-successful repair-depth witness (`include/kr/diagnose_opens.hpp`, `src/diagnose_opens.cpp`, `bench/sweeps/2027-01-01_item852-open-diagnostics/README.md`, `29/29` default-off byte-identical sessions, live KiCad `10.0.9` DRC depth-1 `esp_prog` witness replay `0` new violations / `-1` unconnected); Phase CY item **918** Interactive Visual Design Time Machine and synchronized Before/After PCB and Schematic visual review (`include/kr/visual_time_machine.hpp`, `src/visual_time_machine.cpp`, `src/gui_visual_time_machine.hpp`, `src/gui_visual_time_machine.cpp`, `src/gui_app.hpp`, `src/gui_app.cpp`, atomic `replace_files` Restore/Undo/Redo, `0` external URLs, live `git_history_trace.py`); Phase DE items **960** hardware-firmware-FPGA pad-ownership proofs, lockstep CP-SAT co-synthesis (`CMSIS-SVD`, Zephyr `.dtsi`, Rust HAL, `XDC`/`LPF`/`PCF`), and native SPICE virtual-time HIL (`include/kr/hw_fw_fpga_cosynth.hpp`, `src/hw_fw_fpga_cosynth.cpp`, `66 mA -> 0 mA` shoot-through proved, `0` live KiCad `10.0.9` DRC/ERC/parity errors) and **962** fabrication-tolerant `.hrproof` layout certificates, single-fault safety barrier compiler, and standalone zero-dependency `hrproof-verify` kernel (`include/kr/hrproof.hpp`, `src/hrproof.cpp`, `src/hrproof_verify_main.cpp`, `src/hrproof_wide.hpp`, `992/992` tampered witnesses rejected); Phase DG item **971** bounded-damage-event spatial redundancy router and `.hrproof` v2 192-bit separation certifier (`include/kr/spatial_redundancy.hpp`, `src/spatial_redundancy.cpp`, `601` total kernel lines `< 2,000` LoC, `0` external DLLs, `8.6`–`32.2 ms` standalone verification, `0` live KiCad `10.0.9` DRC violations across all 6 routed boards); and Phase DJ item **982** desktop **Explain my detour** / **Explain my via** single-lift causal replay and 3-net priority-swap Ghost Diff preview (`include/kr/detour_via_explain.hpp`, `src/detour_via_explain.cpp`, `include/kr/gui_ghost_review.hpp`, `src/gui_ghost_review.cpp`, `0` live KiCad `10.0.9` DRC violations and exact SHA-256 Undo/Redo). Also adds top-level pull-request `concurrency:` auto-cancellation to all seven remaining PR-triggered GitHub workflows (`ci.yml`, `incremental-gate.yml`, `offline.yml`, `planner-gate.yml`, `quality.yml`, `release.yml`, `wave-replay.yml`), and synchronizes `--diagnose-opens` across `src/gui_options.cpp`, `docs/CLI_USER_GUIDE.md`/`.pdf` (`450` CLI options), and `docs/GUI_USER_GUIDE.md`/`.pdf` (`442` GUI settings).

**1 January 2027 · StudyPC Exclusive Slot 5 (Blocks 0–4: items 321, 402, 847, and 984 done -> 871 / 1,047 done).** Under the Step M1/M2 [PC timing protocol](docs/BENCHMARKS.md#pc-timing-protocol) on StudyPC (AMD Ryzen 9 9950X3D2, 128 GB RAM, AMD Radeon RX 9070 XT, Windows 11 Pro, KiCad `10.0.9`, ordinary pages, High performance plan, zero competing processes from `08:48:52` to `09:01:52 UTC`, pre-built MSVC Release binaries at `10268c881`; [record](bench/sweeps/2027-01-01_studypc-exclusive-m2-slot5/README.md)): Block 0 calibrated `kit-dev-coldfire-xilinx_5213` at `0.98%` spread (`38.881 / 39.212 / 39.266 s`, `251,654,514` expansions, `3/3` identical `.ses`); Block 1 closed **P0 item 847** (`--audit-cuts` passed all `8/8` KiCad `10.0.9` demos + routed `multichannel_mixer` with `overfull=0`, `no_room=0`, `1t == 4t == default`, and `< 1,000 ms` on every round; slowest demo `video` `344.53 ms` median / `354.28 ms` max); Block 2 closed **item 321** (`tools/visual_report.py` on `video.kicad_pcb`, `5,979,548` bytes: CLI `1.3289 s -> 2.4896 s`, `compute_board_diff` `36.3 ms -> 761.5 ms`, `5/5` byte-identical HTML and JSON); Block 3 closed **P1 item 984** (`480`-frame drag trace `p95 = 0.3068 ms` median `[0.2995..0.3368] ms`, `54.4x` under `16.7 ms`, `0.8906 ms` worst frame across 2,400 frames, `1t == 4t` replay parity, `0` live KiCad `10.0.9` DRC violations); and Block 4 closed **item 402** (all `16` STEP/GLB families, `0` KiCad `10.0.9` STEP warnings, RX 9070 XT D3D11 `1920 x 1080` WebGL2 `105.02`–`105.37 fps` and `909.4`–`911.0 ms` release-to-96 with `0` missing models, zero regression against item `378`). At `09:02:27 UTC`, the Block 5 pre-check detected an unrelated `hyperdrc` MSVC Release build and `ctest` run on StudyPC; Blocks 5 and 6 halted cleanly with zero contaminated timed runs, leaving **745** (`in progress`), **853** (`open`), and **998** (`open`) staged for Slot 5B. This brings the plan to **1,047 items** with **871 done** (`83.19%`).

**1 January 2027 · Merge Train 32 (103 completed items and seven open or in-progress foundations: 740, 741, 743, 802, 810, 811, 812, 814, 815, 816, 817, 820, 821, 822, 823, 824, 825, 826, 827, 828, 838, 839, 840, 846, 849, 850, 851, 854, 858, 859, 862, 863, 864, 865, 866, 868, 869, 872, 873, 875, 880, 883, 884, 885, 886, 889, 891, 893, 895, 896, 897, 898, 899, 900, 901, 902, 903, 906, 907, 908, 909, 910, 912, 914, 915, 916, 917, 926, 927, 928, 929, 930, 931, 933, 936, 937, 938, 939, 941, 949, 959, 981, 985, 986, 987, 989, 990, 991, 992, 993, 996, 1004, 1005, 1029, 1030, 1031, 1034, 1035, 1037, 1039, 1045, 1046, 1047; foundations 819, 831, 853, 867, 874, 984, 998).** Merge Train 32 brings the plan to **1,047 items across Phases A–DU** with **867 done** (+103 completions: Phase CF items **740** package/series delay retuning, **741** single versioned stackup profile driving rounded routed width, coupled pair gap, and per-net delay/weave bounds with protected floor checks and reloaded copper validation, and **743** live and batch routed signal integrity screens with save-canonicalized segments/arcs, explicit `unassessed` reasons, and independent board grades/clearance limits; Phase CN item **802** whole-route cascaded synthetic TDR profiler (`--tdr-net`) and GUI TDR inspector mapping Gaussian/raised-cosine edges, Touchstone `.s2p`/`.s4p` fixtures, and calibrated TDR/`S11` captures onto `(x_mm, y_mm, layer, object_uuid)` with explicit resolution and velocity uncertainty; Phase CO items **810** pinned `lfarrand/llama.cpp` (`17b3658aaf7df0821b551bedb5a940e4df0a51c5`), `mtmd`, and ONNX Runtime `1.23.2` source-built SDK and release packaging live-verified across all three OS families (macOS arm64 Metal+CPU, Linux x64 `$ORIGIN` RPATH + GCC 14 `fclose` fix, and Windows x64 MSVC `/EHsc` Vulkan+CPU+AppContainer; `bench/sweeps/2027-01-01_item810-macos-arm64/verification.json`, `bench/sweeps/2027-01-01_item810-linux-x64/verification.json`, and `bench/sweeps/2027-01-01_item810-windows-x64/verification.json`), **811** zero-LLM embedded Tier-2 GNN offline scoring and plain-English Hardware Auto-Pilot Local AI setup outside the UI thread with `kr_autopilot` Ed25519 checks, `FP16` KV defaults (`Q4_0` blocked), truthful readiness/sandbox badges, and `< 100 ms` cancellation, **812** bounded GBNF-constrained C++ `engineering` tool-calling orchestrator inside `hyperroute-ai-worker` (`src/ai_engineering_rpc.cpp`) with copy-verified traces/DC probes, clickable citation targets, and calibrated abstention, **814** canvas-first drag-to-lasso visual inspection (`src/gui_visual_lasso.hpp`, `src/gui_visual_lasso.cpp`) across 2D PCB, schematic, 3D Quick Start, and thermal views with local `mtmd` vision crops and deterministic C++ spatial fallback, **815** interactive on-canvas Ghost Diff-Before-Apply (`include/kr/gui_ghost_review.hpp`, `src/gui_ghost_review.cpp`, `src/ai_ghost_diff_preview.cpp`) routing AI PCB, schematic, and Code-Mode 3D enclosure edits through isolated CPU DRC/ERC/SPICE/thermal delta checks with hard regression blocking and single-click Accept, Reject, and Undo, **816** quiet deduplicated Watch Mode hazard pills (`<= 3` concurrent pills) plus `kr_studio_patch` verified incremental multi-turn schematic/PCB/BOM/SPICE/enclosure co-design preserving untouched manual edits, **817** drop-a-datasheet-folder offline local RAG with SHA-256 caching, coordinate-verified BOM indexing, schematic/board part filtering, and `[page, x0, y0, x1, y1]` click-to-verify inline PDF viewers, **820** 1:1 KiCad 10 IPC plugin Local AI parity (`kicad_plugin/hyperroute_ipc/ai_copilot.py`, `kicad_plugin/hyperroute_ipc/hr_ui.py`), offline Step 3 onboarding MCP bridge (`kicad_plugin/hyperroute_ipc/mcp_onboarding_bridge.py`, `src/gui_onboarding_wizard.cpp`, compact `7,069`-byte discovery, zero network egress), and all `46` Full-App First-Time-User QA regression checks (`tests/full_app_qa.py`, `46/46` passed on StudyPC Windows with dark/light `1x`/`2x` contrast verification), and **821** automatic Windows `HyperRoute.NativeAI` AppContainer RX ACL provisioning and preflight repair (`src/ai_native_worker_protocol.cpp`, `tools/package_ai_runtime.py`, `.github/workflows/release.yml`) for worker executables, sibling runtime DLLs, and read-only `.hrpack` files with fail-closed denied-folder diagnostics; Phase CP items **822** hardware-to-firmware AI co-pilot scanning local `.dts`/`.dtsi`/`.ioc`/C-header trees against schematic and PCB pins for pinmux/DMA/voltage-domain/serial-swap conflicts and clickable anti-smoke bring-up checklists, **823** closed-loop offline datasheet-PDF-to-verified-subcircuit synthesis (`src/ai_subcircuit_pdf.cpp`, `src/ai_subcircuit_synth.cpp`) with Day-1/Year-N aged MLCC/electrolytic corner gating, simulated capacitor RMS current checks, fail-closed rejection of ambiguous PDF limits, and live `ngspice`/KiCad 10 ERC verification, **824** autonomous five-path copy-verified Optimize-My-Board Pareto explorer (`include/kr/ai_board_optimizer.hpp`, `src/ai_board_optimizer.cpp`, `src/gui_ghost_review.cpp`) combining Fast Placement, approved Item `627` GNN congestion tiles, bounded local A* routing, and EMC/SI/thermal/DRC scorecards with strict zero-DRC pruning and single-step Ghost Diff Undo, **825** bench-to-board multimodal VLM (`mtmd`) lab diagnosis (`src/gui_bench_diag.hpp`, `src/gui_bench_diag.cpp`, `src/ai_bench_multimodal_diag.cpp`) registering local FLIR thermal PNGs, assembly photos, scope, TDR, and near-field CSV captures with SHA-256 `.bench` calibration files, `<= 0.5 mm` fiducial residuals, dual-editor `GuiCrossProbe`, index-bounded `mtmd` corroboration with deterministic fallback, and copy-verified Rev B Ghost Diff previews, **826** sub-200 ms selection/hover rule explainer and GBNF plain-English `.kicad_dru` rule author (`include/kr/gui_rule_lens.hpp`, `src/gui_rule_lens.cpp`, `src/ai_dru_rule_author.cpp`) with warm Slot-0 prefix binding, copper physics reporting, live canvas scope highlighting, and POSIX `kicad-cli` 10.0.9 disposable-copy verification, **827** offline fabrication cost-cliff, DFM/DFA, and local supply-chain snapshot optimizer (`src/ai_cost_cliff_optimizer.cpp`, `src/ai_cost_cliff_native.hpp`, `src/ai_cost_cliff_native.cpp`) with SHA-256 timestamped local snapshots, fail-closed `unassessed` handling, and Item `815` CPU DRC/SPICE/thermal/derating Ghost Diff verification across second-side passives, fine-pitch tracks, HDI/small vias, and approved MPN alternates, and **828** board-linked interactive HTML bring-up guides, pogo-pin test-point coverage audits with KiCad 10.0.9 DRC-checked pad placement copies, and safety-guarded offline Python/SCPI lab scripts (`src/ai_bringup_test_gen.cpp`, `tools/check_bench_script.py`); Phase CR items **838** instant PCB and schematic canvas Command Bar (`Ctrl+K` / `Cmd+K`) and right-click radial actions (`include/kr/ai_command_bar_actions.hpp`, `src/ai_command_bar_actions.cpp`, `src/gui_command_bar.hpp`, `src/gui_command_bar.cpp`, `src/gui_keymap.cpp`) with `< 50 ms` synthesis (`0.3702 ms` median PCB / `0.0163 ms` median schematic on StudyPC), live Item `815` CPU Ghost Diff hover previews, `View Only` guards, single-step Undo, and `0` live KiCad `10.0.9` DRC violations, and **839** offline `mtmd` VLM datasheet table, BGA ball-map, and derating/SOA curve digitizer (`src/ai_digitizer_pdf.cpp`, `src/gui_datasheet_digitizer.cpp`) with visual bounding-box confirmation overlays, deterministic pin-count/unit/SOA sanity checks, fail-closed `unassessed` fallback without weights, and reversible local index writes, and **840** living `.hrintent.json` design-intent contracts (`include/kr/ai_design_intent_contract.hpp`, `src/ai_design_intent_contract.cpp`, `include/kr/ai_intent_watch.hpp`, `src/ai_intent_watch.cpp`, `src/gui_ai_engineering.cpp`) with Watch Mode drift guardrails, Item `815` zero-DRC Ghost Fix verification, fail-closed `unassessed` telemetry handling, and hash-chained ECO logging; Phase CS P0/P1/P2 items **846** opt-in `--relax-rescue` / `--legalize-subdivide-um` PBD/SQP copper legalization recovering `+42` net new KiCad `10.0.9` DRC-clean connections across `35` boards with `0` losses, `0` new DRC violations, and `29/29` default-off byte-identical sessions, **849** seeded broken-board physical DRC defect-injection parity suite (`kr_local_board_check --physical-drc`, root-cause `src/board_audit.cpp` fixes, `100%` parity across `151` mutated copies of four live KiCad `10.0.9` demos: `79 TP, 0 FN, 72 TN, 0 FP`, plus weekly advisory `.github/workflows/kicad-drift.yml`), **850** approved manufacturer 2D land-pattern footprint auditor (`--audit-land-patterns`, `--trusted-brands`, `--strict-land-patterns`) with handedness-aware quarter-turn registration, one-nanometre tolerance gates, strict pre-routing refusal (exit code `3`) without mutating copper, and JSON/HTML highlight maps, **851** opt-in staggered-via differential-pair side-exchange crossover (`--diff-staggered-crossover`) preserving forward travel and pin assignments across mirrored corridors with continuous reference copper, stitching return-via/pad checks, local/final length and delay skew limits, `1t == 4t` determinism, and `0` live KiCad `10.0.9` DRC violations, **854** native inner copper layer-count editor (`--copper-layers`, `--layer-profiles`) and disposable-copy approved stackup advisor (`--try-layers`) preserving thickness/rules/impedances with KiCad `10.0.9` verification, **858** live viewer stall-freeze rejected-path inspector, framed zstd/JSONL replay (`--live-record`, `--live-replay`), `128x128` work/history `HeatGrid`, and zero-curses `hyperroute tui`, and **859** bidirectional Simple Route JSON (`--srj-in`, `--srj-out`), `external_bench.py srj` adapter, and optional `-DKR_BUILD_PYTHON=OFF` GIL-released `pybind11` `hyperroute` module, and **862** full KiCad 10 and Altium Designer teardrop parity (`include/kr/teardrops_parity.hpp`, `src/teardrops_parity.cpp`, `src/teardrop_review.hpp`, `src/gui_ghost_review.cpp`, `kicad_plugin/hyperroute_ipc/plugin_tabs.py`) exposing 56 teardrop CLI/GUI/plan/plugin controls, `Zone`/`Arc`/`Track` styles, adaptive shrink-to-fit, routed-arc, T-junction (`tee`), and width-change (`width_change`) junctions, `prefer_zone_connections`, high-speed exclusion guards, Altium `.PcbDoc` preservation, and live desktop preview with single-step Undo; Phase CT P0/P1 items **863** unified non-modal GUI Constraint Matrix (`src/gui_matrix_panel.hpp`, `src/gui_matrix_panel.cpp`, `src/gui_constraint_matrix.cpp`, `DruRuleEngine::match_objects`) shared across Schematic and PCB views with Item `599` formula limits, CSV/TSV copy-paste, live syntax/floor checks, clickable precedence traces, canvas/pin highlighting, and shared Undo/Redo, **864** 3D Z-axis inter-layer clearance and dielectric withstand with Item `742` two-face backdrill support, **865** parameterized `Repeat()` multi-channel compiler, `InRoom()` scopes, verified Copy Room Formats with single-step undo, and offline Design Snippets, **866** automatic redundant loop removal (`include/kr/loop_removal.hpp`, `src/loop_removal.cpp`, `src/pns_shove.cpp`) preserving locked copper and tagged rings plus live Local Board interactive routing (`include/kr/gui_interactive_router.hpp`, `src/gui_interactive_router.cpp`, `src/gui_app.cpp`) with Walkaround/HugAndPush/PushAndShove/Gloss, arcs, pairs, stackup impedance width/gap binding, single-step Undo, and `0` live KiCad `10.0.9` DRC violations, **868** interactive GUI Output Job (`.hrjob`) and Associative Drawing Studio inside Order File Check with `kr_hrjob` deterministic offline PDF 1.4+ and self-contained 3D HTML assembly exports, and **869** offline F8 ActiveBOM, Managed Component Templates, and local Git/`CausalOpLog` collaborative review panel with CSV default and optional local SQLite/libgit2 adapters; Phase CU items **872** automatic offline KiCad STEP/VRML 3D model loader and instancer (`include/kr/studio_component_pbr.hpp`, `src/studio_component_pbr.cpp`, `src/studio_gpu_path_tracer.cpp`, `src/studio_gpu_path_tracer_metal.mm`, `src/studio_rt_pathtracer.cpp`, `src/studio_rt_vulkan.comp`, `src/studio_rt_metal.mm`, `src/studio_render.cpp`) with smooth barycentric normals, per-face PBR materials and top-face markings, `package_3d` fallbacks, deterministic LOD caps, concave SAC305 solder fillets, and live StudyPC RX 9070 XT Vulkan RT vs CPU parity (`rgb` MAE `1.456e-5`, `albedo` `1.417e-8`, `normal` `1.077e-9`), and **873** AgX/ACES filmic tone mapping, 16-bit PNG/linear EXR export, local and optional OIDN 2 AOV denoising, four anti-aliased tabletop stages, `12` new `--studio-render` CLI/GUI options (`src/studio_photo.cpp`, `src/studio_post_stage.cpp`, `src/gui_studio.hpp`, `src/gui_studio.cpp`, `src/cli.cpp`, `src/gui_options.cpp`), progressive Studio Render dock, and live StudyPC RX 9070 XT Vulkan RT AOV parity (`rgb` MAE `4.646e-5`, `albedo` `1.324e-7`, `normal` `6.057e-9`); Phase CV P0/P1/P2 items **875** hierarchical reusable `ECSet`/`PCSet`/`SCSet` templates (`include/kr/cset_xnet_templates.hpp`, `src/cset_xnet_templates.cpp`, `src/cset_document.cpp`, `src/cset_rules.hpp`, `src/cset_rules.cpp`, `include/kr/constraint_workbook.hpp`, `src/constraint_workbook.cpp`, `include/kr/xsignal.hpp`, `src/xsignal.cpp`) with inheritance/override diffing, fabrication-floor guards, one-click reset, Undo/Redo, and approved multi-channel passive-pack XNet discovery, **880** continuous in-routing live DFx engine with 1 mm tile indexing, atomic unsaved edit transactions, item 848 zone thermal checks, witness jump boxes, and edit-invalidated suppressions matching `full_dfx` across 1,000 mixed edits and live KiCad `10.0.9` controls, **883** interactive freehand scribble, contour-hug, and multi-trace trunk/bus studio (`include/kr/gui_interactive_router.hpp`, `src/gui_interactive_router.cpp`, `include/kr/scribble_trunk_router.hpp`, `src/scribble_trunk_router.cpp`, `src/topological_sketch_router.cpp`, `src/gui_app.cpp`) with non-mutating ghost preview, single-step Undo/Redo, `1t == 4t` determinism, and `0` live KiCad `10.0.9` DRC violations on 8-net and 16-net buses, **884** SPICE worst-case sensitivity/RSS corners, isolated `ngspice` model-stepping supporting both `Binary:` and Windows ASCII `Values:` raw plots, and E12/E24/E96 parametric optimization, and **885** in-canvas continuous color-coded `Z0`/`Zdiff`, NEXT/FEXT (`mV`/`dB`), IR-drop, and return-path plane-void overlays with accessible Viridis/Cividis/Okabe-Ito legends, generation-guarded worker sync, and bidirectional 2D/TDR/3D `Em3dCutout` cross-probing, and **886** standalone `.hrpad` reusable padstack library and native GUI Padstack Editor with SHA-256 `HRPAD.<pin>` KiCad bindings, embedded route/via keepout and clearance/annular-ring gates, explicit diff approval, atomic rollback, and non-clobbering snapshot export, and **889** context-sensitive persistent Properties inspector dock (`include/kr/gui_inspector.hpp`, `src/gui_inspector.cpp`, `include/kr/gui_document.hpp`, `src/gui_document.cpp`, `src/gui_history.cpp`, `src/gui_app.cpp`) bound live to active PCB tools and multi-object selection with mixed-value preservation, discrete choice lists, unit validation, and shared single-step Undo/Redo; Phase CW P0/P1 items **891** IPC-4761 7-via-type DFM rules, 9-profile IPC Class `1/2/3` × Producibility `A/B/C` DFSC matrix, negative-plane photoresist slivers, through-hole wave depth/protrusion extremes, and approved assembly-alternate terminal fit audit (`kr::dfsc::audit_factory`) against native KiCad pads with SHA-256-pinned JSON, **893** deterministic IP export redaction and zero-leakage disclosure verifier for STEP/IDX/ECXML/IPC-2581/BOM packages, **895** 1-to-many logical-to-physical adaptive circuit-block qualification across 4L/6L/cutout/offset outlines and stackups with Item `741` process-grid rounding, exact margin reporting, fail-closed `.kicad_pcb`/`.kicad_pro` export, and `0` KiCad `10.0.9` DRC violations across all 4 qualified layouts, **896** fabricator CAM-Compare etch/drill delta reconciler and 3D AOI/AXI optical solder-joint access auditor, **897** docked unified interactive GUI Hazard Explorer cockpit across 13 domains with zoomed witness diagrams, threaded comments, bulk SHA-256 change-sensitive waivers with single-step Undo, JSON audit-trail export, and cross-revision hazard diffing, **898** multi-domain shared-return ground-bounce nodal solver, multi-port BGA pin-group PDN transient droop verified against live `ngspice 47` (`0.000051 mV` max error), pre-vs-post interface trial budget diffing, and fail-closed PCIe Gen 7 / CEI-224G / DDR5 CUDIMM profiles, **899** wide-bus byte-lane and intra-byte bit-lane swizzling optimizer (`include/kr/wide_bus_swizzle.hpp`, `src/wide_bus_swizzle.cpp`) preserving strobe, ECC, and timing contracts with reversible Item `260` swap records, `0` crossings, and `0` live KiCad `10.0.9` DRC/parity errors, **900** top-down multi-board logical system partitioner, CSV interface signal matcher with physical conductor checks, stitched cross-board/cable passive channel reach verification, bidirectional pin-swap reconciliation, and deterministic SHA-256 manifests, and **901** BCI-ROM thermal network extraction (`0.4964%` max error across `h = 5..100 W/(m² K)`), exact Joule-conserving JSON/ECXML/VTK spatial maps, schema-valid C99 FMI 2.0/3.0 co-simulation FMUs, and explicitly bounded IDF 3.0 cutout and loss-reporting exchange, **902** offline supply-chain risk intelligence and common-supplier exposure simulator (`include/kr/supply_chain_risk_msri.hpp`, `src/supply_chain_risk_msri.cpp`, `src/supply_chain_risk_msri_main.cpp`, `hyperroute-msri`) over dated local CSV/JSON/optional-SQLite snapshots with strict UTC staleness rejection, Multi-Source Risk Index (`MSRI`), supplier/fab/commodity/region build-loss tables, lead-time P95 and lifecycle horizons, pinout-SHA-256-gated second-source ranking, and zero-socket CI checks, and **903** MBE verification-suite templates emitting hash-chained ReqIF Digital Verification Records per variant plus Central Library Governance Cockpit with IEEE 315 / IEC 60617 multi-unit symbol synthesis, rename-safe UUID/SHA-256 3D binding, chamfered TH `.hrpad` padstacks, and cross-project local library drift auditing; Phase CX P0/P1/P2 items **906** unified cross-platform SPICE sandbox with Windows `AppContainer` `LOCALAPPDATA` fix, **907** project-wide `View Only` inspection lock (`.hr-view-only` and `--view-only`) across GUI editors, local MCP, and CLI tools plus non-destructive arbitrary-angle 2D viewport rotation with exact inverse hit-testing, **908** high-velocity daily editing ergonomics (`parse_quick_place`, natural-order `R1/R2/R10` Tab-stepped `Edit values`, live-preview arbitrary-angle `Ctrl+R` rotation card with nudge, and strict full-token measurement input guard wired live into desktop board, schematic, and option controls in `src/gui_daily_ergonomics_panel.hpp`, `src/gui_daily_ergonomics_panel.cpp`, and `src/gui_app.cpp`), **909** persistent per-physical-layer preferred routing directions (`--layer-dir`) and strict project router cost/avoidance profiles (`--router-profile`) with `29/29` byte-identical default sessions, **910** descriptive Undo/Redo history toasts with off-screen `Show` camera jumps and grouped local missing-library batch repair with pin/pad compatibility checks and byte-exact `Restore`, **912** deterministic native build replay timeline with numbered world-space canvas callouts and targeted single-decision revision (`include/kr/native_build_replay.hpp`, `src/native_build_replay.cpp`, `src/ai_board_optimizer.cpp`, `src/gui_ghost_review.cpp`) re-checking downstream DRC and connectivity with single-step SHA-256 Undo and `0` live KiCad `10.0.9` DRC violations, **914** embedded left-sidebar Project Files tree and strictly local offline Git panel (Linux seccomp and Windows restricted child-process isolation, unsaved-edit checkout guard, clean-editor reload, Time Machine HEAD summary, and reversible `hyperroute-kicad` merge-driver setup), **915** switchable HyperRoute/KiCad 10/Altium two-key chord/EAGLE alias desktop keymaps with foreground chord-hint HUD, validated JSON clipboard import/export, and modal text-input protection, **916** forward-compatible KiCad 11 preview primitive reader, stream auditor, and fail-closed edit guard (`UnknownBoardToken::Preview`) keeping Decision 42 and KiCad `10.0.9` defaults unchanged, and **917** offline bidirectional tscircuit Circuit JSON (`--circuit-json-in`, `--circuit-json-out`) board interchange across native C++ CLI/GUI and `tools/tscircuit_bridge.py` with mandatory explicit loss/approximation reports, `<= 0.001 um` pad parity, zero network calls, and `0` KiCad `10.0.9` DRC violations across two roundtrip cycles; Phase DB P0/P1/P2 items **926** physics-driven Palace AMR with complex `delta_s_max` verification, 2nd-order curvilinear FEM meshing (`49.93` ohm vs `49.97` ohm curved coax), Item `650` dispersive/roughness materials, and holdout-verified PROM fast sweeps (`0.000088` max error on live Palace `0.20.0.post2`), **927** layered integer-nm ECAD 2.5D-to-3D conformal mesher, hierarchical SHA-256-cached component sub-domains, swept bondwire/solder-ball stitching, and direct Palace coarse/fine MSH2 export (`0.008813` live Palace/MFEM parity), **928** full-wave 3D FEM Eigenmode solver via Palace (`--mode Eigenmode`, `0.0059%` max frequency error and `0.150%` max `Q_u` error on live Palace `0.20.0`), **929** automated 2D cross-sectional eigenmode Wave Ports, driven-mode far-face termination matching, complex-$\gamma(f)$ de-embedding, Kurokawa renormalization, and Modal/Terminal `.sNp`/JSON export qualified on live Palace `0.20.0` (`0.39911%` $Z_0$, `0.10072%` $\varepsilon_{\text{eff}}$, `0.00000148%` `TE10`, `0.00060125%` `TE20`, `0.00000230` `Offset` recovery across 49 live tests), **930** 3D RWG-MoM Characteristic Mode Analysis and isolated `Bempp-cl` PEC BEM worker, **931** periodic Floquet unit-cell solver with oblique TE alignment and convergence gating plus `2x2`–`8x8` finite-array active-S synthesis qualified on live Palace `0.20.0` (`0.00075515%` reflection, `0.00016447%` transmission, `30 deg` scan blindness, `1.47e-10` active S, `2.24e-8 dB` embedded field across 45 live tests), **933** general 3D EM Optimetrics engine (`bind_solver`, canonical SHA-256 sweep manifests, Sobol/LHS yield keeping censored and failed trials, clearance-gated refined-mesh optimization, multi-region reciprocity `adjoint` material slopes, and opaque `VerifiedRadius` tuning), **936** BVH GO+PO+PTD Shooting-and-Bouncing Rays linked to Item `711` polarized Huygens sources with `>= 1 lambda` gap guards and bit-identical `1t == 4t` reductions, **937** bent rigid-flex 3D cylindrical `kr.em3d.cutout` v3 export from Item `673` folds with quadratic Gmsh Bernstein Jacobian certification and live Palace `0.20.0` `5 GHz` flat/90°/180° WavePort and U-fold coupling solves (`39.919 -> 39.685 -> 39.516` ohm microstrip / `-59.65 dB`; `42.433 -> 42.277 -> 42.122` ohm CPWG / `-63.79 dB`), and **938** sandboxed AST programmable 3D EM Fields Calculator with MKS unit checking and saved tetrahedral/FDTD phasor replay, and **939** open clean-room `.hremcomp` black-box EM component container (`include/kr/em3d_blackbox_comp.hpp`, `src/em3d_blackbox_comp.cpp`, `src/em3d_verify.cpp`, `src/fdtd_cpu.cpp`, `src/em3d_sbr.cpp`, `tools/em3d_palace.py`) with Item `893` zero-leakage checks, passive multiport S-parameters, Huygens surface currents, explicit re-scattering disclosures, and FDTD/Palace/SBR host mounting; Phase DC P0/P2 items **941** six-domain blind pre-registered multiphysics verification harness with SHA-256 miss ledgers and `--check-tier-slip` CI gating and **949** composable cross-physics 3D field dataset pipeline connecting FDTD, Palace, thermal transient, and saved phasor fields with exact vector-parity symmetry unfolding, zero-smearing discontinuous dual-side interfaces, `max_field_mb` bounded sweep retention, and live Palace `0.20.0` crossing-mode tracking; Phase DE P0 item **959** temporal SMT power-tree, reset-tree, and fault-sequencing formal checker (`include/kr/power_tree_smt.hpp`, `src/power_tree_smt.cpp`) with native SPICE clamp confirmation (`700 mV`, `4 mA`, `0` unconfirmed alarms) and reversible brownout-recoverable supervisor synthesis; Phase DJ P0 item **981** pre-route cut X-ray pose ranking, dual strip minimum-layer certificates, and bounded pinout-change copper survival replay (`include/kr/preroute_pinout.hpp`, `src/preroute_pinout.cpp`, `0` live KiCad `10.0.9` DRC violations); Phase DK P0/P1 items **985** connector mating/contact-order/discrete pin checks, **986** variant circuit matrix and I²C startup solver, **987** fuse I²t clearing vs copper damage and footprint process audit, **989** dated shop tariff surcharge locator, normalized copper/mask/silk panel design uniqueness comparison, Basic-part feeder consolidation, and contiguous tape-pocket strip scheduling (`include/kr/shop_preview.hpp`, `src/shop_tariff.cpp`, `src/panel_designs.cpp`, `src/strip_feed.cpp`), and **990** immutable stencil foil and fixed ICT fixture replay on revised boards; Phase DL P0/P1 items **991** cold-board readings and first-power current limits, **992** isolated-fixture probe shorts, loaded waveforms, missed pulses, and probe land preview, and **993** de-energized one-cut, one-wire prototype rework planner (`include/kr/prototype_rework.hpp`, `src/prototype_rework.cpp`, `check_private_board`) with tolerance-bounded corridor checks, dimensioned JSON drawings, SHA-256-locked Rev B removal manifests, and KiCad `10.0.9` parity verification, and **996** offline zero-blob hardware change card (`hyperroute ci-card`, `--card-base`, `--card-head`, `--card-repo`, `--card-out` in `src/ci_card.hpp`, `src/ci_card.cpp`, `src/cli.cpp`, `src/gui_options.cpp`, `src/native_plan.cpp`) comparing local directories or local Git revisions with live KiCad `10.0.9` parity/DRC, pin/firmware/I2C/tariff/physics contracts, opt-in cropped SVG output, and untouched Git worktrees; Phase DM P1 items **1004** partial-discharge site attribution, directional Ethernet PTP one-way delay intervals, and correlated contact-interruption replay and **1005** moisture-sensitive lot feeder scheduling (`35.42%` median reduction) and minimum calibrated X-ray view selection (`50%` BGA / `62.5%` QFN reduction, synthetic coupons); Phase DT items **1029** per-step sensor assembly traveller audit for wash, ultrasound, conformal coating, presolder bake, and port seals, **1030** cumulative AXI X-ray die-dose budgets in `mGy(Si)` per serialized unit and installed memory lifetime (synthetic reinspection logs offline), **1031** steady-state deep-sleep leakage in microamperes and hot Schottky thermal runaway solver separating battery budget from local thermal stability with `1t == 4t` identical outputs, **1034** WLCSP and bare-silicon photoelectric exposure and blinded-trial attribution audit (synthetic held-out assemblies offline), **1035** offline adaptive 1-RDL lithography escape-window compiler with fixed external lands and disabled exposure (synthetic metrology/continuity coupons offline), **1037** buffered femtoamp guard rings, loaded TIA `C_in` phase-margin stability verified in native SPICE and live `ngspice 47` (`8,018x` leakage reduction, `50.72°` -> `40.95°` / `86.00°` compensated), and signed two-leg Seebeck thermal EMF (`-42.425 µV` -> `0 µV` on an isotherm), and **1039** irreversible bond-burial inspection and probe access gate with separate structural and electrical coverage, exhaustive 4,096-schedule oracle parity, and synthetic blinded cross-section coupons; and Phase DU items **1045** mid-solve Fast Placement cancel, tracked-board rip-up-affected-nets, and exact DSN polygon pad preview, **1046** cross-platform HIP RT dynamic loader and shared opt-in HIP SDK CMake checks, and **1047** two-face via backdrill cuts in `ViaPadstack`, `import_tracks()`, `make_kicad_via()`, and span-aware routing/verification preserving both drill tools, layer-specific hole clearances, and surviving plated spans). It also integrates seven open or in-progress foundations without changing release defaults: Phase CO item **819** project-open Slot-0 NVMe prefix warm-up, greedy speculative draft-verify decoding, roofline backend admission, and non-blocking foreground GPU revocation (`118.046`–`195.247 ms` across 5/5 live Catch2 disk hits on `ub-5` RX 7900 XTX Vulkan with Qwen3 8B + 4B draft, `49/49` exact greedy token matches, `14`–`31 us` UI revocation in `bench/sweeps/2027-01-01_item819-ub5-vulkan/README.md`; stays `in progress` pending exclusive Pro 8B + Lite 1.7B speedup, Metal, and XDNA2 checks); Phase CQ item **831** opt-in `KR_APPLE_CPU_TRIAL=OFF` / `KR_EXACT_SIMD_NEON=OFF` Arm64 worker/NEON/Accelerate trial (`29/29` byte-identical sessions and `0` new KiCad `10.0.9` DRC violations on Apple M5 Max, `110.75x` dense Schur speedup, slower vDSP prolongation/star kernels, overlapping router ranges across `28/29` blocks in `bench/sweeps/2027-01-01_item831-m5max-squeeze/README.md`; stays `open` pending exclusive `video` timing and M4 Pro cross-check); Phase CS item **853** opt-in `--crowded-source`, `--reachability-abort`, and `--search-mem-mb` strict-search controls (`-62.00%` failed strict expansions and `+9` clean connections across 17 incomplete KRT and large boards on M5 Max, `35/35` default sessions byte-identical; stays `open` pending exclusive StudyPC Step M2 wall-clock timing); Phase CT item **867** live 2D/3D PCB canvas (`2`/`3` toggle), offline STEP/GLB import, incremental 3D BVH collision with exact convex overlap volumes, interactive rigid-flex fold scrubbing, and docked Enclosure Studio IDX review panel (`0.052 ms` median / `1.18 ms` max in-use drag latency; stays `open` pending an exclusive `< 16 ms` timing run); Phase CU item **874** authenticated offline local-LAN Studio Render Hub mobile client (`tools/studio_render_mobile_hub.py`, `tools/studio_render_hub.py`, seven `--orbit-*`/`--studio-zoom`/`--pan-*`/`--focus-*` CLI/GUI camera options, HMAC/TLS/QR pairing, touch-drag cancellation, zero outbound connections, `bench/sweeps/2027-01-01_item874-studio-cli/README.md`; stays `in progress` pending live Wi-Fi checks on physical iOS Safari and Android Chrome); Phase DJ item **984** live selected-net stackup, width, and clearance preview with limiting-feature audits and Ghost Diff re-verification at Apply (`include/kr/net_stackup_preview.hpp`, `src/net_stackup_preview.cpp`, `src/local_clearance.cpp`, `src/gui_ghost_review.cpp`, `0` live KiCad `10.0.9` DRC violations; stays `in progress` pending exclusive StudyPC Slot 5 `<= 16.7 ms` p95 drag timing); and Phase DK item **998** opt-in `--learned-potential` certified integer potential for `--search-contract index|straight` (`29/29` benchmark boards byte-identical with `0` new KiCad `10.0.9` DRC violations, `-50,928,473` contract cell expansions / `-1.10%`, `224,749` accepted searches, `0` fallbacks in `bench/sweeps/2027-01-01_item998-learned-potential/README.md`; stays `open` pending exclusive StudyPC Step M2 wall-clock timing). Synchronizes `--relax-rescue`, `--legalize-subdivide-um`, `--tdr-net`, `--layer-dir`, `--router-profile`, `--live-record`, `--live-replay`, `--srj-in`, `--srj-out`, `--crowded-source`, `--reachability-abort`, `--search-mem-mb`, `--view-only`, `--audit-land-patterns`, `--trusted-brands`, `--strict-land-patterns`, `--circuit-json-in`, `--circuit-json-out`, `--diff-staggered-crossover`, `--learned-potential`, `--teardrop-options`, 55 `--teardrop-*` flags, `--copper-layers`, `--try-layers`, `--layer-profiles`, `--tone-map`, `--stage`, `--denoise`, `--png-bits`, `--mask-color`, `--finish`, `--lighting`, `--emblem`, `--studio-device`, `--focal-mm`, `--f-stop`, `--focus-mm`, `--orbit-yaw`, `--orbit-pitch`, `--studio-zoom`, `--pan-x`, `--pan-y`, `--focus-x`, `--focus-y`, `--card-base`, `--card-head`, `--card-repo`, and `--card-out` across `src/gui_options.cpp`, `docs/GUI_USER_GUIDE.md`/`.pdf` (`441` GUI settings), and `docs/CLI_USER_GUIDE.md`/`.pdf` (`449` CLI options), updates `docs/AUDIT_COVERAGE.md` (`499` finding codes), keeps explicit `uuid_violation_signature` alongside Item `845` physical DRC signatures, confirms Item `847` `--audit-cuts` SQP pre-check wiring and `0` false cut alarms / `1t == 4t` parity across all `8` KiCad `10.0.9` demos (`open` pending an exclusive idle StudyPC `< 1 s` timing slot), updates `docs/CLI_USER_GUIDE.pdf`, `docs/GUI_USER_GUIDE.pdf`, and `docs/KICAD_PLUGIN_USER_GUIDE.pdf`, and keeps default routing outputs unchanged.

**31 December 2026 · Merge Train 31 (26 completed items, four open-item foundations, and Item 1047).** Merge Train 31 brings the plan to **1,047 items across Phases A–DU** with **764 done** (+26 completions: Phase CF items **739**, **742**, **744**, **746**, **747**; Phase CN items **792**, **793**, **794**, **795**, **796**, **797**, **798**, **799**, **800**, **801**, **803**, **804**, **805**, **806**, **807**, **808**, **809**; Phase CS items **845**, **848**; Phase DU items **1043**, **1044**). It also integrates four open-item foundations without changing release defaults: opt-in `KR_APPLE_CPU_TRIAL=ON` kernels and wave workers (item **831**, default `OFF`, exclusive M5 Max/M4 Pro timing pending), read-only `--audit-cuts` and `--cut-max-gap-mm` planar cut-capacity checks (item **847**, exclusive `< 1 s` StudyPC timing pending), board-grounded Local AI copilot checks and the **HyperRoute: Open Copilot** KiCad 10 IPC action (items **1021** and **1022**, installed worker packaging and live qualification pending), and the offline `tools/ai_rlvr_distill.py` evidence harness and M4 Pro responsiveness sweep (item **968**, real-tier qualification pending). It adds open follow-up item **1047** (Wave 72) for two-face via backdrill support in `ViaPadstack` and `import_tracks()`, bundles `tools/drc_physical_compare.py` in the KiCad plugin release ZIPs and PCM packages, syncs `--export-hyp`, `--audit-cuts`, `--cut-max-gap-mm`, `--aging-years`, and `--protect-thermal-spokes` in `src/gui_options.cpp` (`339` GUI settings / `347` CLI options), updates `docs/AUDIT_COVERAGE.md`, and synchronizes all four illustrated user guides and PDFs.

**31 December 2026 · Phase DU, pull request follow-up audit.** The
[PR follow-up audit](docs/research/pr-followup-audit-2026-12-31/NOTES.md)
checked PRs `#400` to `#496` against `2e1df13e7` and items `1` to `1042`.
It adds four verified open items in Wave 72 (`1043` to `1046`), bringing
the plan to **1,046 items across Phases A–DU** with 738 done. Wave 72 covers
cross-platform file publication and path hardening, a companion schematic
symbol library, Fast Placement mid-solve cancellation and DSN polygon pads,
and Windows portability for `src/amd_bvh_hip.hip`. No routing defaults or
release gates changed.

**31 December 2026 · Phase DT, Parallel CLI research.** The
[two research sweeps](docs/research/hyperroute-parallel-cli-blindspots-2026-12-31/NOTES.md)
add 14 open items and suggest 24 refinements to existing tests. Wave 69 (1029–1033)
covers assembly, standby and rule checks. Wave 70 (1034–1038) covers
package, isolation and channel design. Wave 71 (1039–1042) covers buried
interfaces, cold optics, dense field solves and through-wall ultrasonic links.
These are proposals. No routing results or release gates changed.

**31 December 2026 · Phase DS, Local AI in installed hosts.** The
[Local AI audit](docs/research/hyperroute-local-ai-ux-audit-2026-12-31/NOTES.md) adds eight
open items to the plan.
Wave 67 (1021–1025) covers truthful readiness, model-free inspection, one
worker, reversible edits and a 60-second walkthrough. Wave 68 (1026–1028)
covers changed answers, RAM-only consultation and private regression cases.
The walkthrough and latency checks are proposed. Round 5 qualified 0/4 models.

**31 December 2026 · Merge Train 30 at `a8b163991`.** The [overnight
StudyPC run](docs/BENCHMARKS.md#studypc-on-31-december-2026) at `42e19c128` connected
6,729/7,523 on 29 boards in 465.71 s with ordinary pages. KiCad 10.0.9 found
zero new DRC violations and 15 complete boards. All session hashes matched
`pc/0038` and `krt-boards/0032`. Three expansion counts changed. The separate
[large-board screen](docs/PERFORMANCE.md#slot-4-large-boards-and-interactive-work)
found 199 undersized drills on `polarfire-som`. Fix the via minimum and retest.

The [four slots](docs/BENCHMARKS.md#four-overnight-slots) include Zen 5,
RX 9070 XT and Studio measurements. CPU routing remains the default. The
[sealed evaluations](docs/BENCHMARKS.md#sealed-evaluation-log) left the
portfolio optional and routing defaults unchanged. The [desktop GUI ZIPs](docs/USER_GUIDE.md#standalone-desktop-archives)
are workflow artifacts. The tag upload still omits them. No Round 5 model
qualified. [Next work](docs/ROADMAP.md#work-ahead) includes desktop integration,
Round 6 and the [2030+ proposals](docs/ROADMAP.md#hyperroute-2030).

**31 December 2026 · [Three planning horizons](docs/ROADMAP.md#three-planning-horizons).**
Eight reviews added 40 open items without changing the 738 completed items.
Short-term work (DJ–DL, 981–996) covers routing choices, assembly and
bring-up. Medium-term work (DM–DO, 997–1008) covers optimization, reliability
and safety. Longer-term work (DP–DR, 1009–1020) covers new substrates,
manufacturing and product life.

The [plan](docs/PLAN.md#4-the-items) has these counts today. `tools/plan_graph.py` writes them.

<!-- plan_graph: begin counts. Written by tools/plan_graph.py. Do not edit. -->

- Items in the plan: 1126.

- Done: 895.

- Not done: 231.

- In progress: 45.

- Open: 185.

- Blocked: 1.

<!-- plan_graph: end counts -->

**31 December 2026 (Merge Train 30 — Blitz Stages 1–3, Overnight Exclusive StudyPC Timing Slots 1–4, Retired Sealed Evaluations, All-Platform GUI Release ZIPs, and HyperRoute 2030+ Phases DE–DI).** Merge Train 30 reconciles the 980-item plan to **738 done** (+19 completions: **83**, **84**, **96**, **135**, **146**, **212**, **213**, **216**, **217**, **225**, **257**, **280**, **294**, **418**, **510**, **532**, **639**, **870**, and **871**) and advances **6 items** into `in progress` with StudyPC measurements (**232**, **745**, **819**, **832**, **833**, and **958**). Highlights:
- **Four overnight exclusive StudyPC Step M1/M2 sweeps** (Ryzen 9 9950X3D2 + RX 9070 XT, ordinary pages, `42e19c128`): Slot 1 (`bench/sweeps/2026-12-31_studypc-exclusive-m2-slot1-418-510-532-639-405-546/README.md`) closed **418** (`1.97 ms` max keystroke across 29 boards / `5,170` edits), **510** (`2.63x`–`4.97x` fast legalizer, `3.67x`–`3.89x` 4-start parallel), **532** (`video` `2.225%` / `coldfire` `0.877%` spread), and **639** (`9.08x`–`10.52x` arena SPICE on `100k` elements) while recording **405** (`0.27x`–`0.37x` Vulkan SPICE) and **546** (`1.485x` probe AVX2 / `0.083x` Vulkan FDTD) honestly in progress; Slot 2 (`bench/sweeps/2026-12-31_studypc-exclusive-m2-slot2-routing-core/README.md`) recorded **291** failing `< 2%` overhead (`+6.0%` to `+22.3%`, 0 DRC), **206**/`208` screens (`--wave-occupancy-bound` `< 1.15x`, `--static-distance-bound` `<= 0.50x` neg expansions on 3/5 boards), and **81**/`82`/`298` (`AMDuProfCLI.exe` absent); Slot 3 (`bench/sweeps/2026-12-31_studypc-exclusive-m2-slot3-gpu-zen5-studio/README.md`) closed **870**/`871` with RX 9070 XT `VK_KHR_ray_query` passing the `<= 3.0 s` `2048x1400 @ 256 spp` gate in **`2.884 s` median** (`0.001331` RMSE vs 32t CPU) and `20 um/px` PBR bake in `427.8 ms`, closed **212** (`9.30x` HIP exact raster), **213** (`16.94x` HIP zero-copy VRAM wave ring), **216** (`18.00x` Vulkan RayQuery capsule clearance), **217** (RX 9070 XT 8-start placer, 0 DRC), and **83**/**84** (measured NO-GO at current wave sizes), and measured **832** (WMMA `1.59x`) and **833** (`SpatialIndex` `9.84x`, `exact_copper_simd` `2.75x`, `FDTD Yee` `1.39x`); Slot 4 (`bench/sweeps/2026-12-31_studypc-exclusive-m2-slot4-29boards-and-tail/README.md`) ran the full 29-board ordinary-page baseline (`6,729/7,523` routed, `3,145` vias, `0` new DRC, `465.71 s` vs `503.39 s`), **135** (`3.21x`–`8.11x`), **94** (`+14` routed, `0` DRC), **95** (`--wide-batch` `1.45x`–`4.42x`, sharded coarse `1.55x`–`1.78x`), **96** (`10.05x` thermal superposition at 16t), **232** (6 Antmicro large boards `80.3%`, 5/6 `0` DRC, `polarfire-som` `199` `drill_out_of_range` `0.10 mm` vs `0.15 mm` min hole), **745**, **819** (`32 MiB` NVMe restore `129.68 ms <= 200 ms`, `64 MiB` `259.32 ms`), and **958**.
- **Two Lee-authorized one-shot sealed evaluations (both corpora OPENED & RETIRED, logged in [docs/BENCHMARKS.md](docs/BENCHMARKS.md#sealed-evaluation-log)):** **Item 135** (`--variant-portfolio`) on `bench/corpus/heldout` (`17` boards) -> **`PASS_KEEP_OPT_IN`** (`+1` clean conn, `-36` vias, `0/51` new DRC, `17/17` `1t==12t`); **Item 225** (`v0.3` CRTP defaults) on `bench/corpus/heldout2` (`20` boards) -> **`REJECT_KEEP_CURRENT_DEFAULTS`** (`+2` clean conns, `0` losses, failed `0`-new-DRC gate due to `272` identical baseline+CRTP errors across 3 unseen boards).
- **Fleet verification, scaling & hardening:** **Item 146** closed (`ub-3` hardened `libstdc++` `959/959` TUs, `0` `_GLIBCXX_ASSERTIONS` traps, `clang-tidy-18` `56/56` `0` diags, `8/8` AVX2 mutation kill rate + `tests/mutation.py` `experiments/` fix + M1 Max `libc++`/ARM64 mutation); **Item 294** closed (`ub-4` `46,656`-connection `video 1x..32x` scaling study, `18/18` runs, `0` OOMs, `100%` `1t==4t`, `cleanup` fastest-growing at `alpha = 1.35046`); **Items 257 & 280** closed per Lee's 2026-12-30 approvals; M5 Max verified 29/29 session hashes and 14/19 complex boards (172 KiCad sessions incl. Marble); M4 Pro added `src/portable_from_chars.cpp` for macOS 14 and 254 validated runs for `206`/`208`/`230`/`290`.
- **All-platform GUI release ZIPs, standalone Phase CF & CN–DD engines, and HyperRoute 2030+ Phases DE–DI (items 959–980):** Added standalone desktop GUI release packaging (`tools/package_gui_release.py`) for Windows, macOS, and Linux; integrated standalone C++/Python engines and unit tests across Phases CF and CN–DD (keeping live GUI/CLI wiring tracked honestly in the plan); and added **22 open items** in **Phases DE–DI** (Waves 53–57, items **959 to 980**) for HyperRoute 2030+ long-term vision.

**30 December 2026 (Phase DD, Wave 52, items 951 to 958 — Post-DA Local AI Experience Wave 4, Queued Once Phase DA Lands).** Added **8 open items** (`951` to `958`) authorized by Lee on 2026-12-30 covering all five next-level Local AI UX pillars (A–E), strictly queued after Phase DA (`920` to `925`) lands: three `P0` items (**951** spatial lasso/region micro-snapshot context, live Probe-to-Ask measurement HUD chips & side-by-side datasheet pinout vs. schematic/footprint overlay verification; **952** instant `< 10 ms` deterministic zero-LLM fast-path board query router & semantic cosmetic-edit Slot-0 prefix delta-invalidation with KV compression tuning; and **953** progressive `Draft Fast -> Verify Deep` multi-tier escalation pipeline with asynchronous non-blocking KiCad DRC/`ngspice`/EM proof upgrades) and five `P1` items (**954** editable `.hrstyle.json` house-rules playbook, 1-click post-edit/rejection rule capture into `.hrintent.json` & offline Git/Time Machine change-impact auto-brief; **955** guided 6-domain pre-tapeout Design Review Board walkthrough writing fixes and revision-bound waivers directly into Hazard Explorer `897` and Release Dossier; **956** offline post-fab Bench Bring-Up & fault-isolation copilot with sandboxed `ngspice` fault injection and 2D/3D probe-pad highlighting; **957** pinned offline project datasheet/app-note PDF library with exact clipped page/table/figure thumbnail citations inside the Co-Engineer drawer; and **958** diff-first blast-radius ribbon with untouched-board dimming, clickable Privacy Lock sandbox inspector, crash-safe session persistence & smooth low-spec VRAM yielding). Existing item statuses (`1` to `950`) are unchanged.

**30 December 2026 (Phase DC, Wave 51, items 940 to 950 — Continuum Multiphysics Packaging Reliability, Curated Materials, MQS Magnetics, Vibro-Acoustics & Blind Verification).** Two independent clean-room Parallel CLI audits (Antigravity Neon 4 High: `49` capabilities / `9` proposals across `17` runs; Codex Faradyne Astra 6.3 High: `44` capabilities / `13` proposals across `270` verified workbenches + `6` interactive demos; [notes](docs/research/outside5sigma-multiphysics-2026-12-30/NOTES.md)) of `outside5sigma.com/applied-multiphysics/` (`v0.2.23`, `GPL-3.0-or-later`) against `merge-train-29` (`fa63b816d`) and items `1` to `939` add **11 strictly deduplicated clean-room open items** in **Phase DC** (Wave 51, items **940 to 950**): four `P0` items (**940** unified offline multiphysics material database with temperature/frequency/cure curves, provenance/license ledger & fail-closed range diagnostics, **941** cross-physics blind pre-registered Class A/B/C solver verification harness with 4-band grading, singular-peak/sharp-resonance field comparison guards & CI tier-slip gates, **942** 2D/axisym/3D continuum thermo-mechanical, sequential bonding/cooling layer-activation bow & Prony/WLF viscoelastic micro-mechanics FEM for vias/TSVs/solder/packages, and **943** transient Fickian moisture diffusion `w = C/C_sat` continuity, multi-stage soak/bake schedules & hygro-thermo-mechanical package/board warpage), four `P1` items (**944** nonlinear `k(T)` / Stefan-Boltzmann radiative / pulsed `Z_th(t)` thermal FEM, spatial complex `K/W` transfer matrices & bump/interposer package thermal-network extraction, **945** native 2D/axisym MQS eddy-current, multi-turn coil proximity `R_ac(f)/L(f)`, static/low-frequency shield-can leakage & coaxial permanent-magnet retention/stray-bias FEM, **946** electronics piezoelectric termination-dependent admittance & Class-2 MLCC acoustic singing plus coupled enclosure cavity/vent/diaphragm vibro-acoustic FEM, and **947** concentric filled TSV axial resistance & barrier/thin-liner coaxial capacitance extractor), and three `P2` items (**948** bounded elastomer gasket-squeeze contact & mounting-hole bearing-strain screening, **949** composable cross-physics 3D field dataset pipeline with symmetry unfolding/vector parity, dual-side discontinuous interface fields, memory-bounded sweep retention, streaming plots & mode tracking, and **950** declarative typed multiphysics study spec with hash-chained RFC 6902 reversible op-log, stage-level invalidation caching & interactive parameter-slider Play mode). Zero `GPL-3.0-or-later` code or cloud dependencies imported; existing item statuses (`1` to `939`) are unchanged.

**30 December 2026 (Phase DB, Wave 50, items 926 to 939 — Ansys HFSS Full-Wave 3D EM Workstation Parity).** Independent clean-room Parallel CLI audit (`19` runs, `147` verified URLs; [notes](docs/research/ansys-hfss-gap-audit-2026-12-30/NOTES.md)) of Ansys HFSS (`2025 R1`/`2025 R2`/`2026 R1` & `PyAEDT`) against `merge-train-29` (`fa63b816d`) and items `1` to `925` (`51` capabilities: `19` shipped, `6` planned, `3` excluded out of scope, `23` net-new gaps) adds **14 strictly deduplicated clean-room open items** in **Phase DB** (Wave 50, items **926 to 939**): four `P0` items (**926** Palace MFEM physics-driven AMR, 2nd-order curvilinear Gmsh, dispersive/roughness materials & holdout-verified PROM fast sweeps, **927** layered ECAD 2.5D-to-3D conformal mesher & hierarchical sub-domain mesh assembly with SHA-256 instance caching, **928** full-wave 3D FEM Eigenmode solver for cavities/shield cans/SIWs, and **929** automated 2D eigenmode Wave Ports, exact complex-$\gamma(f)$ de-embedding, Kurokawa complex-$Z_{\text{ref}}$ renormalization & Driven Modal/Terminal S-parameters), six `P1` items (**930** native 3D RWG-MoM/BEM & Characteristic Mode Analysis + optional isolated `Bempp-cl`, **931** periodic Floquet unit-cell scan-blindness/FSS solver & finite-array active S-parameter/embedded-pattern synthesis, **932** two-way RF electrothermal loss coupling & thermo-mechanical CTE detuning, **933** general 3D EM Optimetrics + exact reciprocity/adjoint $\partial S/\partial p$ sensitivity, **934** deterministic multi-rank MPI/HIP/CUDA Palace FEM dispatch & parallel sweep orchestration, and **935** `PyAEDT`-class offline `pyhyperem` Python EM/SI/PI SDK & opt-in local IPC daemon), and four `P2` items (**936** BVH-accelerated GO+PO+PTD SBR linked to Huygens sources for installed 24/60/77 GHz radomes/enclosures, **937** bent rigid-flex 3D curved EM cutouts, **938** programmable 3D Electromagnetic Fields Calculator, and **939** open clean-room zero-leakage `.hremcomp` black-box EM component container). Existing item statuses (`1` to `925`) are unchanged.

**30 December 2026 (Item 625 Owner Training Approval — Direct-GitHub 31-Repo Verified MIT KiCad Corpus).** Lee explicitly approved (`training_approved: true`, `release_approved: false` retained on all model weights) the **31 net-new verified MIT GitHub KiCad repositories** (`30` distinct owners, `1,293` third-party/vendor sub-assets stripped, `0` `bench/corpus/` or `sealed_holdout.json` overlap, `47` validated preference/repair records including `13` zero-new-DRC KiCad `10.0.9` before→after repair pairs closing `16` opens), gated on re-running the 13-board replay on a clean pinned `main` build once PR `#488` merges before training ingestion.

**30 December 2026 (Phase DA, Wave 49, items 920 to 925 — First-Class Local AI Polish & Unified UX Wave 3, Queued After Merge Train 30).** Added **6 open items** (`920` to `925`) approved by Lee on 2026-12-30 to polish Phases CO, CP, and CR into a calm, instantaneous, zero-sprawl Local AI experience once Merge Train 30 lands: three `P0` items (**920** streaming `hyperroute-ai-worker` tokens and live tool-progress pills, instant `Esc` interrupt preserving verified tool outputs, and speculative hover Ghost Diff pre-computation; **921** trusted/untrusted split chat-framing tokenization inside `hyperroute-ai-worker` closing the `Item 813` Round 4 delimiter mismatch without opening prompt-injection holes plus deterministic board-fact context compaction for long sessions; and **922** unified calm Local AI presentation shell with Quiet Canvas default, anchored inline canvas popovers, and single Co-Engineer drawer with synchronized Schematic/2D/3D/Datasheet cross-probing chips) and three `P1` items (**923** multi-option on-canvas Ghost Diff candidate carousel and editable Plan-to-Tweak-to-Apply checklists committed as atomic `Local AI` Time Machine transactions; **924** actionable abstention quick-fill cards converting missing-data stops into 1-click `.hrintent.json`/`.hrvault` parameter entry and immediate deterministic re-verification; and **925** plain-English offline `.hrpack` lifecycle manager with USB/LAN sideload & 1-click rollback, 3-second "Check My AI Setup" self-test/auto-repair, and battery/thermal-aware background throttling). Existing item statuses (`1` to `919`) are unchanged.

**30 December 2026 (Phase CZ, Wave 48, item 919 — Native 3D FDTD Physical Material Fidelity).** Added open `P1` **Item 919** in **Phase CZ** (Wave 48) requested by Lee on 2026-12-30 upgrading HyperRoute's native 3D full-wave Yee FDTD Maxwell solver (`src/fdtd_cpu.cpp`, `src/fdtd_port.cpp`, `src/fdtd_accel.cpp`) beyond PEC-only copper, non-magnetic media, and single-pole Debye loss: (1) causal multi-pole copper Surface Impedance Boundary Condition (SIBC) with skin-effect and causal Hammerstad/Groisse/Huray surface-roughness loss plus ohmic power-budget accounting; (2) static $\mu_r > 1$ and causal Debye/Lorentz dispersive magnetic materials (ferrites, EMI absorbers, magnetic cores/plating) with magnetic energy tracking; and (3) broadband causal multi-pole Djordjevic-Sarkar dielectric dispersion across multi-decade high-speed channels with strict passivity, Kramers-Kronig causality, and `binary64` CPU/GPU parity while keeping existing PEC/vacuum defaults byte-identical. Existing item statuses (`1` to `918`) are unchanged.

**30 December 2026 (Phase CY, Wave 47, item 918 — Interactive Visual Design Time Machine & Synchronized Before/After Review).** Added open `P1` **Item 918** in **Phase CY** (Wave 47) requested by Lee on 2026-12-30 adding an offline-first interactive **Visual Design Time Machine** across local edit checkpoints and local Git history: dual `Versions`/`Timeline` panel with `SCHEMATIC` / `PCB` / `SETUP` swimlanes, `Everyone`/`You`/`Local AI` attribution & `Undo & redo` filters, deterministic natural-language semantic movement/routing summaries (`"Moved J1 44 mm left"`, `"Routed 40 nets"`), non-destructive `EARLIER VERSION` inspection with color-coded `Changes` diff overlays, `Zoom`-to-change, reversible `Restore this version`, and `Back to now`, plus synchronized pan-and-zoom side-by-side `Before`/`After` PCB and Schematic visual review and self-contained offline HTML diff export. Existing item statuses (`1` to `917`) are unchanged.

**30 December 2026 (Phase CX, Wave 46, items 904 to 917 — Kelvin v0.3.2 Clean-Room Refresh Parity).** Two independent clean-room Parallel CLI audits (Antigravity Neon 4 High: `77` capabilities / `13` proposals; Codex Faradyne Astra 6.3 High: `231` capabilities / `6` proposals; [notes](docs/research/kelvin-refresh-2026-12-30/NOTES.md)) of Kelvin `v0.3.2` beta (`8ead465df7`, six releases past our `2026-12-26` `v0.2.6` Phase BH audit) against `merge-train-29` (`fa63b816d`, `409` headers) and items `1` to `903` add **14 strictly deduplicated clean-room open items** in **Phase CX** (Wave 46, items **904 to 917**): three `P0` items (**904** verify and enforce power-layer automatic routing protection across every automatic routing path, **905** live loopback GUI-attached offline MCP co-editing protocol with `if_revision`, `user_is_dragging`, `here:`/`person:` deltas, non-destructive canvas marks, named agent cursor + `Follow`, two-stage risky-edit guard, retained `result_id` slicing & downward-only `.hr-agent-policy` caps, and **906** hardened cross-platform SPICE execution sandbox with `2 GiB` memory caps, `16/64 MiB` model byte/symlink/dotfile/`filesource` guards & `.control` shell/write allowlist), five `P1` items (**907** project-wide read-only `View Only` inspection lock across editors/MCP/CLI & non-destructive arbitrary-angle 2D PCB viewport rotation with exact rotated hit-testing, **908** high-velocity daily editing ergonomics [`"10k 0603"` quick-place, natural-order `R1/R2/R10` Tab-stepped `Edit values`, live `Ctrl+R` rotation card] & strict malformed-measurement input guard, **909** persistent per-physical-layer preferred routing directions `--layer-dir LAYER=H|V|45|135|ANY` & project router cost profiles, **910** descriptive Undo/Redo toasts with off-screen `Show` camera jump & grouped missing-library batch repair with one-click byte `Restore`, and **911** enclosure Code-Mode manufacturing-process DFM rule matrix [FDM/SLA/SLS/CNC/Metal/Silicone/Molding], CNC internal-corner cutter-radius audit & bought/existing STEP PCB-drift check), and six `P2` items (**912** interactive step-by-step build replay timeline with numbered on-canvas decision callouts & targeted single-decision revision, **913** state-verified resumable in-GUI 9-step First-Board & offline SPICE quick-start tutorials, **914** embedded left-sidebar Project Files tree & strictly local offline Git status/branch/commit panel with unsaved-edit guard & local merge-driver installer, **915** switchable multi-EDA keymap presets with Altium two-key chords & chord-hint HUD, **916** forward-compatible KiCad 11 schema primitive reader/checker/preserver keeping Decision `42` on KiCad `10.0.9`, and **917** bidirectional offline tscircuit Circuit JSON board interchange with explicit loss report). Zero `GPL-3.0-or-later` code or telemetry imported; existing item statuses (`1` to `903`) are unchanged.

**30 December 2026 (Phase CW, Wave 45, items 890 to 903 — Siemens EDA Xpedition & PADS Clean-Room Enterprise Parity).** Two independent clean-room Parallel CLI audits (Antigravity Neon 4 High: `57` capabilities / `15` proposals; Codex Faradyne Astra 6.3 High: `144` capabilities / `13` proposals; [notes](docs/research/siemens-xpedition-pads-gap-audit-2026-12-30/NOTES.md)) of Siemens EDA Xpedition & PADS (`VX.2.x`–`2610`, Sketch Router, Valor NPI, HyperLynx, Hazard Explorer, Xtreme Concurrent Design, Systems Designer, FloTHERM/BCI-ROM, EDM, Supplyframe) against `merge-train-29` (`fa63b816d`, `409` headers) and items `1` to `889` add **14 strictly deduplicated clean-room open items** in **Phase CW** (Wave 45, items **890 to 903**, cross-deduplicating incremental plane healing to Phase CV item `878`): five `P0` items (**890** topological Sketch Router bundle Unpack, unequal-pitch BGA fanout/untangling, obstacle Hug/Weave & multi-trunk Sketch Planner, **891** IPC-4761 7-via-type DFM rules, 9-profile IPC Class x Producibility DFSC matrix, negative-plane photoresist slivers, TH lead protrusion/depth & approved assembly-alternate terminal fit audit, **892** extended analytical Electrical DRC rule pack, area scoping, portable ShareLists & sandboxed custom 3D DRC rule SDK, **893** deterministic IP access-control, recipient-specific release packages & export redaction / black-box sanitizer with zero-leakage disclosure verifier, and **894** unified opt-in local-LAN concurrent Schematic + Constraint Matrix + PCB Layout multi-user session engine with encrypted auth, cross-domain conflict resolution & concurrent per-region DFM), eight `P1` items (**895** 1-to-many logical-to-physical adaptive circuit-block reuse, **896** fabricator CAM-Compare etch/drill reconciler & 3D optical AOI/AXI solder-joint access auditor, **897** unified interactive GUI Hazard Explorer cockpit with visual diagrams, threaded comments, change-sensitive bulk waivers & cross-revision hazard diffing, **898** multi-domain DC shared-return ground-bounce coupling, multi-port BGA PDN droop, pre-vs-post interface trial comparison & PCIe Gen 7 / CEI-224G / DDR5 CUDIMM profiles, **899** wide-bus byte-lane & intra-byte bit-lane swizzling optimizer with reversible back-annotation, **900** top-down multi-board system partitioner, Interface Signal Matcher, cross-board+cable channel assembler & bidirectional pin-swap reconciliation, **901** BCI-ROM thermal reduced-order extraction, spatial copper/material/loss CFD/structural export, FMI 2.0/3.0 FMU electro-thermal export & bounded IDF 3 exchange, and **902** offline supply-chain risk intelligence & common-supplier MSRI exposure simulator over dated local snapshots), and one `P2` item (**903** MBE verification-suite regression templates auto-populating hash-chained ReqIF Digital Verification Records & Central Library Governance Cockpit). Existing item statuses (`1` to `889`) are unchanged.

**30 December 2026 (Phase CV, Wave 44, items 875 to 889 — Cadence OrCAD X & Allegro X Clean-Room Enterprise Parity).** Two independent clean-room Parallel CLI audits (Antigravity Neon 4 High: `48` capabilities / `12` proposals; Codex Faradyne Astra 6.3 High: `122` capabilities / `17` proposals; [notes](docs/research/cadence-orcad-allegro-gap-audit-2026-12-30/NOTES.md)) of Cadence OrCAD X & Allegro X (`24.1`/`25.1`/Presto) against `merge-train-29` (`fa63b816d`, `409` headers) and items `1` to `874` add **15 strictly deduplicated clean-room open items** in **Phase CV** (Wave 44, items **875 to 889**): seven `P0` items (**875** hierarchical reusable `ECSet`/`PCSet`/`SCSet` templates & approved multi-channel passive XNet discovery, **876** rolling-window dynamic differential phase tolerance & real-time in-canvas timing/phase routing HUD, **877** interactive multi-net AiDT/AiPT tuning studio & coordinated BGA pin-escape diff-pair neck-down, **878** multi-threaded `< 16 ms` incremental dynamic copper shape healing & per-instance voiding overrides, **879** editable 2D/3D 4-way orientation DFA package-class spacing matrix & live drag-time DFA clearance halos, **880** continuous in-routing live DFx engine refreshing acid traps/slivers/silkscreen/starved thermals/ICT probes on unsaved edits, and **881** clean-room programmable CAD extension platform with typed PCB/schematic DOM API, user-registered custom live DRC hooks, declarative scripted UI forms/wizards & `.hrscr` record/replay), six `P1` items (**882** interactive reusable multi-layer HDI via-structure templates & dynamic layer-pair switching constraints, **883** interactive freehand scribble/contour-hug/trunk-bus bundle routing studio, **884** deterministic SPICE worst-case sensitivity/Extreme-Value/RSS corner analyzer, model-stepping what-if & E-series parametric optimizer, **885** continuous in-canvas `Z0`/NEXT-FEXT crosstalk/return-path heatmap overlays with 3D cross-probing, **886** standalone reusable `.hrpad` padstack library & interactive GUI padstack editor with cross-footprint diff propagation, and **887** opt-in local-LAN / self-hosted real-time simultaneous multi-user co-routing & dynamic copper convergence engine with zero sockets by default per Item `286`), and two `P2` items (**888** precision CAD command-line console, `funckey`/alias macros & 2D mouse-stroke gestures, and **889** context-sensitive persistent properties inspector dock bound to active tool and selection). Existing item statuses (`1` to `874`) are unchanged.

**30 December 2026 (Phase CU, Wave 43, items 870 to 874 — Photorealistic Hardware-RT GPU Studio PCB Path-Tracer Parity).** Audited HyperRoute's shipped Item `782` studio path tracer (`src/studio_gpu_path_tracer.cpp`, `src/studio_gpu_path_tracer_metal.mm`, `src/studio_render.cpp`) against studio-grade `2048x1400` / `256 spp` / `3.0 s` desktop-GPU PCB photography requirements, and added **5 open items** in **Phase CU** (Wave 43, items **870 to 874**) requested by Lee on 2026-12-30: three `P0` items (**870** true perspective thin-lens camera with bokeh DoF, cross-platform Vulkan `VK_KHR_ray_query` [Windows/Linux] and Apple Metal Hardware RT, NEE+MIS softbox/HDRI lighting, and `<= 3 s` `2048x1400` `256 spp` desktop GPU target; **871** high-res physically-based PCB surface baking with dielectric clearcoat solder mask over micro-beveled embossed copper, drilled FR-4 fiberglass edges with plated barrels, ENIG/HASL/OSP finishes, and pad-clipped stroked/TrueType silkscreen text; **872** automatic KiCad STEP/VRML 3D model loader, smooth interpolated vertex normals, per-face optical PBR materials with crisp top-face part markings, `package_3d` parametric SMD/IC fallbacks, and wired `step_mesh_solder` concave glossy SAC305 solder fillets), one `P1` item (**873** AgX/ACES filmic tone mapping, optional offline OIDN/GPU AOV denoising, anti-aliased cutting-mat/studio tabletop stages, main CLI `--studio-render` registration, and interactive GUI Studio camera/focus/material dock), and one `P2` item (**874** opt-in authenticated local-LAN studio render hub mobile/tablet browser client for iOS/Android progressive GPU streaming with strict zero-internet verification). Existing item statuses (`1` to `869`) are unchanged.

**30 December 2026 (Phase CT, Wave 42, items 863 to 869 — Altium Designer Interactive Unified-Environment Parity).** Audited Altium Designer's top capabilities against `merge-train-29` (`409` headers) and items `1` to `862`, and added **7 strictly deduplicated open items** in **Phase CT** (Wave 42, items **863 to 869**) requested by Lee on 2026-12-30 closing the remaining interactive GUI, Z-axis clearance, multi-channel room cloning, real-time 3D drag collision, 3D PDF jobset, and local ActiveBOM/`DbLib`/Collab parity gaps: three `P0` items (**863** unified non-modal Schematic+PCB GUI Constraint Matrix & interactive custom query-expression rule editor with live syntax validation and canvas highlighting, **864** 3D Z-axis inter-layer copper clearance & dielectric withstand rule across stackup prepreg/core thicknesses and blind/buried via depths, **865** parameterized multi-channel `Repeat(Sheet, 1, N)` compiler, bounded queryable PCB Rooms, full `Copy Room Formats` cloning placement/tracks/vias/polygon pours, and reusable Design Snippets library) and four `P1` items (**866** automatic interactive redundant loop removal & live GUI interactive router with stackup impedance width/gap binding, **867** instant `2`/`3` hotkey native 2D/3D canvas toggle with real-time `< 16 ms` 3D STEP/enclosure collision checking while dragging, interactive rigid-flex fold scrubbing, and GUI MCAD IDX panel, **868** interactive GUI `.hrjob` Output Job editor per variant, live-updating associative drawing studio, and deterministic 3D assembly PDF/HTML jobset export, and **869** unified GUI ActiveBOM & local SQLite/CSV/Git `DbLib` managed component workbench plus local Git-backed Collaborative Review / `CausalOpLog` UI). Existing item statuses (`1` to `862`) are unchanged.

**30 December 2026 (Item 862 — Full KiCad 10 & Altium Designer Teardrop Parity).** Added open `P1` **Item 862** in Wave 41 (Phase CS) requested by Lee on 2026-12-30 extending HyperRoute's existing `--add-teardrops` engine to complete KiCad 10 and Altium Designer parity across CLI, GUI, routing plans, KiCad IPC plugin, and Altium `.PcbDoc` I/O: all KiCad 10 parameters and per-pad/per-via overrides, enforced `prefer_zone_connections`, Altium `Arc`/`Track`/`Zone` styles, percentage vs absolute sizing, adaptive symmetric/asymmetric shrink-to-fit, routed `arc` entries into vias/pads, track-to-track T-junctions and width-change tapers, via-type/layer/net-class/selected-region/impedance-guard scopes, `Add`/`Update`/`Remove` with locked-teardrop preservation and single-step Undo, and live non-mutating GUI preview. Existing item statuses (`1` to `861`) are unchanged.

**30 December 2026 (Phase CS, Wave 41, items 845 to 861).** Two independent clean-room Parallel CLI audits (Antigravity Neon 4 High and Codex Faradyne Astra 6.3 High) of `https://github.com/DingoOz/TraceMaker` (`v0.13.0` / `26a6daedf5`, `GPL-3.0-or-later`) against HyperRoute `merge-train-29` (`2829a362f`) and items `1` to `844` add **17 strictly deduplicated clean-room open items** in **Phase CS** (Wave 41, items **845 to 861**; [notes](docs/research/tracemaker-gap-audit-2026-12-30/NOTES.md)): four `P0` items (**845** fail-closed physical DRC comparison refusing clean verdicts on incomplete reports or moved physical faults on surviving UUIDs, **846** opt-in relaxed-clearance rescue with off-lattice Gauss-Seidel PBD and trust-region SQP copper legalization, **847** planar Leiserson-Maley cut-capacity, cell via-room, and whole-board obligatory-crossing bottleneck certificates, **848** deterministic in-memory KiCad-10-parity integer-nm copper zone refiller and thermal-spoke corridor protection), nine `P1` items (**849** seeded broken-board DRC defect-injection parity suite and weekly upstream KiCad drift CI job, **850** approved manufacturer 2D land-pattern footprint auditor with handedness-aware rigid alignment, **851** staggered-via differential-pair side-exchange crossover preserving forward travel, **852** counterfactual copper-removal and first-successful repair-depth diagnostic witness for open connections, **853** crowded-source search reversal, 100k-expansion two-sided reachability abort, and deterministic `--search-mem-mb` cap, **854** native inner copper layer editor and disposable-copy approved stackup/layer-count advisor, **855** exact dual-LP weighted HPWL lower bound, fixed-role A/B placement comparison, and finite-pose local group certifier, **856** deterministic UCB1 bandit placement routability closure loop with dynamic decoupling hinge and movable keepouts, **857** versioned declarative component-rule catalogue with strict overrides and per-instance evidence-to-measurement ledger), and four `P2` items (**858** live viewer stall-freeze rejected-path inspector, zstd-framed event/heatmap replay log, and zero-curses CLI TUI, **859** bidirectional tscircuit Simple Route JSON converter and optional GIL-released `pybind11` module, **860** `--max-neck-mm` escape boundary splitting, trace style linter, checked octilinear dogleg cleanup, and JSON-Pointer report back-links, **861** stateful transactional session replay log, KiCad selected-region routing action, offline agent workflow skills, and shared-GPU VRAM admission/refusal back-off). Zero GPL-3.0 code or fixtures were imported; existing item statuses (`1` to `844`) are unchanged.

**30 December 2026 (Phase CQ Wave 39, items 830 to 837, & Phase CR Wave 40, items 838 to 844).** Added **15 open items** approved by Lee on 2026-12-30 across two new waves: **Phase CQ** (Wave 39, items **830 to 837**, 8 open items for Cross-Vendor Silicon Performance Squeeze — `P0` **830** Apple Metal 4 unified compute/ML timeline, ICBs, BVH refit & M5 `cooperative_tensor`, `P1` **831** Apple M1–M5 CPU `ARMv9 SME`/AMX, 128-byte alignment, P-core QoS & default `arm64` NEON exact-copper SIMD, `P0` **832** AMD RDNA3/4 Wave32 DPP HIP, Vulkan `ray_query` BVH8 refit, WMMA `cooperative_matrix` & ReBAR async overlap, `P0` **833** Ryzen Zen 5 3D V-Cache dual-CCD affinity, 512-bit AVX-512 A*/SpatialIndex/FP64 FDTD, ThinLTO+PGO+BOLT & slab-safe 2 MiB large pages, `P1` **834** NVIDIA CUDA Graphs, OptiX BVH refit, Hopper/Blackwell TMA & `cuDSS`/`AmgX`, `P1` **835** Intel Arc Xe2/iGPU zero-copy USM, subgroup-16, XMX, `ray_query`, mixed-precision refinement & Core Ultra NPU offload, `P0` **836** long-tail wave LPT scheduling, intra-net parallel bidirectional bucketed A* & per-wave class-occupancy bitplanes, and `P1` **837** unified first-run `--calibrate-hw` Class A/B/C/D backend auto-calibrator) and **Phase CR** (Wave 40, items **838 to 844**, 7 open items for First-Class Local AI UX Wave 2 — `P0` **838** instant `< 50 ms` `Ctrl+K` Command Bar & radial micro-actions with hover Ghost Diffs, `P0` **839** offline `mtmd` VLM datasheet table/pinout/curve digitizer with visual confirmation overlays, `P1` **840** living `.hrintent.json` design-intent contracts with continuous drift guardrails, `P1` **841** air-gapped hands-free `whisper.cpp` voice lab companion, `P0` **842** Glass-Box verification proof strip & persistent Correct-and-Pin to `.hrvault` with SQLite `VACUUM` zero-residual compaction, `P0` **843** invisible adaptive `Lite → Fast → Pro → MoE` tier auto-router with live VRAM safety, and `P1` **844** interactive 4-specialist offline Design Review Room with signed HTML/PDF sign-off packet export). Existing item statuses (`1` to `829`) are unchanged.

**30 December 2026 (Phase CP, Wave 38, items 822 to 829).** Added **8 open items** in **Phase CP** (Wave 38, items **822 to 829**) approved by Lee on 2026-12-30 for next-generation Local AI co-engineering beyond Phase CO: two `P0` items (**822** hardware-to-firmware pinmux, devicetree, power-sequencing, and clickable anti-smoke bring-up co-pilot; **823** closed-loop offline datasheet-to-verified-subcircuit and SPICE synthesis with aged MLCC derating and live `ngspice` stability gating) and six `P1` items (**824** autonomous copy-verified multi-step Optimize-My-Board Pareto explorer; **825** bench-to-board multimodal VLM `mtmd` lab diagnosis registering FLIR thermal, assembly photos, scope captures, and TDR/near-field plots onto live PCB coordinates; **826** `< 200 ms` selection/hover rule explainer and GBNF plain-English-to-verified KiCad 10 `.kicad_dru` authoring; **827** offline fab cost-cliff, DFM/DFA, and local supply-chain snapshot optimizer with Ghost Diff previews; **828** clickable bring-up guide, pogo-pin test-point coverage auditor, and offline Python/SCPI lab script generator; and **829** private air-gapped `.hrvault` institutional memory indexing past boards, Rev A→B Git fixes, and proven golden sub-circuits with a transparent Local AI Trust Card). Existing item statuses (`1` to `821`) are unchanged.

**30 December 2026 (Phase CO, Wave 37, items 810 to 821).** Added **12 open items** in **Phase CO** (Wave 37, items **810 to 821**) capturing Lee's 2026-12-30 first-class Local AI experience roadmap, switching all runtime builds from upstream prebuilt `llama.cpp` binaries to source builds of `https://github.com/lfarrand/llama.cpp`, and ensuring fresh Windows extractions launch cleanly inside AppContainer: five `P0` items (**810** default `lfarrand/llama.cpp` + `mtmd` + ONNX Runtime release bundling closing `CL4-001`, **811** instant-on embedded Tier-2 GNN micro-pack and plain-English one-click Hardware Auto-Pilot setup, **812** deterministic GBNF C++ tool-calling engineering orchestrator inside `hyperroute-ai-worker` with clickable citations and calibrated abstention, **813** `v8` Option B multi-tier zero-regression qualification on the fresh Round 5 sealed panel and two-key offline Ed25519 `.hrpack` signing, **821** automatic Windows AppContainer `Read & Execute (RX)` ACL provisioning and preflight repair for bundled AI runtime DLLs so fresh user extractions work on first launch) and seven `P1` items (**814** canvas-first visual lasso + local VLM `mtmd` overlays, **815** on-canvas Ghost Diff-Before-Apply with exact CPU DRC/SPICE/thermal deltas, **816** quiet high-signal Watch Mode hazard pills + incremental multi-turn co-design, **817** drop-a-datasheet-folder offline local RAG with page/bounding-box citations, **818** inspectable per-workspace house-style memory UI + Auto-Fix reranking + Item-634-gated idle LoRA, **819** `<= 200 ms` persistent Slot-0 prefix warm-up + lossless Lite-to-Pro speculative decoding + zero-interference GPU/NPU arbitration, and **820** 1:1 KiCad 10 IPC Plugin Local AI parity, compact offline MCP onboarding bridge, and Full-App First-Time-User QA regression suite closure). Existing item statuses (`1` to `809`) are unchanged.

**30 December 2026 (Phase CN, Wave 36, items 792 to 809).** Two independent Parallel CLI full-site audits of `https://nearfieldnotes.com` (`281` canonical pages, `90` technical notes, `79` glossary entries) against `merge-train-29` (`a24c8cc8f`, items `1` to `791`) add **18 strictly deduplicated open items** in **Phase CN** (Wave 36, items **792 to 809**; [notes](docs/research/nearfieldnotes-full-audit-2026-12-30/NOTES.md)): five `P0` items (**792** cross-domain parasitic back-powering & POR reset-hold, **793** 2D/3D intra-pad shunt copper spreading & sense-chain accuracy budgets, **794** mains MOV broken-neutral runaway & fuse/PPTC/eFuse fault coordination, **795** connector shell ESD `Q/C` cap stress & board return corridors, **796** high-Z 2D surface flux/humidity leakage), nine `P1` items (**797** floating bootstrap charge balance & nonlinear ZVS, **798** inductor stray-field `M dI/dt`, ferrite DC-bias collapse & registered near-field scan comparison, **799** dual-mechanism electrolytic/MLCC aging & Day-1/Year-N rail corners, **800** 3-terminal feedthrough capacitor ESL & via audit, **801** high-speed reach, USB4 redriver/retimer rules, CMC 3rd-harmonic & ESD `C_j`/snapback, **802** whole-route cascaded & measured TDR correlation to PCB coordinates, **803** RF feed tee/open-stub notches, switch polarity & trace-vs-U.FL crossover, **804** broadband PoC choke-ladder isolation & bias saturation, **805** transient plated-joint soldering & electrically isolated AlN thermal jumpers), and four `P2` items (**806** coupled MIPI C-PHY 3-wire trios, **807** nonuniform spread-spectrum & tracking-CDR eye replay, **808** I2C/I3C pull-ups, optocoupler CTR aging, real 0-ohm jumper ratings & logic-capture integrity, **809** series-cell mission energy/balancing, SIMO scheduling, reciprocal thermoelectric elements & UHF RFID forward/backscatter links). Existing item statuses (`1` to `791`) are unchanged.

**30 December 2026 (Merge Train 29, onto `origin/main` `ab7ba1b75`, Phase CL 5/5 & Phase CM 10/10).** Merge Train 29 reconciles the plan to **791 items** (`719` done, `53` in progress, `18` open, `1` blocked). It completes **135 items** across Phases CA–CC, CD, CE, CG–CK, **all 5/5 Phase CL**, and **all 10/10 Phase CM** (**648 to 738** and **748 to 791**): all **75/75** Phase CA–CC items (**648 to 722**), all **10/10** Phase CD HUD, verification scorecard, 3D telemetry, and preflight co-sim items (**723 to 732**), all **6/6** Phase CE Local AI First-Class UX engines (**733 to 738**), all **7/7** Phase CG live runtime, `.hrpack` bundle, ambient coach, and desktop HUD items (**748 to 754**), all **6/6** Phase CH bundled `hyperroute-ai-worker`, native PDF extractor, spatial tools, engineering workflows, `.hrpack` registry CLI, and first-run QA items (**755 to 760**), all **6/6** Phase CI live GUI-to-worker wiring, speculative/VLM worker, RX 7900 XTX and M5 Max `v6` sweeps (Fast 4B qualified across every GGUF tier at `9/9` sealed owners, `p = 0.001953125`, `0` sealed regressions; `release_approved: false`), KiCad 10 IPC Plugin AI Copilot parity, and multi-hardware QA runner items (**761 to 766**), all **4/4** Phase CJ quantized KV-cache, Slot-0 offload, sparse MoE planner, and benchmark items (**767 to 770**), all **6/6** Phase CK PDF 1.5+ BOM datasheet indexer, Schematic Copilot and GBNF translator, CMake AI runtime auto-detect/bundler, AI placement/routing steering, Watch Mode Review Pack, and multi-hardware Go/No-Go dossier items (**771 to 776**), **all 5/5** Phase CL items (**777** full `777a`+`777b`+`777c` wiring with live KV/MoE plan, Slot-0 prewarm/offload/restore, and XDNA2 NPU binding; **778** RX 7900 XTX live runtime compile, KV parity, and honest fail-closed blocked release dossier in `bench/sweeps/2026-12-30_ai-live-qual-ub5-rx7900xtx/`; **779** M5 Max `v7` MLX/Metal qualification and live Metal telemetry across 154 approved owners in `bench/sweeps/2026-12-30_ai-train-m5max-mlx-v7/`, honestly rejecting all 8 dense exports on 1–16 individual regressions despite `246/250` (`98.4%`) Fast MLX and `241/250` Pro `Q4_K_M-imatrix` with `0` unsupported displays, confirming `Q8_0` KV parity PASS / `Q4_0` KV FAIL across both RX 7900 XTX and M5 Max, `release_approved: false`; **780** adversarial Local AI QA auditing 19 verified findings and remediating all 18 code defects `CL4-002` to `CL4-019` across worker, GUI, Schematic Copilot, Prompt-to-PCB Studio, CLI, and KiCad 10 IPC Plugin — including `onnx_score` multi-input Tier-2 GNN tensors, Windows AppContainer NVMe KV offload, and honest non-fixture `self_test` — with `CL4-001` honestly noted as release-build `KR_AI_RUNTIME_AUTO_DETECT=ON` config and `release_approved: false` retained; and **781** Local AI User Guide, architecture docs, and desktop/schematic test sign-off), and **all 10/10** Phase CM items (**782** native GPU/Metal & CPU reference studio path tracer + authenticated local render hub; **783** full offline EasyEDA Standard/Pro `.epro` to KiCad 10 project converter + live `kicad-cli` ERC/DRC cleanup checklist; **784** sandboxed Code-Mode parametric 3D solid CAD enclosure engine, STEP/STL/3MF export, and GUI CAD Studio; **785** local offline JSON-RPC 2.0 `stdio` MCP server with compact progressive "tools/list" discovery; **786** interactive GUI Pin Key Parts & Auto-Place Rest fast placement solver; **787** Schematic Editor double-click hierarchical sub-sheet navigation, clickable breadcrumbs, and reversible sheet-block/pin authoring; **788** GUI Multi-Board Systems workspace with manifest SHA-256 status, mate alignment, 3D exploded/ghost/cutaway preview, continuity matrix, and ECO propagation; **789** interactive GUI Order File Check & Approval Gate with per-file preview, release diff, hash-drift refusal, and signed SHA-256 manifest; **790** unified 3-step First-Run Onboarding Wizard; and **791** optional AMD-signed FastFlowLM `flm` XDNA2 NPU local LLM provider and roofline backend selector), plus the PR `#487` Round 2 first-time-user QA fixes, GUI whitespace/padding polish, Brand Identity assets, cross-platform GCC 13/14 & Apple Clang `-Werror` pre-flight fixes, and Round 4 AI training-source audits (`docs/research/ai-training-sources-round4-neon-2026-12-30/` and `docs/research/ai-training-sources-round4-codex-2026-12-30/`). **Phase CF (Wave 28, items 739 to 747)** remains `open`. **Item 625 owner training approvals (Lee, 2026-12-29 and 2026-12-30):** explicitly approved for training (`training_approved: true` on permissive rows only, mandatory third-party asset stripping and `conflict_check` exclusions enforced; `CameraNexus/sitina1` moved to exclusion; `bench/corpus/` excluded; `release_approved: false` strictly retained on all model weights): Round 3 verified permissive sources, all 11 Group A permissive-core boards, and all 79 unique Round 4 `candidate_permissive` sources across 76 unique owners.

**29 December 2026 (Merge Train 28).** Merge Train 28 integrates the remaining blitz completions, all six Phase BZ Prompt-to-PCB Studio items (**642 to 647**), five mixed/disjoint GPU training sweeps, the live `ub-5` AMD XDNA 1 / XRT diagnostic sweep, and eight research archives onto `origin/main` (`58e4409cb`). It completes **10 items** (**179** thermal placement closed-loop validation with Spearman `0.9985`/`0.9955` and `0` DRC; **316** two-path bit-identical `macos-arm64` release build with `19/19` matching artifacts; **331** copper-weight/mask/margin routing at `+11` connections, `0` regressions, `0` DRC; **640** multi-regime SPICE & PDN verification harness passing `12/12` live `ngspice 45.2` + `Xyce 7.10.0` comparisons; and all **6/6** Phase BZ Prompt-to-PCB Studio items **642 to 647** verified live on KiCad `10.0.9` + `ngspice 47` at `262/262` connections across `80/80` nets with `0` ERC, `0` DRC, and `0` opens), advances **4 items** in `in progress` (**279** read-only `--preview-conflicts` awaiting Lee's 10-connection review; **280** `--portfolio-pareto` 29-board sweep showing `17/29` multi-choice and `56/56` zero-DRC sessions awaiting Lee's shipping sign-off; **532** indexed `build_class_tests` and `SpatialIndex` cutting class storage `-87.4%` with `29/29` byte-identical routes awaiting exclusive StudyPC M2 timing; and **641** live `ub-5` XDNA 1 / XRT `2.21.75` & `2.26.89` hardware validation confirming Linux Phoenix Vitis AI EP absence with zero silent CPU fallback), adds **Phase CA (Wave 23, items 648 to 700)** with **53 strictly deduplicated open items** synthesized from [Neon Round 2 EDA gap review](docs/research/eda-competitor-gap-r2-neon-2026-12-29/NOTES.md) and [Codex Round 2 EDA gap review](docs/research/eda-competitor-gap-r2-codex-2026-12-29/NOTES.md), adds both Round 2 AI training-source catalogs (`docs/research/ai-training-sources-round2-neon-2026-12-29/` and `docs/research/ai-training-sources-round2-codex-2026-12-29/`), adds **Phase CB (Wave 24, items 701 to 705)** with **5 strictly deduplicated open items** synthesized from two independent 2026-12-29 deep research updates ([Neon notes](docs/research/copperweft-2026-12-29-neon/NOTES.md) and [Codex notes](docs/research/copperweft-2026-12-29-codex/NOTES.md)), adds **Phase CC (Wave 25, items 706 to 722)** with **17 strictly deduplicated open items** synthesized from [Codex Antenna review](docs/research/antenna-design-2026-12-29-codex/NOTES.md) and [Neon Antenna review](docs/research/antenna-design-2026-12-29-neon/NOTES.md), and archives mixed/disjoint GPU training evidence on M5 Max MLX, StudyPC RX 9070 XT DirectML, and `ub-5` RX 7900 XTX ROCm (zero weights or datasets in Git).

**29 December 2026 (Merge Train 27).** Merge Train 27 integrates 65 reviewed items and evidence branches onto `origin/main` (`de12c4f`), completes **55 items** (**207**, **258**, **262** closed under kill criterion, **264**, **271**, **273**, **297**, **560**, **561**, **573**, **589**; all **3/3** Phase BV items **595 to 597**; all **22/22** Wave 21 Cross-EDA items **598 to 619**; all **15/15** original Phase BX Local AI items **620 to 634**; and **4/6** Phase BY SPICE items **635 to 638**), bringing the 641-item plan to **574 done**. It adds **Item 641** in Phase BX (Wave 22) for cross-OS AMD XDNA and Intel Core Ultra NPU discovery (`--ai-npus`, live `ub-5` AMD XDNA 1 detected) and ONNX provider qualification, advances **9 items** in `in progress` pending exclusive StudyPC timing, Lee's measurement-boundary confirmation, held-out corpus runs, or physical Windows NPU EP hardware (**135**, **208**, **212**, **217**, **333**, **510**, **546**, **639**, **641**), and adds the Phase BX training-corpus audit (`docs/research/ai-training-circuits-2026-12-29/`), reusable offline model-pack verifier (`tools/ai_model_pack.py`), and three synthetic GPU training and offline replay records on M5 Max MLX, `ub-5` RX 7900 XTX ROCm, and StudyPC RX 9070 XT DirectML (zero weights or datasets in Git; all synthetic candidates kept inactive).

**29 December 2026. Phase BY (Wave 23, items 635 to 640).** Two independent Parallel CLI `ultra` reviews of `https://note.com/jun1okamura/n/n7e5442a74fbd` ([Neon review](docs/research/jun1okamura-n7e5442a74fbd-neon-2026-12-29/NOTES.md), 5 provisional items; [Codex review](docs/research/jun1okamura-n7e5442a74fbd-codex-2026-12-29/NOTES.md), 3 provisional items) were audited and deduplicated against items 1 to 634 into **6 clean-room open items** covering complete transient operation equivalence (**635**), deterministic size/fill-ratio sparse LU dispatch gates and complete-job backend cost checks (**636**), optional process-isolated external Sandia Xyce reference (**637**), path-bounded DC-accurate and bounded-degree TICER PEX RC reduction (**638**), arena-prepared native SPICE sweeps with zero-atomic gather-by-destination stamping (**639**), and a four-regime SPICE/PDN verification suite (**640**). Items 1 to 634 keep their statuses (`519` done).

**29 December 2026 (Merge Train 26).** Merge Train 26 lands 7 completed items (**123**, **292**, **384**, **490**, **536**, **541**, **547**), bringing the 634-item plan to **519 done** (pre-run `--estimate` calibrated on `27/29` PC boards in `<= 8.598 ms` and `38/38` measured memory peaks inside `100–125%`, all seven item 384 board-reader/DSN faults closed with KiCad 10.0.9, local Blender assembly import verified to `0.000000 mm`, native Altium `.PcbDoc` and Allegro `.brd` atomic copper writers, RF coupon mesh-vs-VNA uncertainty separation, and KouRoute `0.6.0` 48-board KiCad 10.0.9 referee comparison), advances 12 items in `in progress` (**96**, **146**, **206**, **211** Part 1, **230** kept OFF per kill criterion, **249**, **290**, **295** Phases 3 to 5 persistent private-pipe worker, snapshot cache, cancellation and opt-in KiCad worker client, **405**, **418**, **546**, **587** C++ selection inspector bridge), adds 4 research archives and 40 clean-room open items across Phases BV, BW and BX (items **595 to 634**), renames competitor-named modules (`layout_checks`, `board_workflow_checks`, `BusHeaderSpec`) and removes competitor brand labels from core source and tests while keeping `"FYTA_POWER"` and external benchmark adapters intact, hardens the Windows `test_gui_runner.cpp` sharing-lock teardown check, and registers `test_kicad_roundtrip.py` and `test_mutation.py` in `.github/workflows/ci.yml`.

**29 December 2026. Phase BX (Wave 22, items 620 to 634).** The [research notes](docs/research/local-self-learning-ai-2026-12-29/NOTES.md) identify 15 open items for local AI.
The plan adds a private worker, device checks and an interactive assistant.
Three tiers cover immediate recall, neural advice for placement and routing, and local model updates.
The CPU verifier and KiCad 10.0.9 retain authority over proposed board changes.
The [plan](docs/PLAN.md#620-supervise-one-offline-ai-worker-per-project) changes no executable or existing item status.

**29 December 2026. Backplane deep refresh and cross-EDA competitor gap analysis (Phases BV and BW, items 595 to 619).** Three independent Parallel CLI `ultra` research reviews ([Backplane refresh](docs/research/backplane-2026-12-29/NOTES.md), [Neon cross-EDA review](docs/research/eda-competitor-gaps-neon-2026-12-29/NOTES.md), and [Codex cross-EDA review](docs/research/eda-competitor-gaps-codex-2026-12-29/NOTES.md)) produced 38 provisional proposals audited and deduplicated against items 1 to 594 and Merge Train 26 (`8997b0ba2`) into **25 clean-room open items** across **Phase BV** (Wave 20, items **595 to 597**: Gerber drill-tool plating/span certification fix for a reproduced `726009933` defect, physical nozzle contact area check, and incremental-vs-complete local copper clearance verification) and **Phase BW** (Wave 21, items **598 to 619**: explainable constraint precedence and change-sensitive waivers, unit-checked formula limits, editable tuning patterns across reload, copper void checks, five-layer library identity and update-set checks, offline project resource transfer verification, linked schematic-and-layout block reuse, declarative release jobsets, IPC-2581C/ODB++ export and audit, associative fabrication/assembly drawings, mask-registration/stencil/tombstoning/wave-shadow DFM/DFA, NFP suppression and controlled-depth backdrill schedules, combined BSDL/ICT/flying-probe/fault DFT coverage, parametric via grids/RF fences/planar RF structures, ordered 3D rigid-flex fold clearance, ProSTEP iViP IDX mechanical proposals, board-to-board multi-board assemblies, cross-variant finite stock allocation, supplier placement revision review, harness wire cut lists, offline EasyEDA Pro import, and heterogeneous rotated panels with audited CPL orientation transforms and offline feeder cost snapshots). Existing item statuses (`1` to `594`) stay unchanged until Merge Train 26 closeout.

**28 December 2026 (Merge Train 25).** Merge Train 25 lands 12 completed items (236, 303, 339, 370, 373, 377, 531, 553, 562, 563, 564, 568), bringing the 594-item plan to **512 done** (including native `.kicad_pcb` routing without DSN on all 29/29 boards at `6,766/7,523` vs `6,729/7,523` DSN with `--pcb-in`/`--pcb-out` CLI dispatch, PyPEEC `5.8.0` live 3D extraction, passive EM-to-SPICE macromodels, switching-stress sweeps, and 3-tier EM validation fixtures), and advances 7 items in `in progress` (207, 295 Phases 1 and 2 under Lee's 2026-12-28 private-pipe supervised worker roadmap, 300, 560, 561, 588, 589).

**28 December 2026 (Merge Train 24).** Merge Train 24 lands 13 completed items (408, 558, 559, 565, 567, 570, 571, 580, 590, 591, 592, 593, 594), bringing the 594-item plan to **500 done** (completing all of Phase BR and Phase BT and resolving all five rejected sessions from the item 585 complex-board baseline), and advances 2 items to `in progress` pending native Apple Silicon M5 Max timing or real local LLM runtime and item 441 C++ selection-view integration (573, 587).

**28 December 2026 (Merge Train 23).** Merge Train 23 lands 22 completed items (284, 311, 463, 495, 496, 497, 499, 566, 569, 572, 574, 575, 576, 577, 578, 579, 581, 582, 583, 584, 585, 586), advances 7 items to `in progress` pending hardware, reviewer or vendor gates (94 Decision 52 complete, 177, 257, 285, 297, 505, 558), adds the Quick Start Multi-Layer Copper Preview Grid (`Layers` tab), adds Phase BU research and Wave 19 items 586 to 590 ([Core ML and ngspice-accel notes](docs/research/coreml-ngspice-accel-2026-12-28/NOTES.md)), and files four follow-up items (591 for three remaining PR #220 routing-plan defects, and 592 to 594 for the five rejected sessions in the item 585 complex-board baseline). Item 311 confirmed Decision 42 stays on KiCad 10.0.9.

**28 December 2026 (Merge Train 22).** Merge Train 22 lands 111 completed items (237, 265, 274, 275, 276, 345, 350, 367, 391, 397, 417, 420, 421, 422, 423, 424, 425, 426, 427, 428, 429, 430, 431, 432, 433, 434, 435, 436, 437, 438, 439, 440, 441, 442, 443, 444, 450, 452, 453, 454, 456, 465, 467, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477, 478, 481, 482, 483, 484, 485, 486, 488, 493, 494, 498, 501, 502, 504, 506, 507, 508, 509, 511, 512, 513, 514, 515, 516, 517, 518, 519, 520, 521, 522, 523, 524, 525, 526, 527, 528, 529, 530, 533, 534, 535, 537, 538, 539, 540, 542, 543, 544, 545, 548, 549, 550, 551, 552, 554, 555, 556, 557), advances 21 items to `in progress` pending exclusive PC, hardware, corpus sweep or Lee review gates (211, 217, 230, 264, 271, 279, 280, 295, 331, 333, 405, 418, 490, 510, 531, 532, 536, 541, 546, 547, 553), and adds the Quick Start X-Ray view. Verified across six gates on `12afb1457`: Windows MSVC 19.52 `/W4 /WX` with `-DKR_BUILD_GUI=ON` (`0` warnings, `6,523` GUI/golden assertions), Linux `ub-1` GCC 13 `-O3 -Werror` (`3,662 / 3,662` CTest, `10 / 10` live KiCad 10.0.9 Python suites, `21 / 21` KRT boards plus demos with `0` new DRC violations, regression, determinism and incremental checks), `ub-2` Clang-21 coverage (`95.22%` line, `97.41%` function across `src/` and `include/`), `ub-5` Clang-21 ASan+UBSan (`7,196,163` assertions, `0` errors), WSL GCC 14 `-O3 -Werror` (`573` targets, `0` warnings), and WSL Clang-18 TSan (`249 / 249`, `0` races).

**28 December 2026. All-PR review-thread and post-PR-470 follow-up audit (Phase BT, items 574 to 585).** The [all-PR audit](docs/research/pr-followup-audit-2026-12-28/NOTES.md) inspected all 473 pull requests (`#1` to `#476`) across open, draft, merged and closed states, including descriptions, comments, reviews and inline review threads, against Merge Train 21 (`2a50b5dd8`) and read-only `merge-train-22`. Phase BT adds 12 items (Wave 18, items 574 to 585): items 574 to 583 track verified live defects from unresolved review threads on merged pull requests (`#69`, `#78`, `#207`, `#211`, `#213`, `#215`, `#217`, `#218`, `#220`, `#224`, `#226`, `#229`, `#231`), item 584 tracks macOS GUI `.app`/`.icns` bundle checks and CI `KR_BUILD_GUI` coverage and `clang-tidy` (`#474`, `#476`), and item 585 tracks the first KiCad 10.0.9 routing benchmark baseline on all 19 complex boards in `bench/corpus/complex` (`#471`).

**28 December 2026. Sparse CPU factors for linear circuits (Phase BS, items 572 and 573).** The [source checks](docs/research/ngspice-accel-2026-12-28/NOTES.md) and [Parallel CLI report](docs/research/ngspice-accel-2026-12-28/REPORT.md) (run `trun_a9856c03704240289dc34e2658b6bcd8`) add Phase BS (Wave 17, items 572 and 573, renumbered from provisional 569 and 570). Item 572 adds a portable sparse CPU solver above item 404's 1,024-unknown dense limit. Item 573 checks optional Apple Accelerate sparse LU against item 572.

**28 December 2026. Differential pairs and strobe references (Phase BR, items 569 to 571).** The [Mars review](docs/research/machdyne-mars-2026-12-28/NOTES.md) adds Phase BR, items 569 to 571. KiCad 10.0.9 counted two separate 1 mm ends against one 1.5 mm limit. Item 569 checks the total. Item 570 gives both legs a common center at a bend. Item 571 matches data paths to a strobe with a signed offset. The [Parallel CLI report](docs/research/machdyne-mars-2026-12-28/REPORT.md) (run `trun_a9856c0370424028bc700fc74d7ad09d`) proposed six experiments. The source checks confirmed the need for a radius test in item 569. No additional item was necessary.

**28 December 2026. Merge Train 21.** Merge Train 21 lands 32 completed items (144, 234, 255, 289, 296, 317, 319, 335, 395, 396, 407, 409, 416, 419, 446, 447, 449, 451, 455, 458, 460, 461, 464, 466, 479, 480, 487, 489, 491, 492, 500, 503), bringing the 568-item plan to 354 done, 36 in progress, 177 open, and 1 blocked. Linux release CTest (2,841/2,841), 13 live KiCad 10.0.9 suites, all 29 benchmark boards (pc/0038 and krt-boards/0032), and Windows MSVC /W4 /WX with -DKR_BUILD_GUI=ON (kr_gui_tests and kr_tests) passed.

**27 December 2026.** Parallel CLI `ultra` deep research ([REPORT.md](docs/research/nearfieldnotes-circuit-vs-field-sim-2026-12-27/REPORT.md), run `trun_a9856c0370424028b6d36a109605ad82`) and [primary-source checks](docs/research/nearfieldnotes-circuit-vs-field-sim-2026-12-27/NOTES.md) on Near Field Notes Note 91 (`circuit-vs-field-sim`), companion notes (`gate-ringing`, `ground-cut`), `PCBUnit`, `Heaviside` and open-source 3D field solvers add **Phase BQ** (Wave 16, items **558 to 568**, renumbered from provisional 506-516 of PR #475 to reconcile with Phase BJ-BP items 506-557) covering a solver-neutral 3D EM cutout/stackup/port contract, mesh/passivity convergence gates, file-isolated `Palace`/`openEMS`/`PyPEEC` backends, passive multiport field-to-SPICE macromodels, coupled switching-stress sweeps with assumption sensitivity bands, deterministic simulation-regime triage, a part-by-physics verification matrix with safe bench plans, high-speed pad reference-plane cutout audits, and open-hardware EM/switching validation fixtures.

**27 December 2026. KiRi review of design history (Phase BP, item 557).** The [KiRi review](docs/research/kiri-2026-12-27/NOTES.md)
adds one open item in Phase BP (Wave 9, Board differences lane). Item 557 traces a net or sheet
instance through local Git history and shows changes that later commits reverse, without checking out
files or requiring a network connection.

**27 December 2026. Ceramic capacitors under load (Phase BO, items 554 to 556).** The [source review](docs/research/mlcc-veriloga-2026-12-27/NOTES.md)
adds three open items in Phase BO. Item 554 checks charge during a load step in Wave 4.
Item 555 checks measured impedance in Wave 5. Item 556 checks ripple loss and temperature in Wave 7.
Items 554 and 555 need the cavity solver from 407. The new work changes no solver or route.
The plan now has 557 items across 53 lanes.

**27 December 2026. Earlier review of items 1 to 553.** We reconciled the 553-item plan against
`main` (`59002284c6cc924c28c54bcbd0c85ea4669add48`, 2026-12-27) and Merge Train 21 revision 14
(`c7fa38b042ce07e3b22deb61413813cc7284a241`). On `main`, the reconciled plan has **322 done,
68 in progress, 162 open and 1 blocked** (231 unfinished items). Item 286 is `done 2026-12-27` on
`main`. Thirty-two items with code and sweep records staged in Merge Train 21 (`144, 234, 255, 289,
296, 317, 319, 335, 395, 396, 407, 409, 416, 419, 446, 447, 449, 451, 455, 458, 460, 461, 464, 466,
479, 480, 487, 489, 491, 492, 500, 503`) stay `in progress` on `main` until Merge Train 21 merges
(which will bring the counts to 354 done, 36 in progress, 162 open and 1 blocked). Items 218 and
377 have partial results. Item 373 is back in progress only for decision 54. Item 162 must wait for
a change to decision 42 and the resolution of the KiCad 11 differences.

**Wave 1 at the earlier review.** Take 17, 81, 41, 82 and 206 first for power, completion and compute.
The separate lanes for 526, 345, 421, 518, 430, 263, 529, 284 and 535 can start in parallel.
Item 7 has its own editor session beside the 15 waves. The 52 lanes cover the 199 non-staged
unfinished items, and the 32 items staged in Merge Train 21 sit in Waves 1 and 4 until merge.
The graph shows 252 dependencies among all 231 unfinished items on `main` (194 dependencies among
the 199 items that stay unfinished after Merge Train 21). Use the existing PC queue. Run one router
at a time and reserve an exclusive slot for timing. No timing or routing result changed in this review.

The [reconciliation](docs/PLAN.md#2026-12-27-reconciliation-of-phases-a-to-bn) gives the PC limits.
The [scope and dependency record](docs/PLAN.md#scope-and-dependency-record) explains each change.
Use the [wave table](docs/PLAN.md#order-of-work) and [file lanes](docs/PLAN.md#lanes-and-what-each-gap-waits-for)
for assignments. Wave numbers in earlier entries refer to the schedule at the time.

**27 December 2026 (research).** The [KiCad EM FDTD review](docs/research/kicad-em-fdtd-2026-12-27/NOTES.md) adds ten open items in Phase BM (537 to 546).
Start with the antenna feed and mesh checks. The later items cover local field calculations,
measurement uncertainty, coupling, radiation, part tolerances, saved runs and optional acceleration.
The router has no new solver or change to its output.

**27 December 2026 (KouRoute review).** [Source checks and two Windows demo runs](docs/research/kouroute-2026-12-27/NOTES.md)
led to seven open items in Phase BN (items 547 to 553). They cover the external comparison,
repair after a KiCad refill, via cost, symmetry, space for vias, placement trials and conflict replay.
Both demos passed a separate KiCad 10.0.9 check. One upstream routing test failed on its first-pass assumption.
The public suites have no KouRoute result yet.

**27 December 2026.** Item 286 is complete. The offline tests passed on `main` at `a4783c5f7` in [run 52102621459](https://github.com/lfarrand/hyperroute/actions/runs/52102621459).
The job tested the CPU engine, the golden sessions and both plugins with only the local loopback interface.
The README links to the job and the list of dependency versions and licences.

**27 December 2026 (item 335, staged in Merge Train 21).** Item 335 stays `in progress` on `main` until Merge Train 21 merges.
The 29-board region-gap check (bench/sweeps/2026-12-27_item335-region-gaps/README.md, staged in Merge Train 21) measured all 8 calibration boards and all 21 verification boards on `29207c079` with KiCad 10.0.9 after items 301 and 352 (ordinary pages, PC in use, no speed claims).
The run measured all 9 pairs on the original `orangecrab_ext_pll` board.
Across 72 inferred pairs (27 calibration, 45 verification), only 9 pairs match a complete label at both ends (0 `switching_analog`, 1 `linear_analog`, 6 `switching_clock`, 2 `digital_analog`).
Because every category has fewer than 10 pairs, the kill criterion keeps all four defaults (`8`, `5`, `5` and `5` mm) as `engineering_assumption` values with the four CLI options and placement report.
No C++ source, default route, or golden hash changed.

**27 December 2026 (decision 54).** Lee chose the KiCad 10.0.9 DRC rule for copper clearance at the board edge.
Exclude only `connect` pads from this clearance check. The finding for `StickHub` pad `JP1-1` at 0.135 mm is a false positive.
Keep the clearance check for `smd` and `thru_hole` pads, tracks, vias and zones.
Reject any pad, including a `connect` pad, if any part extends outside the `Edge.Cuts` outline.
Item 373 now tracks the code change and the tests.

**27 December 2026 (decisions 18 and 19).** Lee set these router time targets for the Ryzen 9 9950X3D2 PC.
Use an exclusive slot, ordinary pages and KiCad 10.0.9. Each board must have zero new DRC violations.

- The 8 demos must take at most 60 s and route at least 2,805/2,835 connections.
- The 21 KRT boards must take at most 150 s and route at least 3,940/4,688 connections.
- All 29 boards must take at most 210 s in total.
- Allow at most 45 s for `video` and 15 s for `kit-dev-coldfire-xilinx_5213`.
- The 16-thread time must not exceed the 8-thread time. The session bytes for each board must match at 1, 4, 8 and 16 threads.

Keep the current regression limits of 112 s for the demos and 252 s for KRT until a new exclusive PC record after Train 21 replaces them.
The [PC timing protocol](docs/BENCHMARKS.md#pc-timing-protocol) applies. These targets do not show a measured speed gain.

**27 December 2026 (decisions 51 to 53).** Lee selected Qt 6 for the native Linux shell in item 518.
For item 94, Lee approved removal of `--via-renegotiate` and use of the best snapshot from `--pass-rollback` by default at the end of negotiation.
The code and board checks for both decisions remain open.
Lee reviewed the KRT licences and approved inclusion of all 21 boards in a public repository.
Keep the [per-board licence and source records](bench/corpus/krt/README.md). The licences have not changed.

**27 December 2026 (item 319, staged in Merge Train 21).** Item 319 stays `in progress` on `main` until Merge Train 21 merges.
The 29-board half-cell study (bench/sweeps/2026-12-26_item319-grid-shifts/README.md, staged in Merge Train 21) checked all 794 open connections at four grid origins.
On routed boards, 16 distinct open connections gained verified paths across five boards (`StickHub`: 1, `glasgow_revC`: 1, `haasoscope_pro_max_test`: 2, `orangecrab_ext_pll`: 2, `ulx3s`: 10; 32 shifted paths).
On bare boards, 1 open connection gained verified paths (`orangecrab_ext_pll` edge 130; 2 shifted paths).
All 34 paths passed exact clearance, reload connectivity, and KiCad 10.0.9 DRC with zero new violations.
One and four replay threads matched byte for byte. The threshold of 10 is met (`16 >= 10`), so the kill criterion does not fire.
No router code changed. Larger boards remain open until the same study runs there.

**26 December 2026 (item 296, staged in Merge Train 21).** The item 296 PC check (bench/sweeps/2026-12-26_item296-train18/README.md, staged in Merge Train 21)
at `7684f177` is ready for Merge Train 21. All 324 measured Mac sessions matched the PC files on all 29 boards.
Staged records `pc/0038` and `krt-boards/0032` include the commands, input hashes, full session hashes and
net results for replay. KiCad found zero new DRC violations. The PC was in use. Its times do not measure speed.

**27 December 2026 (PR follow-up audit).** Inspected all 467 pull requests (`#1` to `#470`) across open, draft, merged, and closed states against commit `29207c079` and items `1` to `505`.
The [audit ledger](docs/research/pr-followup-audit-2026-12-27/NOTES.md) records 112 extracted follow-up items: 79 are already covered (33 implemented, 31 tracked, 9 implemented and tracked, 6 superseded or closed) and 33 genuine unaddressed gaps are grouped into **Phase BL** (items `525` to `536`).

**27 December 2026 (Apple HIG and cross-platform native UI research).** Completed deep research on the Apple Human Interface Guidelines (`Parallel CLI` `ultra` run `trun_a9856c0370424028afd3ad93eb1cfb99`, verified directly against 24 primary Apple, Microsoft Learn, GNOME, Qt and XDG Desktop Portal pages in [docs/research/apple-hig-2026-12-27/NOTES.md](docs/research/apple-hig-2026-12-27/NOTES.md)).
Added HyperRoute's standing cross-platform UI specification in [docs/UI_GUIDELINES.md](docs/UI_GUIDELINES.md) so all platforms follow Apple HIG structure, clarity, safety and accessibility while preserving native OS controls, chrome, dialogs, button order, shortcuts and assistive-technology bridges on macOS, Windows and Linux.
Added **Phase BK** (items 518 to 524) to [docs/PLAN.md](docs/PLAN.md) covering the hybrid native OS shell around the GPU canvas, native menus and `Cmd`/`Ctrl` shortcuts, native pickers and dialog standards across desktop and KiCad 10.0.9 plugins, live OS appearance/High Contrast/Reduce Motion/200% scaling, OS accessibility trees (`NSAccessibility`, UIA, AT-SPI2), browser viewer/HTML report parity, and automated CI conformance checks.

**27 December 2026 (Phase BJ, Backplane research).** Deep research with Parallel CLI `ultra` (`trun_a9856c0370424028ba6dd5ab944da752`) and direct GitHub verification of `BackplaneWorks/Backplane` (`0abb90ee52`, `v0.17.3`, `MIT`), `BackplaneWorks/Backplane_KiCad` (`v10.99.0-bp.17.3`, `GPL-3.0-or-later`), and `BackplaneWorks/kicad-blood` (`6f6ee3b456`, `GPL-3.0-or-later`) are filed in [docs/research/backplane-2026-12-27/NOTES.md](docs/research/backplane-2026-12-27/NOTES.md).
Phase BJ adds twelve clean-room items (506 to 517). They cover exact integer-nm Gerber-to-schematic netlist isomorphism, integer interval tolerance-corner and PDN cut verification, timestamp-independent Gerber freshness checks, relational two-sided placement groups and placement UNSAT certificates, covered-run placement legalization pruning, hash-bound approved corridor and power-plane floorplans, declarative schematic block-plan preflight and geometry linting, SPICE waveform measurements with min-max peak decimation and E24/E96 tuning, rigid-flex stackup zones and bend checks, CPU/GPU 3D FDTD discontinuity extraction, multi-actor concurrent co-editing with crash-safe batches and Git worktree guards, and B-rep face-bounded STEP meshing with illustrative SMD toe-fillet previews.
Zero upstream code or assets were copied. Default routing and KiCad 10.0.9 baselines did not change.

**27 December 2026 (item 300, staged in Merge Train 21).** The first serialized calibration run on `2a3c9b2c0` (KiCad 10.0.9, ordinary pages, PC in use, no timing claims) completed all 16 arms on `complex_hierarchy` and stopped with exit 1 at row 17 (`interf_u`, `inferred`).
The net weight record (bench/sweeps/2026-12-26_item300-net-weights/README.md, staged in Merge Train 21) retains the partial calibration.json (bench/sweeps/2026-12-26_item300-net-weights/calibration.json, 16 of 64 rows) and run.log (bench/sweeps/2026-12-26_item300-net-weights/run.log) with no selection and no check run.
Geometry inspection classified `interf_u` `BUS1` pad `1` as a preexisting placer legality-checker false positive on a locked ISA edge connector whose actual rectangular copper lies inside the `Edge.Cuts` tab (`1.651 mm` inside right edge, `0.254 mm` inside bottom edge): `BUS1` misses `cp.fixed_connectors` and triggers the `3.810 mm` circular `pad_radius_um` check, while item 103 cleared the legacy `P1` courtyard finding so the one-entry result `[BUS1]` no longer matches the two-entry item 178 list `[BUS1, P1]` checked in tools/net_weight_sweep.py (line 156, staged in Merge Train 21).
Item 300 stays `in progress` and the default stays unchanged.

**26 December 2026 (item 300, staged in Merge Train 21).** The net weight protocol (bench/sweeps/2026-12-26_item300-net-weights/README.md, staged in Merge Train 21) fixes the two sets of four demos.
The runner checks repeat placement and keeps the region rules in each trial.
The routed comparison remains open. The default stays unchanged.

**27 December 2026 (item 395, staged in Merge Train 21).** Item 395 stays `in progress` on `main` until Merge Train 21 merges. The staged router change rejects a tidy edit that leaves a new open end on a straight track or an arc.
On all 29 boards (bench/sweeps/2026-12-26_item395-route-tidy/README.md, staged in Merge Train 21), the number of open track ends fell from 3 to 0 without escape lanes.
With escape lanes, the number fell from 7 to 0. KiCad 10.0.9 found no new DRC errors or lost connections.
All 58 sessions without `--route-tidy` stayed identical.

**26 December 2026 (item 249, in progress).** The experimental option `--route-surface` checks each front track on a two-net board.
It keeps the air clearance and checks the surface path separately.
It refuses different project files and tracks below the project minimum width.
The full board checks and the recovery and time records are still due.

**26 December 2026.** Item 263 stays in progress.
[Version 2026-12-26.1](docs/USER_GUIDE.md#version-and-conditions-of-the-process) gives the source of the HDI limits, OSH Park hole limits and price estimates.
With an explicit profile, the board audit now gives `incomplete` for the two examples in [the plan](docs/PLAN.md#263-give-each-process-profile-a-version-its-conditions-and-a-source).
The audit also uses copper graphics to decide if a clearance check applies.
A confirmed failure still takes priority.
No limit or routing default changed.

**26 December 2026.** Item 384 stays in progress. A synthetic KiCad 10.0.9 test confirms the correction from item 327.
Both DSN exporters give all eight mask lines on `ulx3s` a clearance of 50 µm. The native path and the route checks remain open.

**26 December 2026 (item 234, staged in Merge Train 21).** Item 234 stays `in progress` on `main` until Merge Train 21 merges.
The pad access audit (bench/sweeps/2026-12-25_item234-large-board-pad-access/README.md, staged in Merge Train 21) covers replacement sessions on six large boards under the rules of records `0002` and `0003`.
The historical sessions were unavailable. The counts apply only to the replacement sessions.
KiCad 10.0.9 counted 6098 open connections with the stricter limits and 5574 with the original limits.
The stricter limits gave one `grid-only` pad on Jetson. The original limits gave none.
Neither set had a stub conflict or a new DRC violation. Item 128 stays closed.

The PC was in use. These counts give no speed comparison.

**26 December 2026 (item 146).** [PR #326](https://github.com/lfarrand/hyperroute/pull/326) entered `main` at `1eb80e959` on 22 December.
The [quality workflow record](bench/sweeps/2026-12-20_item146-quality-audit/README.md) (updated in Merge Train 21)
passed on 20 of 21 pushes through `3fbd1cfd2`. One `clang-tidy` job failed on 25 December.
All 21 pushes skipped `mutation`. Item 146 stays in progress until the mutation results and the report reviews are complete.

**26 December 2026 (item 409, staged in Merge Train 21).** Item 409 stays `in progress` on `main` until Merge Train 21 merges. Each agent gave 27 correct answers and zero false claims in the three-project comparison (bench/sweeps/2026-12-26_item409-agent-accuracy/README.md, staged in Merge Train 21).
This pair showed no reduction in false claims with MCP.
Merge Train 21 removes the stdio server. All six read-only CLI operations remain. Use `verify_claims --strict` to check claims.

**26 December 2026 (item 224, staged in Merge Train 21).** All seven route identity checks passed on
21 consecutive pushes to `main` (bench/sweeps/2026-12-26_item224-route-identity/README.md, staged in Merge Train 21).
The median elapsed time for the matrix was 1013 s for the first 20 pushes and 1020 s for the last 20.
Both times exceed the 900 s limit. The checks stay optional.

**26 December 2026 (item 396, staged in Merge Train 21).** Item 396 stays `in progress` on `main` until Merge Train 21 merges. The staged route, plan and audit reports give separate counts for estimated and verified pour connections.
The direct route and the native plan found the same two open GND connections as KiCad 10.0.9 on `pic_programmer`.
The test record (bench/sweeps/2026-12-26_item396-verified-pour-connections/README.md, staged in Merge Train 21) gives the results. The comparison of `cd3f3cba` with `7684f177` gave 29 identical default sessions and no new KiCad DRC errors.

**26 December 2026 (item 261).** The optional `--swap-pairs` command compares two assignments of complete differential pairs.
It uses the permission for one device and records the selected pad changes and their inverse.
The real-board checks with KiCad 10.0.9 remain open.

**26 December 2026 (item 317, staged in Merge Train 21).** [Item 317](docs/PLAN.md#317-add-linux-aarch64-to-the-golden-session-matrix) stays `in progress` on `main` until Merge Train 21 merges.
The optional `golden-aarch64` job passed on 5 consecutive pushes to `main` in trains 15 to 19.
All 4 platforms gave the same 3 golden session hashes.

**26 December 2026 (item 144, staged in Merge Train 21).** The [matrix record](bench/sweeps/2026-12-20_item144-route-identity/README.md) (updated in Merge Train 21)
passed at `107efbb9b` after PR #325. Linux, Windows and macOS used hash salts 1 and 2.
All 120 comparisons across eight boards gave identical sessions, stage hashes and stable diagnostics.
Item 144 stays `in progress` on `main` until Merge Train 21 merges. The jobs stay optional under item 224.

**26 December 2026 (item 274).** Item 274 is in progress.
The blind review (bench/sweeps/2026-12-26_item274-blind-review/review/README.md, staged in Merge Train 21) has 50 distinct open connections from item 229.
Lee and a second reviewer must each give a cause and evidence for each case. There is no score yet.

**26 December 2026 (item 449, staged in Merge Train 21).** The project save check (docs/USER_GUIDE.md, staged in Merge Train 21)
reports format upgrades for the board and each sheet. It stops on a library link, unit or pad change.
KiCad 10.0.9 kept the links after relocation of the test project.

**26 December 2026 (item 458, staged in Merge Train 21).** The cable checklist (docs/USER_GUIDE.md, staged in Merge Train 21)
shows each group of wires and its pin connections. The browser keeps the check marks for each cable revision.

**26 December 2026 (item 451, staged in Merge Train 21).** The 2D scene format (docs/SCENE_2D.md, staged in Merge Train 21) keeps the source revision and each parent identity.
The desktop and browser readers check the same board and sheet data before display.

**26 December 2026 (item 460, staged in Merge Train 21).** Supply profiles check boot straps at reset release (docs/USER_GUIDE.md, staged in Merge Train 21).
The report gives the variant, event, voltage bounds, logic limits and cause of an indeterminate level.

**26 December 2026 (item 503, staged in Merge Train 21).** The single-side tool (docs/USER_GUIDE.md, staged in Merge Train 21)
routes the plain fixture without a jumper. The crossover needs one 4 mm jumper on either selected side.
KiCad 10.0.9 found no DRC violations or schematic differences. A blocked terminal or an absent jumper leaves one connection open.

**26 December 2026 (item 500, staged in Merge Train 21).** The topology lock (docs/USER_GUIDE.md, staged in Merge Train 21) permits one bend to move between fixed ends.
On the fixture, the clearance increased from 0.500 mm to 2.500 mm.
KiCad 10.0.9 kept the topology and the via lock. The DRC report had no new violations.

**26 December 2026 (item 487, staged in Merge Train 21).** The panel tool (docs/USER_GUIDE.md, staged in Merge Train 21) makes one row of rectangular boards with tabs or scores.
KiCad 10.0.9 found no violations or open connections on either synthetic panel.

**26 December 2026 (item 255, staged in Merge Train 21).** Item 255 adds three public power boards (bench/corpus/power/README.md, staged in Merge Train 21) under the Apache License 2.0.
The first record (bench/history/power-boards/0001_2026-12-26_item-255-public-power-boards_8df7a18.json, staged in Merge Train 21) compares each route with the original copper.
KiCad 10.0.9 counted 350 of 697 connections and no new DRC errors after a zone refill.
All three routes are incomplete. The 29 boards in the regression checks stay the same.

**26 December 2026 (item 289, staged in Merge Train 21).** Item 289 stays `in progress` on `main` until Merge Train 21 merges. KiCad 10.0.9 checked HyperRoute and Freerouting 2.6.0 on the same boards (bench/sweeps/2026-12-26_item289-pcbench/README.md, staged in Merge Train 21).
HyperRoute passed 14 of 29 development boards and 848 of 1,182 PCBench entries.
Freerouting passed 10 and 614. PCBench had 45 HyperRoute timeouts and 292 Freerouting timeouts.

The PC was in use. The comparison (docs/OTHER_ROUTERS.md, staged in Merge Train 21) gives the limits.

**26 December 2026 (item 480, staged in Merge Train 21).** Item 480 adds local IBIS buffers (docs/USER_GUIDE.md, staged in Merge Train 21) to native transient analysis with PEX.
The two reference cases (bench/sweeps/2026-12-26_item480-ibis/README.md, staged in Merge Train 21) met both limits for receiver voltage and delay.

**26 December 2026 (item 491, staged in Merge Train 21).** Use `--require-complete` to save only a verified route.
The CLI keeps the old session and board if a required pad group stays open or a check fails.

**26 December 2026 (item 407, staged in Merge Train 21).** Item 407 adds the optional `--pdn-cavity` audit.
The JSON and HTML reports give plane modes, impedance peaks and margins for a load step.
Four rectangle modes and five cutout modes (bench/sweeps/2026-12-26_item407-pdn/README.md, staged in Merge Train 21) met the frequency limits.
Review found that the first droop comparison depended on the time step. Discard the 0.91% result.
The revised solver checks successively finer grids. Six AC upper limits gave the same 0.693279 V droop for the 2 A pulse.
The 31.25 fs ngspice reference gave 0.693308 V. A later excursion invalidated the earlier time to settle.
The report now gives an unconfirmed status and a reason. The audit does not change the copper or the verdict.

**26 December 2026 (item 479, staged in Merge Train 21).** Item 479 adds two-port S parameters, poles and zeros, and small-signal distortion to the optional ngspice engine.
The independent checks (bench/sweeps/2026-12-26_item479-ngspice/README.md, staged in Merge Train 21) met all three limits with ngspice 42.
The native solver and the default analyses stay the same.

**26 December 2026 (item 492, staged in Merge Train 21).** The EAGLE XML reader (docs/CROSS_FORMAT.md, staged in Merge Train 21) identifies a board from its contents.
The report names each object that prevents routing. The Allegro reader stays separate.

**26 December 2026 (item 489, staged in Merge Train 21).** The manual assembly checklist (docs/USER_GUIDE.md, staged in Merge Train 21)
keeps local marks for each board copy and variant. A change to one part cancels only its mark.

**26 December 2026 (item 455, staged in Merge Train 21).** The model check (tools/model_check.py, staged in Merge Train 21) compares local OBJ faces with one KiCad footprint.
It shows each error from the top and the side. It needs a terminal map to give a result of `match`.

**26 December 2026 (item 461, staged in Merge Train 21).** The regulator feedback check (docs/USER_GUIDE.md, staged in Merge Train 21)
uses the fitted assembly and the specified data sheet limits. It reports incorrect links and the full output interval.
It does not use a rail name as evidence.

**26 December 2026 (item 446, staged in Merge Train 21).** Item 446 adds the mask and paste check (docs/USER_GUIDE.md, staged in Merge Train 21).
The four KiCad 10.0.9 layers agree with the test board at both plot precisions and with `ecc83-pp` at six decimals.
The report gives the area, board position and pad or via for each difference.

**26 December 2026 (item 447, staged in Merge Train 21).** The pair check (docs/USER_GUIDE.md, staged in Merge Train 21)
compares explicit pairs and name matches with KiCad 10.0.9. KiCad recognized four of the ten HyperRoute name conventions in the private gap test.
The report separates rule scope from recognition. The check does not change the project.

**26 December 2026 (item 464, staged in Merge Train 21).** Item 464 adds row guides (docs/USER_GUIDE.md, staged in Merge Train 21) to the floorplan SVG.
The advisory check reports signed offset and pitch error for each part in a declared row.
Named vacancies keep their slots. The check moves no parts.

**26 December 2026 (item 466, staged in Merge Train 21).** Item 466 stays `in progress` on `main` until Merge Train 21 merges. The IPC API check (tools/check_kipy.py, staged in Merge Train 21) reports problems for each of the six plugin actions.
The check found no API problem with `kicad-python` 0.8.0 on Windows or 0.9.3 on Linux.
The Windows test used the plugin environment for KiCad 10.0.9. The check does not contact the live editor.

**26 December 2026 (item 419, staged in Merge Train 21).** The desktop viewer (docs/USER_GUIDE.md, staged in Merge Train 21)
shows the schematic tree and the full path of each sheet instance.
Each instance keeps its own view. Select a pin to see the reference and unit for that path.

**26 December 2026 (item 416, staged in Merge Train 21).** The [local board view](docs/USER_GUIDE.md#edit-a-local-board) has a 2D canvas, layer controls and an inspector.
Part values and board properties use one undo history. The upper pane is for item 417.

**26 December 2026 (Merge Train 20).** Seven items are complete.
Item 293 sets the expansion limit for each bus lane order from a [six-board sweep](bench/sweeps/2026-12-26_item293-lane-order/README.md).
Item 415 keeps one local design and one undo history.
Items 445 and 448 check copper rings on each layer and compare the copper after two zone refills.
Item 457 checks cables between board variants. Item 459 checks each permitted supply connection order.
Item 462 compares DC demand with guaranteed regulator and fuse limits.

Four items stay in progress. Items 81, 84 and 94 add optional routing passes for fragment repair,
BGA escape guides and recovery. They still need board checks and exclusive PC measurements.
Item 96 adds local heat sources and multigrid solver checks. The solver and placement work continues.

**26 December 2026 (Merge Train 19).** Landed 13 reviewed changes atop `7684f177`: completed items **253** (propose and verify isolation slots for surface-only creepage failures), **336** (opt-in critical-part pin placement for crystals, protection parts, terminations, and feedback dividers), **385** follow-up (`--clamp-net-class-min` and Decision 50 reopening item 207 and part 2 of item 211), **404** (deterministic linear SPICE DC/AC/transient/noise engine with optional `ngspice`), and **3D viewer photorealism + raised silkscreen ink**; advanced partial (`in progress`) items **402** (parametric STEP and GLB 3D packages), **83** (PR #388 Phase 2 GPU MIS prototype), **92** (PR #387 IPC plugin 8-tab orchestration and native zone commits), **135** (PR #384 opt-in verified variant portfolio), **137** (PR #393 KiCad 10 PCM packages, optional signing/notarization, CycloneDX SBOM, and SLSA provenance), and **171** (PR #336 IPC preview/cancel/undo replay); and added **Phase BH** (Kelvin review, Wave 49, items 471–495) and **Phase BI** (Decision 41 settled and remaining TopoR work, Wave 50, items 496–505), plus Lee's settled Phase BE defaults (`418`, `430–434`, `431`).

**26 December 2026.** Lee settled [decision 41](docs/PLAN.md#3-decisions-for-lee).
The [TopoR audit](docs/TOPOR_COMPARISON.md#the-gaps-numbered) accounts for all 15 gaps.
Phase BI adds items 496 to 505. The draft stays in the preview.
The audit includes no run of TopoR Lite.

**25 December 2026 (Merge Train 17).** Landed 18 reviewed changes atop `6d53097a`: completed items **233** (bounded shove Kill-gate removal), **240 / 241 / 245** (free-angle open-connection study and Kill-gate closure), **248** (KiCad 10.0.9 surface-creepage comparison), **301** (region agreement `98.5%` on verification set), **320** (reloaded-board IPC copper provenance), **343** (supply-rail PDN impedance, Kill-gate relative comparison), **348** (KiCad placement rule areas as block regions), **371** (SWIG-free DSN pad corners within `0.0071 um`), **385** (four router-vs-KiCad connectivity/rule/plane faults fixed), **400** (programmatic KiCad 10 schematic authoring and sync), **401** (parametric IPC-7351 footprint generator), **403** (post-layout R/L/C parasitic extraction to SPICE), **406** (unified EMC pre-compliance risk analysis), **413** (interactive dimmed-overlay diff and local BOM/3D cross-probing), and nine KiCad 10 DRU routing, pairwise HV reach, pour-keepout, and plan-runner handover fixes. Advanced partial (`in progress`) items **316** (reproducible release binaries/zips, awaiting macOS runner dry run), **323** (manual `route-pictures.yml` workflow, awaiting post-merge `workflow_dispatch` check), and **409** (read-only local MCP server and claim verification, awaiting coding-agent A/B benchmark).

**26 December 2026.** Item 92 stays in progress. [PR #387](https://github.com/lfarrand/hyperroute/pull/387) adds the **Routing settings** action and a separate worker for DSN export.
The plugin checks the proposed copper on private copies. The visible Windows editor check in item 7 remains open.

**26 December 2026.** Item 171 stays in progress. The [preview tests](tests/python/test_route_preview.py) check the board and the undo history after each action.
KiCad 10.0.9 under Xvfb accepted one Apply. One Undo removed that change and the next Undo restored the previous edit.
The [visible editor check](docs/PLAN.md#171-replay-preview-cancellation-and-undo-sequences) still needs the native zone commit from item 92.

**26 December 2026.** Item 218 includes the Phase 2 prototype from [PR #388](https://github.com/lfarrand/hyperroute/pull/388).
Item 83 stays `in progress`. Both `--gpu-mis` and `KR_ENABLE_GPU_MIS_HIP` are off by default.
The CPU checks the GPU proposals. The speed comparison needs exclusive use of the PC.

**26 December 2026.** Item 135 stays in progress. The new `--variant-portfolio` option is off by default.
It compares five variants with the normal route and reports each rejection.
The 29-board comparison, the time measurements on the PC and the final evaluation on 17 held-out boards remain open.

**26 December 2026 (item 137).** [PR #393](https://github.com/lfarrand/hyperroute/pull/393) adds [KiCad 10 PCM packages and release checks](docs/USER_GUIDE.md#check-a-release-archive).
The workflow compares both unsigned builds before it signs the router. Item 137 stays in progress.
The release dry run, items 7 and 20, and the choice of certificates remain open.

**26 December 2026.** Item 336 adds five optional classes of pin rules.
The placer reports the pin distances, the source of each limit, and the reason for each omitted termination rule.
The [three ColdFire tests](bench/sweeps/2026-12-26_item336-pin-placement/README.md) gave shorter median distances and 4, 4 and 16 more routed connections.
RoyalBlue, StickHub and video failed placement checks in both cases. The placer released the pin rules and gave the same files as the controls.
The options are off by default. Placement areas now keep the electrical domain from the circuit.
The item 301 verification score is 65 of 66 parts (98.5%).

**26 December 2026.** Lee reopened item 207 and part 2 of item 211 after the results of item 372 (decision 50).
The default search stays the same. Items 214 and 215 stay closed.
For item 385, `--clamp-net-class-min` now applies the board minimums to new copper.
Without this option, the router only gives a warning.

**26 December 2026.** Item 253 is `done 2026-12-26`.
For a pair that fails only creepage, `--insulation-domains` now checks isolation slots.
The JSON and HTML reports give the geometry, the gain, the margins and the checks that the designer must do.
The audit changes no board file or verdict.

**26 December 2026.** Item 404 adds a native linear SPICE solver and an optional ngspice solver.
Use `--spice` for DC, AC, transient and noise analysis with or without PEX.
The JSON and offline HTML reports include probe limits and convergence data.

**26 December 2026.** Item 402 is in progress. All 31 footprint presets have STEP and GLB output with `--package-3d`.
The viewer opens the GLB file directly. KiCad 10.0.9 exported the test board with all 16 models.
The frame rate check needs an exclusive slot on the PC.

**26 December 2026 (item 296, staged in Merge Train 21).** The item 296 repeat after Train 18 (bench/sweeps/2026-12-26_item296-train18/README.md, staged in Merge Train 21)
used router `7684f177`. Mac records 0007 to 0012 passed the spread check after a full KRT repeat.
The largest spread above 5 s was 2.94%. All 324 measured Mac sessions matched the Mac CPU reference
for each board. KiCad found zero new DRC violations. Metal was faster on `video` and slower on 18 boards.
Ten results were not resolved. Nineteen sessions differ from the earlier build.

**26 December 2026 (item 296, staged in Merge Train 21).** Item 296 stays `in progress` on `main` until Merge Train 21 merges. The first six Mac records (bench/history/mac/README.md, staged in Merge Train 21)
use router `3d8fec02` on the M5 Max. All 29 sessions matched the PC files.
KiCad 10.0.9 found zero new DRC violations. Four boards exceeded the spread limit in the first KRT block.
The full KRT repeat passed. The largest spread above 5 s in the recorded blocks was 2.39%.
In the Decision 48 comparison (bench/sweeps/2026-12-25_item296-mac-m5max/README.md, staged in Merge Train 21),
Metal was slower on 18 boards. The result was not resolved on 11 boards.

**26 December 2026 (Merge Train 18).** Landed 12 reviewed changes atop `b99eefc9`: completed items **228** (opt-in `--core-grow` UNSAT-core window growth), **243** (checked opt-in `--arc-fillets` native arcs and bounded-error SES chords), **251** (conductive hardware and package bodies in insulation air/surface checks), **278** (KiCad IPC guide-path command and corridor preview), **302** (floorplan part rules in analytical placement and legalization), **410** (hardware-to-firmware interface diff and review-record schematic parity), **411** (local browser Gerber and Excellon visual inspector with audit overlay), **412** (stable semantic review anchors and stale-decision detection), and **414** (user-supplied fabrication limit files, `unchecked_limits`, and saved-vs-refilled zone DRC); plus three research and plan phases: **Phase BE** (native C++ PCB and schematic workspace, Wave 46, items 415–444), **Phase BF** (`spikonado/sprocket` design checks and assembly aids, Wave 47, items 445–466), and **Phase BG** (schematic-driven placement and layout checks, Wave 48, items 467–470).

**25 December 2026 (Merge Train 17).** Landed 18 reviewed changes atop `6d53097a`: completed items **233** (bounded shove Kill-gate removal), **240 / 241 / 245** (free-angle open-connection study and Kill-gate closure), **248** (KiCad 10.0.9 surface-creepage comparison), **301** (region agreement `98.5%` on verification set), **320** (reloaded-board IPC copper provenance), **343** (supply-rail PDN impedance, Kill-gate relative comparison), **348** (KiCad placement rule areas as block regions), **371** (SWIG-free DSN pad corners within `0.0071 um`), **385** (four router-vs-KiCad connectivity/rule/plane faults fixed), **400** (programmatic KiCad 10 schematic authoring and sync), **401** (parametric IPC-7351 footprint generator), **403** (post-layout R/L/C parasitic extraction to SPICE), **406** (unified EMC pre-compliance risk analysis), **413** (interactive dimmed-overlay diff and local BOM/3D cross-probing), and nine KiCad 10 DRU routing, pairwise HV reach, pour-keepout, and plan-runner handover fixes. Advanced partial (`in progress`) items **316** (reproducible release binaries/zips, awaiting macOS runner dry run), **323** (manual `route-pictures.yml` workflow, awaiting post-merge `workflow_dispatch` check), and **409** (read-only local MCP server and claim verification, awaiting coding-agent A/B benchmark).

**25 December 2026.** Item 369 is `done 2026-12-25`. Native plans (`--plan` or `--autoroute` with `--pcb-in` and `--pcb-out`) now support `--checkpoint` and `--resume FILE`.
After each completed stage, HyperRoute writes the updated `.kicad_pcb` board and `<pcb-out>.checkpoint.json` atomically.
On `--resume FILE`, HyperRoute verifies the SHA-256 digests of all inputs, companion `.kicad_pro` and `.kicad_dru` files, the plan JSON, the checkpoint board, and all relevant options before it resumes, and refuses any change.
A resumed native plan produces the same `.kicad_pcb`, `.ses`, and canonical plan report bytes as an uninterrupted run. Default non-checkpointed routing and golden hashes do not change.

**25 December 2026.** Item 327 is `done 2026-12-25`. `tools/kicad_noswig.py` and `src/kicad_pcb.cpp` now use KiCad 10.0.9 via-tenting defaults across `.kicad_pcb` versions 4 through 20260206 (both faces tented by default, document-order precedence between `(tenting ...)` and `(pcbplotparams (viasonmask ...))`, and per-via overrides). SWIG and SWIG-free `prepare` DSN mask keepouts now match on all 29 benchmark boards (4 KRT boards fixed: `esp_prog`, `orangecrab_ext_pll`, `ulx3s`, `watchy`). On the 29-board `--no-swig` run (PC in use; functional check only, no speed claim), HyperRoute connects 2,796 of 2,835 on the 8 demos (40 off-board not counted) and 3,941 of 4,688 on the 21 KRT boards, with 0 new KiCad 10.0.9 DRC violations.

**25 December 2026.** Item 322 is `done 2026-12-25`. `tools/visual_report.py` now joins touching or overlapping collinear straight tracks with equal net, layer, width and saved flags in integer nanometres with zero tolerance before board comparison, and reports track count changes separately in JSON and HTML. `--board-facts` is unchanged.
Dividing all `24,566` straight tracks at exact integer midpoints across all 29 routed benchmark boards (KiCad 10.0.9, WSL2, PC in use, no speed claims) gives `0` changed nets (`1,909` before) and `0` other board data differences.
On the three primary real route pairs (`default` vs `--route-tidy` on `watchy`, `kit-dev-coldfire-xilinx_5213` and `video`), `1` changed net disappears (`PREVGH` on `watchy`: `43 -> 42`), so the kill criterion does not fire ([sweep record](bench/sweeps/2026-12-25_item322-divided-track-join/README.md)). No route changed.

**25 December 2026.** Item 399 is `done 2026-12-25`. `FabCapabilityProfile` adds optional plated slot minimum width and minimum length-to-width ratio with dated sources (`0.50 mm` and ratio `2.0` confirmed on JLCPCB two-layer profiles; width reported as conflicting on JLCPCB multilayer profiles while ratio `2.0` stays confirmed; both reported as missing on OSH Park profiles). `parse_excellon_drill` preserves cut boundaries across `G85` and `M15`..`M16`/`M17` cuts without substituting round holes. `audit_gerber_fab_profile` checks straight plated slots before rounding (`below_min_plated_slot_width`, `below_min_plated_slot_length_ratio`), excludes round holes and known unplated slots, and reports unknown plating and compound cuts as unassessed. `tools/fab_output_check.py` fails the profile verdict only on confirmed breaches when `--fab-profile` is set, and leaves the verdict unchanged without a profile. Default routing does not change.

**25 December 2026.** Item 372 is `done 2026-12-25`. The Kill-gate probe on `8df7a18c` showed that searches hitting the 4,096-cell stop account for 6,045.4M of the 10,328.5M cells in `--search-contract straight` on the 29 benchmark boards (113.5% of the +5,328.2M excess over `main`, and 87.1% in forward cells after the fine bound activates).
Replacing float backward distances with exact 32-bit integer units (`FineBackwardHeuristic::build_units`) and removing `kMaxBoundCells` cuts `straight` work at 4 threads from 10,328.5M to 6,050.7M cells (-41.4%, 1.210x `main` forward cells, 1.020x `main` total including coarse and heuristic cells; 5,092.9M at 1 thread and 8,742.9M at 16 threads).
On `lpddr4-test-board` (8 passes, 4 threads), cells drop from 235.1M to 199.6M (0.728x `main`, 1,326 vs 1,327 routed). On `polarfire-som`, cells drop from 3,438.2M to 2,281.6M (1.158x `main` forward, 0.928x `main` total, 1,575 vs 1,567 routed).
All 29 benchmark boards and both large boards are byte-identical to `straight` on `8df7a18c` with 0 new KiCad 10.0.9 DRC violations, and all 29 boards match at 1, 4 and 16 threads and with the reversed heap ([record](bench/sweeps/2026-12-25_item372-search-contract-bound/README.md), PC in use, no speed claims).
Default routing (`--search-contract off`) is byte-identical on all 29 boards. The runs with 4 and 16 threads did not meet condition 4 of decision 50.

**25 December 2026.** Item 366 is `done 2026-12-25`. `match_board_lengths`, `--length-group`, JSON
length groups and the pipeline plan `length_match` stage now accept `driver`, optional `receivers`,
and `max_diff_mm` or `max_diff_ps`. The matcher measures each copper path from the driver pad to each
receiver pad across two-pad series parts, tunes only the exclusive segments of each short branch, and
leaves the shared trunk and other branches unchanged. Time limits use the physical stackup delay model
of item 312. All synthetic groups (two and three branches, series resistors, shared trunk, time limits
and impossible groups) passed with independent copper-graph walks, zero DRC violations, full copper
connectivity and unchanged `[golden]` hashes. Default routing does not change.

**25 December 2026.** Item 392 is `done 2026-12-25`. `src/fab_profile_audit.cpp` now uses exact continuous erosion survival and adjacency checks, measures bridge width with the tangent-circle method of item 373, reports narrow branches whose narrow length exceeds their width without reporting points of triangles, stars, teardrops or pour corners, and catches isolated 80 um zigzags with 0.1 to 0.3 mm legs. On all 29 plotted KiCad 10.0.9 boards ([bench/sweeps/2026-12-25_item392-gerber-narrow-bridge/README.md](bench/sweeps/2026-12-25_item392-gerber-narrow-bridge/README.md)), 25 boards are unchanged, `video` moves from fail (28 false slivers, 2 false eroded opens) to pass (0 slivers, 0 opens), `orangecrab_ext_pll` removes 1 false eroded open, `rp2350_fpga_eensy_prePlane` drops from 4,188 slivers and 74 opens to 73 real slivers and 51 opens, and `fb_t2q_human` keeps its 1 real 45.2 um pad pinch. Default routing does not change.

**25 December 2026.** Item 334 is `done 2026-12-25`. The [ceramic capacitor flex-stress audit](docs/USER_GUIDE.md#check-ceramic-capacitors-for-flex-stress) (`capacitor-stress` in `assembly_placement_audit`) checks fitted two-pad chip capacitors against panel break lines (`PanelVScore`, `PanelTabs`, `PanelCuttingDisc`), screw holes and connectors, with configurable `--cap-stress-mm`, `--cap-stress-angle-deg` and `--cap-stress-min-size-mm`. Without a panel profile, outer board edges emit notes only and never fail the board verdict. The direction rule is not applied for `PanelCuttingDisc`, interior slots shield direct paths, findings sort near and perpendicular first, and every finding states that this is a stress risk, not a failure rate. On the [29 benchmark boards under KiCad 10.0.9](bench/sweeps/2026-12-25_item334-capacitor-stress/README.md) (570 checked chip capacitors, PC in use, no speed claims), 5.0 mm with all angles flagged 274/570 (48.07% > 25%), so the Kill criterion restricted the default to perpendicular parts only (`--cap-stress-angle-deg 45`), flagging 173/570 (30.35%). Default routing does not change.

**25 December 2026.** Item 398 is `done 2026-12-25`. `tools/review_record.py` now compares a separate
hash-identified baseline project and candidate across board minima, net classes, assignments, patterns,
ordered custom rules, DRC severities and exclusions in JSON and offline HTML, separate from `drc` and
disclosed fabrication tiers. It distinguishes proven effective-limit changes, possible matches and
unresolved scopes, flags missing or stale hash-bound human approvals (board approval alone leaves
rule changes unapproved), reports formatting-only edits as unchanged, fails cleanly on deleted or
unreadable snapshots, and marks malformed rules `incomplete`. All five seeded changes and effective
clearances passed against live KiCad 10.0.9. No C++ source or default route changed.

**25 December 2026.** Item 313 is `in progress`. HyperRoute now checks a Specctra `.ses` file against the documented import feature list of Altium Designer or Cadence Allegro through `--check-ses-target altium|allegro` (`include/kr/ses_import_compat.hpp`, `src/ses_import_compat.cpp`) and reports each dropped, altered, or rejected feature with its finding code (`ses.import_*`), line number, and object. `docs/USER_GUIDE.md` and `docs/CROSS_FORMAT.md` now give the documented import paths, feature matrix, and step-by-step verification procedures. Live import and native DRC verification in licensed Altium Designer and Cadence Allegro have not been run yet and remain open. Default routing did not change.

**25 December 2026.** Item 305 is `done 2026-12-25`. The placer calculates the exact outward normal on curved `Edge.Cuts` outlines (`gr_arc` and `gr_circle`) and aligns each connector mating face outward or to the nearest permitted angle.
It uses a recessed edge only when the recess opening is strictly wider than the connector body plus the plug clearance (2.0 mm by default) with a free straight path to the outside.
The board audit reports an edge connector whose mating face has no free path to the outside with code `connector.mating_face_blocked`.
All three fixtures (round board, wide notch, and narrow slot) pass, and `--audit-board` gives identical results on all 29 benchmark boards.

**25 December 2026.** Item 291 is in progress. `--profile-corridors` now records all negotiation passes in the default `--wide-batch` path and merges worker-local footprints in fixed wave and net order after each wave.
Live checks on `glasgow_revC`, `lpddr4-test-board`, `video` and synthetic `video-4x` (`PC in use, screen only`, ordinary pages, [record](bench/sweeps/2026-12-25_item291-wide-batch-corridor-profile/README.md)) confirm 20/20 pass coverage, byte-identical `.ses` output (`on == off`), exact repeat identity and exact `1t == 4t == 8t` (`8t == 16t` on `video-4x`) profile equality.
An exclusive PC timing slot is still required for the `< 2%` overhead gate.

**25 December 2026.** Item 260 is `in progress`. HyperRoute now writes each accepted pin, channel, or differential-pair swap as a reversible KiCad 10.0.9 change record (`--swap-change-record`, `--apply-swap-record`, `--revert-swap-record`), emits Specctra `(was_is (pins ...))` in `.ses` files on request (`--swap-was-is`), and compares a KiCad schematic netlist against a board (`--compare-schematic-netlist`).
Automated Catch2 (`tests/test_swap_change_record.cpp`) and live KiCad 10.0.9 (`tests/python/test_swap_change_record.py`) tests verify byte-for-byte forward and inverse restoration, `(was_is ...)` import via `pcbnew.ImportSpecctraSES`, `kicad-cli sch export netlist` comparison, and item 198 `--schematic-parity`. Default routing and golden sessions do not change.
The [user guide](docs/USER_GUIDE.md#write-and-apply-a-swap-change-record-in-kicad-1009) records the verified KiCad 10.0.9 procedure. One manual check remains for Lee to close item 260: apply one swap on a real project in KiCad 10.0.9 with **Tools > Update Schematic from PCB...** and confirm that `--compare-schematic-netlist` and item 198 `--schematic-parity` pass.

**25 December 2026.** Item 314 is `done 2026-12-25`. Three structure-aware libFuzzer targets (`fuzz/fuzz_altium_reader.cpp`, `fuzz/fuzz_allegro_reader.cpp`, `fuzz/fuzz_gerber_reader.cpp`), dictionaries, and fixture-seeded corpora now test the Altium, Allegro and Gerber readers and enforce `input.*` or `preflight.*` refusal codes on malformed inputs.
The [one-hour ASan and UBSan campaign](bench/sweeps/2026-12-25_item314-reader-fuzzing/README.md) finished with zero findings after correcting five fault classes in `src/altium_reader.cpp`, `src/allegro_reader.cpp`, `src/gerber_reader.cpp`, and `src/fab_profile_audit.cpp`.
All three targets now run in `.github/workflows/ci.yml`'s `fuzz` job and compile under `gcc-werror`.

**25 December 2026.** Item 250 is `done 2026-12-25`. `--insulation-domains` now records the board and pair construction (`outer_surface`, `inner_layer`, `coating_type` and `qualifying_document`), refuses credit for ordinary solder mask or an unqualified coating (`insulation.unqualified-coating`), names the qualifying document beside every reduced distance, and reports inner-layer copper distances separately from outer-surface distances (`insulation.inner-clearance-low`). The presence of `F.Mask` or `B.Mask` layers changes zero distances. Default routing did not change.

**25 December 2026.** Item 259 is `done 2026-12-25`. `src/swap_contract.cpp` now supports `shared_pins`, per-channel `equal`, and per-channel `class` in version 1 channel groups, with distinct refusal codes `swap.channel_split`, `swap.shared_pin_moved`, and `swap.channel_unequal`. `optimize_channel_swaps()`, `apply_verified_swap_to_pcb()`, and `--swap-channels` move complete equal channels together, keep shared pins and unequal channels fixed, and make a lossless round trip through `.kicad_pcb` verified by the input referee. Default routing does not change.

**25 December 2026.** Item 352 is `done 2026-12-25`. The placer, closed loop and placement write-back now identify each part by its footprint UUID and keep the reference as a label.
If a board has no UUID or two equal UUIDs, a deterministic key from reference and file order is recorded in `identity_notes`.
Unconnected parts with shared or empty references stay fixed as static obstacles unless selected by UUID in `--floorplan`.
Ambiguous floorplan, heat and current rules for a shared reference apply to no part and list the conflicting UUIDs in `ambiguous_rules`. Floorplan files accept UUIDs directly, and the terminal summary line prints `reason=...` on every stop (`ok=false`).
In the [verification record](bench/sweeps/2026-12-25_item352-shared-empty-refs/README.md), zero of the eight named boards stopped for shared or empty references, every written board loaded cleanly in KiCad 10.0.9, `watchy` stayed byte-identical across reversed footprint order at one thread and four threads, and all eight unique-reference KiCad 10.0.9 demos (16 / 16 runs) stayed byte-identical to `8df7a18c`.

**25 December 2026.** Item 229 is `done 2026-12-25`. `--explain-unrouted` now names an inclusion-minimal set of blocking static objects or rules for each bare-board proof (`bare_board_obstacles` in `scoped_core`), with seven classes: `same_part_pad`, `other_part_pad`, `keepout`, `hole`, `board_edge`, `via_rule` and `layer_limit`.
`tools/gap_report.py` summarizes bare-board obstacle counts and compares them with item 227's designer-copper ledger.
On the [29 benchmark boards](bench/sweeps/2026-12-25_item229-bare-board-obstacles/README.md) with KiCad `10.0.9` (PC in use, zero speed claims), all 29 boards match the default baselines (`6,729/7,523`, `0` new DRC, exact routing expansions), and all `261/261` bare-board proofs name their blockers (`250` `same_part_pad`, `18` `other_part_pad`, `0` in the other five classes; `261/261` matched in item 227, where `151` of `168` designer paths use a narrower track, smaller via or smaller clearance than the default rules). No route changes.

**25 December 2026.** Item 238 is `done 2026-12-25`. `tools/other_routers.py`, `tools/benchmark_graph.py`,
`.github/workflows/benchmark.yml`, and [OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md) now include Topola
(`2d92f8d9`, MIT) and GridLess (`22e9a10a` / `v0.2.0`, MIT). Each adapter separates build failures,
crashes, and time limits. In the [29-board public check](bench/sweeps/2026-12-25_item238-topola-gridless/README.md)
under KiCad `10.0.9` (8 demos and 21 public KRT boards; no private boards; 120 s cap; PC in use, no
speed claims; two runs per board), Topola scored 7/29 (0 clean, 14/7,523 net connections, >=1,530
new DRC, 16 crashes, 6 time limits; 7/7 scored byte-identical) and GridLess scored 10/29 (6 clean,
463/7,523 connections, 15 new DRC, 10 crashes, 9 time limits; 9/10 scored byte-identical, with
`splitflap_driver` emitting the same 1,435 copper items in a different order). Default routing did
not change.

**25 December 2026.** Items 358 and 365 are `done 2026-12-25`. The router uses separate
drill spacing for one net and for different nets. The default sessions on all 29 boards
match the base after normalization of the session name. KiCad 10.0.9 found no new
DRC violations on any of the 29 boards. A native plan can refill zones
with KiCad 10.0.9 and try two repairs. A separate KiCad check agrees on zero opens after
repair and one open with the second layer blocked. A failed refill rollback restores the
last board that passed and its net selection. The pair stage also retries a refused
pair if the check removed a different pair. It keeps each accepted pair.

**25 December 2026.** Item 244 is `done 2026-12-25`. A deterministic fixture with ten non-45° segments, three circular arcs, and close-clearance neighbors now runs through Specctra `.ses`, native `.kicad_pcb`, and RS-274X Gerber (`tests/test_free_angle_formats.cpp` and `tests/python/test_free_angle_formats.py`, wired into `ctest` and `.github/workflows/ci.yml`'s `kicad-roundtrip` job).
[CROSS_FORMAT.md](docs/CROSS_FORMAT.md#free-angle-copper-across-output-formats-plan-item-244) gives the measured error table: native `.kicad_pcb` (`1 nm`) stays within `0.000635 um`, KiCad 10.0.9 Gerber `4.6` keeps `0.000635 um` endpoint error and `0.199735 um` reader arc sagitta, and default `.ses` (`um 10`) stays within `0.063655 um` endpoint error and `0.541494 um` chorded arc error; coarser `.ses` (`um 1`, `mil 10`) and Gerber (`4.2`) exceed `1 um`.
The `.ses` and `.kicad_pcb` writers now check exact integer clearances before writing and refuse with `ses.clearance_broken` or `output.clearance_broken` when rounding or arc chording breaks a legal clearance. Default routing does not change.

**25 December 2026.** Item 235 is `done 2026-12-25`. Both DSN exporters (`tools/kicad_roundtrip.py` and `tools/kicad_noswig.py`) now inherit footprint `(clearance ...)` overrides into `HR_PAD_V1` records with KiCad 10.0.9 pad-over-footprint precedence. When `--pcb-in` is given on the DSN path, `apply_native_pad_clearances()` (`src/obstacles.cpp`) merges footprint and pad clearance overrides, unplated holes (`np_thru_hole`), and thin-ring plated holes into `Board::pad_clearances`. `--preflight` reports every footprint and pad clearance override that a standard Specctra DSN cannot carry under `preflight.dsn-clearance-override`. The [record](bench/sweeps/2026-12-25_item235-hole-and-footprint-clearance/README.md) verifies zero new KiCad 10.0.9 DRC violations on the synthetic unplated-hole and footprint-clearance fixtures, on the JP1 `pic-programmer` reproduction (125/125 routed on both exporter and plain-DSN + `--pcb-in` paths), and exact expansion parity on the five CI demos (`pic_programmer` stays at 3,247,439 expansions).

**25 December 2026.** Item 360 is `done 2026-12-25`. `--time-limit-s` now starts at the start of the job and gives the remaining time to each phase (`power planes`, `setup`, `escape planning`, `static build`, `global route`, `negotiate`, `endgame`, `second chance`, `repair`, `cleanup`, via reduction, `smoothing`, `narrow-gap recovery`, `route tidy`, `widen kept`, retries and routing-plan stages). `--report` and `--plan-report` record each phase time and `time_limit_phase` (`null` when not reached), and always verify and write a legal result with the standard exit codes. Default runs without `--time-limit-s` stay byte-identical.

**25 December 2026.** Item 368 is `done 2026-12-25`. Differential pair routing, native routing plans and `--inspect-diff-pair` now accept `trunk_width_um`, `trunk_gap_um`, `breakout_width_um`, `max_breakout_mm`, `max_leg_length_mm`, `narrow_leg_layers`, `max_narrow_share` and `uncoupled_length_limit_mm`, report `length_by_width_layer` for each pair, and refuse or report pairs that break a limit. Default routing does not change.

**25 December 2026.** Item 359 is `done 2026-12-25`. `--protect-area ZONE=NET` and the routing plan key `protected_areas` protect a named DSN keepout or KiCad zone on its layer(s) so only the permitted net can enter it. Tracks, vias and generated pours of all other nets stay out of the area on that layer, other layers do not change, and unknown zone or net names are refused cleanly. `DruRuleEngine` also enforces copper-edge clearance on custom `.kicad_dru` `intersectsArea` disallow rules and excludes disallowed areas from generated pours. Default routing does not change.

**25 December 2026.** Item 341 is `done 2026-12-25`. The board audit now checks fast signals near reference-plane edges (`si.plane-edge-proximity`) and board edges (`si.board-edge-proximity`) in units of stackup dielectric height `H` (default `3 H`, options `--plane-edge-h` and `--board-edge-h`), and checks signals that cross a foreign functional region (`si.foreign-region-crossing`) without a pin in that region. Each finding cites its limit and source, and each region crossing states that it is a review point and not an error. Tier-4 `netlist_cluster` regions stay excluded by default under the kill criterion until item 301 is done (9 of 10 top crossings came from wrong netlist clusters); explicit designer regions (`floorplan`, `kicad_group`, and schematic `sheet`) remain checked. The [29-board list](bench/sweeps/2026-12-25_item341-signal-boundaries/README.md) files designer copper (72 plane-edge, 27 board-edge, 9 region) and routed copper with KiCad 10.0.9 refilled zones (74 plane-edge, 28 board-edge, 11 region). No route, verdict, or exit code changed.

**25 December 2026.** Item 338 is `done 2026-12-25`. The board audit now measures parallel runs per net pair on the same layer and on adjacent signal layers, including arcs, diagonals and whether a reference plane sits between adjacent layers.
`--max-parallel` sets up to four `(gap, length)` limits per net class, and `parallel_runs` in a routing plan sets aggressors, victims, permitted groups and length or backward-coupling limits. Differential pairs and length groups are exempt by default, and without limits the audit lists pairs with no verdict change.
The 2D quasi-TEM backward-coupling estimate (`Kb = 0.25 * (kC + kL)`) agrees with a 2D Laplace field solver within 5.1% on three canonical cross sections and matches the rank order of 20 listed benchmark pairs (Spearman `1.00000`, Kendall `1.00000`, maximum error `3.75%`; [29-board record](bench/sweeps/2026-12-25_item338-parallel-runs/README.md)). No route or default verdict changed.

**25 December 2026.** Item 252 is `done 2026-12-25`. Opt-in `--copper-overlap FILE` and the `"copper_overlap"` routing plan object let the user mark nets as `switching`, `quiet` or `driven_shield` and set a parallel-plate capacitance limit (pF) for each net pair.
The audit estimates capacitance from unshielded cross-layer overlap area (tracks, arcs, pads, vias and filled zones), physical stackup dielectric thickness and `epsilon_r`, and explicitly marks every figure as a parallel-plate estimate in JSON and HTML reports.
Missing stackup data (`copper-overlap.stackup-missing`) or unmeasured copper (`copper-overlap.not-measured`) gives `unknown`, and pairs above their limit report `copper-overlap.capacitance-exceeded`.
Marked switching and paired nets are exempt from reference-plane coverage demands, so added ground copper never improves the audit score. Default routing and reports do not change.

**25 December 2026.** Item 247 is `done 2026-12-25`. `--insulation-domains` now checks surface creepage (`insulation.creepage-low`) separately from straight air clearance (`insulation.clearance-low`), using `min_slot_width_mm` from the user record so slots and unplated holes below that width give no creepage credit.
The surface solver (`src/insulation_surface.cpp`) routes around qualifying slots, cutouts, unplated holes and board edges (with board thickness for opposite outer faces), reports uncovered geometries explicitly without passing them, and draws every failing path on the item 170 board picture in `--report-html`.
Five hand-computed analytical fixtures in `tests/test_insulation.cpp` match their hand values within 1 µm. Default routing did not change.

**25 December 2026.** Item 344 is `done 2026-12-25`. The board audit now checks where separate ground nets join using the physical copper contact graph and path search of item 203 (`src/copper_graph.hpp`, `src/ground_join_audit.cpp`).
With `ground_joins` in a version 1 routing plan, the audit checks the base assembly and each board variant and reports missing joins (`ground_join.missing`), extra or unpermitted joins (`ground_join.extra`) and unassessed cases (`ground_join.unassessed`), plus the distance from each signal between two ground nets to the nearest join.
Without a plan entry, `--audit-board` lists detected joins and signal distances with no pass or fail verdict (`informational`).
Verified with KiCad 10.0.9 on `openair-max/One-Air-Max.kicad_pcb` (passes with `FB1` and 7 crossing signals, ignores a control capacitor, and detects all four seeded faults). Default routing did not change.

**25 December 2026.** Item 337 is `done 2026-12-25`. After `--place`, HyperRoute moves the visible, unlocked silkscreen reference designator of each moved part to a free position from a fixed list of candidates in one or two reading directions (`--place-designators on`, default). It keeps the board's text size, skips locked and hidden designators, leaves unplaceable designators in place, and reports unplaced designators and dense groups in `designators`. `--audit-board` now also checks silkscreen text stroke width (`>= 0.15 mm`), graphic line width (`>= 0.12 mm`), at most two non-opposite reading directions per silkscreen side, and reports one line in `hygiene.board_id` when the board name or revision cannot be read on silkscreen. On all 8 KiCad 10.0.9 demo boards (`--place all --place-only`, seed 1), KiCad silkscreen DRC violations decreased on all 8 boards compared with `--place-designators off` (971 to 285 total) with zero new violations on any placed designator, and hidden designators on `kit-dev-coldfire-xilinx_5213` dropped from 87, 96 and 86 to 22, 37 and 28 across seeds 1, 2 and 3 (every unplaced designator and dense group is listed in the report). Default routing without `--place` does not change.

**25 December 2026.** Item 347 is `done 2026-12-25`. `--floorplan-out FILE` writes the inferred blocks, keep-away rules, adjacency rules and user part rules as an editable `schema_version = 1` JSON floorplan.
Each block and rule carries a `source` (`user`, `kicad_group`, `sheet` or `inferred`), which the placer ignores, and no position or box comes from a movable part.
If an active rule cannot stay in the file without loss, HyperRoute names the rule and writes no file.
On all eight KiCad 10.0.9 demo boards, write -> read -> write gives identical bytes, placement from the file matches placement from the inferred rules byte for byte, and `--check-floorplan` exits 0.
Default placement and routing did not change.

**25 December 2026.** Item 325 is `done 2026-12-25`. `src/zone_fill_check.cpp` checks saved KiCad zone fills with exact 64-bit integer geometry before `--dc-cases` solves, refuses old fills that touch or overlap copper of another net, warns on unfilled zone layers and adds them to "no copper path" failures, and records `zone_fill_check` and its limitations in JSON. The same check runs in `--audit-board` (including `V_min` sign-off), `--inspect-diff-pair`, and `--inspect-channel`. Both `ecc83-pp` and `StickHub` pass all four states, and all 29 benchmark boards give zero false refusals after a KiCad 10.0.9 refill (`video` median 25.563 ms, PC in use, screen only; see [the record](bench/sweeps/2026-12-25_item325-zone-fill-check/README.md)).

**25 December 2026.** Item 308 is `done 2026-12-25`. The return-path checks in `board_audit.cpp` now use exact circular arc and circle/shape geometry for contacts between vias, pads, tracks, arcs, and pours (`KiCadArc::distance_to_shape_um`). Stitching capacitors are checked for parseable capacitance and capacitive reactance `|X_C| = 1 / (2 * pi * f * C)` at `--return-cap-mhz` (default `10` MHz) against `--return-cap-max-ohm` (default `10` ohm), with `capacitance_f`, `frequency_hz`, `impedance_ohm`, and `max_impedance_ohm` in JSON and HTML; a capacitor without a parseable value reports `unknown`. Across all 29 benchmark boards (`KiCad 10.0.9`, [sweep record](bench/sweeps/2026-12-25_item308-return-path-arcs-caps/README.md)), `0` of `1,310` transitions changed (`0` differences against `pcbnew 10.0.9`) because all `443` stitching capacitors (`100 nF`, `4.7 uF`, `220 uF`) have reactance `<= 0.159 ohm` at `10 MHz` and no arc lies in the concave chord-sagitta band.

**25 December 2026.** Item 242 is `done 2026-12-25`. Opt-in `--taut-corridor` shortens single-ended routes inside a rule-aware free corridor after exact verification, using `kr::exact` homotopy and candidate ordering (item 239) and the protected-intent and connectivity guards (item 139).
On all 15 complete benchmark boards with KiCad 10.0.9 ([sweep record](bench/sweeps/2026-12-25_item242-taut-corridor/README.md), PC in use, zero wall-clock speed claims), total track length decreased by 3.44% (`20,526.900 mm` to `19,821.709 mm`, passing the 2% Kill bar), segments decreased from 5,842 to 4,541 (-22.27%), bends decreased from 3,360 to 1,976 (-41.19%), vias stayed at 631, and KiCad counted the same 1,701 of 1,701 connections with 0 new DRC violations.
Length-matched nets, differential pairs and protected nets stay unchanged, and a rejected net restores its copper byte for byte. Default routing does not change.

**25 December 2026.** Item 309 is `done 2026-12-25`. `tools/determinism.py` now permutes declaration order on native KiCad `.kicad_pcb`, Altium `.PcbDoc`, and Allegro `.brd` inputs and enforces exact session equality with `--require-identical`.
Before the fix (`8df7a18c`), three declaration orders produced 3 distinct `.ses` files across all six native multi-format runs (with up to 10.209 mm track spread in Altium and 3.930 mm in Allegro on `native_order_cross`, and 2 `.ses` files on stripped `pic_programmer`).
Canonical sorting in the KiCad, Altium, and Allegro board projections eliminates native reader order leaks so all 9 measured boards produce 1 byte-identical `.ses` across all three orders with zero violations ([record](bench/sweeps/2026-12-25_item309-native-order/README.md)); default DSN `[golden]` sessions did not change.
`tests/test_native_order.cpp`, `tests/python/test_native_declaration_order.py`, and the weekly `.github/workflows/determinism-gate.yml` workflow guard all three native formats.

**25 December 2026.** Item 307 is `done 2026-12-25`, closed at its kill criterion.
Six switching commutation-loop fixtures (three planar areas on two layer distances: `0.210 mm` 4-layer and `1.540 mm` 2-layer) were solved at `100 MHz` with PyPEEC 5.8.0 (MPL-2.0) and cross-checked with FastHenry 3.0.1.
The [calibration record](bench/sweeps/2026-12-25_item307-partial-inductance/README.md) shows errors above the 30% limit under both references: `loop_small_4l` is −42.03% against the full loop, and `loop_small_2l` (+58.33%) and `loop_medium_2l` (+30.20%) exceed 30% against the pure-PCB vertical-port reference.
The commutation-loop audit now reports loop copper geometry and area only and removes the inductance and overshoot figures from `--audit-json` and `--report-html`.
The fixtures, stored solver results and CI comparison test are in the repository. No route changed.

**25 December 2026.** Item 254 is `done 2026-12-25` at its kill criterion. The [via-heating coupon record](bench/sweeps/2026-12-25_item254-via-heating-coupons/README.md) compares the coupled thermal and DC solver and item 306 (`check_via_currents`) against the four published Brooks and Adam coupons across 4.75 A to 8.55 A.
The published articles omit the microsectioned via barrel wall thickness, via pad diameter, end-pad geometry, trace coordinates, and surface emissivity, and no published measured neck-down coupon with full geometry was found.
With 30 um nominal via plating on a trace-aligned 685.8 um grid, the coupled solver matches the hot-spot order on all four coupons using barrel mean temperature (`+0.18%` via rise error on 200 mil / 8.55 A), overpredicts the 27 mil coupons by 18.0% to 25.0% under plate-averaged radiation, and flips the 27 mil order at 25 um default plating.
Item 306 is 2.4x to 5.9x conservative across all four coupons. `docs/USER_GUIDE.md` and `docs/AUDIT_COVERAGE.md` state that via and neck-down heating are not validated and record the 4.75 A to 8.55 A comparison range. No solver code or route changed.

**25 December 2026.** Item 304 is `done 2026-12-25`. Forced-air cooling is **not validated** across 1, 2 and 4 m/s.
Five fixtures in `tests/fixtures/thermal_forced_air/` and `tests/test_thermal_forced_air.cpp` compare the laminar flat-plate model against wind-tunnel measurements from Eveloy (2003, DCU DORAS record `17432`, `CC BY-NC-ND 3.0`) in the [forced-air sweep](bench/sweeps/2026-12-25_item304-forced-air/README.md).
Errors stay within 15% of the measured rise on SEMI G42-88 at 1 and 2 m/s (`+0.22%`, `+6.43%`) and on SO-8 1s0p and 2s2p at 2 and 5 m/s (`-11.55%` to `-2.74%`), but exceed 15% at 4 m/s on all PQFP-160 boards (`+22.31%` to `+68.93%`) and at 2 m/s on the 233 mm Stage 1, Stage 2 and Stage 3 boards (`+16.29%` to `+24.41%`).
No wake model was added because single-part boards already exceed 15% and upstream unpowered parts in Stage 2 cooled the downstream part by 3.0 K and 4.0 K. The [user guide](docs/USER_GUIDE.md#forced-air-cooling-limits) states that forced-air results are not validated. No route or still-air thermal result changed.

**25 December 2026.** Item 317 is `in progress`. `.github/workflows/ci.yml` adds the optional `golden-aarch64` job on `ubuntu-24.04-arm`, and `AGENTS.md` names Linux aarch64 as the fourth golden-session platform.
A local cross-build (`aarch64-linux-gnu-g++` 13.3.0, `-O3`, warnings as errors, `-ffp-contract=off`) and `qemu-aarch64` 8.2.2 passed `kr_tests "[golden],[item220]"` with the same three golden hashes.
Five consecutive passing runs on `main` remain before this item is done.

**25 December 2026.** Item 283 is `in progress`. New benchmark records from `tools/bench.py` and `tools/bench_history.py record` now store each board's portable command, input file SHA-256 hashes (including canonical `.dsn`), KiCad version, `.ses` session SHA-256 hash, and per-net results while staying compatible with older records. `tools/bench_history.py repeat` (`tools/bench_repeat.py`) checks the KiCad version and every input hash, re-routes each board, and compares the `.ses` session byte by byte and the per-net results, naming every mismatched board. The non-required workflow `.github/workflows/repeat-record.yml` runs this check with KiCad 10.0.9 for `pc` and `krt-boards`. Item 283 stays `in progress` until fresh repeatable demo and KRT records are filed and `repeat-record.yml` passes on `main`.

**25 December 2026.** Item 282 is `done 2026-12-25`. `tools/hard_regions.py` and `tools/corpus.py` (`cut-region`, `check-hard-regions`, `report-hard-regions`) publish 36 deterministic hard routing regions in [bench/corpus/hard_regions](bench/corpus/hard_regions/README.md): 12 `two_layer_bus`, 12 `fine_pitch` and 12 `array_escape` from public boards with designer reference copper and full provenance in [regions.json](bench/corpus/hard_regions/regions.json).
In the [first record](bench/corpus/hard_regions/results.json) at `8df7a18c` with KiCad 10.0.9 (PC in use, functional/count verification only, no speed claims), HyperRoute routed 2,245 of 2,388 connections (**23 complete**, **13 partial**, **0 failed**, **0** new DRC violations, max `13.05 s`, all `< 60 s`).

**25 December 2026.** Item 287 is `in progress`. [docs/TUTORIAL.md](docs/TUTORIAL.md) adds the first-run tutorial with three self-contained KiCad 10 example projects under `examples/tutorial/` (simple board, two-layer bus with custom rules, and array escape with one open connection and `--explain-unrouted`). `tests/python/test_tutorial.py` runs in CTest and CI `kicad-roundtrip` to check the `.ses` hashes, open counts, `--explain-unrouted` text and live KiCad 10.0.9 DRC. The item stays `in progress` until a first-time user completes the walkthrough and any unclear steps are corrected.

**25 December 2026.** Wave 45 (Phase BD) adds six open items (409 to 414) from [primary-source research on BoardRepo](docs/research/boardrepo-2026-12-25/NOTES.md).
Item 409 adds a read-only local MCP server, bounded design queries and claim checks.
Item 410 compares hardware-to-firmware interfaces across revisions and assembly variants.
Item 411 adds a local browser Gerber and Excellon visual inspector with audit overlays.
Item 412 adds stable semantic review anchors and stale-decision checks across revisions.
Item 413 adds an interactive dimmed-overlay revision diff and local BOM and 3D cross-probing.
Item 414 adds user-supplied fabrication limit files, unchecked-limit reporting and saved-fill vs refilled zone DRC checks.
Lee already assigned the bottom-to-top 3D layer, trace, via and component fly-through video to the 3D viewer agent, so it is not duplicated here. No route or benchmark changed.

**25 December 2026.** Phase BC (Wave 44) adds nine open items (400 to 408) from Lee's 11-item audit and [notes on `ngspice-cuda` and Vulkan compute SPICE](docs/research/ngspice-cuda-2026-12-25/NOTES.md).
Items 400 to 402 cover schematic authoring, IPC-7351 footprints and STEP/GLB 3D packages.
Items 403 to 408 cover post-layout PEX, CPU SPICE, cross-GPU Vulkan compute SPICE with optional CUDA `cuDSS`, unified EMC analysis, AC PDN plane resonance and first-class xSignals.
No existing item (1 to 399) changed.

**25 December 2026.** Item 393 is `done 2026-12-25`. `tests/python/test_ci_python.py` checks CMake and workflow discovery for every Python test suite, requires `KR_REQUIRE_LIVE=1` on the six live KiCad suites, and runs the five previously unrun suites in `kicad-roundtrip`.

**25 December 2026.** Item 394 is `done 2026-12-25`. `tools/kicad_noswig.py` now matches KiCad 10.0.9 for plated pad copper layers, unplated layer separation, custom pad `gr_arc` strokes and net-assigned `gr_curve` shapes, recorded in [bench/sweeps/2026-12-25_item394-pad-layers-curves/README.md](bench/sweeps/2026-12-25_item394-pad-layers-curves/README.md).

**25 December 2026.** Item 318 is `done 2026-12-25`. `tools/fab_output_check.py` now keeps one identity for each unassigned (`N/C`) electrical pin in the IPC-D-356 netlist.
A physical copper group that joins two distinct unassigned pins fails with `unassigned_pin_short` and names both pins, their coordinates, the copper layers and the group.
Vias, unplated holes, duplicate observations at one position and repeated pad numbers on one non-truncated annotated component do not count as extra pins.
When IPC-D-356 cannot distinguish records on one group, the tool reports `unassigned_pin_ambiguous` and withholds a pass.
On the [29 boards with KiCad 10.0.9](bench/sweeps/2026-12-25_item318-29boards/README.md) (PC in use, no speed claims), 0 boards changed verdict, 0 unassigned pin shorts occurred, and `watchy` gained 4 `unassigned_pin_ambiguous` findings on `J2` that match KiCad DRC `0.0000 mm` `<no net>` pad clearance violations in the item 108 ledger. Default routing does not change.

**25 December 2026.** Item 272 is done. The [fabrication check](docs/USER_GUIDE.md#exported-board-outline)
reports the position of a fault in the Gerber profile. It checks the outer loop separately.
Each cutout must have its own match. New release packages keep the board edges for a second check within 1 um.

**25 December 2026.** Item 321 is `in progress`.
`compute_board_diff` in `tools/visual_report.py` now compares segments, arcs, vias, zone outlines, saved zone fills and pad nets by net in integer nanometres, and compares the remaining board records by kind without UUIDs.
The HTML report and JSON summary state what the tool compares and write `other board data differs` with the record kinds instead of a no-change banner when other board data differs.
`--board-facts` in `src/kicad_pcb.cpp` now adds sorted pad numbers and net names to each footprint line, and `README.md` lists its remaining limits.
All 18 review boards plus UUID-only and reversed-arc fixtures pass, and UUID-only replacement reports zero changes across all 29 benchmark boards.
Before and after wall-clock timing on `video.kicad_pcb` waits for an exclusive PC slot. No route changed.

**25 December 2026.** Item 384 stays `in progress` after five more faults are corrected.

- Item 384: both outline readers match KiCad 10.0.9's 10,000 nm join limit, report larger gaps with positions, and keep cutouts when the outer edge is open; both project readers read KiCad 6 net class member lists in file order; the exporter without SWIG keeps the wide end of a trapezoid pad, keeps other nets clear of the stroke of filled custom pad shapes without counting a circle stroke as contact, and gives each unnamed footprint with pads a unique DSN name while keeping the board references unchanged. Both native audits use the same trapezoid corners as KiCad.
- All 29 benchmark boards produce the same DSN files and the same routed sessions, routed counts and expansion counts as `cf91062e` with both readers (58 runs, PC in use, no speed claims). On the 11 public example boards, the errors from these five causes drop to 0. The keepouts of solder mask openings and small holes stay open.

**25 December 2026.** Item 390 uses the same copper-edge distance for a KiCad rule area
in pair routing, ordinary routing and verification. Both pair strategies passed all five
channel widths. The 29 default sessions are byte-identical with zero new KiCad errors.
See the [functional comparison](bench/sweeps/2026-12-25_item390-rule-areas/README.md).

**25 December 2026.** Item 374 is complete. All 29 default sessions matched `c1cbf41b` byte for byte. The [record](docs/PLAN.md#374-read-the-kicad-custom-rules-as-kicad-10-reads-them) covers all 18 differences. Six groups of synthetic boards passed the KiCad 10.0.9 reference checks. Routing stops on a check-layer comparison, an assertion, a zone connection or `fromTo()`. Check the rule report for partial support.

**25 December 2026.** Item 312 adds physical stackup delays to the pin audit and carries
`pin_constraints` through the plugin plan. The report identifies each layer model and gives one
warning when it uses the previous FR4 estimate. All four published delay comparisons are within 5%.

**25 December 2026.** Item 324 is `done 2026-12-25`. `--dc-cases`, `thermal_dc` and `vmin_signoff` now accept a terminal that has several fitted pads with one reference, pin number and net.
The solver joins those pads with an ideal zero-resistance link inside the part, solves each pad's current share, and applies the same rule to reference, return, sense and `v_min` terminals.
It refuses a terminal whose pads are on different nets (naming the nets) and leaves single-pad terminal output byte-identical.
On KiCad 10.0.9 demo boards (WSL2, PC in use, no speed claims): StickHub `J7-MP` (2 pads, 250 µm) completed in 10.721 s (`-0.123360 A` and `-0.876640 A`, sum `-1.000000 A`) and RoyalBlue54L `U5-41` (18 pads, 500 µm) completed in 47.375 s (all 18 pads carrying current, sum `-1.000000 A`). No route changed.

**25 December 2026.** [Item 303](bench/sweeps/2026-12-25_item303-still-air/README.md) remains in progress.
Six of 18 junctions exceed the 10% limit for error in the measured temperature rise.
The SO-8 1s0p result is 17.72 K low. The Stage 3 PQFP-160 result at M is 16.63 K high.
The solver has no new correction or refusal rule.

**25 December 2026.** Item 342 is `done 2026-12-25`. `PartThermalElectricalRecord` now stores `rated_voltage_v` and `dc_bias_capacitance` with source and qualification, and `--passive-ratings` (with `--part-data`, `--plan` `rail_voltages` / `passive_margins`, and `--passive-{cap,res,ind}-margin`) checks capacitor voltage ratios, resistor power ratios and inductor current ratios in `--audit-json` and `--report-html`. The default margin factor of 2.0 is stated as an assumption with no published source, any voltage from a net name carries an explicit note, unfitted parts report `not_fitted`, and missing data gives `unknown` with `unknown_count`. Verified on `usb_c` and two KiCad 10.0.9 demo boards (`StickHub` and `pic_programmer`, [record](bench/sweeps/2026-12-25_item342-passive-ratings/README.md)). Default routing does not change.

**25 December 2026.** Item 340 adds a [via stub report](docs/USER_GUIDE.md#check-the-unused-ends-of-a-via) to the native board audit.
It shows the ten longest ends and checks each end against the limits that the user supplies. Routing stays the same.
The [two hand checks](docs/PLAN.md#340-report-the-via-stub-from-the-actual-layer-heights) agreed. Of the 29 public boards, 18 gave a complete result, one gave a partial result and ten had no stackup.

**25 December 2026.** Item 266 checks track entry at small passive parts. The
[29-board record](bench/sweeps/2026-12-25_item266-passive-entry/README.md) gives 51 findings on the original boards
and 305 after routing, with 544 parts checked in each set. Eight boards with 402 of these parts
had no tracks or arcs before routing. The audit is advisory.

**25 December 2026.** Item 263 is in progress. The [versioned fabrication profiles](docs/USER_GUIDE.md#version-and-conditions-of-the-process)
list their sources and conditions. A selected profile that disagrees with the board gives an incomplete result unless another check fails.
The two-layer 2 oz profile is explicit. The HDI width and spacing, some OSH Park limits and price estimates remain unconfirmed.

**25 December 2026.** Item 269 is `done 2026-12-25`. The [density audit](docs/USER_GUIDE.md#review-copper-density-and-layer-symmetry)
shows copper maps and opposite layer differences. Use `--density-profile` for user limits.

**25 December 2026.** Item 268 adds a [panel profile](docs/USER_GUIDE.md#check-panel-clearance) to the C++ interface.
A score line reserves its full length. Tabs reserve only the specified locations.
The audit lists conflicts with the separation areas, rails, adjacent boards and panel fiducials.
An open outline and a closed mark on the same drawing use the bounds of both.
Without a profile, the panel checks are off.

**24 December 2026.** Item 388 is done. Opt-in IC datasheet layouts routed all 160 connections
on 12 synthetic boards from three real datasheets. KiCad 10.0.9 found only new reference-field
silkscreen warnings. The two modified public boards retained the control outputs. The [test record](bench/sweeps/2026-12-24_item388-datasheet-layout/README.md)
separates the synthetic circuits from the public board trials.

**25 December 2026.** Item 349 is done. The floorplan picture shows pin groups and the net count of each visible bus.
The report gives all groups at the input positions. Use `--no-floorplan-signals` to hide the layer.
The simple and dense synthetic boards match the hand labels. The dense picture shows 12 buses and counts eight hidden groups.

**25 December 2026.** Item 335 adds [four options for the gaps between regions](docs/USER_GUIDE.md#set-the-gap-between-regions).
The report gives the source, target and measured gap for each pair.
All [16 placement outputs](bench/sweeps/2026-12-25_item335-region-gaps/README.md) on eight public calibration boards kept the same bytes.
Only three pairs matched labels at both ends. The defaults stay. Nine measurements remain open on a board with duplicate references.

**25 December 2026.** Item 376 is done. The placer and the proximity audit now share the tests for supply and ground names, IC pads and capacitor terminals.
The [29-board comparison](bench/sweeps/2026-12-24_item376-decoupling-names/README.md) lists the pairs added and removed. Only the audit checks the 35 pairs with an unfitted IC or capacitor on the RP2350 board.

**25 December 2026.** Work on item 286 was in progress. The [offline job](.github/workflows/offline.yml)
checks the CPU engine, golden sessions and both KiCad plugins. It records the dependency
versions and licences. At that date, the job still had to pass on `main`.

**25 December 2026.** Item 288 adds [seven troubleshooting pages](docs/USER_GUIDE.md#troubleshooting).
Each code in the guide links to a page. The first table of findings in the HTML report links to the same advice offline.
The CLI gives links on standard error. The JSON fields do not change.

**25 December 2026.** The review of item 389 corrected the copper of custom pads and the dimensions of narrow tracks and small vias. The board fact tool now asks for a refill when it cannot establish a connection because the saved copper extends beyond its zone.

**24 December 2026.** Item 389 is `done 2026-12-24`. `tools/board_fact_verify.py` now has the layer order, arcs, pad shapes and zone fills of KiCad 10.0.9.
The open nets agree with KiCad on 117 of the 123 public boards that KiCad can load (94 before), and the [sweep](bench/sweeps/2026-12-24_item389-board-fact-layers/README.md) gives the reason for the other 6. On two boards, KiCad changes the net of some copper when it loads the file, so the facts are not the same after a save. The tool reports the net of the file, and this is accepted.

**25 December 2026.** Wave 43 adds three open items from a [review of 14 questions before ordering a board](docs/PCB_ORDER_REVIEW.md).
Item 397 checks access for programming and recovery. Item 398 shows which rules changed and which nets they affect.
Item 399 checks plated slot dimensions in the drill files. These checks are planned.

**24 December 2026.** Item 375 is `done 2026-12-24`. `tools/board_fact_verify.py` reads the net form of KiCad 10, `(net "GND")`. Before, a board in this form had no net on its pads, tracks and vias.
The 80 files without this form give the same result as before, and 51 files have new facts. Four other tools read a quoted name such as `"0"` or `"42"` incorrectly, and they are corrected.
The [sweep](bench/sweeps/2026-12-24_item375-kicad10-nets/README.md) has the boards. Item 389 is for the false open connections that the tool still gave.

**24 December 2026.** Item 383 is `done 2026-12-24`. The board audit now names each custom rule it cannot read.
The verdict is `incomplete` (exit 2) unless a check fails. A real violation still gives `drc-failed` (exit 3).
The violation count excludes reader errors. An audit that stopped at exit 3 only because of an unread rule now gives exit 2.
All 29 benchmark boards have the same audit reports, verdicts and default routes.

**24 December 2026.** Item 361 is `done 2026-12-24`. Escape lanes (`--escape-lanes`) leave no dangling track. On the 29 boards, KiCad 10.0.9 found 142 before the change and finds 0 now, with the same routed connections. The default sessions do not change. The [record](bench/sweeps/2026-12-24_item361-escape-dangling/README.md) has each board.

**24 December 2026.** Item 388 is new, and it is open: look up example circuits from IC datasheets and replicate the manufacturer's suggested layout in placement and routing.

**24 December 2026.** Items 384, 386 and 387 are in progress. Three faults are corrected:

- Item 384: the DSN export no longer closes a path that KiCad permits at a small hole or at a mask opening. The DSN files of nine KRT boards change, and the [record](bench/sweeps/2026-12-24_item384-permitted-keepouts/README.md) gives the reason. The sum of the routed connections of these boards decreases by 16 with SWIG and increases by 21 without SWIG. [krt-boards/0031](bench/history/krt-boards/0031_2026-12-24_item-384-permitted-keepouts-on-krt-boards_ec92aa9.json) has the full series: 3,924 of 4,688 connections (3,940 in 0030) and no new violation.
- Item 386: the pair tuner and the length matcher can enter a zone fill that KiCad fills again.
- Item 387: `--explain-unrouted` gives a local cause for 25 of the 30 open pads of the demo boards (15 before).

**24 December 2026.** Item 382 is `done 2026-12-24`. The HTML report, the JSON report and the review record now put the findings that can stop the circuit first, and `--finding-page` writes one SVG page about one finding.
Lee accepted the five rendered finding pages and keeping `copper_spacing_violation` in Group 2 (separate touching-copper code tracked as follow-up).

**24 December 2026.** Item 351 is `done 2026-12-23`. A job with `--pcb-in` gives a warning for each rule of the `.kicad_dru` file that it does not apply in full. The placement, routing and audit reports list each rule.
One table gives the stages that apply each of the 34 KiCad 10 rule types. Placement and the audit apply `courtyard_clearance`, and `physical_clearance` in part (item 332).
`--cross-format-report` uses the same table. It now accepts KiCad types such as `length` and `hole_size` with a warning, and refuses five names that KiCad does not have, such as `min_length`.
No route and no placement changed.

**24 December 2026.** Item 362 is `done 2026-12-24`. The second line of `--version` and
the JSON reports give the build commit. Tracked changes add `-dirty`. Source archives give
`unknown` unless the builder supplies the commit. See the [user guide](docs/USER_GUIDE.md#route-by-hand-command-line).

**24 December 2026.** Item 373 is `done 2026-12-24`. With `--fab-profile`, one finding for a limit that the supplier confirms gives the verdict `drc-failed`. Limits that the supplier does not confirm are only listed. The order of the file does not change a finding with two holes, the Gerber audit reports an isolated track that is too narrow, and the hole distances use the exact shape of pads and slots.
The review of the item found that a trapezoid pad was turned around. The shape now agrees with KiCad 10.0.9 in each audit that uses it. The width check for Gerber islands now measures the widest place of a pointed island.
On the [29 boards](bench/sweeps/2026-12-24_item373-fab-verdicts/README.md), 7 boards change to `drc-failed` with `--fab-profile`, and no verdict changes without it. Default routes stay byte-identical.

**24 December 2026.** Items 386 and 387 are `done 2026-12-24`, and item 384 is in progress.

- Item 386: on a large board, the pair router searches again on a fine grid in a window around the pads if the coarse grid gives no path. With the change to the pair tuner and the length matcher, the item is complete.
- Item 387: a direct route and each type of plan use one rule for `--skip-net` and give the same counts. A direct route now also counts the connections that kept copper makes on a skipped net, and its audit uses these counts. The open connections of a skipped net with a pour count in each job. With the local causes of `--explain-unrouted`, the item is complete.
- Item 384: each job that has the board file uses the true shape of a track arc. Other faults of the item stay open.

**24 December 2026.** Item 378 is `done 2026-12-24` (approved by Lee on the AMD Radeon RX 9070 XT pass).
In the [exclusive 3D viewer test](bench/sweeps/2026-12-24_item378-3d-frame-rate/README.md) (`rc=0`, KiCad 10.0.9, 1,920 by 1,080, High performance power plan on AC power), all four boards (`ecc83-pp`, `StickHub`, `pic_programmer` and `synthetic-1024`) met both limits: mean 58.23 to 58.93 fps (limit >= 30 fps), slowest 1% 27.73 to 29.85 fps (no limit) and release to 96 samples 1,630.9 to 1,708.6 ms (limit <= 3,000 ms).
The first exclusive run (07:19 UTC, `rc=3`) also met both limits on all four boards but returned not valid under the old 10% other-CPU rule because of routine Windows background load; Lee approved keeping passes at any load, and the passing run followed an 08:02 UTC slot timeout (`rc=2`).
Chrome did not switch to integrated Radeon under `--force-low-power-gpu` and D3D11, so integrated graphics was not tested.

**24 December 2026.** Item 354 is `done 2026-12-24`. With the index of the rule queries, a job with `--pcb-in` is 3.7 times faster on `tigard` and 2.1 times faster on `watchy`, with the same sessions.
The default route of five boards passes the limit of 3%. On `rp2350_fpga_eensy_prePlane`, a slowdown of approximately 1% is possible (1.010 [1.002 to 1.027]).
The first run gave no result for three blocks, and a second and last run passed for them. The [sweep](bench/sweeps/2026-12-24_item354-rule-query-speed/README.md) is a screen of 5 of the 29 boards in WSL2.

**24 December 2026.** Items 363 and 364, corrections after a code reading. The plan check of a native job compares the full length of each track, so it finds a gap. It also compares track widths, via sizes, drills and layer spans, and it finds copper without a net.
It refuses an arc that exceeds the board limit. `--time-limit-s` applies when the pair stage connects other pads. A note names each open skipped net, and each pour that a rule area without copper fill covers in part.

**23 December 2026.** Items 363 and 364 are done. A plan can name the pads of a pair in order, and the pair stage then connects all pads of the two nets.
A failed pair search names the obstacle, its place and the grid. A native job accepts tracks, arcs and vias in the input, and it accepts `--skip-net`. It does not change the input copper.

**24 December 2026.** Items 386 and 387 are new, and they are open: pairs on large boards, and the report of open connections. Item 384 has two more faults of the DSN export, the keepouts of mask openings and small holes and the track arcs.

**24 December 2026.** Item 148 is `done 2026-12-24`. [PR #327](https://github.com/lfarrand/hyperroute/pull/327) adds the peak memory, the main array sizes and the attempts per connection of each phase to the report and the benchmark history.
The records `pc/0037`, `krt-boards/0030`, `synthetic-tiled-video/0001` (4x) and `synthetic-tiled-video/0002` (16x) hold the fields (PC in use, no speed claims). All 29 boards have the same sessions as `main` at 1 and 4 threads.
The overhead limit of 0.1% applies to the total of the 29 boards (decision of the project owner, 23 December 2026). The [sweep](bench/sweeps/2026-12-23_item148-memory-retries/README.md) has the two tests in an exclusive slot:

- The first test failed. The total passed (0.0027%), but `qfn_underpad_coupling` lost more time than the calculation explained (0.524 ms against 0.168 ms). The cause is the memory query, which costs more at the first call and after real work.
- After this result, the cost model in `overhead.py` changed. The router and the limits did not change.
- The second test passed: 0.013% for the 29 boards, no loss without an explanation, and the same sessions and counts.

**24 December 2026.** Item 149 is `done 2026-12-24`, closed at its Kill gate as not kept (decision of the project owner). On the 29 boards, 0% of the endgame expansions are repeats without a change near them, and the limit is 20%.
In the second chance, only 1.27% are repeats that failed again. This is the upper limit of the gain there. [PR #383](https://github.com/lfarrand/hyperroute/pull/383) does not merge, and no route changed.

**23 December 2026.** [Item 41](bench/sweeps/2026-12-23_item41-via-access/README.md) adds local vias to the optional `--c10-pad-recovery` pass.
With the option, KiCad 10.0.9 counted 2,812 of 2,835 connections on the demos (2,805 without it) and 3,945 of 4,688 on the KRT boards (3,940), with no new DRC violation.
`--report` now names the closed pads and the nets in the way for each net that this pass cannot connect. 23 demo connections stay open, and the record gives the cause of each.
The option stays off by default. Default routing did not change, and item 41 stays in progress.

**24 December 2026.** Lee confirmed that the shadow flicker in item 378 is gone.
The viewer now gives KiCad a private copy of the board that HyperRoute writes from the records that it read, and it checks each model path in this copy. It also retries temporary folder removal on Windows.

**24 December 2026.** Items 383, 384 and 385 were added to the plan.
Items 384 and 385 have nine faults that the external benchmark runs of item 133 found in the board readers, the DSN export and the router.

**23 December 2026.** Items 355, 356 and 357 are done. The native reader loads a filled board with more than four million records, and its limit follows the size of the file.
A pair can cross the fill of a zone that KiCad can fill again. Fill the zones again before you check DRC.
A pair stage now keeps each good pair, also if a different pair fails, and the plan report names each failed pair and each violation. The default sessions of the 29 boards are byte-identical.

**23 December 2026.** Item 332 is `done 2026-12-23`. The placer and `--audit-board` obey the KiCad rules `courtyard_clearance` and `physical_clearance`. With a rule of 1 mm, KiCad 10.0.9 finds no gap error on `pic_programmer` (79 before) and `multichannel_mixer` (119 before).
`--place-gap-um` and `--place-grid-um` set the gap and the grid. The defaults stay at 250 µm, because each other value in the [series](bench/sweeps/2026-12-23_item332-gap-grid/README.md) loses connections on `interf_u`. The PC was in use, so the series makes no speed claims.

**23 December 2026.** Item 380 is done. The audit of a board file gives a warning when a step-down converter has no ceramic capacitor near its input pin. It puts an external diode in the loop and shows the loop on the board in the HTML report.
On the ESP32-PoE-ISO Rev. N1, it names U5, C27 and D5 and gives 10.8 mm. The 29 boards have no finding. Only one of these boards has a step-down stage with pin functions, thus the result does not show that the check has no wrong findings. No route or exit code changed.

**23 December 2026.** Item 133 is `done 2026-12-23`. Three external suites have a [complete run](bench/sweeps/2026-12-23_item133-external-suites/README.md) at pinned commits.
HyperRoute passes 3 of 8 Koppar boards, 14 of 235 `pcb-corpus` boards and 105 of 119 PCBWorld D3 boards under the rule of each suite. Under our rule the counts are 3, 23 and 109.
Most open connections on `pcb-corpus` are on pour nets (item 237). The runs also show faults of the DSN export that have no item. No route changed.

**23 December 2026.** Item 354 is in progress. A job with `--pcb-in` now examines only the obstacles near a query, and it resolves the rules only for an obstacle that the query can touch.
On `tigard`, the rule lookups go from 1,608,798,503 to 10,096, and the session does not change. The run under the PC timing protocol is open.

**23 December 2026.** Item 379 is `done 2026-12-23`. The board audit now reports an input pin without a connection. It finds pin 3 of U506 on Bus Pirate 5 REV10 and gives no such fault on the corrected REV10A.
On the 29 boards it gives 162 open inputs, all on one design that its author cut down ([record](bench/sweeps/2026-12-23_item379-open-pins/README.md)). Lee agreed that they are true open inputs.
The review record now also has the errors of KiCad's electrical rules check for open pins. No verdict, exit code or route changed.

**23 December 2026.** Item 353 corrects three input errors of the native board path (`--pcb-in`).
A paste aperture no longer closes the pad below it, and a clearance rule with `A.Net != B.Net` applies as in KiCad, also to a pad without a net. It does not apply to a track, via or graphic without a net (item 374).
The pair router obeys the KiCad drill minimum. The main router gives a warning if the via drill of a net class is smaller.
A `hole_to_hole` or `hole_clearance` rule that compares two nets still has no effect. The job now gives a warning for it.
The default sessions of the 29 boards are byte-identical to the base (`dd72f69`). With `--pcb-in`, sessions change on boards that have pads without copper.

**23 December 2026.** Item 328 is `done 2026-12-23`. The new option `--place-decoupling on` places each decoupling capacitor at one supply pin and reports the pin, the distance and the limit.
The option is off by default. On the [eight demo boards](bench/sweeps/2026-12-23_item328-decoupling-placement/README.md) it reduces most decoupling distances, but four boards lose connections in one or more trials.

**23 December 2026.** Item 377 gives all tools the same reader for the shapes of the board edge. Before, ten readers ignored the corner radius of a rectangle, the arcs of a polygon, a curve, or a full circle that is one arc.
On small test boards, KiCad 10.0.9 then reported copper and parts outside the board edge after placement, routing, length tuning and teardrops. It now reports none.
None of 134 public boards has these shapes. The two memory tester boards and two KiCad demos have board edge lines in a footprint. `placement_eval.py`, the length tuner, the pair router and the pair tuner now read them.
If a tool cannot read a shape, `--plan`, `--place`, `--reuse-layout`, `--match-lengths` and `--add-teardrops` print a warning.

**23 December 2026.** Item 381 is `done 2026-12-23`. The audit now reads a KiCad 7 board that has the word `unlocked` in the position of a text. No route changed.

**23 December 2026.** Item 378 is in progress. The local viewer shows the KiCad assembly and can save a PNG.
On the PC in use, the RX 9070 XT showed 57.5 frames per second on StickHub and 57.9 on pic_programmer at 1920 × 1080.
Both pictures reached 96 samples in 1.73 seconds. These results are preliminary.
Lee approved the look from the pictures. He found a shadow flicker when he turned the board.
The preview now uses a fixed soft shadow. The exclusive frame rate test and the test on integrated graphics remain open.

**23 December 2026.** Lee set a new bar to open item 207 again (decision 50 in the [plan](docs/PLAN.md)): the mean and the worst run of six tie orders, no new DRC violation, and no more search work than `main`. Items 214 and 215 and part 2 of item 211 stay closed.
Items 371 to 382 are new: the pad corners in the SWIG-free DSN, the lower bound of the search contract, four defects of the fabrication audit, the reader of the KiCad rules, the net names in the board fact tool, one list of supply names, the outline readers, a photo-like 3D scene in the local browser viewer, open input pins, the input capacitor of a converter, KiCad 7 text, and the order of the findings. No route changed.

**23 December 2026.** Item 329 is `done 2026-12-23`. The audit of a board file now compares track width, copper spacing, via ring and edge distance with the fabrication profile.
With `--fab-profile`, a finding gives the verdict `drc-failed`. On the [29 boards](bench/sweeps/2026-12-23_item329-fab-limits/README.md), 9 boards have findings. The change also removes six false ring findings on oval holes.

**23 December 2026.** Phase AU adds items 353 to 370 (waves 35 and 36) from work on Lee's first private board.
They correct the native board input, the cost of its rules in the search, and plans with pairs, planes and kept copper in one job. No route or benchmark changed.

**23 December 2026.** Item 326 is done. The KiCad readers now keep the cutouts of a zone, and the audits, the routing keepouts, the placement checks, the DSN export and the zone writer use them.
The audit of the routed `glasgow_revC` goes from 2,202 false violations to 0. The SWIG-free path connects 807 of its 879 connections (102 before), and the path with `pcbnew` connects 813.
The remaining difference comes from the round corners of pads in the SWIG-free DSN, not from the cutouts. Item 371 owns it.

**23 December 2026.** [PR #442](https://github.com/lfarrand/hyperroute/pull/442) explains the connections that `--search-contract straight` loses ([record](bench/sweeps/2026-12-23_item207-straight-loss/README.md)).
The loss of 11 is inside the variation of the tie order, but the budgets cause a true loss on two boards.
A path now has a charge by its length. With this charge, KiCad 10.0.9 counted 6,788 of 7,523 connections on the 29 boards, against 6,745 on `main`, with no new DRC violation.
The search expands 2.1 times the cells of `main`, and one large board loses 1 connection.
Item 207 stays `done 2026-12-23`. The default search does not change.

**23 December 2026.** Item 330 corrects the JLCPCB limits of the fabrication audit. The report now names the profile that the audit used.
On the 29 boards, the `jlcpcb_*` profiles rejected 245 vias and now reject none. The audit reports 27 more small rings on `complex_hierarchy`. No verdict changed, and default routing did not change.

**23 December 2026.** Item 346 is done. `--check-floorplan FILE` measures each rule of a floorplan file on a placed board, and `--place` reports the same check.
A hard rule that is not met now gives exit code 3. Before, a part rule away from an edge connector had no effect and gave no message. Placement and routing did not change.

**23 December 2026.** A review of [design guides and designer advice](docs/research/pcb-design-advice-2026-12-23/NOTES.md) adds items 329 to 351 (Phase AT, waves 33 and 34).
They cover fabrication limits, floorplan rules, placement at the pins, parallel runs and part ratings. Item 352 corrects a stop of `--place` on boards with a shared reference. No route or benchmark changed.

**23 December 2026.** Phase AS adds item 328 (place each decoupling capacitor at its supply pin) in wave 32. Item 47 infers this rule, but the placer does not read it.

**23 December 2026.** Item 203 has a routed test board with a real protection switch, the TI TPD6S300A ([folder](tests/fixtures/protection_switch/README.md)).
HyperRoute routed all 72 connections, and KiCad 10.0.9 found no unconnected items and two silkscreen warnings.
The check passes the correct assembly. It finds each of the two fitted bypass parts and an open CC1 line in the correct plug direction.
The board is synthetic, and nobody manufactured it. The check itself did not change.

**23 December 2026.** Item 207 is `done 2026-12-23`. [PR #430](https://github.com/lfarrand/hyperroute/pull/430) tests the search contract and closes it at its stop rule.
KiCad 10.0.9 counted 6,711 (`index`) and 6,734 (`straight`) of 7,523 connections on the [29 boards](bench/sweeps/2026-12-23_item207-search-contract/README.md), against 6,745 on `main`, with no new DRC violation.
The default search does not change. `--search-contract` stays as an option for tests.
Items 214 and 215 are `done 2026-12-23` for the same reason, because they need the contract. Part 2 of item 211 is closed. Part 1 stays open and can start.

**23 December 2026.** Item 210 is `done 2026-12-23`. [PR #437](https://github.com/lfarrand/hyperroute/pull/437) adds the Metal checks from Lee's MacBook Pro M5 Max.
The forced variant `metal-shared` gives the same `.ses` bytes as the CPU on all 29 benchmark boards, and `--report` gives the device, the driver, the flags and the variant.
The [record](bench/sweeps/2026-12-23_item210-metal-m5-max/README.md) makes no speed claim. Item 217 can now start. Default routing does not change.

**23 December 2026.** `gcc-werror (13)` and `gcc-werror (14)` are now required checks on `main`. There are ten required checks.

**22 December 2026.** [PR #324](https://github.com/lfarrand/hyperroute/pull/324) completes item 142.
The [ledger](docs/AUDIT_COVERAGE.md) gives a fault case, a clean control, the report formats and a limit for each audit function, report field and finding code.
A test compares it with the source and the user guide. A pull request that adds a finding code must also add its row.
The minimum width of a surface pad has no check, because no dated process limit is available. No audit rule and no route changed.

**23 December 2026.** Phase AR adds items 326 (read the cutouts of a KiCad zone) and 327 (use the KiCad default for via tenting in the SWIG-free path) in wave 31.

**22 December 2026.** Item 315 is `done 2026-12-22`. [PR #427](https://github.com/lfarrand/hyperroute/pull/427) limits the arc-to-chord error to 0.5 um.
Each clearance test of an arc adds the actual error or uses the exact arc. One million generated pairs give no case that passes with chords and fails with the exact arc.
The rework also fixes clipped-ring end-row scanning in `BoundaryEdgeIndex::unsigned_dist()` (`src/fab_profile_audit.cpp`).

**22 December 2026.** Item 223 is `done 2026-12-22`. [PR #429](https://github.com/lfarrand/hyperroute/pull/429) makes the SWIG-free DSN the same as KiCad's export on `multichannel_mixer` and `rp2350_fpga_eensy_prePlane`.
It adds the keepouts of round holes without a copper ring, the rule areas of footprints and KiCad's default net class values.
It also adds the outline width of copper polygons.
Each caller now makes its own `BoardReader`, so one test module cannot change the reader of the next.
On the 29 benchmark boards without SWIG, 6039 of 7523 connections routed before the merge of item 231 (5751 without this item), with 6 new violations (17 without it) (PC in use, functional check only, zero speed claims).
One difference stays: the SWIG-free reader ignores the cut-out of a board rule area, which blocks the outer layers of `glasgow_revC`.

**23 December 2026.** Item 246 is `done 2026-12-23`. [PR #424](https://github.com/lfarrand/hyperroute/pull/424) adds opt-in `--insulation-domains FILE`.
The file gives the voltage domains and one insulation record for each pair. The user supplies every value.
The audit gives pass, fail or unknown for clearance and creepage. A missing input, a conflict or copper that it cannot measure prevents a pass.
A path between two domains can go through all other copper, also the copper of a third domain.
The check does not calculate the surface path. Item 247 adds it. Default routing and reports do not change.

**22 December 2026.** Item 267 is `done 2026-12-22`. [PR #426](https://github.com/lfarrand/hyperroute/pull/426) keeps the IPC-4761 protection type of each via through import, routing and export.
The router reports each via whose type an output does not carry. The fabrication audit names the vias whose type the profile does not offer, and reports `via_protection_not_confirmed` for unconfirmed supplier lists (`oshpark_2l`, `oshpark_4l`).
With `--fab-profile`, the router puts no new via in a pad unless the profile and the via type permit it. Default routing does not change.

**22 December 2026.** Item 277 is `done 2026-12-22`. [PR #410](https://github.com/lfarrand/hyperroute/pull/410) adds `tools/review_record.py`. It writes one JSON file and one HTML page for a routed board: hashes, version, options, rules, the result for each net, the DRC difference and the findings of each audit. The reviewer's fields are empty, and only a person completes them. The tool made a record for each of the 29 boards. Two complete runs gave the same bytes, and each record agrees with the schema. KiCad counted 6,745 of 7,523 connections and 0 new DRC violations. The audits gave 29,159 findings. The [record of the 29 boards](bench/sweeps/2026-12-22_item277-review-record/README.md) gives the figures.

**22 December 2026.** Item 231 is `done 2026-12-22`. [PR #419](https://github.com/lfarrand/hyperroute/pull/419) corrects the four rejected large-board sessions. The exporters now send the pad holes and the pad mask openings that the copper clearance does not cover. The export cuts free track ends. KiCad 10.0.9 finds zero new DRC violations on all six large boards with the original project limits ([large-boards/0003](bench/history/large-boards/0003_2026-12-22_item-231-corrected-large-board-sessions_02dfa1a.json), PC in use, no speed claim). The routed counts of the 29 benchmark boards do not change (`pc/0036`, `krt-boards/0029`).

**22 December 2026.** Item 270 is `done 2026-12-22`. [PR #417](https://github.com/lfarrand/hyperroute/pull/417) adds a release package with a manifest to `tools/fab_output_check.py`. The manifest gives each file, its hash and its purpose, the board revision, the stackup, the assembly variant and the drill tools. If the selected formats drop a feature of the board, the tool lists it and writes no package; you can accept named losses. The check fails if the manifest is missing, or if a file is missing, changed or does not agree with the other files. The [user guide](docs/USER_GUIDE.md#write-and-check-a-release-package) gives the commands and codes. Routing does not change.

**22 December 2026.** Item 299 is `done 2026-12-22`. [PR #423](https://github.com/lfarrand/hyperroute/pull/423) adds two legaliser passes for boards with a curved outline or dense parts. They run only when a part has no position. In the [68 demo placements](bench/sweeps/2026-12-22_item299-legal-placement/README.md) (PC in use, no speed claims), `multichannel_mixer` is legal in all runs, and `StickHub` places all parts except one connector, which the report names. All 45 placements that were legal before keep their bytes.

**22 December 2026.** Item 221 is `done 2026-12-22`. [PR #412](https://github.com/lfarrand/hyperroute/pull/412) adds 73 rows to the [code reference](docs/USER_GUIDE.md#finding-and-refusal-codes), which now has 295 codes across the merged repository.
The new rows include the `referee.*`, `ses.*` and `vmin.*` codes, the hole-to-copper codes and the differential pair findings.
`tools/check_findings.py` now also reads `include` and gives the file of each code that has no row. The report text and default routing did not change.

**22 December 2026.** Item 281 is `done 2026-12-22`. [PR #422](https://github.com/lfarrand/hyperroute/pull/422) adds `tools/reduce_case.py`.
The tool reduces a failing board to a small case with generated names, while the same connection stays open for the same cause.
The test reduces a board of 500 nets with one walled pad to fewer than 20 nets and keeps the failure.
The [three demos](bench/sweeps/2026-12-22_item281-reduced-cases/README.md) go from 47, 156 and 95 nets to 9, 4 and 3.
The [user guide](docs/USER_GUIDE.md#make-a-small-case-for-a-defect-report) tells a user how to attach the case.

**22 December 2026.** Item 203 is `done 2026-12-22`. [PR #413](https://github.com/lfarrand/hyperroute/pull/413) adds the optional plan array `protection_checks`.
The board audit finds copper and part paths that stay closed after a series protection switch opens.
It checks the normal connection first. Missing part data gives `unassessed`.
No real board with a protection switch was checked. Default routes and reports do not change.

**22 December 2026.** Item 210 is `in progress` ([PR #411](https://github.com/lfarrand/hyperroute/pull/411)).
The router selects a GPU variant from the flags of the device, a class test and a short calibration. `--report` gives the device, the driver, the flags and the variant.
Emulated Metal and HIP modules give the same `.ses` file as the CPU for each forced variant and each failure.
On the RX 9070 XT, both HIP variants also give the same `.ses` file as the CPU on three boards. The checks on the Apple M5 Max remain. A standard build has no GPU code, and its default routing does not change.

**22 December 2026.** Item 227 is `done 2026-12-22`. [PR #409](https://github.com/lfarrand/hyperroute/pull/409) adds `tools/designer_replay.py`.
The tool finds the designer's path for each connection that the router leaves open, checks it with the exact verifier and gives it classes.
The [ledger](bench/sweeps/2026-12-22_item227-designer-copper/README.md) has all 778 connections (PC in use, zero speed claims).
564 have a designer path. 214 do not, because the layouts that we have for Haasoscope, RP2350 and `fb_t2q` are not complete or have other nets.
452 paths have a narrower track, a smaller via or a smaller clearance than the rules that the router received. 529 are off the grid.
Only 23 have a free angle or an arc, and 11 need a pour. No route changes.

**22 December 2026.** Item 222 is `done 2026-12-22`. [PR #407](https://github.com/lfarrand/hyperroute/pull/407) corrects the open count when KiCad cuts its list short at 499 entries.
The reader without SWIG then counts the copper of the board itself, including tracks and vias without a pad.
Each benchmark row names the method of its two counts in `score.count_method`.
The counts agree with KiCad 10.0.9 `pcbnew` on the 29 benchmark boards and the six large boards, without copper and as filed
(PC in use, functional check only, zero speed claims).

**22 December 2026.** Item 220 is `done 2026-12-22`. [PR #420](https://github.com/lfarrand/hyperroute/pull/420) adds the optional `gcc-werror` job.
It builds the library, the program, the tests and the fuzz harnesses with GCC 13 and GCC 14 at `-O3`, with each warning an error.
It then runs the golden sessions. The pull request corrects the last GCC 14 diagnostic, in `src/escape_lanes.cpp`.
The eight required checks do not change.

**22 December 2026.** Item 205 is `done 2026-12-22`. [PR #415](https://github.com/lfarrand/hyperroute/pull/415) adds opt-in `reserve_before_routing` to `decoupling_loops`.
If a bypass capacitor loop misses its limit, HyperRoute reserves the supply and return paths and routes the board again.
It keeps the ordinary route if the trial fails a check. On the first test board, the loop went from 15.00 mm to 10.50 mm after a refill in KiCad 10.0.9.
The [test record](bench/sweeps/2026-12-22_item205-bypass-reserve/README.md) gives the three test boards and the 29-board comparison.
Default routing does not change. A loop length does not give the impedance or the stability of a supply.

**22 December 2026.** Item 310 is `done 2026-12-22`. [PR #421](https://github.com/lfarrand/hyperroute/pull/421) adds `tools/netlist_check.py`, a second netlist check that uses KLayout and not the KiCad DRC.
On the [29 routed boards](bench/sweeps/2026-12-22_item310-netlist-check/README.md), KLayout and KiCad find the same 818 opens.
The 5 differences in the shorts have stated causes. The new `netlist-gate` workflow runs each week and is not a required check.

**22 December 2026.** Item 256 is `done 2026-12-22`. [PR #416](https://github.com/lfarrand/hyperroute/pull/416) adds a contract file for permitted swaps of pins, channels and differential pairs.
`--swap-contract` and `--swap-permutation` check a permutation and write a JSON record with its inverse. They do not change the board.
Routing and `--pin-swap` do not change. Items 257, 259, 260 and 261 can start.

**22 December 2026.** Item 306 is `done 2026-12-22`. [PR #418](https://github.com/lfarrand/hyperroute/pull/418) lists the current in each via barrel in the `--dc-cases` report and the audit report.
The report compares each current with an IPC-2152 limit from the drill size, the plating thickness and the permitted rise.
Finding `dc.via_barrel_current` gives the net, position and current of each via above its limit.
The tests use hand calculations for one via and for five vias with unequal currents. No coupon data supports the limit yet (item 254).
Routing does not change.

**23 December 2026.** Item 209 is `done 2026-12-23`. [PR #406](https://github.com/lfarrand/hyperroute/pull/406) adds `--record-wave`, `--wave-index` and `--replay-wave`.
A wave file has the frozen maps of one negotiation wave, its searches and the CPU results. A replay compares a kernel or the CPU with them bit for bit.
Four waves of `polarfire-som` and `lpddr4-test-board` (4,709 searches) replay on Linux with no difference.
Wave 1 of each board also replays on Windows and macOS with no difference ([run 51213414743](https://github.com/lfarrand/hyperroute/actions/runs/51213414743)).
Default routing does not change.

**20 December 2026.** [PR #325](https://github.com/lfarrand/hyperroute/pull/325) (item 144)
passed all 15 CI jobs in run
[50555563374](https://github.com/lfarrand/hyperroute/actions/runs/50555563374) on `1a01531b`.
All 120 pair checks across Linux, Windows, macOS and hash salts 1 and 2 agreed on all eight
small gate boards, all 139 stage boundaries, session SHA-256 and stable diagnostics.
The [evidence record](bench/sweeps/2026-12-20_item144-route-identity/README.md) lists every
board and hash for this pull request run.

**21 December 2026.** [PR #385](https://github.com/lfarrand/hyperroute/pull/385) completes item 139.
Only straight pad entry met the [29-board threshold](bench/sweeps/2026-12-21_item139-29boards/README.md).
It reduced non-straight entries by at least 10% on 27 boards. Jog removal qualified on 17 boards and via-pair removal on none.
The CLI runs straight pad entry only with `--route-tidy`. No board lost a connection or added a DRC violation.

**20 December 2026.** [PR #326](https://github.com/lfarrand/hyperroute/pull/326) advances item 146 (`in progress`, ready for merge to `main` to run all four checks there).
`.github/workflows/quality.yml` adds four optional jobs (CodeQL C++/Python SARIF artifacts, `clang-tidy-18` on changed C++ files, GCC `-D_GLIBCXX_ASSERTIONS` hardened tests, and weekly/manual mutation testing) without changing `.github/workflows/ci.yml`'s eight required checks.
`.clang-tidy` now excludes fetched `build/_deps/catch2-src/src/` headers, and `tests/mutation.py` checks 9 faults across `src/geometry.cpp`, `src/verify.cpp`, and the scalar, AVX2, and AVX-512 exact-copper kernels (`9/9` killed, `0` survivors, `0` untested paths, 3 surviving mutants turned into regression checks in `tests/test_geometry.cpp` and `tests/test_router.cpp`, and 1 equivalent ray-direction mutant documented in [bench/sweeps/2026-12-20_item146-quality-audit/README.md](bench/sweeps/2026-12-20_item146-quality-audit/README.md)).
In native WSL Ubuntu `ext4`, `clang-tidy-18` audited 24 C++ files (`0` errors, `0` core warnings, `9` documented benign warnings) and GCC `13.3.0` `-D_GLIBCXX_ASSERTIONS` passed `1,557,409` assertions across `243` Catch2 test cases.
Default routing did not change.

**22 December 2026.** Item 204 is `done 2026-12-22` ([PR #404](https://github.com/lfarrand/hyperroute/pull/404)). The named DC cases of `--dc-cases` accept optional input pin voltage checks for the startup, normal and shutdown states.
Each check compares the declared input range with a fixed maximum and an offset above the local supply, in integer microvolts.
Missing data gives `unassessed`, not a pass. The [user guide](docs/USER_GUIDE.md#input-pin-voltage-limits-in-each-power-state) gives the format.

**22 December 2026.**
Item 239 is `done 2026-12-22`. [PR #408](https://github.com/lfarrand/hyperroute/pull/408) adds exact integer tests for side, crossing and tangent contact, and one fixed order for candidate paths (`include/kr/exact_geometry.hpp`, `src/exact_geometry.cpp`).
They agree with a separate rational reference on one million generated cases, with the same bytes for 1 and 16 threads. No router code uses them yet and routes do not change. Item 244 can start.

**22 December 2026.** The [second kicad-pcb-workflow review](docs/research/kicad-pcb-workflow-2026-12-22/NOTES.md) adds items 324 and 325.
They cover DC terminals with several pads and old zone fills. Item 289 now compares with Freerouting 2.6.0.
No route or benchmark changed.

**22 December 2026.** The [pcb-diff-action review](docs/research/pcb-diff-action-2026-12-22/NOTES.md) adds items 321 to 323.
They cover board changes that our comparison does not show, divided tracks and pictures for a route change.
No route or benchmark changed.

**2026-12-22, item 219 ([PR #405](https://github.com/lfarrand/hyperroute/pull/405)).**
Item 219 is `done 2026-12-22`. `tools/plan_graph.py` writes the counts and the order of work on this page, and the order of work and the graph in the plan.
A pull request that completes an item changes its row, its status line and a dated note here. Then it runs the tool.
An open pull request that changed the old lists by hand has a conflict one more time. Take the text of `main` for these lists and run the tool.

**22 December 2026.** The [Copperweft source review](docs/research/copperweft-2026-12-22/NOTES.md) adds items 318 to 320.
They cover a copper bridge between two pins without a net, paths between grid rows and the identity of copper after a reload.
No route or benchmark changed.

**22 December 2026.** Item 131 is `done 2026-12-20`. [PR #360](https://github.com/lfarrand/hyperroute/pull/360) adds
opt-in `--bus-lane-orders` to try five deterministic lane orders per bus cluster within an
expansion limit and keep the best verified result. The option stays off by default, so
default sessions stay byte-identical. In the
[29-board KiCad 10.0.9 check](bench/sweeps/2026-12-20_item131-bus-lane-order/README.md)
(PC in use, zero speed claims), `--bus-lane-orders` gains 21 connections on the four
`fb_t2q` boards (`466` to `487` of `556`), 42 connections on KRT (`3,940` to `3,982` of
`4,688`), and 2 connections on demos (`2,805` to `2,807` of `2,835`), with zero losses and
no new DRC violations.

**22 December 2026.** Item 118 is `done 2026-12-20`. [PR #369](https://github.com/lfarrand/hyperroute/pull/369) adds opt-in `--widen-kept NET=UM`.
The pass widens kept and routed segments in place without moving endpoints or vias, checks exact clearance against foreign copper, pads, holes, keepouts, board edges and DRU rules behind `ImprovementGate`, and writes before/after width metrics and remaining thin runs with layer, coordinates and blocker to `--report`.
The 20-segment fixture widens 12 of 20 segments, reports all 8 blocked thin runs, matches `1t == 4t` across `.ses`, `.kicad_pcb` and `widen_kept` JSON, and passes `verify_routes()`, `copper_connected()` and KiCad 10.0.9 DRC with zero violations. Default routing does not change when `--widen-kept` is off.

**22 December 2026.** Item 111 is `done 2026-12-20`. [Item 111](https://github.com/lfarrand/hyperroute/pull/302) adds a Copperhead process adapter, completing Phase S (items 98 to 115).
Repeat live runs with the updated adapter checks on the synthetic `completion` board gave identical sessions
(14 of 14 connections, 467,192 expansions). Copperhead verified all six nets.
KiCad 10.0.9 found no violations or unconnected items.
The [test record](bench/sweeps/2026-12-19_item111-engine/README.md) includes the separate item 105 replay
and its warning about a VCC track.

**2026-12-22, after [#402](https://github.com/lfarrand/hyperroute/pull/402) (`a9b9c48d`), plan review and Phases AD to AN.**
After the review the plan had 317 items: 172 done, 25 in progress and 120 open.

The [plan review](docs/PLAN.md#2026-12-22-review-of-the-plan-and-the-next-100-items-phases-ad-to-an-items-218-to-317) compares the plan with `main` and with the open pull requests.
Sixteen items move from `open` to `in progress`, because each has an open pull request that waits for merge (seven others from the 22 December 2026 snapshot — items 109, 119, 128, 143, 181, 183 and 185 — plus #400 and #402 merged first).
Items 218 to 317 are new. They are in eleven phases, from the merge queue (AD) to inputs and verification (AN), in waves 17 to 27.
Lee settled decision 49 on 22 December 2026, accepting the studies of Phases AF and AH and items 279 and 280.
Five [research reports](docs/research/parallel-deep-research-2026-12-22/NOTES.md) support six of the phases. Their figures are not verified.

**2026-12-22, Phase AC ([PR #402](https://github.com/lfarrand/hyperroute/pull/402), after [#355](https://github.com/lfarrand/hyperroute/pull/355) `2c4926b5`).**
Lee settled four questions about GPU work on 22 December 2026 (decisions 44 to 47 of the plan).
The item 19 no-go is withdrawn. HyperRoute uses the best features of each GPU vendor.
The search contract test is approved. A GPU placement can be different on different devices.
[docs/GPU_VENDOR_FEATURES_RESEARCH.md](docs/GPU_VENDOR_FEATURES_RESEARCH.md) adds items 206 to 217 in Phase AC.
Item 202 has a new **Do** list and now also follows items 206 to 210.
The hosts for NVIDIA and Intel are not yet named.
Lee named his MacBook Pro M5 Max for the speed of Metal variants (decision 48).
The [first record from that Mac](bench/sweeps/2026-12-22_metal-price-m5-max/README.md) shows no gain from the item 19 price module on Metal.
The 29 benchmark boards take 271.862 s on the CPU and 272.175 s with Metal, with identical sessions.

**22 December 2026.**
Item 183 is `done 2026-12-20`. [Item 183](bench/sweeps/2026-12-20_item183-krt-pad-losses/README.md) ([PR #355](https://github.com/lfarrand/hyperroute/pull/355)) traced all 50 historical KRT pad-loss records from `#100`, `#104` and `#98` against item 127's physical-pad ledger (`krt-boards/0027`): 29 recovered, 19 stay open (17 distinct physical pads) and 2 are unmatchable from count-only archives. All local clearance, footprint copper and mask, and unique pad-membership rules remain in force, and `src/dsn_reader.cpp` now deduplicates repeated DSN pad tokens per physical pad while keeping distinct physical pads sharing a printed pin number separate.

**22 December 2026.**
Item 109 is `done 2026-12-19`. [PR #299](https://github.com/lfarrand/hyperroute/pull/299) adds the read-only `hyperroute --board-facts [--] FILE` command for Git text conversion.
Use [the Git setup](README.md#compare-kicad-boards-with-git) to compare revisions.

**22 December 2026.**
Item 181 is `done 2026-12-20`. [Item 181](bench/sweeps/2026-12-19_item181-tiled-yield/README.md) ([PR #343](https://github.com/lfarrand/hyperroute/pull/343)) tested the
sequential marginal-yield stop rule (`40,000,000` vs `0`) on synthetic tiled `video`
at 2×, 4×, 8× and 16× with KiCad 10.0.9 and a fixed `65,000,000` repair pool.
The rule fired on 2× (pass 18), 4× (pass 29) and 8× (pass 22), and did not fire on 16×
(peak `27,576,821.58` at pass 30).
Across all four sizes, the current rule saved `4,643,074,546` total expansions, routed
`59` more KiCad-verified connections (`42,204` vs `42,145`) and added `0` new DRC violations.
The evidence supports retaining the `40,000,000` threshold.
`tools/tail_pricing.py` now subtracts `coarse_expansions` to match `src/router_negotiate.cpp`
and disables `window_exp_per_cleared` when `max_exp_per_cleared <= 0`.
The study excludes all wall-clock timings because item 136 unit tests overlapped the 2× run.

**22 December 2026.**
Item 128 is `done 2026-12-20`. [Item 128](bench/sweeps/2026-12-20_item128-access-patterns/README.md) ([PR #348](https://github.com/lfarrand/hyperroute/pull/348))
closed at its first Kill gate against Item 127's 29-board ledger (`pc/0034` and `krt-boards/0027`,
778 open connections). Only 1 open connection is `grid-only` (`rp2350_fpga_eensy_prePlane`
SMD pad `RN1-2` on `/T8F49I2X/PIN.9`), below the 20-connection threshold (`0` `grid-only` on the
8 demos, `58` `walled`, `0` `neck-down`, `719` `other`). No router code or default session changed.
Re-open the technique on larger boards (such as Item 132's corpus with `<= 0.5 mm` fine-pitch
arrays) if the continuous-geometry audit counts at least 20 `grid-only` open connections or
measures neighbour-stub mutual blocking.

**22 December 2026.**
Item 143 is `done 2026-12-20`. [PR #322](https://github.com/lfarrand/hyperroute/pull/322) adds an independent exact-rational clearance test (`tests/clearance_reference.hpp` and `tests/test_clearance_oracle.cpp`) at the limit and 1 nm on each side across geometry and the scalar, AVX2 and AVX-512 exact-copper kernels with zero disagreements; production code and routing defaults did not change.

**22 December 2026.**
Item 119 is `done 2026-12-20`. [PR #308](https://github.com/lfarrand/hyperroute/pull/308) adds read-only `--query-point` and `--query-via-sites` DSN commands that report obstacle kinds, reasons, measured distances and clearance shortfalls in JSON on standard output without routing or writing files.

**22 December 2026.**
Item 185 is `done 2026-12-20` and completes Phase Y (items 184 to 191). [PR #357](https://github.com/lfarrand/hyperroute/pull/357) adds `mikehoyer/gpuroute` (`MIT`, deterministic CPU core by default and opt-in ROCm HIP backend) to `tools/other_routers.py`, `.github/workflows/benchmark.yml`, and `tools/benchmark_graph.py`, runs `run-gpuroute` and `gpuroute-stage` out of process with KiCad `10.0.9` shims and `--no-drc --no-fill` import, records backend and stage provenance on every external router row in `tools/kicad_roundtrip.py` and `tools/bench.py`, documents setup and caveats in [docs/OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md), and adds cross-platform unit tests in `tests/python/test_gpuroute_harness.py`.

**22 December 2026.**
The [USB-C hub review](docs/research/ai-pcb-layout-boards-2026-12-22/NOTES.md) adds three items to the plan.
Item 203 checks for paths around a protection switch. Item 204 checks input voltage limits in each power state.
Item 205 reserves the supply and return paths of a bypass capacitor before signal routing.
Items 1 to 202 keep their numbers, order and status.

**22 December 2026.**
Item 184 is `done 2026-12-20`. [PR #353](https://github.com/lfarrand/hyperroute/pull/353) adds `tools/ai_layout_bench.py`, offline unit tests in `tests/python/test_ai_layout_bench.py`, and replay commands for both `place-route-pour` and `route-only` tracks in [docs/OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md) without copying any unlicensed files.
The default router completed 15 of 29 boards. KiCad 10.0.9 counted 30 open
connections on the demos and 748 on the KRT boards, with no new DRC violations.

**21 December 2026.** [Item 41](bench/sweeps/2026-12-21_item41-c10-recovery/README.md) adds the optional `--c10-pad-recovery` pass.
It connected C13-1 and U1-28 on StickHub without a loss of previous connections.
KiCad 10.0.9 counted 28 open connections across the eight demos and no new DRC violations.
All eight sessions matched byte for byte at 1, 4 and 16 threads.
The default router still has 30 open connections. Item 41 stays in progress.

**20 December 2026.** [Item 41](bench/sweeps/2026-12-19_c10-demo-access/README.md) checked all 30 open demo connections and traced the saved copper diffs.
Targeted reroutes connected two more pads on StickHub (`+1V8` via a `22.1 um` X-grid phase shift) and three on video (`/graphic/HDREFOUT`, `/TVG3`, `/X_CLK`) without a loss on any net.
In the wider video trial, `/CSYNC-OUT` and `/DQ1` displaced `/PTWR`, while `/ADR4`, `/BE-2` and `/DQ5` (`U11-94`, `U24-26`) lost connections as `static` barriers with zero copper intrusion near their pads (`/DQ5` also closed `U10-97`).
KiCad 10.0.9 found no new DRC violations. The default router and the gate limits did not change.

**22 December 2026.** [PR #311](https://github.com/lfarrand/hyperroute/pull/311) completes item 122 (`done 2026-12-21`) and adds `--preroute` to check and lock manual copper and `--reroute-box` to limit copper removal to unlocked items strictly inside a box on one net.

**22 December 2026.** [PR #358](https://github.com/lfarrand/hyperroute/pull/358) completes item 187 (`done 2026-12-21`) and reports `.kicad_pro` net-class patterns, exact assignments and `.kicad_dru` rule selectors that match no board net.
The JSON and HTML reports identify possible net names, unused classes and shadowed patterns without changing the project.

**22 December 2026.** [PR #304](https://github.com/lfarrand/hyperroute/pull/304) completes item 116 (`done 2026-12-21`) and adds the [power pour audit](docs/USER_GUIDE.md#check-foreign-copper-in-a-power-pour) for foreign tracks, arcs and vias on each zone layer.
The [29-board record](bench/sweeps/2026-12-19_item116-pour-intrusion/README.md) distinguishes saved copper from the earlier outline check.

**22 December 2026.** [PR #292](https://github.com/lfarrand/hyperroute/pull/292) completes item 103 (`done 2026-12-21`) and adds [connector placement rules](docs/USER_GUIDE.md#place-connectors-at-the-board-edge).
Each placement round reports the edge, mating face angle and copper clearance. The placer keeps locked parts in position.

**22 December 2026.** [PR #291](https://github.com/lfarrand/hyperroute/pull/291) completes item 106 (`done 2026-12-21`) and adds post-route degradation tests that check how defects and repairs change audit results.
Removal of a misplaced capacitor keeps the strict failure. The router and audit code stay the same.

**22 December 2026.** [PR #310](https://github.com/lfarrand/hyperroute/pull/310) completes item 121 (`done 2026-12-21`) and adds `--without-parts` and `--without-dnp`.
The JSON report compares the full route with a route without the selected terminals.
The pads and keepouts stay on the board. Default routing stays the same.

**22 December 2026.** [PR #309](https://github.com/lfarrand/hyperroute/pull/309) completes item 120 (`done 2026-12-21`).
Retry improved 16 of 857 flagged paths on 6 boards, and the flag count fell from 857 to 856.
The [29-board check](bench/sweeps/2026-12-21_item120-29boards/README.md) found no lost connections and no new KiCad DRC violations.
All 29 default sessions matched main at `9077feb2` byte for byte.

**22 December 2026.** [PR #316](https://github.com/lfarrand/hyperroute/pull/316) completes item 134 (`done 2026-12-21`).
The [matrix](bench/sweeps/2026-12-21_item134-variant-matrix/README.md) covers six options on 29 development boards.
KiCad 10.0.9 found no new DRC violations in 174 valid results.
The default gave 6,745 connections. The best single option, `--portfolio 8`, gave 6,791.
The oracle gave 6,795, a gain of 50 over the default and 4 over the best single option.
Item 135 can start. The 17 held-out boards stay sealed.

**22 December 2026.** [PR #301](https://github.com/lfarrand/hyperroute/pull/301) completes item 113 (`done 2026-12-22`).
[The connectivity checks](docs/BENCHMARKS.md#item-113-connectivity-checks-19-december-2026)
verify 29 empty boards, eight complete designs and byte-identical offline replay.

**22 December 2026.** [PR #300](https://github.com/lfarrand/hyperroute/pull/300) completes item 110 (`done 2026-12-22`).
[The installation check](docs/USER_GUIDE.md#check-the-installation) reports local capabilities with `--doctor` or `--doctor=json`.

**Item 5, done 2026-12-21.** Lee settled decisions 1 and 15 on 21 December 2026.
The four private MPS projects stay outside HyperRoute on his PC. Commit only summary tables and benchmark records.
The [MPS results](docs/BENCHMARKS.md#item-5-private-mps-boards-21-december-2026) show 3,316/3,950 connections in `lee-boards/0001`.
KiCad 10.0.9 found zero new errors on all four boards and all three refill trials.
The synthetic series `synthetic-mps/0001` uses 1.0 and 3.0 mm widths and requests 2.0 and 8.0 mm clearances.
All 17 cases passed DRC. No eligible demo net had an 8 mm gap.

**21 December 2026.** [PR #345](https://github.com/lfarrand/hyperroute/pull/345) completes item 145 (`done 2026-12-21`).
The [native board checks](docs/ARCHITECTURE.md#native-board-readback-checks) cover pad and net identity,
via spans and mask faces, multilayer zones, thermal reliefs and version diagnostics.

**21 December 2026.** [PR #344](https://github.com/lfarrand/hyperroute/pull/344) completes item 136.
The [KiCad 11.0.0-rc1 matrix](bench/sweeps/2026-12-21_item136-kicad11-matrix/README.md) covers all 29 boards.
The two KiCad versions reported different error identities on seven inputs.
Neither version found new errors after the bounded session imports. Decision 42 keeps item 162 on hold.

**21 December 2026.** [PR #359](https://github.com/lfarrand/hyperroute/pull/359) completes item 197 (`done 2026-12-21`) and finishes Phase Z (items 192 to 198).
The audit checks pin-1 marks and connector polarity labels on both sides of the board.
The JSON and HTML reports give the pad name and schematic pin function for each polarity decision.
If the evidence conflicts or gives no polarity, the result is `unassessed`.
Default routing stays the same.

**21 December 2026.** [PR #371](https://github.com/lfarrand/hyperroute/pull/371) completes item 194.
The router connects each sense pin to a permitted tap pad.
The audit checks the first junction, the clearance from switch copper and the length of each local decoupling loop.

**21 December 2026.** [PR #365](https://github.com/lfarrand/hyperroute/pull/365) adds the differential channel audit (item 189).
The audit checks skew, via balance, polarity, ESD stubs, launch width and reference planes for each plug position.
Use `--inspect-channel` for JSON or `--audit-board` with a plan for JSON and HTML.
Default routing stays the same.

**21 December 2026.** [PR #363](https://github.com/lfarrand/hyperroute/pull/363) completes item 195.
The placer can put repeated channels in a row or a grid.
The `channel-array` command compares track length and via count for free, soft and hard placement.

**21 December 2026.** [PR #362](https://github.com/lfarrand/hyperroute/pull/362) completes item 193.
The router can route the return before the gate drive. The audit measures the area of each
loop and checks the distance to the return copper and the vias at both ends.

**21 December 2026.** [PR #315](https://github.com/lfarrand/hyperroute/pull/315) completes item 129 (`done 2026-12-20`) at its Kill gate.
`src/router_repair.cpp`, `src/cli.cpp`, `src/router.cpp`, `src/routing_plan.cpp`, and the shove unit tests (removed in item 233) add the opt-in transactional bounded shove pass (`--shove`, off by default).
The [29-board evaluation](bench/sweeps/2026-12-20_item129-bounded-shove/README.md) (`PC in use`, ordinary pages, KiCad `10.0.9`) routed `6,745/7,523` connections against `6,745/7,523` by default (`+0` net, `0` losses, `0/29` new DRC violations, `70` attempts, `0` verified recoveries, `70` rollbacks, `56,074` shove expansions, `29/29` byte-identical `.ses` files; `1t == 4t` verified on `interf_u` and `StickHub`).
Because `0 < 10`, bounded shove is recorded as not kept for default routing in section 5 of `docs/PLAN.md`, and default routing did not change.

**21 December 2026.** [PR #320](https://github.com/lfarrand/hyperroute/pull/320) completes item 138 (`done 2026-12-21`).
The [route quality report](docs/BENCHMARKS.md#route-quality) compares the router and the original copper by board and net class.
Item 139 can start.

**21 December 2026.** [PR #312](https://github.com/lfarrand/hyperroute/pull/312) completes item 112 (`done 2026-12-21`).
The [live survey](bench/sweeps/2026-12-21_item112-29boards/README.md) covers all 29 boards.
KiCad 10.0.9 found no new DRC violations. All session hashes and expansion counts matched the saved results.
On 16 boards, HyperRoute used a lower median track width on 471 of 1,093 comparable nets.
PC in use (functional/count verification only, zero wall-clock speed claims).

**21 December 2026.** [PR #376](https://github.com/lfarrand/hyperroute/pull/376) completes item 151 and Phase V.
The thermal solver adds up to three internal sheets per dielectric ply above 400 µm.
The [disc error](bench/sweeps/2026-12-20_item151-sublayers/README.md) decreased in magnitude from −14.601% to −2.338%.
On the four validation boards, the mean absolute error rose from 6.5280 K to 7.4920 K.

**21 December 2026.** [Item 132](docs/BENCHMARKS.md#public-large-boards-item-132) is `done 2026-12-21`.
The [first record](bench/history/large-boards/0001_2026-12-21_item-132-large-boards_4e43dc9.json) covers six Apache-2.0 designs.
KiCad 10.0.9 counted 8,368 of 14,444 connections with four new errors.
The [stricter run](bench/history/large-boards/0002_2026-12-21_item-132-stricter-copper-floors_e6fda26.json) had 7,995 connections and no new errors.
The PC was in use. The times give no speed comparison.

The series stays separate from the 29 boards and the sealed evaluation. Step W5 still needs Lee's boards.

**21 December 2026.** [PR #341](https://github.com/lfarrand/hyperroute/pull/341) completes item 156 (`done 2026-12-21`).
The [C++ example](docs/USER_GUIDE.md#compare-thermal-edits-in-c) shows how to request heat paths and compare via arrays, copper fill, copper weight and part loads.
The [four cases](bench/sweeps/2026-12-20_item156-verify/README.md) use the item 49 power fixture and KiCad 10.0.9 demos.
The temperatures are simulated. The edits leave the board and the default report unchanged.

**Item 169 (done 2026-12-20).** [PR #391](https://github.com/lfarrand/hyperroute/pull/391) adds opt-in rated heatsinks and explicit chassis contacts in `include/kr/thermal_contacts.hpp` and `src/thermal_contacts.cpp`, with additive hooks in `thermal_dc` and `thermal_placement`. Active contacts mask covered convection and radiation once, solve nonlinear `R_sa(Q)` curves, report per-contact heat flows, sink temperatures, residuals, assumptions and simulated rises with and without the sink, and give unconfirmed or gapped contacts zero cooling credit. Removing contacts restores the baseline bit-for-bit. Default routing did not change. All temperatures are simulation results.

**Item 200 (done 2026-12-21).** [PR #398](https://github.com/lfarrand/hyperroute/pull/398) adds a [read-only position check](docs/USER_GUIDE.md#check-pick-and-place-coordinates).
The check compares the KiCad CSV with the footprint anchors and the variant from item 199.
On StickHub, `--bottom-negate-x` changed 51 bottom X coordinates and kept all 86 references.

**Item 201 (done 2026-12-21).** [PR #397](https://github.com/lfarrand/hyperroute/pull/397) adds the [vertical tool check](docs/USER_GUIDE.md#check-vertical-tool-access).
The check uses the fitted list from item 199. It replays each proposed order on one board side.
A fixed obstruction, a cycle or incomplete geometry prevents an order.

**Item 199 (done 2026-12-21).** [PR #395](https://github.com/lfarrand/hyperroute/pull/395) adds a [read-only assembly check](docs/USER_GUIDE.md#check-an-assembly-variant).
The report gives the source of each override and separate decisions for fit, BOM and position output.
The check compares the list with a schematic BOM and reports missing evidence as `unassessed`.
Items 200 and 201 use this list.

**21 December 2026.** [PR #378](https://github.com/lfarrand/hyperroute/pull/378) completes item 155.
The [thermal comparison](bench/sweeps/2026-12-20_item155-thermal-validation/README.md) covers 18 probes on four boards in still air.
With the item 151 model, the mean signed error is +3.72 K. The mean absolute error is 7.49 K.
The largest absolute error occurs at U1 on the SO-8 1s0p board (-17.72 K).
The score excludes the calibration board and six JEDEC boards.

**21 December 2026.** [PR #331](https://github.com/lfarrand/hyperroute/pull/331) completes item 150 (`done 2026-12-21`).
The [thermal verification record](bench/sweeps/2026-12-19_item150-thermal/README.md) includes the plate, disc, FieldCraft trace and Windows resource measurements for `ecc83-pp`.
The plate peaks differ by less than 3%. The disc mean is 14.601% low on the finest grid.
The synthetic 0.1 A demo and the trace comparison give no hardware validation.

**21 December 2026.** [PR #392](https://github.com/lfarrand/hyperroute/pull/392) completes item 154 (`done 2026-12-20`), adding laminar flat-plate forced-air convection, streamwise air warming, and asymmetric forced-air placement scoring in `include/kr/thermal_airflow.hpp` and `src/thermal_airflow.cpp`.
Cell-averaged forced convection matches `Nu_L = 0.664 Re_L^(1/2) Pr^(1/3)` to `< 1e-10`; leaving-air enthalpy matches convected heat to `< 1e-5`; downstream equal parts run strictly hotter and reverse symmetrically under a `180 deg` flow flip; zero air speed reproduces item 153 bit for bit; and forced-air placement of a clean-room 4-layer fan-cooled fixture (`2.0 m/s`) reduces peak simulated temperature from `106.29 C` (still-air placement) to `94.28 C` (`-12.01 K`) while keeping `U_CTRL` at `52.67 C` (below its `55 C` derating margin).

**21 December 2026.** [PR #339](https://github.com/lfarrand/hyperroute/pull/339) completes item 153 (`done 2026-12-20`).
The optional [natural convection and radiation model](docs/ARCHITECTURE.md#heat-loss-from-the-two-outer-faces)
passes the plate, boundary, convergence, bit-identity and refusal-report checks, and unblocks items 154, 155 and 169.
The [comparison notes](bench/sweeps/2026-12-20_item153-mixer-control/README.md)
record fixed-vs-variable differences on the mixer control, routed `pic_programmer` demo
and item 49 power fixture. The fixed 10 W/(m²·K) default remains unchanged until
item 155 validation and Lee's decision.

**21 December 2026.** [PR #337](https://github.com/lfarrand/hyperroute/pull/337) completes item 152 (`done 2026-12-20`).
The [package model](docs/ARCHITECTURE.md#package-heat-flow) uses θJB and θJC.
The placer keeps the layers and shapes of individual pads across placement rounds.

**21 December 2026.** [PR #332](https://github.com/lfarrand/hyperroute/pull/332) completes item 160 (`done 2026-12-21`).
The CLI gives one line for an unknown option, routing plan key, floorplan key or DC case field.
It suggests a name only if one valid name differs by one edit.
The JSON error report keeps the Item 104 format.

**21 December 2026.** [PR #335](https://github.com/lfarrand/hyperroute/pull/335) completes item 161 (`done 2026-12-21`).
CTest and CI [check tracked text](tools/check_local_paths.py) for user home paths.
The check skips the third-party corpus. Each other exception needs a reason and a SHA-256 digest of the applicable lines.

**21 December 2026.** [PR #340](https://github.com/lfarrand/hyperroute/pull/340) completes item 180 (`done 2026-12-20`) and removes `i180`.
`src/corridor_profile.hpp` limits the fixed-order corridor dependency cache to 1 MiB (`1,048,576` bytes; one bit per pair up to `4,096` positive-work searches) and recomputes exact overlaps above that size with linear `O(P)` count arrays.
Live synthetic tiled `video` checks (`1×` to `16×`, `PC in use`, ordinary pages, zero speed claims; [evidence](bench/sweeps/2026-12-20_item180-tiled-memory/README.md)) confirm the `<= 1 MiB` cache bound (`0` B exact recompute on `4×`–`16×`, `23,434` corridor records and `32,827` phase searches at `16×`, peak RSS `8,434.57` MiB), `100%` byte-identical `.ses` outputs, `100%` `llvm-cov-18` changed-line coverage, dual-compiler zero-warning builds, and passing KiCad `10.0.9` small-demo regression (`8/8`, `0` new DRC) and determinism gates. Default routing did not change.

**21 December 2026.** The [Placemate study](docs/research/placemate-2026-12-21/NOTES.md) adds **Phase AA, items 199–201** to the [plan](docs/PLAN.md).
Placemate guides manual assembly. [OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md) gives the product details.
The proposed checks cover the parts for each variant, pick-and-place coordinates and access for a vertical tool.
Item 197 gets a note on polarity evidence. Default routing stays the same.

**20 December 2026.** [PR #364](https://github.com/lfarrand/hyperroute/pull/364) completes item 188 (`done 2026-12-20`), unblocking item 194.
HyperRoute adds per-pin loaded power-rail `V_min` sign-off (`V_pin = V_source_min - dV_supply - dV_return`), optional return-net voltage drop, configurable plated-via wall thickness, split-pour series-neck detection, parallel stitching-via cluster ampacity, and high-impedance sense-branch separation with `max_sense_mohm` Kelvin checks in `include/kr/vmin_signoff.hpp` and `src/vmin_signoff.cpp`.
`--dc-cases` accepts optional `--part-data` for cached `v_in_min_v` fallback, emits JSON and HTML reports with Decision 39 labels and solver assumptions, and produces byte-identical output at `1t` and `4t`.

**20 December 2026.** [PR #342](https://github.com/lfarrand/hyperroute/pull/342) completes item 176 (`done 2026-12-20`) and removes `i176 --> i177`, so item 177 waits only for item 5.
`tools/part_data_fetch.py --offline --datasheet-dir` parses structured multi-domain electrical and thermal rating tables from local PDFs (`I_max`, `V_in`, `V_ds`/`V_rrm`, `V_out`, `R_ds_on` max, `P_max`, `V_f`, `I_sat`, `I_rms`, `DCR`, `R_theta_ja`/`jc`/`jb`, `T_j`/`T_a`/`T_c`, and nominal passives) and rejects typical values in maximum fields.
The automated 50-field audit ([bench/part-data/2026-12-20_datasheet-audit/README.md](bench/part-data/2026-12-20_datasheet-audit/README.md)) matched 50 of 50 ratings (`0` mismatches, `0` typical-as-max violations, `0` provider calls, byte-identical offline replay) across 15 parts and 8 part types on the 29 boards, alongside the 29-board public census ([bench/part-data/2026-12-19/README.md](bench/part-data/2026-12-19/README.md)), `kr::placement_part_thermal_specs`, and all five negative and edge tests in C++ and Python.
Default routing did not change.

**20 December 2026.** [PR #328](https://github.com/lfarrand/hyperroute/pull/328) completes [item 157](docs/USER_GUIDE.md#read-local-data-sheets) (`done 2026-12-20`).
`tools/part_data_fetch.py` adds an offline local PDF data-sheet folder source (`--datasheet-dir`) with optional `pypdf` (`>= 5`), disabling both online providers.
It matches package and pin count, stores file, page, header, and row citations, and reports conflicts without changing cached records.
The synthetic 50-value audit matched 50 of 50 with zero typical-as-max violations, and the [manufacturer PDF repeat](bench/part-data/item-157-tables/README.md) matched 22 of 22 verified ratings with original file names and 18 of 22 with MPN names (`0` wrong, `0` typical-as-max).

**20 December 2026.** [PR #379](https://github.com/lfarrand/hyperroute/pull/379) completes item 130 (`done 2026-12-20`) and removes `i82 --> i130`.
`include/kr/unrouted_explain.hpp` and `src/unrouted_explain.cpp` add scoped bounded-window minimal UNSAT-core explanations, explicit no-core reason codes, and strict wording verification across `--report`, `--explain-unrouted`, and `--conflict-repair` without changing routed copper.
In the 29-board KiCad `10.0.9` audit (`PC in use`, ordinary pages; [bench/sweeps/2026-12-20_item130-29boards/README.md](bench/sweeps/2026-12-20_item130-29boards/README.md)), all 29 `.ses` files and routing expansion counts match the default baselines with `0` new DRC violations, all `778/778` open connections (`30` demos, `748` KRT) have a `scoped_core` (`460` minimal UNSAT cores, `261` obstacle-only bare-board proofs, `57` stated no-core reasons, `0` missing), and `2,925` C++ wording checks pass with `0` violations.
Default routing did not change.

**20 December 2026.** [PR #381](https://github.com/lfarrand/hyperroute/pull/381) completes item 192 (`done 2026-12-20`).
`include/kr/power_stage_pours.hpp` and `src/power_stage_pours.cpp` add declarative `zone_families` in `RoutingPlan`, opt-in `--power-stage-pours` switching-stage synthesis (`SW` priority 4 with `max_load_vias = 0`, `VIN` and `VOUT` priority 3, multilayer `GND` priority 0), deterministic IPC-2152 multi-via parallel output transfer clusters at `L1`, and post-refill surviving-neck verification with rollback in `audit_board` (`8` new `power_stage.*` codes in `docs/USER_GUIDE.md`).
Live KiCad 10.0.9 refill and DRC on the 4-layer buck fixture pass with `0` violations and `0` unconnected items (`0` vias on `/SW`, `5` transfer vias at `L1-2`, `1t == 4t` exact, `[golden]` unchanged).
Default routing did not change.

**20 December 2026.** [PR #390](https://github.com/lfarrand/hyperroute/pull/390) completes item 126 (`done 2026-12-20`).
`include/kr/board_workflow_checks.hpp` and `src/board_workflow_checks.cpp` (originally `workflow_parity`) add all 19 item 126 board workflow checks and thermal/DC via-plating additions, with additive hooks in `thermal_dc`, `dru_rules`, `power_planes`, `router_grid`, `pour_cost`, `preflight`, `cli`, `board_audit`, `audit_report`, `placer`, and `tools/compare_routes.py`.
Checks confirm `0` warnings under `clang++-18` and `g++`, `95.94%` C++ and `94.06%` Python changed-line coverage, unchanged `[golden]` hashes, `1t == 4t` determinism, and `29/29` read-only corpus audits with `0` new KiCad 10.0.9 DRC violations. Default routing did not change.

**20 December 2026.** [PR #305](https://github.com/lfarrand/hyperroute/pull/305) completes item 108 (`done 2026-12-20`) and removes `i108 --> i126`.
`include/kr/router.hpp`, `src/obstacles.cpp`, `src/verify.cpp`, `src/cli.cpp`, `tools/kicad_roundtrip.py` and `tools/bench_history.py` record measured copper clearances, compare final verifier findings with new KiCad `10.0.9` DRC clearance errors, keep missing distances as `null`, and display per-board disagreement tables in `docs/BENCHMARK_HISTORY.md` (`unavailable` for historical runs without a comparison).
Across all 29 benchmark boards ([29-board ledger](bench/sweeps/2026-12-20_item108-29boards/README.md), KiCad `10.0.9`, ordinary pages, `in use`, no speed claims), 29 of 29 boards match `pc/0034` and `krt-boards/0027` in exact expansion counts with `0` new DRC violations, `0` verifier violations, `0` clearance disagreements, `0` unresolved groups and `DRC at limit: no`.
Live KiCad `10.0.9` fixtures confirm the `5.106 um` round-rectangle corner-arc disagreement (`144.894 um` vs `150.0 um`), the copper `(arc ...)` DSN-chord `kicad_only` disagreement (`null` vs `150.0 um`), and the synthetic `5 um` arc ledger entry. Default routing did not change.

**20 December 2026.** [PR #377](https://github.com/lfarrand/hyperroute/pull/377) completes item 196 (`done 2026-12-20`).
`include/kr/commutation_loop.hpp` and `src/commutation_loop.cpp` add the read-only two-stage switching commutation-loop geometry and closed-form partial-inductance audit (`--commutation-loops FILE`) to `--audit-json` and `--report-html`, with hooks in `src/region_infer.cpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, and `src/cli.cpp`.
Stage 1 traces closed AC copper paths across tracks, refilled pours, vias, and the nearest continuous return plane, linking return-plane slot crossings to item 191. Stage 2 keeps `L_pcb_nh` separate from `L_pkg_nh`, marks every electromagnetic value as an unvalidated closed-form estimate under decision 39, and refuses overshoot sign-off (`unassessed_missing_edge_rate_or_pkg_inductance`) when edge rate or package inductance is absent. Default routing did not change.

**20 December 2026.** [PR #361](https://github.com/lfarrand/hyperroute/pull/361) completes item 191 (`done 2026-12-20`).
`include/kr/antipad_sliver_audit.hpp` and `src/antipad_sliver_audit.cpp` add the read-only post-refill via-antipad plane-slot audit (`merged_plane_antipad_slot`) and same-net etching-sliver audit (`same_net_etch_sliver`) to `--audit-json` and `--report-html`, with hooks in `include/kr/board_audit.hpp`, `src/board_audit.cpp`, and `src/audit_report.cpp`.
The [29-board read-only scan](bench/sweeps/2026-12-20_item191-antipad-sliver/README.md) found `279` merged antipad slots and `45` same-net etching slivers across the 8 KiCad `10.0.9` demos and 21 KRT boards, with identical `1t` and `4t` output. Default routing did not change.

**20 December 2026.** [PR #372](https://github.com/lfarrand/hyperroute/pull/372) completes item 124 (`done 2026-12-20`).
`include/kr/assembly_placement_audit.hpp` and `src/assembly_placement_audit.cpp` add the read-only assembly heat and screw-access placement audit (`solder-heat-near`, `hole-covered`, and `hole-head-clear`), with hooks in `src/placement_io.cpp`, `include/kr/board_audit.hpp`, `src/board_audit.cpp`, `src/audit_report.cpp`, and `src/cli.cpp` (`--solder-heat-near-mm`, `--hole-head-clear-mm`).
Every `hole-covered` finding is an assembly-sequence note (`severity = note`, `refusal = false`), never a refusal.
Across the [29-board read-only scan](bench/sweeps/2026-12-20_item124-assembly-audit/README.md) under KiCad `10.0.9`, the audit reported `149` `solder-heat-near`, `2` `hole-covered` notes, and `32` `hole-head-clear` findings (`183` total) with `29/29` input `.kicad_pcb` SHA-256 digests unchanged. Default routing did not change.

**20 December 2026.** [PR #294](https://github.com/lfarrand/hyperroute/pull/294) completes item 102 (`done 2026-12-20`), unblocking items 124 and 196.
`src/board_audit.cpp` and `src/audit_report.cpp` add the read-only C++ placement-intent audit (`BoardAuditOptions::placement_intent`) with measured and permitted values (or explicit skips) for hot-loop area, chain order and detour, crystal and radio outer-edge distance, and foreign-block hull intrusion.
`src/region_infer.cpp` adds DNP exclusion on switch-node topology, channelized bootstrap tokens (`BOOT_23`, `CH_BOOT`, `BST_A`) and Kelvin `PHASE` returns, fitted two-hop series bootstrap resistors (`<= 100 ohm`), general `Vsw_*` and unnamed-IC inductor-to-power-rail/bulk-cap switch inference, and IC-to-IC `PHASE` logic control separation.
Verified in WSL Ubuntu `ext4` with KiCad `10.0.9`: item 47 verification holds `13/13` parts, `7/7` regions, and `11/11` nets (`3/3` converter switches), item 47 calibration rises to `17/19` parts and `56/56` nets, all 29 boards reach `10/10` converter switches and `22/22` negative bootstrap controls (`0` false positives), 20 synthetic controls give `9/9` reachable matches (`0` false positives), and 6 Antmicro boards match `22/22` fitted bootstrap circuits (`0` on DNP `C191`). See [bench/sweeps/2026-12-20_item102-closeout/README.md](bench/sweeps/2026-12-20_item102-closeout/README.md). Default routing did not change.

**20 December 2026.** [PR #374](https://github.com/lfarrand/hyperroute/pull/374) completes item 178 (`done 2026-12-20`).
It adds `--place-only`, `--place-weights uniform|inferred`, and `--place-seed N` to `hyperroute`, adds `tools/demo_placement_score.py`, and files the [eight-demo placement ledger](bench/sweeps/2026-12-20_item178-demo-placement/README.md) with separate prepared-input and withheld-reference SHA-256 digests.
All 8 KiCad 10.0.9 demos were placed with designer coordinates withheld and routed under identical rules (51 placed candidates plus 8 controls, PC in use, no wall-clock speed claims). Checks verified 51/51 zero fixed-part drift, 48/51 zero movable courtyard overlap, 42/51 fully legal placements, and 47/51 zero new KiCad 10.0.9 DRC. On `multichannel_mixer` (`native_missing`, 19 off-board parts), uniform routed 175/200 and inferred routed 172/200 (0 new DRC; control 143/160 with 40 off-board connections excluded; bar 195/200 missed). In `synthetic_missing`, uniform passed 5/8 and inferred passed 4/8 Item 46 bars (8/8 uniform and 8/8 inferred with 0 new DRC). In full placement (`all`), uniform had 7/8 legal (7/8 at 0 new DRC) and inferred had 6/8 legal (7/8 at 0 new DRC). Item 47 uniform vs inferred checks passed on 4/17 trials. Pooled Spearman correlation across all 34 candidates was +0.8652 (smooth vs track), +0.8198 (smooth vs routed), and +0.8539 (HPWL vs track).
Default routing did not change.

**20 December 2026.** [PR #307](https://github.com/lfarrand/hyperroute/pull/307) completes item 175 (`done 2026-12-20`) and removes `i175 --> i178` (unblocking item 178).
It adds the read-only `--floorplan-svg` preview (`src/floorplan_svg.cpp`, `include/kr/place_route_loop.hpp`, `src/place_route_loop.cpp`, `src/cli.cpp`) with fences, front/back hatching, mounting holes, DNP dashes and a domain legend, plus frozen independent labels (`bench/region_labels/labels.json`, `buildbotics.json`, `motor_hbridge.json`, `empty.kicad_pcb`) with SHA-256 verification (`tests/python/test_region_agreement.py`), per-board disagreements and root causes (`bench/region_labels/results.md`, `bench/region_labels/README.md`).
On the untuned verification split, part agreement is `49/66` (`74.2%`, below the proposed `90%` bar of item 47); no classifier or threshold was trained on verification, and items 96 and 102 keep verification held out.
Default routing did not change.

**20 December 2026.** [PR #389](https://github.com/lfarrand/hyperroute/pull/389) completes item 182 (`done 2026-12-20`).
`tools/qualify_optional_modes.py` qualifies partial vias, native `.kicad_dru`/project rules, bus corridors, layer guides, QFN escape, permitted swaps, post-route audit repairs, and saved `--plan` replay across all 29 boards under KiCad 10.0.9 without SWIG (`pcbnew`), recording full applicability, verdicts, connectivity, vias, expansions, DRC, and Item 173 strict versus escalated separation in [bench/sweeps/2026-12-20_item182-optional-modes/README.md](bench/sweeps/2026-12-20_item182-optional-modes/README.md). Zero optional modes are promoted to default. `tests/test_optional_modes_182.cpp` (100% changed-line C++ coverage) and `tests/python/test_qualify_optional_modes.py` (96.22% Python line coverage) verify negative checks, ECO membership, `1t == 4t` equality, disabled-mode byte identity, and rollback. Default routing did not change.

**20 December 2026.** [PR #380](https://github.com/lfarrand/hyperroute/pull/380) completes item 115 (`done 2026-12-20`) and removes `i115 --> i126`.
`include/kr/layout_checks.hpp` and `src/layout_checks.cpp` (originally `copperhead_parity`) add the 10 grouped item 115 layout checks with opt-in and additive hooks in `part_data`, `placer`, `region_infer`, `tools/placement_eval.py`, `router_grid`, `router`, `board_audit`, `audit_report`, `routing_plan`, and `cli` (`--auto-stitch`, `--power-width-fallback`, and unified `--fab-profile`; `131` finding codes verified by `tools/check_findings.py` and `153` CLI options verified by `tools/check_options.py`).
Catch2 suites (`[layout_checks]`, `[fab_profile_audit]`, `[cli]`, `[golden]` unchanged, touched modules), `clang++-18` and `g++` zero-warning builds, `97.29%` C++ and `98.04%` Python changed-line coverage, and live KiCad 10.0.9 DRC and `1t == 4t` determinism checks passed.
Default routing did not change.

**20 December 2026.** [PR #370](https://github.com/lfarrand/hyperroute/pull/370) completes item 93 (`done 2026-12-20`), unblocking item 115 and leaving only item 17 before item 192.
HyperRoute adds geodesic multi-component split planes with castellated edge-pin snapping and bridge-channel records, bounded outer-layer starved-thermal local clearance relaxation before solid fallback, per-branch and per-layer width stepping, automatic parallel via-stitching escalation in the place-route loop, opt-in IPC-2152 adjacent-plane thermal coupling via `KiCadStackup::dielectrics_between`, and exact segment-to-pour intersection in `--drop-dangling`.
Catch2 suites (`[golden]` unchanged), `clang++-18` and `g++` zero-warning builds, `92.26%` `llvm-cov-18` changed-line C++ coverage, and live KiCad 10.0.9 DRC checks on `ESP32-C3-DevKit-Lipo` (`both_gnd_share` `137/140 -> 139/140`, `relax=1`, `0` new DRC, `1t == 4t` exact) and `pico-ice` (`287/313`, `5` filled zones, `0` new DRC, four threads only) passed. Only the restricted run at `266/313` compared one and four threads.
Default routing did not change.

**20 December 2026.** [PR #373](https://github.com/lfarrand/hyperroute/pull/373) completes item 190 (`done 2026-12-20`).
`include/kr/fab_profile_audit.hpp` and `src/fab_profile_audit.cpp` add width-eroded physical Gerber connectivity (`fragile_sliver_connection` with exact bottleneck coordinates and zero net-label repair), dated PTH, via and NPTH hole-class clearance rules (`2026-standard-multilayer` and `2026-standard-2layer`), and separate process-option surcharge flags (`small_via_surcharge`, `filled_capped_via_required`, `is_live_price_quote: false`) across `--inspect-gerber`, `--audit-json`, `--report-html` and `--fab-profile`.
`tools/fab_output_check.py --self-test` catches `5/5` seeded Gerber and drill mutations and reports an optional `gerbonara` copper-area cross-check (`available: false` when absent; `124` codes verified by `tools/check_findings.py`).
Default routing did not change.

**20 December 2026.** [PR #386](https://github.com/lfarrand/hyperroute/pull/386) completes item 98 (`done 2026-12-20`).
`detail::recover_narrow_gaps` in `src/pour_cost.cpp` runs after `finish_escapes` only when `--pour-layer-cost` activates poured inner-layer costs. On `video` with pours and KiCad 10.0.9 zone refill, it connects `/X_IRQ` at `U24-11` through the `32.8 um` sub-grid corridor (`1,328/1,345`, `0` signal opens, `0` new DRC, inner share `48.76% -> 10.89%`). `kit-dev-coldfire-xilinx_5213` stays at `469/478` (`0` signal opens, `0` new DRC, inner share `42.36% -> 6.29%`), and all 29 stripped benchmark boards stay byte-identical with `0` losses and `0` new DRC. See [bench/sweeps/2026-12-20_item98-xirq-recovery/README.md](bench/sweeps/2026-12-20_item98-xirq-recovery/README.md). Default routing did not change.

**20 December 2026.** [PR #375](https://github.com/lfarrand/hyperroute/pull/375) completes item 198 (`done 2026-12-20`).
`include/kr/zone_signature.hpp` and `src/zone_signature.cpp` add canonical multilayer zone-family semantic signatures, and `tools/kicad_noswig.py`, `tools/kicad_roundtrip.py` and `tools/native_roundtrip_check.py` add `--schematic-parity` with KiCad `10.0.9` schema-version pre-flight checks (`20260306`).
The board referee (`src/input_referee.cpp`) and conversion comparator (`src/board_audit.cpp`) report `referee.zone_semantic_drift` when write-back or conversion drops copper layers, changes zone priority, changes `connect_pads` mode or clearance, changes fill settings or outlines, or loses filled copper or pad contacts (`115` codes verified by `tools/check_findings.py`).
Default routing did not change.

**20 December 2026.** [PR #366](https://github.com/lfarrand/hyperroute/pull/366) completes item 147 (`done 2026-12-20`) and unblocks item 190.
`hyperroute --inspect-gerber` exports physical surviving copper islands, plated drill barrel contacts, physical connected groups, registration checks, and Gerber X2/X3 attribute conflicts as versioned JSON before `tools/fab_output_check.py` loads Item 107's IPC-D-356 netlist.
Across all 29 routed benchmark boards ([29-board ledger](bench/sweeps/2026-12-20_item147-29boards/README.md), KiCad `10.0.9`, `in use`, no timing claims), 601 of 601 open nets match KiCad DRC, 3 physical short groups match all 6 KiCad `shorting_items`, 0 unmatched test points and 0 missing plated drills occur, and all 4 remaining representation differences are attributed in Item 108's ledger (`0` unattributed, `0` uncompared; `second_checker: unavailable`). Default routing did not change.

**20 December 2026.** [PR #356](https://github.com/lfarrand/hyperroute/pull/356) completes item 186 (`done 2026-12-20`), unblocking item 198.
`include/kr/input_referee.hpp` and `src/input_referee.cpp` add the clean-room native `.kicad_pcb` board-integrity referee (`--verify-against-input`, `--eco-in` and `--no-verify-against-input`).
The referee parses the reference input board and candidate output board independently and checks component references, copper layers, 2D rigid pad poses, pad shapes, corner radii, drills, plating, copper layer masks, courtyards, locked poses, top-only assembly rules, outlines, cutouts and net partitions with optional item 70 or item 125 ECO swaps.
The check runs automatically before native `.kicad_pcb` write-back in `--autoroute` and `--plan` unless `--no-verify-against-input` is set (`105` codes verified by `tools/check_findings.py`).
Default routing did not change.

**20 December 2026.** [PR #368](https://github.com/lfarrand/hyperroute/pull/368) completes item 168 (`done 2026-12-20`).
HyperRoute loads, checks, routes, and verifies native KiCad, Specctra DSN, Altium, Allegro, and supplemented Gerber inputs without an installed editor.
The new `--cross-format-report`, `--input-supplement`, and `--truth-manifest` flags check canonical facts against `tests/fixtures/cross_format/expected_truth.json` and confirm lossless `.ses` round-trips.
Raw Gerber stays inspection-only (`ses.inspection_only`), stale supplement digests fail (`ses.stale_supplement`), and unknown enabled constraints fail (`ses.unsupported_constraint`).
See [docs/CROSS_FORMAT.md](docs/CROSS_FORMAT.md). Default routing did not change.

**20 December 2026.** [PR #367](https://github.com/lfarrand/hyperroute/pull/367) completes item 170 (`done 2026-12-20`).
`include/kr/finding_witness.hpp` and `src/finding_witness.cpp` link fabrication and board-audit findings in `--audit-json` and `--report-html` to canonical layer-scoped board object IDs, retain tied findings in canonical order, refuse stale, missing or off-board geometry highlights, keep hidden HTML rows visual-only, and report electrical-intent obligations as `verified`, `violated` or `unassessed` with named missing assumptions (`104` codes verified by `tools/check_findings.py`).
Default routing did not change.

**20 December 2026.** [PR #330](https://github.com/lfarrand/hyperroute/pull/330) completes item 159 (`done 2026-12-19`), unblocking item 170.
The [user guide](docs/USER_GUIDE.md#finding-and-refusal-codes) adds a 96-row reference table for all finding and refusal codes on `main`, and `tools/check_findings.py` checks source emitters and guide rows in both directions inside `tests/python/test_checks.py`.
Default routing did not change.

**20 December 2026.** [PR #329](https://github.com/lfarrand/hyperroute/pull/329) completes item 158, leaving only item 159 before item 170 and only item 147 before item 190.
The fabrication audit adds advisory `--max-drill-aspect` (`fab-rules.max-drill-aspect`, assumed default `8`) across through holes and partial copper-foil plus dielectric-ply spans (`not_run` when the stackup is absent) and `--min-inside-radius-mm` (`fab-rules.min-inside-radius`, assumed default `0.25` mm) across closed `Edge.Cuts` loops, nested cut-outs and oval pad slots, plus KiCad 10 `(via buried ...)` and nested `(tenting (front yes))` support.
The [29-board fabrication audit](docs/FABRICATION_AUDIT.md) verified all 4,101 checked holes across 19 boards with stackups (`49` above `8`) and 150 inside features (`26` below `0.25` mm) against KiCad 10.0.9 without changing default routes or the designer verdict.

**20 December 2026.** [PR #333](https://github.com/lfarrand/hyperroute/pull/333) completes item 163, unblocking item 168.
HyperRoute reads `PowerDissipation` and `FYTA_POWER` fields directly from footprints, connects `--dc-cases` to `resolve_operating_power`, keeps `0 W` probes, removes DNP device heat and retains DNP copper.
KiCad 10.0.9 round-trip checks, Catch2 operating-power, DC-case, placement and thermal suites, 1-thread and 4-thread synthetic placement runs (`0` KiCad 10.0.9 DRC errors) and no-field comparisons passed.
Default routing did not change.

**20 December 2026.** [PR #306](https://github.com/lfarrand/hyperroute/pull/306) completes item 117, unblocking item 188.
The `--dc-cases` command runs named DC simulations on saved board copper without starting the router.
The JSON report gives current and temperature peaks, grid pitch, copper thickness source and copper area above two limits.
The HTML report shows side-by-side outer-layer (`F.Cu` and `B.Cu`) current and temperature simulation maps.
The [user guide](docs/USER_GUIDE.md#simulate-dc-loads) documents the input format and model limits.
Item 163 connects footprint power fields to `--dc-cases`, and no hardware measurements were made.

**20 December 2026.** [PR #313](https://github.com/lfarrand/hyperroute/pull/313) completes item 125, unblocking item 195.
The C++ placer reports per-bus crossing counts and supports allow-listed equal-footprint position swaps with ECO JSON.
On the six reversed headers, crossings drop from 15 to 0 with three swaps and stay at 15 with 0 swaps without an allow-list.
Item 61 live routing with KiCad 10.0.9 DRC routes 11/11 connections on both placements with 0 new DRC violations (`1t == 4t`)
and cuts routed vias from 2 to 0 (`561,985 -> 8,245` expansions).

**20 December 2026.** [PR #321](https://github.com/lfarrand/hyperroute/pull/321) completes item 140, unblocking item 193.
The advisory `--return-via-mm` audit reports the reference layer and net on each side of a signal
transition and checks connected return vias or stitching capacitors. The [29-board record](docs/RETURN_VIA_AUDIT.md)
counted 1,310 transitions at 2.5 mm (17 pass, 438 fail, 855 unknown) and agreed with KiCad 10.0.9
on all 1,256 signal via transitions and 107 reported pin rows. Default routes did not change.

**20 December 2026.** [Item 141](https://github.com/lfarrand/hyperroute/pull/323) added
`pin_constraints` (`chain`, `star`, `tee`), ordered pin decomposition and post-rollback
`pin_audits` to pipeline plans, unblocking item 189. All `[pin_offline]`, `[pin_route]`,
`[golden]`, saved-copper replay and five KiCad `10.0.9` constrained round-trip checks
passed with `0` new DRC violations and `0` open connections. All 29 unconstrained boards
(8 demos and 21 KRT boards, PC in use, no speed claims) matched `origin/main` (`60414292`)
byte-for-byte.

**20 December 2026.** [Item 166](https://github.com/lfarrand/hyperroute/pull/352) is done.
The clean-room native Cadence Allegro binary `.brd` reader and optional Extracta supplement
reader decode nine documented Allegro revisions, refuse foreign EAGLE `.brd` dialects and
unresolved external `.dcfx` rules, and route the committed asymmetric 4-layer `.brd` fixture
headless without Cadence or KiCad.

**20 December 2026.** [Item 165](https://github.com/lfarrand/hyperroute/pull/351) is done.
The clean-room Altium reader decodes binary `.PcbDoc` containers and `.PrjPcb` project
variants directly into `BoardInput`, keeps polygon boundaries separate from poured copper,
enforces priority-ordered rules and path confinement, and supplies deterministic headless
routing without Altium or KiCad.

**20 December 2026.** [Item 167](https://github.com/lfarrand/hyperroute/pull/349) adds a
clean-room RS-274X, `.gbrjob` or manifest, and XNC or Excellon drill reader
(`include/kr/gerber_reader.hpp`, `src/gerber_reader.cpp`). A 2D planar arrangement
computes surviving dark-minus-clear copper islands, checks layer and drill registration
before joining copper across layers, and reports islands, holes, connected groups and
X2/X3 attribute conflicts without KiCad. Artwork-only sets remain inspectable while
design connectivity and routing fail closed under item 164, and complete supplemented
sets route deterministically without KiCad, unblocking item 147.

**20 December 2026.** [Item 174](https://github.com/lfarrand/hyperroute/pull/338) binds
saved routing plan stages to native pair routing, skew tuning, length and delay
matching, escape lanes, via-reduction checks and teardrops. Accepted board text,
session copper, options and net protection commit or roll back atomically, and
missing zone-refill backends fail plan validation before execution. Live CLI
replay at one and four threads produced byte-identical `.ses` and `.kicad_pcb`
files with zero KiCad 10.0.9 DRC errors on both direct and imported copper,
unblocking item 182.

**20 December 2026.** [Item 164](https://github.com/lfarrand/hyperroute/pull/334) defines
one versioned board input model and eligibility check for DSN and native KiCad inputs.
Separate checks gate inspection, connectivity, thermal analysis and routing with stable
refusal codes shared with item 104, unblocking items 165, 166 and 167.

**20 December 2026.** [Item 104](https://github.com/lfarrand/hyperroute/pull/298) checks
native board inputs before routing. The CLI reports each fault with a stable code and lists
completed files on a run-time error. The synthetic two-pad session matched the CLI at `345e8540`.

**20 December 2026.** Parallel CLI `ultra` deep research and primary-source verification on
`https://cathode.ai` (archived in `docs/research/cathode-2026-12-20/`) add **Phase Z, items 192–198**
to the [plan](docs/PLAN.md) and update Cathode's entry in [docs/OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md).
Phase Z adds clean-room deterministic tasks for terminal-aware power-stage polygon bridges and
priority-nested multilayer zone families (192), gate-drive and switching-return loop routing and
audits (193), physical Kelvin sense-tap and quiet-zone copper contracts (194), ordered
repeated-channel placement macros with routed wirelength comparison (195), switching
commutation-loop geometry and calibrated partial-inductance audits (196), semantic pin-1 and
connector-polarity silkscreen checks (197), and schematic-to-board parity plus multilayer zone
conversion gates (198). Items 140, 170 and 184 also receive dated notes.

**20 December 2026.** Parallel CLI `ultra` deep research and a direct read-only source review
of `mgwalkerjr95/ai-pcb-layout-boards` (`afedc4a3`, no licence stated; archived in
`docs/research/ai-pcb-layout-boards-2026-12-20/`) add **Phase Y, items 184–191** to the
[plan](docs/PLAN.md) and update [docs/OTHER_ROUTERS.md](docs/OTHER_ROUTERS.md) (`gpuroute` MIT,
`Sprocket` FSL-1.1, `Backplane` MIT/GPL, `Cathode` commercial). Phase Y covers an external
fixed-kit layout benchmark adapter (184), `gpuroute` harness integration with backend provenance
(185), a post-layout circuit and footprint integrity referee (186), pre-flight `.kicad_pro`
net-class pattern and hierarchical-slash coverage checks (187), per-pin loaded power-rail `V_min`
sign-off with sense-branch separation (188), whole-channel multi-net differential-pair skew and
plug-state audits (189), Gerber sliver-erosion connectivity, hole-class rules, fab surcharges and
five seeded mutations (190), and post-refill via-antipad plane-slot and same-net etching-sliver
audits (191).

**19 December 2026.** [Item 105](https://github.com/lfarrand/hyperroute/pull/293) checks the
18 Copperhead boards. The [repeat check](bench/sweeps/2026-12-19_item105-verifier/README.md)
found no extra faults. KiCad 10.0.9 confirmed all 49 connections in the three saved sessions.

**19 December 2026.** The [IPC-D-356 check](bench/sweeps/2026-12-19_item107-ipcd356/README.md)
verified 13,041 native pad centres on 29 boards. The largest upper bound was
899 nm. KiCad needed temporary copies to export 373 mask-only or paste-only pads.

**19 December 2026.** The [item 127 audit](bench/sweeps/2026-12-19_item127-pad-access/README.md)
found one grid-only exit, 58 walled pads, no neck-down cases and 719 other
results. It checked the 778 open connections on copies or saved files.
The [local checks](bench/sweeps/2026-12-19_item127-pad-access/interference.csv)
identify the nets that interfere with all 13 bare-board exits. The cause
at ULX3S AE1-1 stays unknown. The default sessions did not change.

**19 December 2026.** [Item 114](bench/sweeps/2026-12-19_item114-dsn-order/README.md) tested three orders
of the DSN declarations on each of the eight demos. The routed count changed
on four boards. The largest change was five connections on `coldfire` (529 to 534).
KiCad 10.0.9 found no new DRC errors in the 24 sessions.

**19 December 2026.** [Item 94](https://github.com/lfarrand/hyperroute/pull/278) adds
negotiable escape lanes for fine-pitch BGAs and keeps each component's accepted lane
report across routing stages. In the [29-board repeat](bench/sweeps/2026-12-19_item94-escape-lanes/README.md),
lanes connected 6,720 of 7,523 against 6,745 by default. Neither run added a DRC violation.
The option stays off by default. The plan keeps the losses, recovery, GND negotiation
and exclusive PC tests open.

**18 December 2026.** [Item 82](bench/sweeps/2026-12-18_item82-conflict-repair/README.md)
preserved all 29 default sessions. With `--conflict-repair`, KiCad counted 6,747 of
7,523 connections, two more than the default, with no new DRC violations. The option
stays off by default. Track B passed. Track A still needs an exclusive PC session.

**18 December 2026.** The [item 81 checks](bench/sweeps/2026-12-18_item81-endgame/README.md)
matched all 29 default sessions from item 98. With region decomposition, only `interf_u`
changed its session. KiCad confirmed the same connection counts with no new DRC violations.
Item 81 stays in progress for the synthetic losses and speed target.

**18 December 2026.** The [item 98 tests](bench/sweeps/2026-12-18_item98-pour-layer-cost/README.md)
matched all 29 standard sessions with automatic track costs off and on. The harness strips pours.
With pours, the option reduced the share of inner-layer tracks on ColdFire and video.
Both boards used more vias. Video lost one connection on `/X_IRQ` at U24-11.
The [19 December replay](bench/sweeps/2026-12-19_item98-refill/README.md) explains the power counts.
A local change to the saved session connected U24-11. The router still misses this path.

**18 December 2026.** The [item 99 checks](bench/sweeps/2026-12-18_item99-clearance/README.md)
matched all 29 default sessions from item 97. KiCad 10.0.9 confirmed 6,745 of 7,523 connections
with no new DRC violations. The two new records include the minimum clearance ratio
and the share of segments close to the rule.

**18 December 2026.** [Item 97](bench/sweeps/2026-12-18_item97-geometry/README.md) fixes
segment order and distance calculations at extreme coordinates. It also checks the clearance
shortcut and replaces fixed waits in the timeout tests. All 29 default sessions matched
the previous records. KiCad 10.0.9 found no new DRC violations.

**17 December 2026.** [PR #275](https://github.com/lfarrand/hyperroute/pull/275) completes item 91.
The [user guide](docs/USER_GUIDE.md#check-or-change-a-native-board) gives the ten new CLI options.
The [test record](bench/sweeps/2026-12-17_item91-cli/README.md) gives the KiCad 10.0.9 results.

**17 December 2026.** [PR #284](https://github.com/lfarrand/hyperroute/pull/284) adds 18 Copperhead microboards for separate tests.
The verifier found the short, open and clearance faults with no extra reports.
KiCad 10.0.9 confirmed all 49 connections on the three routing cases with no new DRC errors.
The first check left five differences for [item 105](bench/sweeps/2026-12-17_item105-copperhead/README.md).

**17 December 2026, item 100 against `main` at `2b7a1377`.** [PR #282](https://github.com/lfarrand/hyperroute/pull/282)
adds optional [net limits](docs/USER_GUIDE.md#check-limits-for-a-net). The synthetic direct route passed all three checks.
The detour failed all three. The check leaves the session, native copper and board verdict unchanged.

**17 December 2026.** Item 101 adds [layout reuse for board revisions](docs/USER_GUIDE.md#use-a-layout-from-an-earlier-revision)
in [#283](https://github.com/lfarrand/hyperroute/pull/283). The command leaves reference-free placement and routing unchanged.

**17 December 2026.** [Item 172](bench/sweeps/2026-12-17_glasgow-transition/README.md#result-after-item-41)
keeps the In2.Cu track on the Glasgow `+3V3` tree and connects U30-C10.
KiCad 10.0.9 counts 745 of 811 connections. The ledger matches all 66 open edges.
The [default runs](docs/BENCHMARKS.md#item-172-glasgow-17-december-2026) give 3,940 of 4,688 KRT connections and 2,805 of 2,835 demo connections.
No board has a new DRC violation.
Confirm the process for the via in U30-C10 with the supplier before production.

**17 December 2026.** [PR #272](https://github.com/lfarrand/hyperroute/pull/272) adds native copper
arcs, paired vias, fly-by routes, multi-span tuning and optional mask and via delay estimates.
KiCad 10.0.9 found no violations or open connections on the synthetic board or its tuned copy.
See the [item 90 tests](bench/sweeps/2026-12-17_item90-native-arcs/README.md).

**17 December 2026, PR description review through [#265](https://github.com/lfarrand/hyperroute/pull/265).**
[Item 41](bench/sweeps/2026-12-17_c10-final-access/README.md) connects two more pads on `video` at the default settings.
KiCad 10.0.9 counts 1,434 of 1,458 connections on this board. Step C10 remains open.
The KRT boards gained six connections for a total of 3,938 of 4,688.
KiCad found no new DRC violations across [all 29 boards](docs/BENCHMARKS.md#item-41-step-c10-17-december-2026).

Phase X adds **172–183** to the [plan](docs/PLAN.md).
Item 173 checks the original rules after changes to fabrication settings. In #263 the
default passed on all 29 boards. Standard and advanced fabrication tiers each failed the
original rules on six of the 11 incomplete KRT boards tested. Both were opt-in screens.

**Item 173, 17 December 2026.** [PR #268](https://github.com/lfarrand/hyperroute/pull/268)
checks fabrication tiers against the original rules. The tests used the router from #263.
KiCad reported 250 new error entries on
`video` with the standard tier. The router connected all 1,458 connections. This result fails the gate.

The [tier checks](bench/sweeps/2026-12-17_fab-tier-checks/README.md) cover all 116 results.
No optional tier gave another complete board that passed the original rules.

[PR #261](https://github.com/lfarrand/hyperroute/pull/261) closed item 88 at `405fe26a` and
unblocked the native reader fuzz harness (145). At the final PR head (`f39bbf30`) the
[full gate](https://github.com/lfarrand/hyperroute/actions/runs/50006681086) passed on all eight demos
with no new DRC violations. The [dry run](https://github.com/lfarrand/hyperroute/actions/runs/50006681183)
verified all six archives. Item 20 still needs the live plugin check in 7 and both gates at the proposed tag commit.

The [second FYTA and Sculta review](docs/research/tool-trawl-2026-12-17/README.md) adds **Phase W,
items 163–171**. Lee asked for footprint operating power and direct Altium, Allegro and Gerber input.
The shared model must distinguish inspection from safe routing. Item 147 will use item 167's
Gerber and drill reader. Item 150 carries item 45's outstanding independent solver comparison.
Item 144 includes the order of the live viewer's disconnected-pad lines.

Items 172 and 173 are complete. The other ten Phase X items remain open.

**17 December 2026, item 99.** [PR #281](https://github.com/lfarrand/hyperroute/pull/281)
adds two clearance ratios and an optional scale for each route stage.
The [comparison](bench/sweeps/2026-12-17_item99-clearance/README.md) matched all 29 default sessions at `2b7a1377`.
KiCad 10.0.9 counted 6,743 of 7,523 connections. No board lost a connection or had a new DRC violation.

**Two tools read for what could be copied, 2026-12-16, night (against `main` at `d59a3ce9`).** Lee named
`anarthrous-eda/FYTA`, a thermal analyser for circuit boards, and `wrong-nebula/forma`, which now
redirects to `wrong-nebula/sculta`, a 3D modelling engine. Both were read as text and nothing in them
was run; the notes are in `docs/research/tool-trawl-2026-12-16/`. They add **Phase V, items 150 to 161**:
eight on the thermal solver (verification cases with published answers, thick laminate, a junction node
from the θJC and θJB that are stored and not yet read, surface loss that depends on temperature, forced
air, validation against published measured boards, where each part's heat goes, and a local data-sheet
folder) and four practices (two fabrication checks, a finding-code reference, one-line errors with the
nearest name, and a guard against user-home paths in tracked files). Six open items gain a dated note
(`96, 97, 104, 117, 126, 144`). Lee then answered four questions the same night: a published
measurement of somebody else's board counts as the measured board of decision 39, so item 155 waits
only for items 152 and 153; item 104 may write a failure to `--report`; the project adopts the latest
KiCad when it is available (decision 42), which adds **item 162** after item 136; and issue #139 is
closed. The full gate, started by hand on `main` at `d59a3ce9`, passed (run `49927949599`). The
[numbered plan](docs/PLAN.md) then stood at **162 items — 78 done, 6 in progress
(`7, 17, 81, 82, 83, 84`), 77 open (`20, 41, 88–162`), and 1 blocked (`5`)**. The paragraph below was
written the same evening, before this one, and its count of 149 items is the count before Phase V and
item 162.

**Review and research round on 2026-12-16, evening (read against `main` at `d59a3ce9`; nothing merged after `#259`).**
Every item not done was read against the code, the tests and the records: **no item moves to `done`**,
three are partly met (`94`, `97`, `102`), and what remains was corrected on `41`, `81`, `82`, `83`, `84`
and Step `K2` (the 756 open KRT connections are mostly on `haasoscope_pro_max_test` 210,
`orangecrab_ext_pll` 188 and `ulx3s` 138, not on the four `fb_t2q` boards, which hold 90; items 81 to 84
have merged engines that no command-line switch or routing phase reaches yet). Ten Parallel CLI
deep-research reports, kept as received in `docs/research/parallel-deep-research-2026-12-16/`, add
**Phase U, items 127 to 149**: the [numbered plan](docs/PLAN.md) now stands at **149 items — 78 done,
6 in progress (`7, 17, 81, 82, 83, 84`), 64 open (`20, 41, 88–149`), and 1 blocked (`5`)**. The steps of
[the queue](docs/NEXT_STEPS.md) are unchanged in number and status (93 steps: 80 done, 5 in progress,
4 open, 3 waiting for Lee, 1 conditional). No figure in a research report is measured on this router,
and nothing was built, routed or timed for this update. The paragraphs below are the closeout of the
same day and still describe `main`.

**Consolidated sprint closeout on 2026-12-16 (reconciled against `main` at `713f881e`, post-PR `#258`).**
Fifty-five pull requests merged since `c76daf1b` (`#205`–`#258` plus reopened `#179`, bringing the
13–16 December sprint to **113 PRs merged**). The [numbered plan](docs/PLAN.md) now stands at
**126 items — 78 done (`+28` closed `2026-12-16`: `14, 15, 18, 42–49, 53, 55, 61, 64–72, 79, 80,
85–87`), 6 in progress (`7, 17, 81, 82, 83, 84`), 41 open (`20, 41, 88–126`), and 1 blocked (`5`)**,
and [the next steps](docs/NEXT_STEPS.md) / [dependency graph](docs/NEXT_STEPS.html) stand at
**93 steps in 14 lanes — 80 done, 5 in progress (`K2`, `MC9`, `MC10`, `GPU1`, `GPU2`), 4 open
(`C10` ready on needs; `C11`, `W5`, `V1` waiting on needs), 3 waiting for Lee (`P1`, `W4`, `V2`),
and 1 conditional (`R7`)**. Latest exclusive-slot default PC records (AMD Clang `24.0.0git`,
ordinary pages, KiCad `10.0.9`) are
[pc/0026](bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json)
(**`2,803 / 2,835`**, 98.9%, `32` open, **`5/8` demos complete** including
**`kit-dev-coldfire-xilinx_5213 534/534`**, `video 1,432/1,458`, `StickHub 222/226`, `interf_u 198/200`,
`1,461` vias, `1,301.8M` exp, **`111.99 s` router time**, `0/8` new DRC) and
[krt-boards/0019](bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json)
(**`3,932 / 4,688`**, 83.9%, `756` open, **`10/21` complete** including `tigard 290/290`,
`1,711` vias, `3,799.4M` exp, **`251.61 s` router time**, `0/21` new DRC) — combined
**`6,735 / 7,523` (89.5%, `15/29` complete) in `363.6 s` (`3.60×` faster than `pc/0021 + krt-boards/0014`)
with `0/29` new KiCad `10.0.9` DRC**. Exclusive Step M2 PC qualification in PR `#258`
([evidence](bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md)) closed `MC7` (item `79`)
and `MC8` (item `80`) short of their speed kill bars (bit-identical `.ses`), kept `main --parallel-astar`
as opt-in (`video` resolved **`-7.52%` / `1.081×` faster**, `2,803/2,835` `+0`, `0/8` DRC), and
qualified Step `C12` (item `87`, `0/116` KiCad `10.0.9` DRC, `6/6` `1t==32t` PASS):
`--via-renegotiate` **DROP**, `--pass-rollback` **PROMOTE CANDIDATE** (`+7` on `haasoscope_pro_max_test`,
`0/29` regressions), `--prune-unroutable` **KEEP as opt-in** (`+12` net, `orangecrab -8`), and
combined **DO NOT BUNDLE**.

**Plan update on 2026-12-16 (against `main` at `b95aeeaf`, `kicad-pcb-workflow` feature-parity
trawl).** `hminhphi/kicad-pcb-workflow` (`7d457ccd`, MIT) and `hminhphi/kicad-power` (`12bd2987`)
were trawled via Parallel CLI and GitHub API and cross-checked against live `main` (`b95aeeaf`)
and items `1`–`115`. Eleven new items (**116 to 126**,
[Phase T](docs/PLAN.md#phase-t-added-on-2026-12-16-kicad-pcb-workflow-feature-parity-candidates-items-116-to-126):
10 new workflow candidates plus 19 grouped parity gaps on existing items) were added to
[docs/PLAN.md](docs/PLAN.md) in step 11 under a new `workflow parity` lane, bringing the numbered
plan to **126 items — 50 done, 3 in progress, 72 open, and 1 blocked**. Status closeouts for items
1–87 merged since `c76daf1b` stay deferred to the consolidated post-benchmark reconciliation pass.

**Plan update on 2026-12-16 (against `main` at `e11bff3e`, Copperhead feature-parity trawl).**
Copperhead (`main` `f6a29b36` / `v0.15.1`, unmerged branch `pcb-placement` `313cc2a6`, unmerged
branch `issue-141-layout-quality`, `copperbench`, `PCBGolf`, `copperhead.sh`, and
`docs.copperhead.sh`) was trawled via Parallel CLI and cross-checked against live `main`
(`e11bff3e`) and items `1`–`97`. Eighteen new items (**98 to 115**,
[Phase S](docs/PLAN.md#phase-s-added-on-2026-12-16-copperhead-feature-parity-candidates-items-98-to-115):
17 new Copperhead candidates `N1`–`N17` plus 13 grouped parity gaps on existing items) were added
to [docs/PLAN.md](docs/PLAN.md) in step 10 under a new `Copperhead parity` lane, bringing the
numbered plan to **115 items — 50 done, 3 in progress, 61 open, and 1 blocked**. Status closeouts
for items 1–87 merged since `c76daf1b` stay deferred to the consolidated post-benchmark
reconciliation pass.

**Plan update on 2026-12-16 (against `main` at `8d88aa04`, PR #1–#252 shipping-fix audit).** All
251 open and closed pull requests (`#1`–`#252`) were audited for remaining undone "What I would fix
before shipping" items and verified against live `main` (`8d88aa04`). Ten grouped pre-ship
hardening, packaging, harness, CLI/plugin, recovery, scaling and test-hygiene items (**88 to 97**,
[Phase R](docs/PLAN.md#phase-r-added-on-2026-12-16-pre-ship-hardening-packaging-and-follow-ups-from-prs-1252-items-88-to-97))
were added to [docs/PLAN.md](docs/PLAN.md) (with **88** placed in step 5 ahead of **20**'s `v0.2`
release tag and **89 to 97** queued in step 9), bringing the numbered plan to **97 items — 50 done,
3 in progress, 43 open, and 1 blocked**. Status closeouts for items 1–87 merged since `c76daf1b`
stay deferred to the consolidated post-benchmark reconciliation pass.

**Status on 2026-12-15 (evening, reconciled against `main` at `c76daf1b`).** Three more pull
requests merged on 15 December (#202 CI speedup with ccache + Ninja, 4-shard Catch2, and parallel
Python coverage; #203 prior docs reconciliation + Phase P; and #204 Step S13 `--global-route`
48-run 8-demo re-measurement), bringing the 13–15 December sprint to **58 PRs merged**, while open
PR #205 completed Step S14 (`1×–16×` tiled-`video` two-level scaling, `0` new KiCad 10.0.8 DRC on
`17/17` boards, closing item 31 / Step S15 **NO-GO** on a 3rd coarse level). Lee settled every
pending decision (`W1`, `S8`, `C9`, `S13`, `S12`, `C4`, `H3`, `M4`), dropped the obsolete KRT DRC
exception in `AGENTS.md` (`0` new DRC now holds across all 29 boards), prioritized **Automatic
Power Planes (`items 17, 65 [zone slice], 68`)** into Wave 1, and approved adding clean-room
items **85–87** (`P5`, `P6`, `C12`) plus targeted enhancements audited from `parisxmas/fastroute`
and `melihkarakelle/metalrouter`. The queue of work is [the next steps](docs/NEXT_STEPS.md), drawn
as [a dependency graph](docs/NEXT_STEPS.html): **93 steps in 14 lanes — 56 done, 1 in progress
(`K2`: Causes #1–#2 merged, `fine-pitch` & `congestion` ahead), 12 non-placement open steps ready
on needs (`W6`, `W2`, `S8`, `C9`, `S12`, `C5`, `MC7`, `MC8`, `MC9`, `GPU1`, `P5`, `P6`), 3 waiting
for Lee (`P1`, `W4`, plus `V2` waiting on `V1`), 20 waiting on needs/order (including `MC10`,
`GPU2`, `C10`–`C12`, `R6`, `P4`, `W3`, `W5`, `V1`, and `T1`–`T10` held by decision 40), and 1
conditional (`R7`, no-go stands per `R2` #176)**. The [numbered plan](docs/PLAN.md) has **87 items
— 50 done, 3 in progress, 33 open, and 1 blocked**. Default-settings PC records remain
[pc/0021](bench/history/pc/0021_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-windows_0cb3814.json)
(**2,798 / 2,835** demos, `1,309` vias, `1,333 M` exp, `388.73 s`, `0` new DRC) and
[krt-boards/0014](bench/history/krt-boards/0014_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-krt-boards_0cb3814.json)
(**3,951 / 4,688** KRT, **`+102`** vs `krt-boards/0011`, `10/21` complete including `tigard 290/290`,
`1,691` vias, `918.65 s`, `0` new DRC on all 29 boards).

**Prior reconciliation, 2026-12-15 (`main` at `76149457`, PR #203).** Five pull requests merged
earlier on 15 December (#197 prior docs reconciliation, #198 Step K2 Cause #2 `plan_no_terminal_pad_access()`
with exclusive PC records `pc/0021` and `krt-boards/0014`, #199 Step MC6(a) Zen 5 AVX-512 / AVX2 SoA
exact-copper clearance, #200 Step MC5 opt-in `--parallel-astar` single-CCD `Q=8` sharded parallel
A*, and #201 210-run exclusive Step M2 qualification of #199 and #200), bringing the sprint to
55 PRs merged, closing all six Phase O items (`MC1`–`MC6`, items 73–78), and adding Phase P
(items 79–84).

**Prior reconciliation, 2026-12-15 (`main` at `fe54818a`, PR #197).** Ten more pull requests merged
across 14–15 December (#187 S9/S10/MC1, #188 prior reconciliation, #189 MC4 NO-GO, #190 MC2, #191
S7, #192 C8, #193 MC3 hybrid tile-paged scratch, #194 M2 qualification for MC2/S7/MC3, #195 MC6(b)
`--portfolio N`, and #196 M2 qualification for M3 step 10, hybrid MC3b KEEP and C8/C9 `video` A/B),
bringing the 13–15 December sprint to **50 PRs merged**. The queue of work had **83 steps in 13
lanes — 47 done, 2 in progress (`MC6`, `K2`), 2 non-placement open steps ready (`MC5`, `S13`), 10
waiting for Lee (9 unblocked), 21 waiting on needs/order, and 1 conditional (`R7`)**, and the
numbered plan had **78 items — 45 done, 6 in progress, 26 open, and 1 blocked**, with default PC
records `pc/0018` and `krt-boards/0011`.

**Prior reconciliation, 2026-12-14 (`main` at `c818e5cb`, PR #188).** Six more pull requests merged
on 14 December (#183, #164 C3, #157 C6, #184 S5, #185 M3, #186 C7), and PR #187 (`dafcb29c`,
Steps S9/S10/MC1) was open and ready. Lee approved the 6-stage **Multicore Compute Utilization Plan
(`MC1`–`MC6`)**, now added as [plan items 73–78](docs/PLAN.md#phase-o-added-on-2026-12-14-multicore-compute-utilization-items-73-to-78-steps-mc1mc6)
(Phase O) and a new **`MC` lane** in [the next steps](docs/NEXT_STEPS.md), drawn as
[a dependency graph](docs/NEXT_STEPS.html): **83 steps in 13 lanes — 38 done, 5 in progress
(`M3` #185 steps 7–9 merged / step 10 separate-day verification ahead; `S9`, `S10`, `MC1` PR #187;
`K2` Cause #1 #168 merged / Causes #2+ ahead), 5 non-placement steps ready on needs (`S7`, `C8`,
`S13`, plus `MC4` [better after `MC3`] and `MC6` [better after `MC2`, `MC3`]), 10 waiting for Lee
(`H3`, `M4`, `S8`, `S12`, `C4`, `C9`, `P1`, `W1`, `W4`, `V2`), 24 waiting on needs/order
(including `MC2`, `MC3`, `MC5` and `T1`–`T10` held by decision 40), and 1 conditional (`R7`, no-go
stands per `R2` #176)**. The [numbered plan](docs/PLAN.md) had **78 items — 39 done, 7 in
progress, 31 open, and 1 blocked**. Latest default-settings PC records
([pc/0018](bench/history/pc/0018_2026-12-14_pr-157-step-c6-item-16-via-reduction-and-pull-tight-on-windows_b29c7ad.json)
and [krt-boards/0011](bench/history/krt-boards/0011_2026-12-14_pr-157-step-c6-item-16-via-reduction-and-pull-tight-on-krt-boards_b29c7ad.json),
PR #157, exclusive PC slot under the Step M2 timing protocol, ordinary pages): **2,798 / 2,835**
connections routed on the 8 demos (`+6` vs `pc/0016`; **`1,309` vias**, `-98` vs `pc/0016`, `-114`
vs `pc/0017`; `1,333 M` expansions; **`324.1 s` router time**; `37` demo opens left: `video 29`,
`coldfire 3`, `interf_u 3`, `StickHub 2`) and **3,849 / 4,688** on the 21 KRT boards (`+16` vs
`krt-boards/0009`; **`1,575` vias**, `-159` vs `krt-boards/0010`; `506.5 s` router time; `839` KRT
opens left), with **0 new DRC violations** on all 29 boards. Opt-in PC records also on `main`:
`--wide-batch` ([pc/0019](bench/history/pc/0019_2026-12-14_step-s5-item-64-wide-batch-on-windows_73110c8.json) /
[krt-boards/0012](bench/history/krt-boards/0012_2026-12-14_step-s5-item-64-wide-batch-on-krt-boards_73110c8.json),
PR #184) and `--escape-planner` ([pc/0020](bench/history/pc/0020_2026-12-14_step-c7-items-15-and-29-escape-planner-on-windows_3ee6f87.json) /
[krt-boards/0013](bench/history/krt-boards/0013_2026-12-14_step-c7-items-15-and-29-escape-planner-on-krt-boards_3ee6f87.json),
PR #186).

**Prior reconciliation, 2026-12-14 (`main` at `33ab055b`, PR #183).** Thirty-four pull requests merged
across 13–14 December (#146–#182, excluding closed #179 and open #157/#164). The queue of work is
[the next steps](docs/NEXT_STEPS.md), drawn as [a dependency graph](docs/NEXT_STEPS.html): **77 steps
in 12 lanes — 34 done, 3 in progress (`C3` #164, `C6` #157, `K2` Cause #1 #168 merged / Causes #2+
ahead), 4 ready now (`M3`, `S5`, `C7`, `S13`), 10 waiting for Lee (`H3`, `M4`, `S8`, `S12`, `C4`,
`C9`, `P1`, `W1`, `W4`, `V2`), 25 waiting on needs (including `T1`–`T10`), and 1 conditional (`R7`,
no-go stands per `R2` #176)**. The [numbered plan](docs/PLAN.md) has **72 items — 37 done, 6 in
progress, 28 open, and 1 blocked**. Latest PC records ([pc/0016](bench/history/pc/0016_2026-12-14_pr-168-step-k2-boxed-in-pad-access-on-windows_8d4ec0d.json)
and [krt-boards/0009](bench/history/krt-boards/0009_2026-12-14_pr-168-step-k2-boxed-in-pad-access-on-krt-boards_8d4ec0d.json),
exclusive PC slot under the Step M2 timing protocol, ordinary pages): **2,792 / 2,835** connections
on the 8 demos (1,407 vias, 1,320 M expansions, **397.1 s** router time vs 638.1 s in `pc/0015`
after Step S1 #181 `1.525×` and Step S3 #180 `1.038×` landed) and **3,833 / 4,688** on the 21 KRT
boards (`+190` vs `krt-boards/0008` from Step K2 Cause #1 #168; 1,669 vias; 670.0 s router time),
with **0 new DRC violations** on all 29 boards. Two output-changing pull requests remain open and
ready (`#164` Step C3 and `#157` Step C6).

**Prior reconciliation, 2026-12-13 (`main` at `25380761`, step H1).** `main` includes the
search and conflict-check agreement (#112), bounded via clean-up (#113), main-thread affinity and
page-backing measurements (#134), gridless and whole-board speed research notes (#135), the
coldfire planner floor fix (#140), the faster Clang coverage job (#142), the 77-step queue and
dependency graph (#143), routing clean-up audit metrics in the plan (#144), and the archive of the
54 unmerged branches under `bench/sweeps/2026-12-13_unmerged-branches/` (#145). No pre-existing
pull requests were open before this wave. The queue of work is [the next steps](docs/NEXT_STEPS.md),
drawn as [a dependency graph](docs/NEXT_STEPS.html): 77 steps in 12 lanes — 1 done (H1), 18 ready
to start, 10 waiting for Lee, 47 waiting on needs and 1 conditional — replacing the 50-step roadmap
and the raw-speed queue, which stay as history. The [numbered plan](docs/PLAN.md) still holds each
item's acceptance criteria under the [standing rules](AGENTS.md). Latest PC records (`pc/0015` and
`krt-boards/0008`, PC in use, `--large-pages`): **2,792 / 2,835** connections on the 8 demos (1,407
vias, 1,320 M expansions, 638.1 s router time) and **3,643 / 4,688** on the 21 KRT boards (1,464
vias, 509.3 s router time), with **0 new DRC violations** on all 29 boards. Demo router time rose
from 179.6 s (`pc/0014`) to 638.1 s (`pc/0015`) across #112 while the PC was in use; step M5
profiles it.

**Plan update, 2026-12-13, against `main` at `30798399` (Step K3 / decision K4).** The remaining
features of [docs/KRT_PARITY.md](docs/KRT_PARITY.md) — grounded in Step K1's 1,045-open KRT cause
ledger (PR #154 against `krt-boards/0008`) — are now costed plan items **65 to 72** (Phase N) in
[docs/PLAN.md](docs/PLAN.md#phase-n-added-on-2026-12-13-krt-feature-parity-decision-k4), queued
in step 9 after speed, completeness, v0.2 and items 55–60 and before placement with thermals
(decisions 27, 34 and 40). TopoR's 15 numbered gaps ([docs/TOPOR_COMPARISON.md](docs/TOPOR_COMPARISON.md))
are cross-checked against those items and put to Lee in [decision 41](docs/PLAN.md#3-decisions-for-lee).

**Status at 07:13 UTC on 13 December 2026.** Main at `48148a8` includes the DSN length and grid fixes (#138), the Vulkan clearance study (#133), the functional-block placement plan (#127) and the TraceMaker benchmark integration (#131). The 50-step roadmap still has 15 complete, seven in progress, seven below target and 21 unstarted. [Roadmap update](docs/NEXT_50.md#state-at-0713-utc-on-13-december) · [#138 follow-ups](https://github.com/lfarrand/hyperroute/issues/139)

**Status at 11:05 UTC on 1 December 2026.** Main had moved to `6c31837`. Eighteen pull requests merged after 25 November, the last #137 (a plan for FieldCraft comparisons, documents only). Fifteen of the 50 roadmap steps are complete, seven are in progress and seven missed their bar; step 37 is now a measured no-go (#118). Lee accepted #112 at 197 of 200 on interf_u on 30 November. Times in PC records since 25 November are not speed evidence. [Roadmap update](docs/NEXT_50.md#state-at-1105-utc-on-1-december).

**GPU no-go withdrawn, 2026-12-22.** Lee withdrew the item 19 no-go, because the router changed much after that spike.
The item 19 measurements stay as a record of the router of 28 November 2026. Each GPU method needs a new measurement on the current router.
Lee also requires the best features of each GPU vendor (Apple Metal, AMD Vulkan and HIP, NVIDIA CUDA, Intel), not only the shared features.
[docs/GPU_VENDOR_FEATURES_RESEARCH.md](docs/GPU_VENDOR_FEATURES_RESEARCH.md) gives the research and the proposed items.

**Item 19 closeout, 2026-11-28 (PR #118, no-go; decision withdrawn 2026-12-22).** Plan item 19 (GPU backend spike) is **done 2026-11-28** as a **no-go** on today's 29-board corpus against StudyPC's 16-core Ryzen 9 9950X3D2 CPU across exact bit-identical v0.1 (7 mechanisms), relaxed wide-batch RX 9070 XT wavefront A* and GAMER sweeps, non-maze-search GPU congestion warm-start / rasterization / embedded geometry / joint conflict-set oracles, and an independent Parallel Deep Research literature review ([docs/GPU_SPIKE.md](docs/GPU_SPIKE.md), [wide-batch/README.md](bench/profiles/2026-11-25_item19-gpu/wide-batch/README.md)). Relaxing bit-identical ordering instead proved a **wide-batch CPU** win (`34.35 s [33.65–36.75]` = `3.77×` on `video`, `165.14 s` vs `554.85 s` = `3.36×` across all 29 boards, `+81` net connections, 100% deterministic across 87 StudyPC trials, `0` new StudyPC Windows KiCad 10.0.8 DRC violations on all 29/29 boards), tracked in a separate CPU follow-up item and PR.

**Plan update, 2026-11-28, against main at `159c384`.** Functional-block floorplanning research
from `@yashiro_ld`'s EasyNMR rev8 post and KRT's `floorplan-intent` schema is folded into the
queued placement items without changing wave order (decision 40): item 42 also reads KiCad
groups and schematic sheet paths, item 46 adds an optional declarative block-floorplan input
with soft regions, `keep_away` and pre-placement feasibility checks, item 47 generalizes
regions to named functional blocks with a deterministic SVG floorplan preview, and item 61 adds
a reference-free block-guided against flat placement A/B scored by full routing.
[Placement plan items](docs/PLAN.md#phase-l-added-on-2026-11-23-placement-with-thermals)

**Plan update, 2026-11-28, against main at `cbd8f73`.** The first HeyPCB follow-up is a KiCad
route preview with Apply and Discard. Item 63 uses item 52's changed pad groups to show which
connections a reroute gains or loses. Item 62 follows with selected-pad explanations and
shareable finding locations. The placement and power work gains an LED rotation test (61) and
a way to locate the limiting copper between a source and load (45).
[Route preview acceptance criteria](docs/PLAN.md#63-preview-a-route-in-kicad-before-applying-it)

**Status at 21:59 UTC on 25 November 2026.** Main at `d17de01` includes #116’s [raw routing speed graph](docs/RAW_SPEED.html). Cloudflare published the dashboard for this commit. [Cloudflare deployment](https://github.com/lfarrand/hyperroute/actions/runs/45708262111) · [Roadmap update](docs/NEXT_50.md#state-at-2159-utc-on-25-november).

**Raw speed review, 25 November 2026.** Start with repeatable PC timings. The [speed graph](docs/RAW_SPEED.html) shows the dependencies. The [review](docs/NEXT_50.md) accounts for all 50 earlier steps, including the Windows records since filed on #98.

**Status at 17:34 UTC on 25 November 2026.** Main at `eda4c9d` includes the StickHub ground-connectivity check after zone refill (#117). Glasgow retains the filed #98 result of 657/811 native connections. The nested pad alias found in review is a separate follow-up. #112 remains a draft after its [KiCad gate failed](https://github.com/lfarrand/hyperroute/actions/runs/45639094662/job/139292440608). The [roadmap update](docs/NEXT_50.md#state-at-1734-utc-on-25-november) records the refill evidence. The [dependency graph](docs/NEXT_50.html) and [numbered plan](docs/PLAN.md) give the prerequisites and acceptance criteria under the [standing rules](AGENTS.md).

**Dashboard update at 19:59 UTC on 25 November 2026.** Main at `af8e792` includes the roadmap and dashboard (#89). The Actions budget blocked Cloudflare publication. [Deployment run](https://github.com/lfarrand/hyperroute/actions/runs/45689886971) · [Roadmap update](docs/NEXT_50.md#state-at-1959-utc-on-25-november).

**Item 38 update, 2026-11-23, against main at `5e8046b`.** PC record `pc/0007` accounts
for 132 open on-board connections on the eight demos. KiCad excludes another 40 on
multichannel. All eight sessions match the plain run, with zero new DRC violations.
[Saved evidence](bench/sweeps/2026-11-23_item38-gap-report/README.md).

The pull request that completes a plan item, or that changes what is open, brings this page up to
date: it adds a dated note at the top and corrects whichever list the change touches. It runs
`python3 tools/plan_graph.py` for the counts and "Order of work".
`tests/python/test_briefs.py` fails unless these are current.

## What is merged

- **17–19 December 2026.** [The 19 merges after #266](https://github.com/lfarrand/hyperroute/compare/8f44be78...df0d7090)
  completed items 89–91, 97, 99–101, 172 and 173. Items 41, 81, 82, 84, 94, 96, 98 and 105
  have partial results. The other two changes set KiCad 10.0.9 for new work and publish
  the [autorouter comparison](https://github.com/lfarrand/hyperroute/tree/benchmark-results) after merges.

- [PR #260](https://github.com/lfarrand/hyperroute/pull/260) merged as `d9895e06`. It added Phases U and V and the KiCad release policy.

- Pull requests #1 to #58 are merged, except #41, which was closed. Since this page was first
  written: #54 (this page and its test), #55 (the plan revision: speed on the PC, item 35), #56
  (the A* hot path), #57 (a flaky test on macOS) and #58 (the grid and serial hot path). #61
  (plan item 35, the #58 A/B below, and `ctest --parallel 8` in every CI job and in the build
  instructions) merged on 2026-11-22 as `a5507d8`. #59 and #60 were closed, their content in #58.
  #63 (item 27) merged on 2026-11-22 as `2e0fb79`, #62 (the claim on item 9) as `cf4e3f9`,
  #64 (item 34's code and tests) as `0f5a64a`, #65 (item 34's PC measurement and plan result)
  as `fb846e3`, #67 (plan item 9: the obstacle-aware heuristic, with PC record `pc/0002`) as
  `354b529`, #66 (plan item 10: remember the class nets' static tests, with PC record
  `pc/0003`) as `ea758fa`, #68 (plan item 33: counts 2 and 3, both ruled out) as `a29d38c`, and
  #70 (plan item 11: opt-in `--global-route`, with PC record `pc/0004`) as `9ecbdb9`. Plan item 30
  (integer/fixed-point search costs, measured on Lee's PC and recorded as not kept) landed in #74 at `54edc04`.
- **#59's and #60's content came in with #58.** #59 is the `segments_intersect` tests and this
  page's refresh; #60 runs the coverage job's tests with `ctest --parallel 8` (its test step took
  3m39 on #60's own run against 15m01 serial on `main`'s run of the same commit, with the same 193
  tests and the same 97% of lines covered). #60's branch was merged into #59's and #59's into
  #58's, on Lee's instruction, so that one merge lands all three; #59 and #60 were then closed.
- **#56 and #58 are speed-ups from another agent, outside the plan's items.** The plan's section
  1, "2026-11-21, night", says what each changed and in whose files, and items 9, 10, 13, 14, 27
  and 34 open with a note on what changed under them.
- PRs #69 and #72–86 have merged. These include the quoted-pin reader fix, the PC build experiments, the planner re-test, the first-pass and speculative repair options, the convergence screen, off-board accounting, the differential study, the expanded corpus and the placement plan. #73 delivered second chance and repair; endgame and clean-up remain open.
- All eight required [CI jobs](https://github.com/lfarrand/hyperroute/actions/runs/45213133376) passed on `9557422`. At that review the most recent successful [full gate](https://github.com/lfarrand/hyperroute/actions/runs/45196127641), [incremental gate](https://github.com/lfarrand/hyperroute/actions/runs/45186592547) and [planner gate](https://github.com/lfarrand/hyperroute/actions/runs/45176429223) ran at `ffc7c38`, `d765692` and `00c7c6f` respectively.
- **Item 37** closed in #88 (`5e8046b`). The reader fix merged in #78 (`e5ae357`). The recovered coldfire net brings KiCad to 517/534
  by default and 533/534 with the planner, with zero new violations in both runs. All seven
  other sessions match byte for byte. Router and KiCad open counts agree on all eight demos.
  The default and planner gates carry the new floors.
  [Evidence](bench/sweeps/2026-11-22_item37-quoted-pin/closeout/README.md).
- At `713f881e` (2026-12-16 consolidated sprint closeout, post-PR `#258`) the plan has **126 items**: **78 done** (1–4, 6, 8–16, 18, 19, 21–40, 42–80, 85–87), **6 in progress** (7, 17, 81, 82, 83, 84), **41 open** (20, 41, 88–126) and **1 blocked** (5). Merging an experiment or partial pass leaves its acceptance work open where the item says so.
- **Merged 15–16 December (`#205`–`#258` plus reopened `#179`, bringing `main` to `713f881e` — 55 PRs merged since `c76daf1b`, 113 PRs in the Dec 13–16 sprint):**
  - *Default promotions, completeness & PC records (`KiCad 10.0.9`, `0/29` new DRC):* `#252` (`8d88aa04`, Step `S12` `M = 40M` sequential negotiation stop rule `yield_w4_m40M_p10` + `pc/0022` / `krt-boards/0015`), `#254` (`70dd1357`, Step `S8` / item `64` `--wide-batch` default + `--no-wide-batch`, `pc/0023` `2,783/2,835` in `104.30 s` [`2.46×` vs `pc/0022`] & `krt-boards/0016` `3,892/4,688` in `221.32 s` [`2.55×`]), `#255` (`664f6df4`, Step `C9` / item `15` `--escape-planner` default + KiCad `10.0.9` 1 nm RoundRect QFP fix `eb6850dd`, `pc/0024` `2,803/2,835` with `coldfire 534/534` & `video 1,432/1,458` + `krt-boards/0017`), `#235` (`bea368c7`, Step `K2` Cause #3 fine-pitch pad access -> `+40` KRT to `3,932/4,688`, `pc/0025` & `krt-boards/0018`), `#239` (`90aaee99`, Steps `C4`/`C5` items `14`/`53` witnessed-neighbourhood & bounded multi-tree regional repair, `pc/0026` & `krt-boards/0019`), and reopened `#179` (`e11bff3e`, Step `S2` merged per Lee's 2026-12-16 approval for `-89.7%` tree visits / `-92.4%` `dist_to_pad` / `-94.6%` FastDiv / `-99.95%` reallocs; byte-identical).
  - *Automatic Power Planes & KRT parity (items `17 [W1–W3]`, `55`, `65`–`72`):* `#208` (`a7a70aef`, Step `W2` IPC-2152 ampacity estimator), `#210` (`c1a0c8af`, `--auto-planes`, split planes, `--plane-share`, native KiCad 10 zone I/O), `#222` (`bf3faddc`, `pico-ice` & `ESP32-C3-DevKit-Lipo` validation), `#225` (`ab1284d6`, IPC-2152 sizing, multi-via taps, stitching/return vias, `--obstacle-zones`, post-refill thermal auditor), `#240` (`c72a115f`, power-planes P0-1..P2-7 hardening), `#217` (`134dafe5`) & `#231` (`2bbd17b9`, item `65` full native I/O & 29-board round-trip parity), `#218` (`da91e283`) & `#246` (`f14cf8ed`, item `66` blind/buried/micro-via & via-in-pad), `#214` (`3ba1acdc`) & `#249` (`6d706696`, item `67` `.kicad_dru` resolver, Kelvin & fab-tier ladder), `#215` (`d95ddd92`, item `69` single-ended & bus delay matching), `#223` (`5a6b2f42`, Step `R6` / item `55` `--escape-lanes`), `#224` (`cbfd5814`) & `#248` (`2ac4c37c`, item `70` bus corridors, `User.*` guides, BGA/QFN escape parity & Hungarian pin swap), `#216` (`360f8714`), `#227` (`883eb01e`), `#247` (`0c16be22`) & `#219` (`10426192`, item `71` stackup impedance, SI/hygiene audit, teardrops, verdict engine & SVG/HTML visual diff), `#220` (`e0118061`) & `#221` (`b8b6a21b`, item `72` JSON routing plan orchestrator & 8-tab IPC plugin parity), and `#251` (`cc77bd42`, unified CLI wiring & `PlacerMode::Missing` legalization fix).
  - *Placement with thermals & harness/UX (items `18`, `42`–`49`, `61`, `85`–`87`):* `#212` (`8a723a95`, Step `P4` / item `18` SWIG-free `tools/kicad_noswig.py`), `#207` (`6014c36e`, Step `P5` / item `85` `--live` viewer), `#209` (`06a74542`, Step `P6` / item `86` atomic checkpoints, graceful stop, watchdog & `--initial-session`), `#226` (`405da094`, Step `C12` / item `87`), `#233` (`a246bffe`, item `42`), `#241` (`984a41a6`, item `43`), `#242` (`b6caad66`, item `44`), `#234` (`21298e68`, item `45`), `#237` (`0575ea92`, item `46`), `#236` (`23ab36c1`, item `47`), `#244` (`8f22ce48`, item `48`), `#250` (`92513140`, item `49`), and `#238` (`cd9c75dd`, item `61` zero-SWIG `tools/placement_eval.py`).
  - *Phase P compute, qualification & plan audits (`#205`, `#206`, `#211`, `#213`, `#228`–`#230`, `#232`, `#243`, `#245`, `#253`, `#256`–`#258`):* `#205` (`ba4e2653`, Step `S14` `1×–16×` tiled `video`), `#206` (`2b2626d5`, 2026-12-15 reconciliation), `#211` (`c88f3d31`, `MC7`), `#213` (`4b9bb85c`, `MC8`), `#228` (`13e3c5ff`) + `#232` (`59f4e238`) + `#245` (`9f347dd3`, `MC9` RND portals, paged-scratch worker cap & parallel endgame), `#229` (`8567a786`, `MC10` Track B CDCL/UNSAT-core), `#230` (`48965497`, `GPU1` Phase 1 MIS engine), `#243` (`6dce7a0a`, `GPU2` Phase 1 `CERT`/`GAP-LA`), `#253` (`7eaea6f0`, Phase R items `88–97`), `#256` (`b95aeeaf`, Phase S items `98–115`), `#257` (`8e464e2d`, Phase T items `116–126`), and `#258` (`713f881e`, exclusive Step M2 qualification for `MC7`, `MC8`, `main --parallel-astar`, and 29-board Step `C12`).
- **Merged 15 December afternoon (#202–#204, bringing `main` to `c76daf1b` — 58 PRs merged since 13 December; plus PR #205 Step S14):** #202 (`5d1b3154`, CI speedup: ccache + Ninja, 4-shard Catch2, dynamic `ctest`, parallel Python coverage), #203 (`7e99333f`, docs reconciliation through #201 + Phase P items 79–84), #204 (`c76daf1b`, Step S13 / Plan item 11 48-run exclusive M2/M3 re-measurement of `--global-route` vs default on all 8 KiCad demos: `video` `1.621×` faster at `-6` routed, `coldfire` `0.505×` / `-7`, `interf_u` `0.439×` / `+1`, `0` new DRC; default promotion NO-GO, opt-in kept as-is, closing item 11), and #205 (`ba4e2653`, Step S14 / Plan item 31 `1×–16×` synthetic tiled `video` two-level scaling with `0` new DRC on `17/17` boards and verified multilevel literature, closing item 31 / Step S15 **NO-GO** on a 3rd coarse level with `N` left unset).
- **Merged 15 December (#197–#201, bringing `main` to `76149457` — 55 PRs merged since 13 December):** #197 (`340bbf01`, plan/status/benchmarks/roadmap reconciliation through #196), #198 (`ab7b391f`, Step K2 Cause #2 `plan_no_terminal_pad_access()` + wide-class neck-down propagation with exclusive-slot PC records `pc/0021` [`2,798/2,835`, `1,309` vias, `388.73 s`, `0` new DRC] and `krt-boards/0014` [**`3,951/4,688`**, **`+102`** vs `krt-boards/0011`, `10/21` KRT boards complete including `tigard 290/290`, `haasoscope +28`, `rp2350 +25`, `watchy +19`, `orangecrab +7`, `no-terminal` opens cut `202 -> 41` [`-79.7%`], `0` new DRC across all 29/29 boards]), #199 (`d22b3b3d`, Step MC6(a) / Plan item 78 Zen 5 AVX-512 / AVX2 SoA exact-copper clearance in `src/exact_copper_simd*` with runtime CPUID + OS `XGETBV` dispatch, `29/29` default + `2/2` `--wide-batch` SHA-256 bit-identical, `2.75×–6.35×` kernel micro-screen, merged under Lee's relaxed memory/architecture keep criterion — completing item 78 alongside MC6(b) `#195`), #200 (`76149457`, Step MC5 / Plan item 77 single-CCD `Q=8` sharded-ownership deterministic parallel A* gated behind opt-in `--parallel-astar` [default OFF, `100%` SHA-256 bit-identical on default and plain `--wide-batch`, restoring `video --wide-batch` `1,420/1,458`], `par_spin_wait` backoff + `hardware_concurrency()` cap + safe Windows CCD pinning, `2.57×–3.23×` pure A* on solo `>= 100K` searches, `1.26×–1.46×` faster `endgame` on heavy `--wide-batch` boards, `1t == 4t == 8t == 32t` deterministic, `0` new DRC — completing item 77 and all 6 Phase O items 73–78), and #201 (`c79bdf73`, 210-run exclusive Step M2 qualification report for `#199` and `#200` under `bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification/`).
- **Merged 14–15 December (#187–#196, bringing `main` to `fe54818a` — 50 PRs merged since 13 December):** #187 (`7d131e35`, Steps S9/S10/MC1 `--wide-batch` `1t–32t` scaling on `video` and `coldfire`: `video` negotiation `5.01×` at `8w` / `5.86×` at `16w`, `-31.6%`/`-41.5%` vs `4w` PASS, `-36.57%` exp; exposed `39%–41%` serial `layer-change reroute`), #188 (`4c5cd566`, plan/status/roadmap reconciliation through #186 + Phase O items 73–78), #189 (`22f3de25`, Step MC4 / Plan item 76 offline Read-Set TLS replay screen **NO-GO** on `0/3` targets, `tools/tls_replay.py` 99% coverage archived), #190 (`59d8b892`, Step MC2 / Plan item 74 parallel `layer-change reroute` via `RepairOverlay`), #191 (`f296b042`, Step S7 / Plan item 64 cutout edge-clearance DRC fix `0/29` new DRC + `+33` `--wide-batch` routed connections recovered, `7/8` demos at/above default, signed 9-board trade list for Step S8), #192 (`9476c0f0`, Step C8 / Plan item 15 selective 4-sided hollow QFP escape planning + `gap <= w_def_` + dead-end 1-layer via omission: `coldfire 534/534`, `video 1,435/1,458` `+6` / `-320` vias / `-57.41%` exp vs C7, 8-demo vias `+10.92% <= +15%`, `haasoscope` completes, `0` new DRC), #194 (`842c6d68`, exclusive M2 PC timing qualification: MC2 **PASS** `2.56×` at `8t` on both `video` and `coldfire`; re-scored Step S10 full late `2.11×` `video` / `2.54×` `coldfire`, closed short; `video` `--wide-batch` `4.40×` / `64.43 s`; rejected initial pure-paged MC3 `+6.97%–7.41%` `1t` overhead), #195 (`924e203b`, Step MC6(b) / Plan item 78 opt-in deterministic `--portfolio N` closing `+40` additional KiCad-clean connections across 11 boards with `0` new DRC and `1t==8t==16t` SHA-256 identity — `4.0×` over kill bar), #196 (`2b50986d`, exclusive M2 PC qualification: Step M3 Step 10 separate-day `2026-12-15` check **PASS** `interf_u +16.82%` 3/3 and `coldfire +16.05%` 3/3 `0.87%` spread closing M3; Hybrid MC3b **KEEP** `<= 3%` `1t` PASS on 4/4 boards, `video` `2 GiB` `4w->16w` `1.41×` / `-29.01%` `93.01 -> 66.03 s` at `2.62×` less RAM; Step C8/C9 `video` A/B **`1.189×`** completing 3/4 Step C9 scorecard for Lee), and #193 (`fe54818a`, Step MC3 / Plan item 75 hybrid `32×32` tile-paged per-worker A* scratch with zero-overhead flat dispatch and `recycle_warm()`).
- **Merged 14 December (#183, #164, #157, #184, #185, #186, bringing `main` to `c818e5cb`):** #183 (`7925affa`, plan/status/roadmap reconciliation through #168), #164 (`652045bc`, Step C3 / Plan item 39 clean-component retention and bounded exact-hard starved clear-path recovery, `+23` KiCad-verified connections across 29 boards [`+6` demos, `+17` KRT vs `krt-boards/0009`], `pc/0017` and `krt-boards/0010`, `0` new DRC), #157 (`73110c89`, Step C6 / Plan item 16 `#112` via-rise explanation, 4-tier via reduction `-273` vias across 29 boards, 4-stage `pull_tight`, `#144` copper audit, `pc/0018` and `krt-boards/0011`, `0` new DRC), #184 (`3ee6f87c`, Step S5 `--wide-batch` 29-board PC record `pc/0019` and `krt-boards/0012`, `29/29` `1t==8t==32t` SHA-256 PASS, interleaved `video` `2.73×`, flagged `watchy` 6-DRC blocker and 10 floor drops), #185 (`db388ae7`, Step M3 steps 7–9 78-run CCD1 pinning sweep winning 14/15 rounds per core across `interf_u`/`coldfire`/`video` [`+5.3%` to `+15.3%`], cutting `coldfire` spread `5.4×`, and deploying opt-in `tools/ab_bench.py --pin-main-cpu`), and #186 (`c818e5cb`, Step C7 / Plan item 29 `--escape-planner` 29-board record `pc/0020` and `krt-boards/0013`: `coldfire 534/534` PASS, fails `video` time `2.60×` slower, `+36.82%` demo vias, `watchy` 7 DRC and `haasoscope_pro_max_test` `1,200 s` timeout; Step C8 `pad_map.json` saved).
- **Merged 13–14 December (#146–#182, bringing `main` to `33ab055b`):** #148 (H1 briefs), #156 (H2 dashboard), #161 (C2 / item 40 closeout), #165 (M1 large-page refusal 1450), #150 (D1 / item 56 native KiCad I/O), #151 (E1 / item 50 net/pad scorer), #158 (D2 / item 57 coupled diff pairs), #159 (E3 / item 52 pad-group diff), #170 (D3 / item 58 diff delay & signed skew), #162 (P2 / item 63 KiCad route preview), #173 (D5 / item 60 local skew tuning), #163 (D4 / item 59 offline meander validation), #160 (E4 / item 54 held-out native corpus), #153 (E2 / item 51 paired bench resume), #154 (K1 1,045-open KRT cause ledger), #152 (H5 bounded clearance memory), #172 (P3 / item 62 why-pad-open & native fact verification), #149 (H4 issue #139 DSN limits & padstack drill errors), #167 (E5 TraceMaker demos split), #147 (C1 43-open demo cause ledger), #155 (R5 via hole-spacing verifier), #166 (R4 exact pad-contact interval), #169 (K3 / decision K4 Phase N items 65–72 & TopoR decision 41), #171 (S11 negotiation tail pricing), #174 (M2 unified PC timing protocol, `0.366%` spread on `video`), #175 (M5 post-#112 CPU profile), #176 (R2 gridless window replay & R7 GPU no-go), #177 (R1 conflict-graph replay no-go), #178 (R3 four cheap screens — Screen 3 contested-exit trunk check earns prototype), #146 (S6 parallel rip-up repair under `--wide-batch`), #181 (S1 exact-copper spatial index, `1.525×` across 29 boards), #180 (S3 base-16 inline-min `RadixHeap`, `1.038×` across 29 boards), #182 (S4 29-board qualification — KEEP S1 & S3, REJECT S2 #179 closed), and #168 (K2 Cause #1 boxed-in SMD/BGA pad access, `+190` KRT routed, `pc/0016` and `krt-boards/0009`).
- **Default results on 16 December.** Records [pc/0026](bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json) and [krt-boards/0019](bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json) use `69c26b7` (PR #239).
  The run used KiCad 10.0.9 and ordinary pages in an exclusive PC slot under Step M2.
  KiCad counted 2,803 of 2,835 demo connections and 3,932 of 4,688 KRT connections.
  No board had a new DRC violation. See the [16 December results](docs/BENCHMARKS.md) for the other measurements.
  The earlier `pc/0004` record uses a different total and compares global routes with `pc/0003`.
- **Merged 23–25 November (#87–#117):** #87 (first KRT PC baseline), #88 (item 37), #89 (50-step roadmap and dashboard), #90 (item 13 endgame trace), #91 (item 29 PC planner record), #92 (KRT DRC inventory), #95 (glasgow terminal trace), #96 (ulx3s DRC reproduction), #98 (explicit DSN pad deduplication), #100 (local pad clearance), #101 (item 38 open-connection classifier, done 2026-11-23), #102 (Windows benchmark timeouts), #103 (Specctra keepout window cutouts), #104 (footprint copper and solder-mask obstacles), #105 (item 40 35-case audit), #106 (item 39 budget audit), #107 (tiled video inputs), #108 (power current contract), #109 (item 16 prep), #110 (item 14 rollback screens), #111 (item 12 corridor ceiling), #114 (`tools/hidden.py`), #115 (Lee's first private board trial) and #117 (StickHub zone-refill ground check).
- **Merged 25 November to 1 December, in order (to `6c31837`):** #116, #119, #99, #120, #121, #122, #124, #125, #93, #97, #94, #123, #126, #118 (item 19 GPU spike, done 2026-11-28 as no-go), #128 (item 64 opt-in `--wide-batch`), #130, #132 and #137.
- **Merged 1 to 13 December, in order (bringing `main` to `25380761`):** #136 (`c6e4e80`, 1 December roadmap update), #138 (`da2ba4c`, reject out-of-range DSN lengths and saturate grid cell casts), #133 (`c95189e`, Vulkan ray-query clearance index confirming item 19 no-go), #127 (`5d88be7`, functional-block floorplanning plan), #131 (`48148a8`, TraceMaker benchmark integration), #140 (`0519f75`, align coldfire planner floor with deduplicated pad count), #141 (`1a2f272`, 50-step roadmap through TraceMaker), #142 (`86ce6b1`, faster Clang `llvm-cov` coverage job with Catch2 sharding), #113 (`d65d7b4`, item 16 bounded via reduction; `pc/0014`, `krt-boards/0007`), #112 (`95482ad`, item 40 step 20 exact rim confirmation and `+2m` bloat removal; `pc/0015`, `krt-boards/0008`), #134 (`fae8640`, main-thread affinity and Windows page-backing study on asynchronous `video`), #135 (`c419703`, gridless routing and whole-board speed research notes in `docs/GRIDLESS_ROUTING_RESEARCH.md` and `docs/PCB_ROUTING_SPEED_RESEARCH.md`), #143 (`679eccb`, 77-step queue in `docs/NEXT_STEPS.md` and graph in `docs/NEXT_STEPS.html`), #145 (`c42ad48`, archive of the 54 unmerged branches under `bench/sweeps/2026-12-13_unmerged-branches/` and 269 commits of the 51 shared-history branches in PR #145's head `354670e`) and #144 (`25380761`, routing clean-up audit metrics in `docs/PLAN.md`).
- Lee's decisions following the 2026-11-23 review: keep item 12 open for a different experiment and redirect item 11 toward recovering the lost connections; decision 28 (2026-11-22) settled running the other routers on the PC (now worded as settled in `AGENTS.md`).

## Order of work

The plan's section 4 gives the reasons, a note for some waves, the graph and the lanes.
`tools/plan_graph.py` writes this list. Start a free lane when its prerequisites and external conditions permit. Keep item 162 on hold.

<!-- plan_graph: begin order. Written by tools/plan_graph.py. Do not edit. -->

Beside the waves: item 7 in a separate visible editor session.
<!-- 7 -->
- **7** Plugin on the IPC API, with incremental modes (in progress).

1. **Wave 1.** Power, CPU limits and shared board data.
    <!-- 17 -->
    - **17** Pours and power nets (in progress).
    <!-- 81 -->
    - **81** Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals (in progress).
    <!-- 41 -->
    - **41** Every demo complete, or each open connection accounted for; then held by the gate (in progress).
    <!-- 82 -->
    - **82** uProf IBS miss profile, conditional manual AMAC state machine vs SMT, and bounded deterministic CP-SAT / UNSAT-core conflict repair (in progress).
    <!-- 206 -->
    - **206** Count waves, searches and phase times on StudyPC for GPU work (in progress).
    <!-- 526 -->
    <!-- 345 -->
    <!-- 421 -->
    <!-- 518 -->
    <!-- 430 -->
    <!-- 263 -->
    - **263** Give each process profile a version, its conditions and a source (in progress).
    <!-- 529 -->
    <!-- 284 -->
    <!-- 535 -->
    <!-- 144 -->
    <!-- 234 -->
    <!-- 255 -->
    <!-- 289 -->
    <!-- 296 -->
    <!-- 317 -->
    <!-- 319 -->
    <!-- 335 -->
    <!-- 395 -->
    <!-- 396 -->
    <!-- 407 -->
    <!-- 409 -->
    <!-- 416 -->
    <!-- 419 -->
    <!-- 446 -->
    <!-- 447 -->
    <!-- 449 -->
    <!-- 451 -->
    <!-- 455 -->
    <!-- 458 -->
    <!-- 460 -->
    <!-- 461 -->
    <!-- 464 -->
    <!-- 466 -->
    <!-- 479 -->
    <!-- 480 -->
    <!-- 489 -->
    <!-- 491 -->
    <!-- 492 -->
    <!-- 500 -->
    <!-- 503 -->

2. **Wave 2.** Negotiation, geometry and desktop foundations.
    <!-- 94 -->
    - **94** Post-smoothing clear-path recovery, regional GND co-negotiation, KiCad 10.0.9 escape parity and negotiable escape lanes (in progress).
    <!-- 417 -->
    <!-- 92 -->
    - **92** KiCad IPC plugin live-editor orchestration, native zone commit and non-blocking export (in progress; follows 7).
    <!-- 377 -->
    <!-- 418 -->
    <!-- 508 -->
    <!-- 513 -->
    <!-- 135 -->
    <!-- 274 -->
    <!-- 532 -->
    <!-- 523 -->
    <!-- 123 -->
    <!-- 300 -->
    - **300** Calibrate the inferred net weights on routed results (in progress).
    <!-- 146 -->
    <!-- 283 -->
    - **283** Make each benchmark record repeatable from a clean checkout (in progress).
    <!-- 287 -->
    - **287** Write a first-run tutorial with three example projects (in progress).
    <!-- 311 -->
    <!-- 423 -->

3. **Wave 3.** Search, zone contacts and repeatable checks.
    <!-- 519 -->
    <!-- 530 -->
    <!-- 171 -->
    - **171** Replay preview, cancellation and undo sequences (in progress; follows 92).
    <!-- 207 -->
    <!-- 525 -->
    <!-- 538 -->
    <!-- 218 -->
    - **218** Merge the open pull requests in a fixed order (in progress).
    <!-- 497 -->
    <!-- 426 -->
    <!-- 275 -->
    <!-- 547 -->
    <!-- 402 -->
    <!-- 84 -->
    <!-- 95 -->
    - **95** Large-board compute and memory scaling follow-ups (in progress; follows 81).
    <!-- 177 -->
    - **177** Check inferred branch currents against independent loads (in progress).
    <!-- 208 -->
    - **208** Bound tests on the CPU for wave tables and exact distance tables (in progress; follows 206).
    <!-- 313 -->
    - **313** Return a routed session to Altium and Allegro through their Specctra import (in progress).
    <!-- 333 -->
    - **333** Check the gap between package types against a named assembler profile (in progress; follows 263).
    <!-- 420 -->
    <!-- 432 -->

4. **Wave 4.** Edge clearance, electrical evidence and CPU fields.
    <!-- 527 -->
    <!-- 444 -->
    <!-- 367 -->
    <!-- 539 -->
    <!-- 509 -->
    <!-- 373 -->
    <!-- 321 -->
    <!-- 437 -->
    <!-- 453 -->
    <!-- 495 -->
    <!-- 20 -->
    - **20** v0.2 release (follows 7).
    <!-- 211 -->
    - **211** Run the explanation of unrouted pads in the worker pool, then as a GPU batch (in progress; follows 207).
    <!-- 212 -->
    <!-- 224 -->
    - **224** Make the route-identity job a required check after 20 green runs (in progress; follows 144).
    <!-- 257 -->
    <!-- 276 -->
    <!-- 285 -->
    - **285** Measure review time on machine routes against the designer's routes (in progress).
    <!-- 297 -->
    <!-- 431 -->
    <!-- 469 -->
    <!-- 487 -->
    <!-- 554 -->

5. **Wave 5.** Ports, placement and verified copper.
    <!-- 540 -->
    <!-- 520 -->
    <!-- 510 -->
    <!-- 537 -->
    <!-- 424 -->
    <!-- 429 -->
    <!-- 552 -->
    <!-- 83 -->
    <!-- 137 -->
    - **137** Signed and attested distribution: KiCad PCM package, Windows signing, macOS notarisation, SBOM and provenance (in progress; follows 7, 20).
    <!-- 232 -->
    - **232** Route the six large boards without a cap (in progress; follows 81, 95).
    <!-- 236 -->
    <!-- 237 -->
    <!-- 271 -->
    <!-- 280 -->
    <!-- 290 -->
    - **290** Measure and reduce the cost of custom rules for each search edge (in progress).
    <!-- 295 -->
    - **295** Keep one engine process for an editor session (in progress; follows 92).
    <!-- 433 -->
    <!-- 450 -->
    <!-- 555 -->

6. **Wave 6.** Transfer, access and performance checks.
    <!-- 542 -->
    <!-- 546 -->
    - **546** Test CPU vector instructions and GPU kernels for field updates (in progress; follows 540).
    <!-- 521 -->
    <!-- 428 -->
    <!-- 264 -->
    <!-- 213 -->
    <!-- 230 -->
    - **230** Connect power and ground pads in a BGA field before signal routing (in progress; follows 17).
    <!-- 249 -->
    - **249** Use the surface distance check when the router accepts a path (in progress).
    <!-- 260 -->
    - **260** Write each accepted swap as a change record that KiCad can apply (in progress).
    <!-- 273 -->
    <!-- 292 -->
    <!-- 303 -->
    <!-- 316 -->
    <!-- 323 -->
    - **323** Make before and after pictures when a pull request changes a route (in progress; follows 321).
    <!-- 384 -->
    <!-- 405 -->
    - **405** Accelerate large PEX transient SPICE with cross-GPU Vulkan compute and optional CUDA cuDSS (in progress).
    <!-- 422 -->
    <!-- 440 -->

7. **Wave 7.** Discontinuities, groups and refill acceptance.
    <!-- 515 -->
    <!-- 550 -->
    <!-- 179 -->
    <!-- 216 -->
    <!-- 258 -->
    <!-- 291 -->
    - **291** Record corridor profiles in the wide-batch path (in progress).
    <!-- 294 -->
    <!-- 298 -->
    - **298** Act on the IBS cache-miss profile (follows 82).
    <!-- 331 -->
    <!-- 397 -->
    <!-- 425 -->
    <!-- 427 -->
    <!-- 439 -->
    <!-- 442 -->
    <!-- 556 -->

8. **Wave 8.** Native input, accessible previews and revision checks.
    <!-- 522 -->
    <!-- 551 -->
    <!-- 553 -->
    <!-- 262 -->
    <!-- 279 -->
    - **279** Preview a suggested path that has marked conflicts, and never apply it (in progress; follows 273).
    <!-- 370 -->
    <!-- 441 -->
    <!-- 454 -->
    <!-- 463 -->
    <!-- 471 -->
    <!-- 476 -->
    <!-- 478 -->
    <!-- 486 -->

9. **Wave 9.** Default selection and design comparisons.
    <!-- 96 -->
    <!-- 225 -->
    <!-- 261 -->
    - **261** Swap complete differential pairs inside a declared group (in progress; follows 260).
    <!-- 391 -->
    <!-- 435 -->
    <!-- 438 -->
    <!-- 472 -->
    <!-- 482 -->
    <!-- 488 -->
    <!-- 490 -->
    <!-- 493 -->
    <!-- 494 -->
    <!-- 496 -->
    <!-- 505 -->
    - **505** Compare TopoR Lite on the PC with KiCad as the referee (in progress).
    <!-- 528 -->
    <!-- 557 -->

10. **Wave 10.** Release evidence and workbench integration.
    <!-- 524 -->
    <!-- 217 -->
    <!-- 226 -->
    - **226** Release v0.3 (follows 20, 92, 137, 218, 225).
    <!-- 265 -->
    <!-- 434 -->
    <!-- 443 -->
    <!-- 477 -->
    <!-- 483 -->
    <!-- 498 -->
    <!-- 533 -->
    <!-- 534 -->
    <!-- 536 -->
    <!-- 541 -->
    <!-- 545 -->
    <!-- 470 -->

11. **Wave 11.** Device results, electrical certificates and collaboration.
    <!-- 202 -->
    - **202** Apple Metal, NVIDIA CUDA and Intel GPU backends for surviving scoped-GPU kernels (follows 83, 84, 206, 207, 208, 211, 212, 213, 216, 217).
    <!-- 339 -->
    <!-- 350 -->
    <!-- 436 -->
    <!-- 452 -->
    <!-- 456 -->
    <!-- 475 -->
    <!-- 481 -->
    <!-- 484 -->
    <!-- 506 -->
    <!-- 507 -->
    <!-- 516 -->
    <!-- 543 -->

12. **Wave 12.** Delay, dense views and repair. No open items.
    <!-- 408 -->
    <!-- 465 -->
    <!-- 467 -->
    <!-- 485 -->
    <!-- 517 -->
    <!-- 531 -->
    <!-- 544 -->
    <!-- 549 -->

13. **Wave 13.** Placement, floorplan approval and refill repair. No open items.
    <!-- 468 -->
    <!-- 474 -->
    <!-- 501 -->
    <!-- 511 -->
    <!-- 514 -->
    <!-- 548 -->
    <!-- 569 -->

14. **Wave 14.** Rule limits, attached tracks and schematic preflight. No open items.
    <!-- 499 -->
    <!-- 504 -->
    <!-- 512 -->
    <!-- 570 -->

15. **Wave 15.** Group editing, conflict drafts and the version hold.
    <!-- 473 -->
    <!-- 502 -->
    <!-- 571 -->
    <!-- 162 -->
    - **162** Move to KiCad 11.0.0 when it is released: pins, harness, baselines and records (blocked; follows 311).

16. **Wave 16.** 3D EM cutouts, external solvers and field-to-SPICE verification. No open items.
    <!-- 558 -->
    <!-- 559 -->
    <!-- 560 -->
    <!-- 561 -->
    <!-- 562 -->
    <!-- 563 -->
    <!-- 564 -->
    <!-- 565 -->
    <!-- 566 -->
    <!-- 567 -->
    <!-- 568 -->

17. **Wave 17.** Sparse CPU factors for linear circuits. No open items.
    <!-- 572 -->
    <!-- 573 -->

18. **Wave 18.** Review-thread fixes, GUI CI checks and complex corpus baseline. No open items.
    <!-- 574 -->
    <!-- 575 -->
    <!-- 576 -->
    <!-- 577 -->
    <!-- 578 -->
    <!-- 579 -->
    <!-- 580 -->
    <!-- 581 -->
    <!-- 582 -->
    <!-- 583 -->
    <!-- 584 -->
    <!-- 585 -->
    <!-- 591 -->
    <!-- 592 -->
    <!-- 593 -->
    <!-- 594 -->

19. **Wave 19.** Local circuit advice and sparse circuit diagnostics.
    <!-- 586 -->
    <!-- 587 -->
    - **587** Explain a circuit match with an offline local language model (in progress; follows 409, 441, 586).
    <!-- 588 -->
    - **588** Check local model updates on independent circuit projects (in progress; follows 586, 587).
    <!-- 589 -->
    <!-- 590 -->

20. **Wave 20.** Backplane deep-refresh fabrication and editor clearance checks. No open items.
    <!-- 595 -->
    <!-- 596 -->
    <!-- 597 -->

21. **Wave 21.** Cross-EDA competitor gap checks, reuse, release, DFM/DFT, RF, MCAD and production panels. No open items.
    <!-- 598 -->
    <!-- 599 -->
    <!-- 600 -->
    <!-- 601 -->
    <!-- 602 -->
    <!-- 603 -->
    <!-- 604 -->
    <!-- 605 -->
    <!-- 606 -->
    <!-- 607 -->
    <!-- 608 -->
    <!-- 609 -->
    <!-- 610 -->
    <!-- 611 -->
    <!-- 612 -->
    <!-- 613 -->
    <!-- 614 -->
    <!-- 615 -->
    <!-- 616 -->
    <!-- 617 -->
    <!-- 618 -->
    <!-- 619 -->

22. **Wave 22.** Local AI, neural routing guidance, device selection, and Prompt-to-PCB Studio.
    <!-- 620 -->
    <!-- 621 -->
    <!-- 622 -->
    <!-- 623 -->
    <!-- 624 -->
    <!-- 625 -->
    <!-- 626 -->
    <!-- 627 -->
    <!-- 628 -->
    <!-- 629 -->
    <!-- 630 -->
    <!-- 631 -->
    <!-- 632 -->
    <!-- 633 -->
    <!-- 634 -->
    <!-- 641 -->
    - **641** Discover and qualify AMD XDNA and Intel Core Ultra NPUs on Windows and Linux (in progress; follows 621, 622).
    <!-- 642 -->
    <!-- 643 -->
    <!-- 644 -->
    <!-- 645 -->
    <!-- 646 -->
    <!-- 647 -->

23. **Wave 23.** Multi-regime SPICE solvers and Cross-EDA Parity Round 2 specialist signoff. No open items.
    <!-- 635 -->
    <!-- 636 -->
    <!-- 637 -->
    <!-- 638 -->
    <!-- 639 -->
    <!-- 640 -->
    <!-- 648 -->
    <!-- 649 -->
    <!-- 650 -->
    <!-- 651 -->
    <!-- 652 -->
    <!-- 653 -->
    <!-- 654 -->
    <!-- 655 -->
    <!-- 656 -->
    <!-- 657 -->
    <!-- 658 -->
    <!-- 659 -->
    <!-- 660 -->
    <!-- 661 -->
    <!-- 662 -->
    <!-- 663 -->
    <!-- 664 -->
    <!-- 665 -->
    <!-- 666 -->
    <!-- 667 -->
    <!-- 668 -->
    <!-- 669 -->
    <!-- 670 -->
    <!-- 671 -->
    <!-- 672 -->
    <!-- 673 -->
    <!-- 674 -->
    <!-- 675 -->
    <!-- 676 -->
    <!-- 677 -->
    <!-- 678 -->
    <!-- 679 -->
    <!-- 680 -->
    <!-- 681 -->
    <!-- 682 -->
    <!-- 683 -->
    <!-- 684 -->
    <!-- 685 -->
    <!-- 686 -->
    <!-- 687 -->
    <!-- 688 -->
    <!-- 689 -->
    <!-- 690 -->
    <!-- 691 -->
    <!-- 692 -->
    <!-- 693 -->
    <!-- 694 -->
    <!-- 695 -->
    <!-- 696 -->
    <!-- 697 -->
    <!-- 698 -->
    <!-- 699 -->
    <!-- 700 -->

24. **Wave 24.** FDTD drift gates, non-pad artwork, dual-limit DRC, schematic overview LOD, and manual-first legends. No open items.
    <!-- 701 -->
    <!-- 702 -->
    <!-- 703 -->
    <!-- 704 -->
    <!-- 705 -->

25. **Wave 25.** PCB and discrete antenna design, matching, 3D radiation, MIMO, and regulatory pre-screening. No open items.
    <!-- 706 -->
    <!-- 707 -->
    <!-- 708 -->
    <!-- 709 -->
    <!-- 710 -->
    <!-- 711 -->
    <!-- 712 -->
    <!-- 713 -->
    <!-- 714 -->
    <!-- 715 -->
    <!-- 716 -->
    <!-- 717 -->
    <!-- 718 -->
    <!-- 719 -->
    <!-- 720 -->
    <!-- 721 -->
    <!-- 722 -->

26. **Wave 26.** Ambient-first HUD, verification scorecard, 3D telemetry, and preflight co-sim. No open items.
    <!-- 723 -->
    <!-- 724 -->
    <!-- 725 -->
    <!-- 726 -->
    <!-- 727 -->
    <!-- 728 -->
    <!-- 729 -->
    <!-- 730 -->
    <!-- 731 -->
    <!-- 732 -->

27. **Wave 27.** Local AI First-Class UX engines and provenance ledger. No open items.
    <!-- 733 -->
    <!-- 734 -->
    <!-- 735 -->
    <!-- 736 -->
    <!-- 737 -->
    <!-- 738 -->

28. **Wave 28.** High-speed path exchange, electrical checks and dense-board editing.
    <!-- 739 -->
    <!-- 740 -->
    <!-- 741 -->
    <!-- 742 -->
    <!-- 743 -->
    <!-- 744 -->
    <!-- 745 -->
    - **745** Measure and gate shove and live rule latency on a dense ten-layer board (in progress; follows 597, 648, 655, 656).
    <!-- 746 -->
    <!-- 747 -->

29. **Wave 29.** Local AI live runtime, .hrpack bundles, ambient coach, and desktop HUD. No open items.
    <!-- 748 -->
    <!-- 749 -->
    <!-- 750 -->
    <!-- 751 -->
    <!-- 752 -->
    <!-- 753 -->
    <!-- 754 -->

30. **Wave 30.** Bundled AI worker, native PDF extraction, spatial tools, and engineering workflows. No open items.
    <!-- 755 -->
    <!-- 756 -->
    <!-- 757 -->
    <!-- 758 -->
    <!-- 759 -->
    <!-- 760 -->

31. **Wave 31.** Live GUI-to-worker wiring, speculative/VLM worker, v6 sweeps, and KiCad plugin parity. No open items.
    <!-- 761 -->
    <!-- 762 -->
    <!-- 763 -->
    <!-- 764 -->
    <!-- 765 -->
    <!-- 766 -->

32. **Wave 32.** Quantized KV-cache, Slot-0 offload, and sparse MoE hardware planning. No open items.
    <!-- 767 -->
    <!-- 768 -->
    <!-- 769 -->
    <!-- 770 -->

33. **Wave 33.** PDF 1.5+ BOM indexer, schematic Copilot, runtime packaging, Watch Mode, and Go/No-Go dossier. No open items.
    <!-- 771 -->
    <!-- 772 -->
    <!-- 773 -->
    <!-- 774 -->
    <!-- 775 -->
    <!-- 776 -->

34. **Wave 34.** Phase CJ-CK full-surface AI wiring, Round 4 v7 training sweeps, and release qualification. No open items.
    <!-- 777 -->
    <!-- 778 -->
    <!-- 779 -->
    <!-- 780 -->
    <!-- 781 -->

35. **Wave 35.** GPU photorealistic render, EasyEDA full migration, Code-Mode 3D CAD, progressive MCP, GUI workflows, and XDNA2 NPU LLM provider. No open items.
    <!-- 782 -->
    <!-- 783 -->
    <!-- 784 -->
    <!-- 785 -->
    <!-- 786 -->
    <!-- 787 -->
    <!-- 788 -->
    <!-- 789 -->
    <!-- 790 -->
    <!-- 791 -->

36. **Wave 36.** Near Field Notes physics, protection, sensing, magnetics, aging, SI/RF, thermal, and measurement correlation. No open items.
    <!-- 792 -->
    <!-- 793 -->
    <!-- 794 -->
    <!-- 795 -->
    <!-- 796 -->
    <!-- 797 -->
    <!-- 798 -->
    <!-- 799 -->
    <!-- 800 -->
    <!-- 801 -->
    <!-- 802 -->
    <!-- 803 -->
    <!-- 804 -->
    <!-- 805 -->
    <!-- 806 -->
    <!-- 807 -->
    <!-- 808 -->
    <!-- 809 -->

37. **Wave 37.** First-class Local AI experience: lfarrand/llama.cpp runtime bundling, deterministic tool calling, v8 release qualification, canvas VLM/ghost co-design, datasheet RAG, and low-latency scheduling.
    <!-- 810 -->
    <!-- 811 -->
    <!-- 812 -->
    <!-- 813 -->
    - **813** v8 Option B multi-tier zero-regression qualification (Lite 1.7B, Fast 4B, Pro 8B, 30B-A3B MoE, Tier-2 GNN) on fresh Round 5 sealed panel and two-key offline Ed25519 .hrpack signing (follows 625, 634, 749, 766, 776, 778, 779, 810, 812).
    <!-- 814 -->
    <!-- 815 -->
    <!-- 816 -->
    <!-- 817 -->
    <!-- 818 -->
    - **818** Inspectable per-workspace local house-style memory UI, Auto-Fix preference reranking, and Item-634-gated idle Tier-3 LoRA adaptation (follows 632, 634, 753, 777, 813).
    <!-- 819 -->
    - **819** Sub-200 ms persistent Slot-0 board prefix warm-up, lossless Lite-to-Pro speculative draft-verify decoding, roofline silicon scheduling, and zero-interference GPU arbitration (in progress; follows 762, 767, 768, 769, 782, 791, 810).
    <!-- 820 -->
    <!-- 821 -->

38. **Wave 38.** Next-generation Local AI co-engineering: HW-to-FW pinmux/DTS, closed-loop datasheet subcircuit synthesis, autonomous Pareto optimizer, bench multimodal diagnosis, plain-English .kicad_dru authoring, cost-cliff optimizer, bring-up scripts, and air-gapped .hrvault memory.
    <!-- 822 -->
    <!-- 823 -->
    <!-- 824 -->
    <!-- 825 -->
    <!-- 826 -->
    <!-- 827 -->
    <!-- 828 -->
    <!-- 829 -->
    - **829** Private air-gapped .hrvault institutional memory indexing past boards, Rev A-to-B Git fixes, and proven golden sub-circuits with a transparent Local AI Trust Card (follows 634, 738, 753, 813, 818).

39. **Wave 39.** Cross-vendor silicon performance squeeze: Apple Metal 4 & M1-M5 SME/AMX, AMD RDNA3/4 Wave32 DPP/WMMA/BVH8 & Zen 5 3D V-Cache AVX-512/PGO, NVIDIA CUDA Graphs/OptiX/TMA, Intel Xe2 USM/XMX/NPU, long-tail LPT wave & parallel A*, and unified --calibrate-hw auto-tuner.
    <!-- 830 -->
    - **830** Apple Metal 4 unified compute/ML timeline, MTLResidencySet, Indirect Command Buffers, in-place BVH refit, and M5 cooperative_tensor acceleration (follows 202, 212, 213, 216, 546).
    <!-- 831 -->
    - **831** Apple Silicon M1-M5 CPU microarchitecture squeeze: ARMv9 SME/AMX Accelerate kernels, 128-byte cache-line alignment, P-core QoS capping, and default arm64 NEON exact-copper SIMD (follows 296, 297, 573).
    <!-- 832 -->
    - **832** AMD RDNA3/RDNA4 Wave32 DPP HIP reductions, Vulkan VK_KHR_ray_query in-place BVH8 refit, VK_KHR_cooperative_matrix WMMA, and ReBAR async compute/SDMA queue overlap (in progress; follows 83, 202, 212, 213, 216).
    <!-- 833 -->
    - **833** AMD Ryzen Zen 5 3D V-Cache dual-CCD straggler affinity, 512-bit AVX-512 8-neighbor A*/SpatialIndex/FP64 FDTD kernels, ThinLTO+PGO+BOLT release builds, and slab-safe 2 MiB large pages (in progress; follows 82, 298, 532, 546).
    <!-- 834 -->
    - **834** NVIDIA CUDA Graphs multi-wave and SPICE replay, OptiX custom-primitive hardware BVH refit, Hopper/Blackwell TMA streams, and cuDSS/AmgX/Tensor Core integration (follows 202, 216, 405).
    <!-- 835 -->
    - **835** Intel Arc Xe2 and integrated GPU squeeze: zero-copy shared USM, subgroup-16 specialization, XMX cooperative_matrix, Xe2 ray_query, mixed-precision FP32/FP64 refinement, and Core Ultra NPU offload (follows 202, 216, 405, 641).
    <!-- 836 -->
    - **836** Long-tail wave bottleneck elimination: deterministic LPT longest-net-first wave scheduling, intra-net parallel bidirectional bucketed A*, and pre-built per-wave class-occupancy bitplanes (follows 81, 95, 208, 290, 294).
    <!-- 837 -->
    - **837** Unified first-run hardware auto-calibrator (--calibrate-hw) selecting verified Class A/B/C/D CPU/GPU backends per board-size threshold with cached host profile and --report provenance (follows 202, 830, 832, 835).

40. **Wave 40.** First-class Local AI UX Wave 2: Ctrl+K Command Bar & radial micro-actions, mtmd VLM datasheet table/pinout/curve digitizer, living .hrintent.json drift guardrails, air-gapped whisper.cpp voice lab companion, Glass-Box verification strip with SQLite VACUUM compaction, adaptive Lite-to-MoE auto-router, and 4-specialist Design Review Room.
    <!-- 838 -->
    <!-- 839 -->
    <!-- 840 -->
    <!-- 841 -->
    - **841** Hands-free air-gapped offline lab voice companion (whisper.cpp) for probe-mode canvas zooming and timestamped .hrvault bring-up logging (follows 810, 825, 828, 829).
    <!-- 842 -->
    - **842** Glass-Box verification proof strip with one-click raw-evidence jumps and persistent Correct-and-Pin to .hrvault feedback with SQLite VACUUM zero-residual compaction (follows 588, 812, 829).
    <!-- 843 -->
    - **843** Invisible adaptive Local AI tier auto-router (Lite to Fast to Pro to MoE) with sub-20 ms complexity triage, mid-session cancel/escalation, and live VRAM-safe context/quantization scaling (follows 811, 813, 819).
    <!-- 844 -->
    - **844** Interactive 4-specialist offline Design Review Room (SI/EMC, Power/Thermal, DFM/DFA Cost, Firmware/Bring-Up) with accept/defer/waive triage and signed air-gapped HTML/PDF sign-off packet export (follows 815, 822, 827, 828, 829).

41. **Wave 41.** Clean-room routing/DRC verification, off-lattice SQP rescue, planar cut & in-memory zone refill, staggered diff crossover, placement optimality/closure, land-pattern/rule provenance, full KiCad 10 & Altium teardrop parity, and session/SRJ/stall-freeze UX.
    <!-- 845 -->
    <!-- 846 -->
    <!-- 847 -->
    <!-- 848 -->
    <!-- 849 -->
    <!-- 850 -->
    <!-- 851 -->
    <!-- 852 -->
    <!-- 853 -->
    - **853** Crowded-source search reversal (--crowded-source), 100k-expansion mid-search two-sided reachability abort, and deterministic per-search memory cap (--search-mem-mb) (follows 294).
    <!-- 854 -->
    <!-- 855 -->
    <!-- 856 -->
    <!-- 857 -->
    - **857** Declarative versioned component-rule catalogue with strict overrides and end-to-end per-instance evidence-to-measurement ledger (follows 598, 654, 817, 826, 840).
    <!-- 858 -->
    <!-- 859 -->
    <!-- 860 -->
    - **860** Neck-down max-length boundary splitting (--max-neck-mm), trace style linter, checked octilinear dogleg cleanup, and JSON-Pointer report back-links (follows 534, 598).
    <!-- 861 -->
    - **861** Stateful transactional session replay log, KiCad selected-region routing action, offline agent workflow skills, and shared-GPU VRAM admission/refusal back-off (follows 202, 295, 785, 819, 820).
    <!-- 862 -->

42. **Wave 42.** Altium Designer interactive unified-environment parity: non-modal Constraint Matrix & live query editor, 3D Z-axis inter-layer clearance, Multi-Channel Repeat()/Rooms/Copy Room Formats/Snippets, interactive loop removal & router GUI, instant 2D/3D drag collision & MCAD panel, GUI Output Jobs/Drawings/3D PDF, and ActiveBOM/local DbLib/Collab UI. No open items.
    <!-- 863 -->
    <!-- 864 -->
    <!-- 865 -->
    <!-- 866 -->
    <!-- 867 -->
    <!-- 868 -->
    <!-- 869 -->

43. **Wave 43.** Photorealistic hardware-RT GPU studio PCB path tracer: perspective thin-lens camera & Vulkan/Metal hardware RT, high-res clearcoat/copper-emboss/FR-4/silkscreen surface baking, auto STEP/VRML + smooth normals + solder fillets, AgX/OIDN + CLI/GUI studio dock, and local-LAN mobile render hub client.
    <!-- 870 -->
    <!-- 871 -->
    <!-- 872 -->
    <!-- 873 -->
    <!-- 874 -->
    - **874** Authenticated local-LAN studio render hub mobile/tablet browser client (iOS/Android progressive streaming via desktop GPU hub, touch orbit/focus-tap, QR/token auth, strict zero-internet verification) (in progress; follows 782, 873).

44. **Wave 44.** Cadence OrCAD X & Allegro X enterprise parity: reusable CSets/XNet passive discovery, dynamic phase HUD, AiDT/neck-down, <16 ms dynamic copper healing, 4-way DFA matrix & live DFx, programmable CAD extension platform, HDI via structures, scribble/trunk routing, SPICE WCA/optimizer, SI heatmaps, .hrpad editor, opt-in LAN co-routing, command console/strokes, and persistent property inspector.
    <!-- 875 -->
    <!-- 876 -->
    <!-- 877 -->
    - **877** Interactive multi-net auto-interactive delay and phase tuning studio (AiDT/AiPT) and coordinated pin-escape differential-pair width/gap neck-down (follows 408, 497, 600, 740, 860, 866, 876).
    <!-- 878 -->
    <!-- 879 -->
    - **879** Editable 2D/3D 4-way orientation DFA package-class spacing matrix (side/end/height tiers) and live interactive drag-time DFA clearance halos (follows 333, 608, 655, 863, 867).
    <!-- 880 -->
    <!-- 881 -->
    - **881** Clean-room programmable CAD extension platform: typed PCB/schematic DOM API, user-registered custom live DRC hooks, declarative scripted UI forms/wizards, and .hrscr command record/replay (follows 611, 655, 696, 859, 861, 863).
    <!-- 882 -->
    <!-- 883 -->
    <!-- 884 -->
    <!-- 885 -->
    <!-- 886 -->
    <!-- 887 -->
    <!-- 888 -->
    - **888** Precision CAD command-line console (x/y/ix/iy/iangle/pick), user-bindable funckey/alias macros, action recording, and configurable 2D mouse-stroke gestures (follows 440, 696, 700, 838, 861, 881).
    <!-- 889 -->

45. **Wave 45.** Siemens EDA (Xpedition & PADS / Valor NPI / HyperLynx) parity: Sketch Router Unpack/Planner, IPC-4761/DFSC/alternate-fit DFM, analytical Electrical DRC & ShareLists, IP export redaction, unified LAN Schematic+Constraint+PCB concurrency, 1-to-many adaptive reuse, CAM-Compare/AOI, Hazard Explorer, shared-return/PDN/PCIe7, byte/bit swizzling, top-down multi-board/cable channels, BCI-ROM/FMU/IDF3, offline supply-chain MSRI, and ReqIF/Central Library Governance.
    <!-- 890 -->
    <!-- 891 -->
    <!-- 892 -->
    - **892** Extended analytical Electrical DRC rule pack (IC-over-split, Power-to-GND stitching cap, edge-rate-to-period, exposed clock, board-edge shield via pitch, CMC/filter-to-connector), area scoping, portable ShareLists, and sandboxed custom 3D DRC rule SDK (follows 367, 598, 696, 743, 881).
    <!-- 893 -->
    <!-- 894 -->
    <!-- 895 -->
    <!-- 896 -->
    <!-- 897 -->
    <!-- 898 -->
    <!-- 899 -->
    <!-- 900 -->
    <!-- 901 -->
    <!-- 902 -->
    <!-- 903 -->

46. **Wave 46.** Kelvin v0.3.2 clean-room refresh parity: power-layer routing guard, live loopback GUI-attached MCP co-editing, hardened SPICE sandbox, View Only lock & rotated 2D viewport, daily editing ergonomics, per-layer routing directions, descriptive Undo & grouped missing-library repair, enclosure DFM matrix, build replay timeline, milestone tutorials, local Files/Git sidebar, multi-EDA keymaps, KiCad 11 schema preservation, and bidirectional Circuit JSON.
    <!-- 904 -->
    <!-- 905 -->
    - **905** Live loopback GUI-attached offline MCP co-editing protocol (if_revision concurrency, user_is_dragging lock, live here/person deltas, non-destructive canvas marks, named agent cursor + Follow, two-stage risky-edit guard, retained result_id slicing, and downward-only .hr-agent-policy cap) (follows 439, 785, 815, 861).
    <!-- 906 -->
    <!-- 907 -->
    <!-- 908 -->
    <!-- 909 -->
    <!-- 910 -->
    <!-- 911 -->
    - **911** Enclosure Code-Mode manufacturing-process DFM rule matrix (FDM/SLA/SLS/CNC/Metal/Silicone/Molding), CNC internal-corner cutter-radius verification, and bought/existing STEP PCB-drift audit (follows 443, 694, 784, 867).
    <!-- 912 -->
    <!-- 913 -->
    <!-- 914 -->
    <!-- 915 -->
    <!-- 916 -->
    <!-- 917 -->

47. **Wave 47.** Interactive Visual Design Time Machine for PCB, Schematic, and Setup history scrubbing, semantic change summaries, live diff overlays, reversible restore, and synchronized Before/After review. No open items.
    <!-- 918 -->

48. **Wave 48.** Native 3D full-wave FDTD material physics upgrade: causal copper surface-impedance/roughness loss, magnetic materials (μr > 1 and dispersive ferrites/absorbers), and broadband causal multi-pole Djordjevic-Sarkar dielectric dispersion.
    <!-- 919 -->
    - **919** Native 3D FDTD physical material fidelity: causal copper surface-impedance and roughness loss (SIBC + Hammerstad/Groisse/Huray), μr > 1 and dispersive magnetic materials, and broadband causal multi-pole Djordjevic-Sarkar dielectric dispersion with binary64 CPU/GPU parity (follows 538, 539, 540, 542, 543, 546).

49. **Wave 49.** First-Class Local AI Polish & Unified UX Wave 3: streaming worker & hover pre-computation, split trusted/untrusted tokenization & context compaction, unified calm UI shell, visual candidate carousel & editable plans, actionable abstention quick-fill, and offline pack lifecycle / laptop awareness (queued after Merge Train 30 lands).
    <!-- 920 -->
    <!-- 921 -->
    - **921** Trusted/untrusted split chat-framing tokenization inside hyperroute-ai-worker and deterministic board-fact context compaction for long multi-turn sessions (follows 620, 755, 767, 812, 813, 840).
    <!-- 922 -->
    - **922** Unified calm Local AI presentation shell: Quiet Canvas default, anchored inline canvas popovers, and single Co-Engineer drawer with synchronized Schematic/2D/3D/Datasheet cross-probing chips (follows 754, 780, 814, 816, 838, 842, 844).
    <!-- 923 -->
    - **923** Multi-option on-canvas Ghost Diff candidate carousel and editable Plan-to-Tweak-to-Apply checklists committed as atomic Local AI Time Machine transactions (follows 815, 824, 838, 842, 912, 918).
    <!-- 924 -->
    - **924** Actionable abstention quick-fill cards converting missing-data stops into 1-click .hrintent.json/.hrvault parameter entry and immediate deterministic re-verification (follows 812, 817, 829, 840, 842).
    <!-- 925 -->
    - **925** Plain-English offline .hrpack lifecycle manager with USB/LAN sideload and 1-click rollback, 3-second Check My AI Setup self-test/auto-repair, and battery/thermal-aware background throttling (follows 759, 810, 811, 818, 821, 843).

50. **Wave 50.** Ansys HFSS Full-Wave 3D EM Workstation Parity: Palace AMR/curvilinear/PROM fast sweeps, layered ECAD/hierarchical meshing, 3D FEM Eigenmode, 2D eigenmode Wave Ports & Modal/Terminal de-embedding, surface RWG-MoM/CMA, periodic Floquet/finite arrays, two-way RF electrothermal/CTE detuning, 3D EM Optimetrics/adjoint sensitivity, MPI/GPU Palace FEM, pyhyperem SDK, product-scale SBR, bent flex EM, Fields Calculator, and open black-box .hremcomp components.
    <!-- 926 -->
    <!-- 927 -->
    <!-- 928 -->
    <!-- 929 -->
    <!-- 930 -->
    <!-- 931 -->
    <!-- 932 -->
    - **932** Two-way RF electrothermal loss coupling and thermo-mechanical CTE detuning loop (RF surface/volume loss -> thermal T(x,y,z) -> sigma(T)/Dk(T)/Df(T) & CTE shift -> re-solved RF S(f) and delta-f0) (follows 560, 670, 671, 711, 901, 919, 926, 928).
    <!-- 933 -->
    <!-- 934 -->
    - **934** Deterministic multi-rank MPI, AMD HIP / NVIDIA CUDA GPU Palace FEM dispatch, and parallel frequency-chunk / Optimetrics variation orchestration (follows 546, 559, 560, 861, 926, 933).
    <!-- 935 -->
    - **935** PyAEDT-class clean-room offline Python EM/SI/PI automation SDK (pyhyperem) and opt-in local UDS/loopback IPC orchestration service (follows 558, 560, 561, 562, 651, 859, 881).
    <!-- 936 -->
    <!-- 937 -->
    <!-- 938 -->
    <!-- 939 -->

51. **Wave 51.** Continuum Multiphysics Packaging Reliability, Curated Materials, MQS Magnetics, Vibro-Acoustics & Blind Verification: unified offline materials DB, Class A/B/C solver eval + singularity/resonance guards, continuum via/TSV/package thermo-viscoelastic & build-stage FEM, transient Fickian moisture warpage, nonlinear/pulsed/interposer thermal FEM, 2D/axisym MQS eddy/shield/magnet FEM, piezo/MLCC-singing & enclosure acoustics, filled TSV RC, gasket/hole mechanics, composable dataset pipeline, and declarative op-log Play mode.
    <!-- 940 -->
    - **940** Unified offline multiphysics material property database with temperature/frequency/cure curves, provenance/license ledger, and fail-closed range diagnostics (follows 650, 671, 919).
    <!-- 941 -->
    <!-- 942 -->
    - **942** 2D/axisymmetric and 3D continuum thermo-mechanical, sequential bonding/cooling layer-activation bow, and Prony/WLF viscoelastic micro-mechanics FEM for vias, TSVs, solder joints, and package warpage (follows 662, 668, 669, 671, 940).
    <!-- 943 -->
    - **943** Transient Fickian moisture diffusion (w = C/C_sat continuity), multi-stage soak/bake schedules, and hygro-thermo-mechanical package/board warpage and reflow delamination screening (follows 669, 671, 676, 940, 942).
    <!-- 944 -->
    - **944** Nonlinear k(T), Stefan-Boltzmann radiative, and transient/pulsed Z_th(t) thermal FEM, spatial complex K/W thermal transfer matrices, and bump/interposer package thermal network extraction (follows 666, 668, 669, 670, 940).
    <!-- 945 -->
    - **945** Native 2D planar and axisymmetric magneto-quasi-static (MQS) eddy-current, coil proximity R_ac(f)/L(f), low-frequency shield-can leakage, and permanent-magnet retention/stray-bias FEM solver (follows 559, 560, 562, 610, 694, 713, 714, 731, 798, 940).
    <!-- 946 -->
    - **946** Electronics piezoelectric (termination-dependent admittance and Class-2 MLCC acoustic singing) and coupled enclosure acoustic cavity/vent/diaphragm vibro-acoustic FEM screening (follows 554, 556, 563, 670, 671, 694, 713, 784, 940, 942).
    <!-- 947 -->
    - **947** Concentric filled through-silicon via (TSV) axial resistance and barrier/thin-liner coaxial capacitance extractor for advanced package stacks (follows 559, 560, 669, 940).
    <!-- 948 -->
    - **948** Bounded elastomer gasket-squeeze contact and fastener/mounting-hole bearing-strain screening for PCB enclosures (follows 671, 694, 784, 940, 942).
    <!-- 949 -->
    <!-- 950 -->
    - **950** Declarative typed multiphysics study spec with hash-chained RFC 6902 reversible operation log, stage-level invalidation caching, and interactive parameter-slider Play exploration mode (follows 516, 558, 785, 923, 940, 949).

52. **Wave 52.** Post-DA Local AI Experience Wave 4 (queued once Phase DA lands): spatial lasso/probe-to-ask context & datasheet pinout overlay, sub-10ms deterministic zero-LLM fast path & cosmetic-edit prefix delta-invalidation, progressive Draft-Fast to Verify-Deep escalation, .hrstyle.json house rules & post-rejection rule capture + Git/Time Machine impact briefs, Design Review Board walkthrough, offline Bench Bring-Up fault-isolation copilot, pinned PDF thumbnail citations, and blast-radius ribbon / Privacy Lock inspector / crash-safe persistence.
    <!-- 951 -->
    - **951** Spatial lasso/region micro-snapshot AI context, live Probe-to-Ask measurement HUD chips, and side-by-side datasheet pinout vs. schematic/footprint overlay verification (follows 785, 839, 920, 922).
    <!-- 952 -->
    - **952** Instant sub-10ms deterministic zero-LLM fast-path board query router and semantic cosmetic-edit Slot-0 prefix delta-invalidation with KV compression tuning (follows 767, 768, 785, 843, 920, 921).
    <!-- 953 -->
    - **953** Progressive Draft-Fast to Verify-Deep multi-tier escalation pipeline with asynchronous non-blocking KiCad DRC, ngspice, and EM proof upgrades (follows 755, 842, 843, 920, 923).
    <!-- 954 -->
    - **954** Editable personal and team house-rules playbook (.hrstyle.json), 1-click post-edit/rejection rule capture into .hrintent.json, and offline Git/Time Machine change-impact auto-brief (follows 840, 914, 918, 922, 923).
    <!-- 955 -->
    - **955** Guided pre-tapeout Design Review Board walkthrough mode writing accepted fixes and reasoned waivers directly into Hazard Explorer (897) and Release Dossier (follows 724, 842, 897, 922, 923).
    <!-- 956 -->
    - **956** Offline post-fab Bench Bring-Up and fault-isolation copilot combining measured multimeter/scope readings, schematic topology, ngspice fault injection, and 2D/3D probe-pad highlighting (follows 825, 829, 906, 922, 924).
    <!-- 957 -->
    - **957** Pinned offline project datasheet and app-note PDF library with exact clipped page, table, and figure thumbnail citations directly inside the Co-Engineer drawer (follows 737, 839, 840, 922, 924).
    <!-- 958 -->
    - **958** Diff-first blast-radius ribbon with untouched-board dimming, clickable Privacy Lock sandbox inspector, crash-safe session persistence, and smooth low-spec VRAM yielding (in progress; follows 769, 811, 821, 920, 922, 923, 925).

53. **Wave 53.** HyperRoute 2030+ Formal Proofs, Hardware-Firmware-FPGA Lockstep, Proof-Carrying Layouts, Verifiable Circuit Crates, and Semantic Git Merge. No open items.
    <!-- 959 -->
    <!-- 960 -->
    <!-- 961 -->
    <!-- 962 -->
    <!-- 963 -->
    <!-- 964 -->

54. **Wave 54.** HyperRoute 2030+ Closed-Loop Physical Lab Digital Twin, Inverse-Physics Calibration, Optimal Panel Coupons, and Verifier-Guided Local AI Self-Improvement.
    <!-- 965 -->
    - **965** Air-gapped local bench instrument bus (USBTMC/USB-CDC/CMSIS-DAP/LXI/UVC IR), cross-instrument event-order alignment, live boundary-scan overlay, and AR optical-probe digital twin (follows 541, 566, 610, 725, 732, 798, 802, 825, 828, 956).
    <!-- 966 -->
    - **966** Closed-loop measured-to-simulated inverse-physics calibration (.hrcal.json Reality-to-Solver Loop) with Fisher parameter-identifiability guards (follows 541, 559, 568, 798, 802, 919, 926, 933, 940, 941, 944, 965).
    <!-- 967 -->
    - **967** Optimal minimal panel test-coupon designer statistically distinguishing competing fabrication etch, dispersion, and roughness process models (follows 606, 662, 678, 966).
    <!-- 968 -->
    - **968** Offline verifier-guided cross-tier distillation (Best-of-N STaR/ReST^EM + on-policy GKD) and RLVR/GRPO recursive self-improvement pipeline for local AI with anti-collapse sealed gates (follows 813, 814, 921, 952, 953, 954, 956, 957).

55. **Wave 55.** HyperRoute 2030+ Homotopy-First Delaunay Curvilinear Routing, 3D Distributed Passive/Magnetics Co-Synthesis, and Bounded-Damage Spatial Redundancy.
    <!-- 969 -->
    <!-- 970 -->
    - **970** Space-constrained 3D distributed passive, interleaved planar magnetics, and 40+ GHz broadband ESD T-coil copper co-synthesizer (follows 611, 668, 712, 795, 823, 864, 919, 926, 933, 944, 945).
    <!-- 971 -->

56. **Wave 56.** HyperRoute 2030+ Autonomous Bed-of-Nails Fixtures, Proof-Carrying Boundary-Scan, Zero-Spin Alternate Qualification, Reflow Meniscus Yield, and Right-to-Repair Cartridges.
    <!-- 972 -->
    - **972** Autonomous bed-of-nails mechanical test fixture CAD, FEM load-deflection/MLCC-strain (<500 ue) clamp solver, and 100%-autorouted pogo carrier PCB compiler (follows 345, 610, 644, 645, 671, 675, 682, 694, 784, 828, 942).
    <!-- 973 -->
    <!-- 974 -->
    - **974** Zero-spin physics-verified alternate-part qualification, firmware-invariant field drop-in proofs, and multi-source co-footprint synthesizer (follows 407, 564, 639, 666, 685, 686, 687, 799, 802, 823, 867, 891, 896, 902, 944, 963).
    <!-- 975 -->
    - **975** 3D Laplace-Young capillary solder-meniscus, stencil-aperture, and transient reflow wetting-torque yield co-optimizer against tombstoning and component lift (follows 608, 676, 680, 805, 872, 940, 943, 944, 965).
    <!-- 976 -->
    - **976** Right-to-Repair IP-safe diagnostic cartridge (.hrrepair), optimal active-entropy fault tree, and neighbor-safe hot-air rework thermal shield compiler (follows 639, 672, 676, 828, 893, 944, 956, 974).

57. **Wave 57.** HyperRoute 2030+ Post-FR4 Frontier Substrates: 2.5D/3D Chiplet Interposers, Co-Packaged Photonics, Conformal 3D-MID/Aerosol-Jet, and Cryogenic/Space Extreme Physics.
    <!-- 977 -->
    - **977** 2.5D/3D chiplet silicon/glass/organic interposer RDL, UCIe/BoW microbump escape, CMP metal-density compliance, and post-bond spare-lane repair co-router (follows 669, 836, 876, 899, 927, 942, 944, 947, 960, 969).
    <!-- 978 -->
    - **978** Co-packaged integrated photonics (CPO), adiabatic G2 Euler-spiral waveguide-plus-copper co-router, and coupled thermo-optic alignment/heater budgeter (follows 651, 669, 926, 940, 944, 966, 969, 977).
    <!-- 979 -->
    - **979** Conformal non-planar 3D structural electronics (3D-MID / LDS / 5-axis aerosol-jet) intrinsic geodesic manifold placer, kinematic DFM checker, and surface EM verifier (follows 443, 708, 784, 911, 926, 930, 937, 969).
    <!-- 980 -->
    - **980** Extreme-environment physics pack: millikelvin superconducting quantum dilution-fridge stage-budgeted interconnects and space-grade vacuum/radiation physics (follows 537, 617, 672, 691, 864, 919, 928, 940, 944, 962, 966, 971).

58. **Wave 58.** Route choices in the editor.
    <!-- 981 -->
    <!-- 982 -->
    <!-- 983 -->
    - **983** Paint local routing preferences on the canvas (follows 426, 815, 861, 909).
    <!-- 984 -->

59. **Wave 59.** Assembly and fabrication checks before ordering.
    <!-- 985 -->
    <!-- 986 -->
    <!-- 987 -->
    <!-- 988 -->
    - **988** Check mating and tool access, paper fit and thermal camera visibility (follows 345, 456, 728, 867).
    <!-- 989 -->
    <!-- 990 -->

60. **Wave 60.** First power, repair and review.
    <!-- 991 -->
    <!-- 992 -->
    <!-- 993 -->
    <!-- 994 -->
    - **994** Print useful board legends and distinguish unmarked assemblies (follows 460, 489, 705, 988).
    <!-- 995 -->
    - **995** Export a single-file offline HTML5 Board Companion (follows 345, 489, 523, 728, 893, 994).
    <!-- 996 -->

61. **Wave 61.** Route bounds and signal integrity.
    <!-- 997 -->
    - **997** Price congestion and select compatible paths from a route pool (follows 82, 207, 836, 847).
    <!-- 998 -->
    - **998** Check a learned A* potential against the canonical shortest path (follows 207, 627, 774).
    <!-- 999 -->
    - **999** Bound the error of a passive parametric EM model (follows 541, 559, 560, 563, 565, 926, 933, 966).
    <!-- 1000 -->
    - **1000** Close jitter, crosstalk and PLL limits across radio channels (follows 407, 650, 652, 660, 706, 718, 721, 919).

62. **Wave 62.** Drive electronics, field failures and production.
    <!-- 1001 -->
    - **1001** Balance GaN and SiC commutation paths with cable and shaft limits (follows 564, 667, 692, 944, 945).
    <!-- 1002 -->
    - **1002** Place robot sensors against motor return fields and vibration modes (follows 671, 691, 942, 945, 946).
    <!-- 1003 -->
    - **1003** Distinguish glass-weave filament growth from wet surface migration (follows 660, 671, 864, 940, 942, 943).
    <!-- 1004 -->
    <!-- 1005 -->

63. **Wave 63.** Safety cases and hardware assurance.
    <!-- 1006 -->
    - **1006** Allocate safeguards, field loops and representative EMC tests (follows 566, 617, 691, 721, 864, 940, 962).
    <!-- 1007 -->
    - **1007** Compute functional safety metrics with seven physical dependence checks (follows 666, 672, 903, 942, 944, 945, 959, 971, 1003).
    <!-- 1008 -->
    - **1008** Bind physical integrity checks and private compliance evidence to a build (follows 137, 407, 610, 685, 893, 945, 962, 963, 965, 966).

64. **Wave 64.** Patterned surfaces and package interfaces.
    <!-- 1009 -->
    - **1009** Synthesize freeform copper and time-coded microwave surfaces (follows 919, 926, 931, 932, 933, 940, 950, 960, 970).
    <!-- 1010 -->
    - **1010** Shape heat flow and mechanical stop bands around sensitive parts (follows 671, 940, 942, 944, 946).
    <!-- 1011 -->
    - **1011** Co-route two-phase coolant channels and interposer copper (follows 668, 670, 940, 942, 944, 947, 977).
    <!-- 1012 -->
    - **1012** Connect glass-core packages through detachable sub-THz links (follows 661, 669, 926, 929, 932, 942, 977).
    <!-- 1013 -->
    - **1013** Partition embedded dies and vertical power delivery across the package boundary (follows 668, 669, 864, 942, 944, 945, 960, 977).

65. **Wave 65.** Moving circuits and specialized devices.
    <!-- 1014 -->
    - **1014** Verify liquid-metal and textile circuits over a full strain history (follows 514, 940, 942, 943, 944, 948, 979).
    <!-- 1015 -->
    - **1015** Compile a self-deploying circuit and its moving phased array (follows 514, 612, 718, 784, 931, 937, 942, 1014).
    <!-- 1016 -->
    - **1016** Co-design a tactile event readout and a memristive crossbar (follows 639, 665, 731, 944, 977, 1014).
    <!-- 1017 -->
    - **1017** Synthesize trap electrodes and cryogenic fanout for ion and spin devices (follows 639, 926, 928, 930, 933, 944, 977, 980).

66. **Wave 66.** Manufacture, recovery and product service.
    <!-- 1018 -->
    - **1018** Plan a print-and-place cell with bounded recovery and process qualification (follows 681, 784, 940, 944, 965, 966, 967, 975, 979).
    <!-- 1019 -->
    - **1019** Verify reversible and transient assemblies through recovery and power loss (follows 615, 685, 805, 809, 943, 959, 960, 965, 974, 976).
    <!-- 1020 -->
    - **1020** Compile a product service guarantee into a multi-board design (follows 614, 691, 784, 809, 900, 903, 959, 960, 962, 963, 1019).

67. **Wave 67.** Local AI in installed hosts.
    <!-- 1021 -->
    - **1021** Prove Local AI readiness, action scope and recovery in the installed GUI and KiCad 10 plugin (follows 736, 746, 754, 760, 761, 765, 766, 777, 780, 810, 815, 821, 845, 907).
    <!-- 1022 -->
    - **1022** Inspect a board without a model and stream interruptible answers (follows 757, 812, 817, 838, 840, 842, 920, 921, 952, 953, 1021).
    <!-- 1023 -->
    - **1023** Share one Local AI installation, worker and Privacy Lock inspector (follows 759, 810, 811, 819, 821, 843, 925, 958, 1021).
    <!-- 1024 -->
    - **1024** Connect Quiet Canvas, Ghost Diff, Quick-Fill and atomic Time Machine Undo (follows 815, 820, 907, 918, 922, 923, 924, 951, 958, 1022, 1023).
    <!-- 1025 -->
    - **1025** Gate live Phase DD workflows on a 60-second first-time Local AI walkthrough (follows 522, 524, 760, 766, 776, 780, 820, 897, 913, 954, 955, 956, 957, 1024).

68. **Wave 68.** Local AI evidence replay and privacy.
    <!-- 1026 -->
    - **1026** Why did this answer change? Replay evidence across revisions (follows 840, 918, 953, 954, 1025).
    <!-- 1027 -->
    - **1027** Offer “Ask once, keep nothing” for confidential local consultations (follows 829, 893, 907, 958, 1025).
    <!-- 1028 -->
    - **1028** Make a private regression example from a wrong Local AI answer (follows 842, 849, 893, 903, 1025, 1027).

69. **Wave 69.** Short term · Assembly, standby and rule checks.
    <!-- 1029 -->
    <!-- 1030 -->
    <!-- 1031 -->
    <!-- 1032 -->
    - **1032** Constrain the Local AI token decoder with board-symbol radix tries and seven SI base dimensions (follows 599, 748, 755, 812, 826, 1021).
    <!-- 1033 -->
    - **1033** Compile `.kicad_dru` and Constraint Matrix rules with a zero-LLVM Copy-and-Patch SIMD stencil JIT (follows 290, 598, 654, 863, 880).

70. **Wave 70.** Medium term · Package, isolation and channel design.
    <!-- 1034 -->
    <!-- 1035 -->
    <!-- 1036 -->
    - **1036** Verify galvanic-isolation `C_iso × dv/dt` and high-side gate-loop CMTI (follows 564, 797, 864, 1001).
    <!-- 1037 -->
    <!-- 1038 -->
    - **1038** Infer spatial constraints from one example with visual intent glyphs for elastic multi-channel rooms (follows 598, 604, 840, 863, 865, 895, 1024).

71. **Wave 71.** Longer term · Buried interfaces, cold optics and field solvers.
    <!-- 1039 -->
    <!-- 1040 -->
    - **1040** Audit line-of-sight molecular outgassing onto cold and cryogenic optics (follows 614, 728, 940, 941, 944).
    <!-- 1041 -->
    - **1041** Audit Ozaki Scheme II INT8 modular CRT for dense RWG-MoM and BEM on FP64-limited GPUs (follows 202, 832, 834, 835, 930, 941).
    <!-- 1042 -->
    - **1042** Co-design a hermetic ultrasonic power and data link through an unperforated metal wall (follows 614, 784, 940, 941, 942, 946, 980).

72. **Wave 72.** PR follow-up audit hardening and portability. No open items.
    <!-- 1043 -->
    <!-- 1044 -->
    <!-- 1045 -->
    <!-- 1046 -->
    <!-- 1047 -->

73. **Wave 73.** Unified desktop UX, GPU 2D renderer, Windows installer, and opt-in frontier LLM adapter.
    <!-- 1048 -->
    <!-- 1049 -->
    - **1049** G grid pitch popup, coordinate/grid status bar, right-sidebar Snap Options panel, anchored Copy/Paste ghost, align/layer-step shortcuts, bottom PCB layer tab strip, and cursor-anchored zoom (follows 785, 1048).
    <!-- 1050 -->
    - **1050** Ctrl+Click unselected segment drag with obstacle-stop clamping, Ctrl+Click 45-degree route auto-complete, Ctrl+W routing options popover, and live 45-degree pad/via entry glossing (follows 866, 876, 883, 890, 1048, 1049).
    <!-- 1051 -->
    - **1051** Live canvas polygon edge/vertex drag with incremental repour, Polygon Manager, reversible KiCad-safe Shelve/Unshelve Polygons, Board Shape from Selected Primitives, starter outline, and corner round/chamfer drag (follows 862, 878, 1048, 1049).
    <!-- 1052 -->
    - **1052** Altium-style solid green full-viewport crosshair cursor, Shift+S Single-Layer Greyscale Dim Mode keeping selected net lit across layers, Transparent 2D edit mode, and 8 dark schematic canvas themes (follows 785, 1048).
    <!-- 1053 -->
    - **1053** Retained batched/instanced GPU 2D board renderer (D3D11/Metal/GL3.3/Vulkan) for dense 10+ layer boards with < 16 ms drag start and < 1 ms zero-rebuild GPU layer switching (follows 785, 878, 1048).
    <!-- 1054 -->
    - **1054** Reproducible Windows installer (.msi/.exe) bundling GUI, CLI, AI worker, and libraries with Start Menu shortcuts, optional KiCad file associations, clean uninstaller, and signing/SBOM hooks (follows 137, 785, 1048).
    <!-- 1055 -->
    - **1055** Explicit off-by-default BYO-key frontier LLM adapter in the AI sidebar gated by user consent and item 893 outbound redaction, preserving item 286 offline default and verified Ghost Diff/DRC loop (follows 810, 829, 893, 920, 1021, 1048).
    <!-- 1056 -->
    - **1056** Show transient EM fields as animated arrows in 3D (follows 1048).
    <!-- 1057 -->
    - **1057** Import SVG board art and shape traces along a guide spline (follows 1048).
    <!-- 1058 -->
    - **1058** Add chord menus, area zoom, clearance display and refill cancellation (follows 1050).
    <!-- 1059 -->
    - **1059** Offer automatic software update checks only after opt-in (follows 137, 1054).

74. **Wave 74.** Certified EM solve reduction.
    <!-- 1060 -->
    - **1060** Investigate a reduction of at least 24× in full EM solves (follows 999).

75. **Wave 75.** Physical DRC evidence in reports and the editor.
    <!-- 1061 -->
    - **1061** Check physical DRC evidence in every result reader and before Apply (follows 845, 849).

76. **Wave 76.** Build demand and local quotations.
    <!-- 1062 -->
    - **1062** Calculate demand from each board and assembly variant (follows 602).
    <!-- 1063 -->
    - **1063** Import authorised local quotations and inventory (follows 602, 697).

77. **Wave 77.** Offline build readiness.
    <!-- 1064 -->
    - **1064** Check alternative parts and lifecycle evidence for each build (follows 433, 685, 686, 850, 891, 1062, 1063).
    <!-- 1065 -->
    - **1065** Allocate each physical stock pool once across the build (follows 615, 1064).
    <!-- 1066 -->
    - **1066** Price the selected purchases and check pack constraints (follows 463, 1065).
    <!-- 1067 -->
    - **1067** Report build readiness from the command line (follows 1066).

78. **Wave 78.** ActiveBOM build report.
    <!-- 1068 -->
    - **1068** Show build readiness and supply risk in ActiveBOM (follows 433, 677, 869, 902, 1067).

79. **Wave 79.** Optional supplier access.
    <!-- 1069 -->
    - **1069** Control optional supplier access and data use (follows 430, 431, 1063).
    <!-- 1070 -->
    - **1070** Qualify one live supplier stock display for one region (follows 1068, 1069).

80. **Wave 80.** Shipment comparison.
    <!-- 1071 -->
    - **1071** Calculate delivered cost and arrival dates by shipment (follows 619, 827, 989, 1067).
    <!-- 1072 -->
    - **1072** Compare fixed procurement and shipment scenarios (follows 902, 1071).

81. **Wave 81.** Analog IC devices and schematics.
    <!-- 1073 -->
    - **1073** Validate a local foundry process design kit (follows 669, 906).
    <!-- 1074 -->
    - **1074** Capture hierarchical analog IC schematics with PDK devices (follows 657, 1073).

82. **Wave 82.** Analog IC simulation and layout.
    <!-- 1075 -->
    - **1075** Simulate the schematic at process, voltage and temperature corners (follows 513, 884, 906, 1074).
    <!-- 1076 -->
    - **1076** Place and route custom analog IC cells (follows 1074).
    <!-- 1077 -->
    - **1077** Write and verify GDSII and OASIS layout streams (follows 1076).

83. **Wave 83.** Process verification and extraction.
    <!-- 1078 -->
    - **1078** Check IC geometry with process design rules (follows 1077).
    <!-- 1079 -->
    - **1079** Compare extracted IC devices and connectivity with the schematic (follows 1074, 1077).
    <!-- 1080 -->
    - **1080** Extract on-chip resistance and capacitance at process corners (follows 1079).

84. **Wave 84.** Extracted analog performance and reliability.
    <!-- 1081 -->
    - **1081** Repeat analog specifications with extracted parasitics (follows 1075, 1080).
    <!-- 1082 -->
    - **1082** Verify on-chip electromigration and supply voltage drop (follows 898, 1080, 1081).

85. **Wave 85.** Metal fill and foundry handoff.
    <!-- 1083 -->
    - **1083** Apply metal fill and repeat all affected checks (follows 1078, 1079, 1081, 1082).
    <!-- 1084 -->
    - **1084** Prepare a foundry signoff record and tapeout package (follows 1073, 1083).

86. **Wave 86.** PyPEEC verification and field slices.
    <!-- 1085 -->
    - **1085** Verify PyPEEC results and show AC current density in the local viewer (follows 559, 562, 727).

87. **Wave 87.** Placement geometry, converter evidence, viewer export and connectivity.
    <!-- 1086 -->
    - **1086** Preserve board cutouts and rotated rectangles in placement and geometry checks (follows 377, 384).
    <!-- 1087 -->
    - **1087** Check converter topology and supply evidence before reporting an input capacitor result.
    <!-- 1088 -->
    - **1088** Check whether Stop leaves a KiCad export running under a wrapper (follows 417, 581).
    <!-- 1089 -->
    - **1089** Check two nets on one pad number in the board audit (follows 373).
    <!-- 1090 -->
    - **1090** Compare open connections independently of zone fill order.

88. **Wave 88.** Portfolio comparison on StudyPC.
    <!-- 1091 -->
    - **1091** Compare the variant portfolio with the default on all 29 boards (follows 135).

89. **Wave 89.** Public board and thermal solver checks.
    <!-- 1092 -->
    - **1092** Check pour bridges on the four-layer pico-ice board at full budget (follows 237).
    <!-- 1093 -->
    - **1093** Measure multigrid resources on a large multilayer board (follows 96).

90. **Wave 90.** Gerber copper area verification.
    <!-- 1094 -->
    - **1094** Require a copper layer comparison before Gerbonara can report a pass (follows 525).

91. **Wave 91.** Benchmark reports and connector markings.
    <!-- 1095 -->
    - **1095** Check the reported DRC counts before accepting a layout.
    <!-- 1096 -->
    - **1096** Verify the backend and library used by gpuroute.
    <!-- 1097 -->
    - **1097** Review polarity labels on fine-pitch connectors.

92. **Wave 92.** Fabrication limits, quality checks and preview approval.
    <!-- 1098 -->
    - **1098** Use confirmed fabrication limits for drill depth and inside corners (follows 263, 531).
    <!-- 1099 -->
    - **1099** Complete the hosted quality checks on main (follows 146).
    <!-- 1100 -->
    - **1100** Restore candidate approval and native zone checks.

93. **Wave 93.** 2-layer/THT via minimization and branch-current power-trunk sizing.
    <!-- 1101 -->
    - **1101** 2-layer/THT via minimization, via-in-SMD-pad elimination, and global layer-flip cleanup (follows 395).
    <!-- 1102 -->
    - **1102** Branch-current power-trunk tapering, `--auto-power-widths`, and pour-spoke thermal protection (follows 533, 534).

94. **Wave 94.** KouRoute v0.7.0+ clean-room synthesis: thermal spoke repair, pad via arrays, dual-side wide copper, pair escape guards, fiducials, and multi-placer referee.
    <!-- 1103 -->
    - **1103** Post-route starved-thermal spoke straightening, radial stub synthesis, and DRC-guided blocker rip-up (follows 548, 848, 1102).
    <!-- 1104 -->
    - **1104** Oriented thermal and current via-array synthesis on large exposed plane pads with IPC-2152 sizing (follows 533, 611).
    <!-- 1105 -->
    - **1105** General variable-width and dual-side high-current copper corridors with phase-optimized overlap via stitching (follows 237, 533).
    <!-- 1106 -->
    - **1106** Pre-routed differential-pair escape-trap detection, guard-halo pair re-routing, and reload length invariance (follows 851).
    <!-- 1107 -->
    - **1107** Automatic board-level global-fiducial corner placement, unpulled-part outline containment, and fiducial clearance enforcement.
    <!-- 1108 -->
    - **1108** KouRoute v0.7.0+ router refresh and neutral multi-placer KiCad 10.0.9 referee benchmark (follows 547, 1107).

95. **Wave 95.** Animated exploded 3D PCB layer stackup, autonomous schematic-to-production bundle, silkscreen optimizer, MCP agent benchmark, and mobile touch client.
    <!-- 1109 -->
    - **1109** Animated rotating exploded 3D PCB copper-layer stackup view (interactive + deterministic APNG/MP4 turntable export) (follows 728, 867, 871, 1048).
    <!-- 1110 -->
    - **1110** Autonomous multi-block schematic synthesis (boxed functional blocks + zero-ERC loop) and one-click verified Production File Bundle export (follows 428, 772, 1044).
    <!-- 1111 -->
    - **1111** Automatic readable silkscreen and reference-designator placement optimizer with legibility score gate (follows 649, 880).
    <!-- 1112 -->
    - **1112** End-to-end prompt-to-production MCP agent benchmark harness (time, tool steps, token cost, KiCad DRC/ERC, and silkscreen legibility) (follows 785, 1110, 1111).
    <!-- 1113 -->
    - **1113** Companion mobile and tablet touch client (iOS/iPadOS/Android PWA/shell) for schematic/PCB touch editing, 3D viewing, Git clone, and AI agent (follows 427, 782, 785, 1109).

96. **Wave 96.** Estimator qualification and Copperhead replay.
    <!-- 1114 -->
    - **1114** Verify estimator latency and predictions on independent boards (follows 123, 292).
    <!-- 1115 -->
    - **1115** Trace the dangling VCC track in the Copperhead replay (follows 1061).

97. **Wave 97.** GPU escape macro qualification, thermal phase profiling, and motor classification.
    <!-- 1116 -->
    - **1116** Qualify GPU escape macros on 29 boards and large multi-BGA carriers (follows 84, 1046).
    <!-- 1117 -->
    - **1117** Profile thermal and DC solver phases and small-grid threading on StudyPC (follows 96, 1093).
    <!-- 1118 -->
    - **1118** Close production motor-driver region and net-role classification (follows 96).

98. **Wave 98.** Offline Ed25519 Local AI model licensing, `.hrpack` tier gating, and hybrid post-quantum signing.
    <!-- 1119 -->
    - **1119** Offline Ed25519 Local AI model licensing (`kr::ai_license`), `.hrpack` tier gating, Community Lite / BYOM freedom, and perpetual fallback (follows 749, 759).
    <!-- 1120 -->
    - **1120** Hybrid post-quantum signing (`Ed25519 + ML-DSA-65` FIPS 204) for `.hrpack` bundles and `.hrlic` licenses (follows 749, 1119).

99. **Wave 99.** `.kicad_dru` rule engine, Kelvin audit and escalation hardening.
    <!-- 1121 -->
    - **1121** Harden `.kicad_dru` parser, rule resolution, keepouts, mask ownership and fingerprint.
    <!-- 1122 -->
    - **1122** Harden Kelvin star-point routing audit and disclosed escalation ladder.

100. **Wave 100.** Opt-in remote AI model web API for users without local GPU VRAM.
    <!-- 1123 -->
    - **1123** Opt-in remote AI model web API gateway, paid tier metering, and privacy-gated HyperRoute client (follows 749, 1119).

101. **Wave 101.** Contested-exit guarded trunk retention screen and prototype.
    <!-- 1124 -->
    - **1124** Re-screen and qualify contested-exit guarded clean-trunk retention in negotiation.

102. **Wave 102.** Publication-grade split thermal overview, hotspot inset and boundary-bracket GUI view.
    <!-- 1125 -->
    - **1125** Split thermal overview, synchronized hotspot inset, boundary-bracket table and publication figure export in the GUI (follows 725, 1048).

103. **Wave 103.** Ray-query benchmark validation.
    <!-- 1126 -->
    - **1126** Check exclusive resumes and every worker report in the ray-query benchmark.

<!-- plan_graph: end order -->

Items 14, 15, 36, 37, 38, 39, 40 and 53 are complete.
KiCad counts 2,805 of 2,835 connections in `pc/0037`. Five of the eight demos are complete.

## What is open, and what each waits for

Use the [current work list](#order-of-work) for all 234 unfinished items after the capacitor review.
The [item table](docs/PLAN.md#4-the-items) identifies the inputs, including completed work.
The notes below record earlier states. They do not assign the next wave.

### Earlier work and measurements

- **Historical snapshot, 2026-12-17, `405fe26a`.** The [numbered plan](docs/PLAN.md) includes the research in PRs #260 and #265. The [93-step queue](docs/NEXT_STEPS.md) still has 80 done. Of the four open steps, `C10` is ready and `C11`, `W5` and `V1` have unmet dependencies. Five steps are in progress, three wait for Lee and one is conditional.
- **Router fix.** [PR #264](https://github.com/lfarrand/hyperroute/pull/264) fixed the soft keep-away data race reported by ThreadSanitizer on #260. The PR reports five passing ThreadSanitizer runs and 29 unchanged default sessions. Only the targeted tests exercise the race.
- **Item 89 (done 2026-12-17).** [PR #270](https://github.com/lfarrand/hyperroute/pull/270) adds the M2 checks, SWIG-free scores, refill controls, compact reports and placement zones. [CI](https://github.com/lfarrand/hyperroute/actions/runs/50063031659/job/154338507253) reported 94% Python coverage at `1defdb06`.
- **In progress at the earlier review**

  - **7 (`P1`):** IPC plugin merged; awaits Lee's live KiCad GUI edit-loop check on the PC (`< 10 s`, single undo).
  - **17 (`W5`).** Check the power connections after refill. At least 302 open connections involve nets left to pours on the three MPS boards.
  - **41 (`C10` / `C11`).** [PR #274](https://github.com/lfarrand/hyperroute/pull/274) closes two of the 32 demo connections from [PR #263](https://github.com/lfarrand/hyperroute/pull/263). The [pad list](bench/sweeps/2026-12-17_c10-final-access/demo_pads.csv) shows 24 open connections on `video`, four on `StickHub` and two on `interf_u`. Step C10 needs a fix or physical evidence for each. Step C11 follows C10.
  - **81 (`MC9`).** [PR #267](https://github.com/lfarrand/hyperroute/pull/267) changes the commit order in the parallel endgame and the second chance.
    The [results](bench/sweeps/2026-12-17_mc9-wave-losses/README.md) include the first different decision on each of the three boards that lost connections in #262.
    RND matched the default counts on all 29 benchmark boards with zero new KiCad 10.0.9 violations.
    It lost the previous gains on seven boards. Only `interf_u` changed its session from the default.

    On 18 December, RND alone gained nine connections on synthetic `video-4x` against the default.
    With global routing, RND still lost seven connections against global routing alone.
    On synthetic `video-8x`, RND alone lost three against the default with no new DRC violations.
    The parallel endgame alone lost the same three without a region tree or portals.
    RND sessions matched at 1, 8 and 16 requested threads on each synthetic board.
    Both switches stay off by default until the quality and speed checks pass.
  - **82 (`MC10`).** [PR #271](https://github.com/lfarrand/hyperroute/pull/271) connects the solver from #229 to `--conflict-repair`. The default stays off. The [29-board check](bench/sweeps/2026-12-18_item82-conflict-repair/README.md) gained two connections. One and eight threads gave identical sessions. KiCad 10.0.9 found zero new DRC violations. Track A needs AMD uProf IBS measurements on the PC in an exclusive slot.
  - **83 (`GPU1`):** Phase 1 (`#230`, S14 batch census & CPU-authoritative MIS engine) merged; Phase 2 RX 9070 XT kernel evaluation follows `MC9` timing.
  - **84 (`GPU2`).** The [synthetic screen](bench/sweeps/2026-12-17_gpu2-synthetic/README.md) passed on the RX 9070 XT. KiCad 10.0.9 found zero new errors and zero opens on both 300-net boards. The 5,000-net carrier passed the escape and layer checks only. Full routing, real boards (`W4`) and exclusive Step M2 tests remain open.
  - **94.** [Escape lanes](bench/sweeps/2026-12-19_item94-escape-lanes/README.md) lost 25 connections overall and used 264 more vias. Check OrangeCrab and Glasgow, recovery after smoothing, GND negotiation, pruning and rollback before exclusive PC tests.
  - **96.** [Solver and placement checks](bench/sweeps/2026-12-17_item96-thermal-placement/README.md) reached 2,000 parts and over 250,000 cells. Mesh refinement, independent labels, platform tests and exclusive profiles remain.
  - **Step `K2`.** After #269, 748 KRT connections remain open. The four `fb_t2q_*` boards still have 90 open connections. Test local blockers on the 13 pads where the audit found a full-width exit only without the saved copper.
  - **146.** The [CI record](bench/sweeps/2026-12-20_item146-quality-audit/README.md) lists the open checks after the merge.
  - **Other pull requests from the 22 December review (8 items):** `92` ([#387](https://github.com/lfarrand/hyperroute/pull/387)), `95` ([#382](https://github.com/lfarrand/hyperroute/pull/382)), `123` ([#317](https://github.com/lfarrand/hyperroute/pull/317)), `133` ([#319](https://github.com/lfarrand/hyperroute/pull/319)), `135` ([#384](https://github.com/lfarrand/hyperroute/pull/384)), `137` ([#393](https://github.com/lfarrand/hyperroute/pull/393)), `142` ([#324](https://github.com/lfarrand/hyperroute/pull/324)) and `171` ([#336](https://github.com/lfarrand/hyperroute/pull/336)).
    The [plan review](docs/PLAN.md#2026-12-22-review-of-the-plan-and-the-next-100-items-phases-ad-to-an-items-218-to-317) gives the state of each pull request and what remains. Item 218 gives the merge order.
- **Open**

  - **20 (`V1` / `V2`).** Item 20 needs the live plugin check in item 7 and both release gates at the proposed tag commit.
  - **Decision 42 (`162`).** Use KiCad 11 only for comparison. The migration requires a change to decision 42.
  - **Phase X (`177, 179`).** Items 177 and 179 can use the private boards. They still need independent reference data.
  - **Scoped GPU ports (202).** Apple Metal, NVIDIA CUDA and Intel Level Zero need kernels that pass the StudyPC checks.
  - **Phase AB (203).** Items 204 and 205 are done. The protection switch check can start independently.
  - **Phase AC (206 to 217), wave 16.** GPU work for each vendor. Items 206, part 1 of item 211 and item 217 can start now. Items 209 and 210 are done. Items 207, 214 and 215 and part 2 of item 211 are closed.
  - **Phase AD (218 to 226), wave 17.** Merge the open pull requests, stop the document conflicts and release v0.3.
  - **Phase AE (227 to 237), wave 18.** Find what the model lacks for each open connection. Complete the large boards.
  - **Phase AL (290 to 298), wave 19.** Measure and remove the costs that the large boards and the native board path show.
  - **Phase AM (299 to 308), wave 20.** Correct the model errors that the validation items recorded and left open.
  - **Phase AN (309 to 317), wave 21.** Check the readers and the results with independent tools and on one more platform.
  - **Phase AF (238 to 245), wave 22.** Measure if free-angle geometry connects pads that the grid cannot. Build only what the measurement supports.
  - **Phase AG (246 to 255), wave 23.** Keep air distance and surface distance as two checks. Refuse a pass when an input is unknown.
  - **Phase AH (256 to 262), wave 24.** Find if a permitted change of pins closes an open connection. Keep each change reversible and recorded.
  - **Phase AI (263 to 272), wave 25.** Check the board against a named process and report what a test fixture can reach.
  - **Phase AJ (273 to 281), wave 26.** Let the engineer select the work, see each change and see why a connection stays open.
  - **Phase AK (282 to 289), wave 27.** Publish results that another person can repeat and compare under one referee.
  - **Phase AO (318 to 320), wave 28.** Check N/C pads, measure paths on shifted grids and identify copper after a reload.
  - **Phase AP (321 to 323), wave 29.** Show each kind of board change, ignore divided tracks and make pictures for a route change.
  - **Phase AQ (324 and 325), wave 30.** Accept a DC terminal with several pads and refuse a DC result from an old zone fill.
- **Closed `done 2026-12-16` (28 plan items):** `14`/`53` (`#239`), `15` (`#255`), `18` (`#212`), `42` (`#233`), `43` (`#241`), `44` (`#242`), `45` (`#234`), `46` (`#237`+`#251`), `47` (`#236`), `48` (`#244`), `49` (`#250`+`#251`), `55` (`#223`), `61` (`#238`), `64` (`#254`), `65` (`#210`+`#217`+`#231`), `66` (`#218`+`#246`+`#251`), `67` (`#214`+`#249`), `68` (`#210`+`#222`+`#225`+`#240`), `69` (`#215`), `70` (`#224`+`#248`+`#251`), `71` (`#216`+`#227`+`#247`+`#219`), `72` (`#220`+`#221`+`#251`), `79` (`#211`+`#258`, closed short of kill bar), `80` (`#213`+`#258`, closed short of kill bar), `85` (`#207`), `86` (`#209`), and `87` (`#226`+`#258`).
- **Historical snapshot (2026-12-15 evening, `main` at `c76daf1b`):** Active work previously had 56 done, 1 in progress (`K2`), 12 non-placement open steps ready on needs, 3 waiting for Lee, 20 waiting on needs/order, and 1 conditional.
- **Automatic Power Planes (Wave 1 priority — items 17, 65 [zone slice], 68; Steps `W1` done, `W6` / `W2` ready now):** Lee settled `W1` on 2026-12-15 in [docs/POWER_CURRENT.md](docs/POWER_CURRENT.md) (`--auto-planes` + `--plane NET:LAYER`, whole-board + multi-net split inner planes + local pours, geometric/rail selection + IPC-2152 at `10 °C` rise from native `KiCadStackup::copper_layers[i].thickness_um`, native `(zone ...)` thermal reliefs / solid-connect, off-layer stubs + power vias including `--plane-share R`, and KiCad `10.0.8` refill + DRC). `W6` (item 68) and `W2` (item 17) are unblocked at the top of Wave 1.
- **Phase O / Multicore Compute Utilization (items 73–78, steps `MC1`–`MC6`, 100% done 2026-12-15):** **73 (`MC1`, done 2026-12-14 — #187)** passed `>= 25%` on `video` (`8w -31.6%` / `16w -41.5%`); **74 (`MC2`, done 2026-12-15 — #190/#194)** parallelized `layer-change reroute` (`2.56×` at `8t` on both `video` and `coldfire`, PASS `>= 2.5×`, `1t==4t==8t==16t` identical, `0` new DRC); **75 (`MC3`, done 2026-12-15 — #193/#196)** shipped hybrid `32×32` tile-paged scratch with zero-overhead flat dispatch and `recycle_warm()` (`KEEP`: `<= 3%` `1t` PASS on 4/4 boards, `video` default `2 GiB` `4w->16w` `1.41×` / `-29.01%` `93.01 -> 66.03 s` at `2.62×` less RAM, `100%` bit-identical); **76 (`MC4`, done 2026-12-14 — #189)** closed **NO-GO** on offline Read-Set TLS replay (`0/3` targets met `>= 60%` survival / `>= 1.80×`; `tools/tls_replay.py` archived); **77 (`MC5`, done 2026-12-15 — #200/#201)** merged single-CCD `Q=8` sharded-ownership deterministic parallel A* gated behind opt-in `--parallel-astar` (`2.57×–3.23×` pure A* on solo `>= 100K` searches, `1.26×–1.46×` `endgame` on heavy `--wide-batch` boards, `1t==4t==8t==32t` deterministic, `0` new DRC; default and plain `--wide-batch` `100%` bit-identical); **78 (`MC6`, done 2026-12-15 — #195/#199/#201)** merged MC6(b) opt-in `--portfolio N` (`+40` clean connections across 11 boards, `0` new DRC, `1t==8t==16t` identical) and MC6(a) Zen 5 AVX-512 / AVX2 SoA exact-copper clearance (`29/29` default + `2/2` `--wide-batch` SHA-256 bit-identical, `2.75×–6.35×` kernel micro-screen, merged under Lee's relaxed keep criterion).
- **Phase P / Next-Wave Compute & Scoped GPU (items 79–84, steps `MC7`–`MC10` and `GPU1`–`GPU2`, approved by Lee 2026-12-15):** **79 (`MC7`, done 2026-12-16, closed short of its kill bar)** attacks the measured `29.9%–34.6%` serial backward-heuristic rekey wall left after MC5 via parallel/AVX-512/cached exact direction-free builds (including evaluating `metalrouter`'s segmented `(min,+)` horizontal prefix scan on 16-lane AVX-512); **80 (`MC8`, done 2026-12-16, closed short of its kill bar)** adds ForkGraph-style two-CCD spatial job ownership for `--wide-batch` / LCR waves plus 8/10-lane AVX-512 neighbor candidate generation; **81 (`MC9`, in progress, #262 fails the quality check)** adds fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals plus serial `endgame + second_chance` scaling (`60.8%–70.6%` of `16×` router time) and paged-slab worker-cap sizing (`16 -> 7` at `701 MiB` slabs); **82 (`MC10`, in progress: Track B has an optional repair pass, Track A needs IBS data)** runs AMD uProf IBS miss profiling, conditional allocation-free AMAC vs 32T SMT, and bounded deterministic CP-SAT / UNSAT-core conflict-zone repair (`5–20` nets); **83 (`GPU1`, in progress: Phase 1 library merged, Phase 2 follows the `MC9` measurements)** evaluates CPU-authoritative bulk GPU conflict-graph corridor/track MIS assignment & scoring on RX 9070 XT (`2,968` pass-1 nets at `8×`, `5,936` at `16×`); **84 (`GPU2`, in progress: Phase 1 library merged, Phase 2 on real boards needs `W4`)** evaluates CPU-authoritative batched GPU dense BGA escape (`CERT`) and multi-layer assignment (`GAP-LA`) macros for future 8–16-layer multi-BGA carrier boards.
- **Phase Q / Clean-Room UX, Resilience & Soft Via Renegotiation (items 85–87, steps `P5`, `P6`, `C12`, audited from `fastroute` and `metalrouter` 2026-12-15):** **85 (`P5`, done 2026-12-16)** zero-dependency local HTTP/SSE live browser routing viewer (`--live[=PORT]`, bit-identical output, interactive Stop-keep-best); **86 (`P6`, done 2026-12-16)** atomic best-so-far checkpoints, signal-safe graceful `Ctrl+C`/`SIGTERM` flush, 30 s watchdog, and `--initial-session` resume; **87 (`C12`, done 2026-12-16)** post-negotiation soft high-via-cost renegotiation (`2.5×`/`1.6×`) + solo-board unroutable early-skip, capped whole-net rip-up, and bad-pass rollback.
- **Step M3 (`done`, PRs #185 `db388ae7` and #196 `2b50986d`):** 78-run CCD1 pinning sweep won 14/15 rounds per core across `interf_u`, `coldfire` and `video` (`+5.3%` to `+15.3%`), deployed opt-in `tools/ab_bench.py --pin-main-cpu <N>` (normal OS scheduling remains default), and passed the separate-day `2026-12-15` Ticket Step 10 check (`interf_u +16.82%` 3/3, `coldfire +16.05%` 3/3 `0.87%` spread, `ci_regression.py` & `determinism.py` 8/8 PASS), unblocking Step `MC5`.
- **Item 39 (`done 2026-12-14`, Step C3, PR #164 `652045bc`):** clean-component retention and bounded exact-hard starved clear-path recovery closed `+23` KiCad-verified connections across 29 boards (`+6` demos in `pc/0017`, `+17` KRT vs `krt-boards/0009` in `krt-boards/0010`, `0` new DRC).
- **Item 16 (`done 2026-12-14`, Step C6, PR #157 `73110c89`):** explained `#112`'s `+358` via rise, cut `−273` vias across 29 boards (`pc/0018` `1,309` demo vias, `krt-boards/0011` `1,575` KRT vias), shipped 4-stage `pull_tight` and `#144` `CopperAudit` columns with `0` new DRC on all 29 boards. Remaining `interf_u` 66 vs 48 / pre-#113 denominator gap is documented in the item's closeout; parallel `layer-change reroute` landed in item 74 (`MC2`).
- **Item 64 (`done 2026-12-16`, Step S8 merged in #254):** Steps S5 (#184), S6 (#146), S7 (#191), MC2 (#190/#194), and MC3 (#193/#196) are done; Lee approved promoting `--wide-batch` to default (`video 4.40× / 64.43 s` at default `2 GiB`, `0/29` new DRC, accepting the signed 9-board trade list). Step `S8` merged in #254 with `pc/0023` and `krt-boards/0016`.
- **Item 15 (`done 2026-12-16`, Step C9 merged in #255):** Step C7 (#186), Step C8 (#192), and exclusive `video` M2 A/B (#196, `1.189×` for `+6` `video` / `+9` demo connections, `+10.92%` vias, `coldfire 534/534`, `0` new DRC) are done; Lee approved promoting `--escape-planner` to default. Step `C9` merged in #255 with `pc/0024` and `krt-boards/0017`.
- **[Issue #139](https://github.com/lfarrand/hyperroute/issues/139)** closed as completed on 2026-12-16. Steps H4 (#149) and H5 (#152) covered the three follow-ups to #138.
- **Item 40** (`done 2026-12-13`; step 20 merged in #112, closeout in step C2 #161): exact rim confirmation and dropping the `+2m` bloat closed 88 demo connections (`pc/0015`: 2,792/2,835) and 118 KRT connections (`krt-boards/0008`: 3,643/4,688) with 0 new DRC on all 29 boards; Lee accepted `interf_u` at 197/200 and video's +61.3% expansions; `--explain-unrouted` now runs after `pull_tight` (`reverse-only = 0` on all 8 demos) and `self_check` passed on all 8 demos including `video` with 0 failures. Remaining post-#112 speed and tail follow-ups are tracked under step S12 (S1 #181, M5 #175 and S11 #171 merged).
- **Hosted CI incident (2026-11-24, historical note):** Hosted CI assigned no runner from about 08:14 UTC on 2026-11-24 until some time before 17:37 UTC; any red check from that window says nothing about the pull request and should be re-run.
- **Lee's requirement of 2026-11-23: every feature KiCad Routing Tools has.** The list, feature
  by feature against HyperRoute, is [docs/KRT_PARITY.md](docs/KRT_PARITY.md); plan decision 34
  holds it. [Plan items 55–60](docs/PLAN.md#phase-m-routing-research-and-validation) schedule the researched package-escape and differential-pair work, and Step K3 (2026-12-13) turned the remaining parity list into costed [plan items 65–72](docs/PLAN.md#phase-n-added-on-2026-12-13-krt-feature-parity-decision-k4) (native board I/O first in **65**, extending **56**; then partial-span vias **66**, full `.kicad_dru` rules/keepouts/recovery **67**, native pours/stitching **68**, single-ended/bus delay matching **69**, BGA/QFN escape & bus corridors **70**, SI/hygiene audits/impedance/teardrops **71**, and orchestrator/plans/plugin tabs **72**), grounded in Step K1's 1,045-open KRT cause ledger (PR #154). Per decision K4 and decision 40, items 65–72 sit in step 9: **after** the speed, completeness and v0.2 items, and **before** placement with thermals; agent skills and renders/movies stay in a future phase (decision K3).
- **The benchmark is 29 boards since 2026-11-23** (Lee: "add all of the new boards to the
  benchmark"): the 8 demos, and 21 boards copied from KiCad Routing Tools at `61565f3` into
  [bench/corpus/krt](bench/corpus/krt/README.md) (series `krt-boards`), each with its origin,
  licence and sha256. `AGENTS.md`, "The benchmark's boards", has the rule; the comparison on
  `main` routes both suites with every router. The gates and `FULL_BASELINES` are still of the 8
  demos. The earlier cloud first look
  ([bench/sweeps/2026-11-23_krt-boards-first-look](bench/sweeps/2026-11-23_krt-boards-first-look/README.md),
  a screen) scored 2572 of 4688 connections and 10 of 21 boards complete; the initial PC baseline
  ([krt-boards/0001](bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json)
  at `9557422`) scored 2,916/4,688 with 32 new violations on `esp_prog`, `watchy` and `ulx3s`,
  and `glasgow_revC` at 44/811. After the pad, keepout, graphic-obstacle, via-reduction and
  check-agreement fixes (#98, #100, #103, #104, #113, #112) and Step K2 Causes #1–#2 (#168, #198), **[krt-boards/0014](bench/history/krt-boards/0014_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-krt-boards_0cb3814.json)
  scores 3,951/4,688 with 0 new DRC violations on all 21 KRT boards** (`glasgow_revC` 744/811,
  `tigard` 290/290 complete; ten boards complete; 737 connections remain open across 11 boards —
  `no-terminal` cut `202 -> 41`, `fine-pitch` and `congestion` remaining in step K2).
  Five of the 21 have no licence stated (the four `fb_t2q_*` of the Allwinner H3 to DDR3 bus
  bench, and `rp2350_fpga_eensy_prePlane`): copied on Lee's instruction, to be taken out before
  the repository is ever public.
- **Placement, with thermals (2026-11-23): eight plan items (42–49, steps T1–T10), nothing built.** Lee asked for an
  option to place components automatically, taking heat and signal integrity into account,
  with thermal modelling of parts and traces, and asked whether the finite element method can
  be used. The plan's section 1, "2026-11-23: placement, with thermals", has his words, the
  answer (yes for the physics, by superposition inside the placement loop and a full solve to
  correct it) and what is not known; items 42 to 49 and decisions 35 to 40 are the plan. They
  are the last step of the order of work: after the gap is closed and after the release
  (decision 40, settled by Lee: placement waits until everything else in the plan is
  finished). Item 42 builds on item 56's `.kicad_pcb` reader and writer (step D1).
- **The plan to close the completeness gaps (items 36–41, 14, 15):** items 36, 37, 38, 39 (#164) and 40 (#112/#161) are done. Demo opens fell from 173 before item 36 (40 off-board excluded on `multichannel_mixer`) to 132 in `pc/0007`, 43 in `pc/0015`, and now **37 in `pc/0018`** (`video` 29, `coldfire` 3, `interf_u` 3, `StickHub` 2; `coldfire --escape-planner` is 534/534). Steps C4, C5 and C8–C11 close the remaining gaps (items 14, 15, 41, 53).

- **Item 11** (`done 2026-12-15`, step S13, PR #204 `c76daf1b`, [evidence](bench/sweeps/2026-12-15_s13-global-route-8demos/README.md)): 48-run exclusive M2/M3 A/B across all 8 demos measured `video` `1.621×` faster at `-6` routed (`1,423/1,458`), `pic_programmer` `1.190×` (`125/125`), while `coldfire` regressed `0.505×` (`-7` routed) and `interf_u` regressed `0.439×` (`+1` routed) due to `repair` blow-up; `0` new DRC on all 8 demos. Default promotion closed **NO-GO**; `--global-route` stays opt-in as-is.
- **Item 31** (`done 2026-12-15`, steps S14 & S15, PR #205): 21 timed runs on `1×–16×` synthetic tiled `video` (`1,458–23,328` connections) passed `0` new KiCad 10.0.8 DRC on `17/17` boards and verified multilevel literature in `docs/LITERATURE.md`; **third coarse level closed NO-GO (`N` left unset)** because coarse stage stays `<= 1.371%` (`9.40 s / 685.48 s` on `16×`, `99.64%` hit rate) and peak RAM stays `<= 11.21 GiB`, while `max_cells` (`60M`) coarsens the fine grid at `4×`/`8×`/`16×` (a fine-grid cap, not a coarse-graph scaling limit).
- **Item 12** (`done 2026-12-15`, step S9, PRs #187, #191, #193, #196; earlier PRs #75, #99, #111): #187 measured `video` negotiation at `3.43×` capped at 2 GiB (`4w`) and **`5.01×`** uncapped at `8w` (**`5.86×`** at `16w`, `-36.57%` expansions); Step S7 (#191) cut the routed deficit from `-19` to `-9` (`1,420/1,458`, `-26.53%` exp) and hybrid MC3 (#193/#196) unlocked `16w` inside default `2 GiB`. Closed with measured figures; Step S8 approved by Lee.
- **Item 13** (`done 2026-12-15`, step S10, closed short of `3.0×`; PRs #187, #190, #194; earlier PRs #73, #90): #187 measured `1.29×` `coldfire` / `1.69×` `video` full late due to serial `layer-change reroute`; after MC2 (#190) parallelized LCR (`2.56×` at `8t`), re-scoring in #194 raised full late phases (`8t` vs `1t`) to **`2.11×`** on `video` and **`2.54×`** on `coldfire` — closed short of `3.0×` due to serial `endgame`, with solo-net A* scaling tracked in item 77 (`MC5`).
- **Item 28** (`done 2026-11-23`, PR #77; no candidate kept) and **Item 29** (`done 2026-11-23`, PR #91; re-measured in Step C7 #186 `c818e5cb` with `pc/0020`, `krt-boards/0013` and `pad_map.json`): `--escape-planner` reaches `coldfire 534/534`; Step C9 default promotion approved by Lee on 2026-12-15.
- **Item 34** (`done 2026-11-22`, PRs #64/#65; `--large-pages`) and **Item 10** (`done 2026-11-22`, PR #66; class-net static tests remembered): both done. Step M1 (#165) diagnosed Windows error 1450 large-page refusal.
- **Item 7** (IPC plugin, step P1): merged as #31 and #34, rehearsal staged in #94. Outstanding is the check in KiCad's window on the PC; the steps are in the item's section of the plan.
- **Item 17** (Wave 1 priority; step `W1` done 2026-12-15, steps `W2`, `W3`, `W5` + item 68 step `W6` ahead): Lee settled the v1 contract in [docs/POWER_CURRENT.md](docs/POWER_CURRENT.md) (`--auto-planes`, `--plane NET:LAYER`, whole-board + multi-net split inner planes + local pours, geometric/rail + IPC-2152 sizing from native stackup `thickness_um`, native `(zone ...)` emission + `--plane-share R`, KiCad `10.0.8` refill + DRC); #120 and #137 plan the trace-heating estimate and FieldCraft comparison.
- **Item 5** (`W4`, done 2026-12-21). The [sweep](bench/sweeps/2026-12-21_item5-mps-corpus/README.md) identifies the four private revisions and the open connections.
- **Item 32** (`done 2026-12-15`, step M4; PRs #69, #97): mimalloc, LTO and PGO were measured and not kept as defaults ([bench/sweeps/2026-11-22_item32-build-experiments](bench/sweeps/2026-11-22_item32-build-experiments/README.md)); Lee closed item 32 on 2026-12-15 without running the remaining `clang-cl` ISA / `norm()` 29-board repeats.

## Still needs Lee

See the [decisions](docs/PLAN.md#3-decisions-for-lee) and the [human checks](docs/NEXT_STEPS.md#waiting-for-lee). Decisions 51 to 54 are settled. Decision 42 holds only the migration in 162.

- **Item 625 / Local AI model release sign-off.** Lee granted owner training approval on 2026-12-29 and 2026-12-30 for Round 3 permissive sources, 11 Group A permissive-core boards, and 79 Round 4 `candidate_permissive` sources (`CameraNexus/sitina1` excluded); `release_approved: false` remains enforced on all trained weights pending separate owner release sign-off after Phase CL (`778`–`780`) qualification.
- **Items 92 and 171.** Use the visible editor to check the native zone and track transaction after item 7.
- **Items 137 and 224.** Confirm the signing certificates. Keep the identity checks optional while the median exceeds the limit.
- **Items 260 and 313.** Apply a real swap in KiCad and record the live imports where licensed tools are available.
- **Items 279 and 280.** Review `--preview-conflicts` on ten open connections of Lee's boards (item 279) and decide whether the `--portfolio-pareto` set ships after the 29-board sweep (`17/29` multi-choice, `56/56` zero-DRC; item 280).

- **Item 218.** Merge or close the open pull requests in the order that item 218 gives. Only Lee merges.
- **Items 257 and 285.** Declare the swap groups. Find a second reviewer.
- **Item 274.** Review the 50 open connections independently of a second reviewer. Keep both reviews separate until both are complete.
- **Step `P1` (Plan item 7 — KiCad GUI edit loop):** Move a part on one of Lee's boards in the visible KiCad `10.0.9` editor on the PC, run "Re-route selected parts", confirm `< 10 s` to a reviewable board and single undo.
- **Item 177.** Supply independent loads and operating conditions for at least three authorized boards. Keep these values separate from current inference.
- **Step `V2` (Plan item 20 — tag `v0.2.0`, waits on `V1`):** Tag the verified release candidate once `V1` produces a green full gate and release dry run.
- **Settled on 2026-12-15 (removed from waiting):** `W1` (Automatic Power Planes contract locked in `docs/POWER_CURRENT.md`; `17`, `65 [zone slice]`, `68` prioritized into Wave 1), `S8` (promote `--wide-batch` to default -> `done`, #254), `C9` (promote `--escape-planner` to default -> `done`, #255), `S12` (apply `M = 40M` sequential negotiation stop rule -> `done`, #252), `C4` (fund 3rd bounded regional-repair candidate -> `done`, `C5` ready), `H3` (3 separate-root branches tagged `archive/feature-split-router` `52ae434e`, `archive/feature-track-pcb-routing` `6ee752ed`, `archive/wip-items-1-2` `e10c8842` and deleted from `origin` -> `done`), `M4` (item 32 closed -> `done`), `S13` (`--global-route` stays opt-in -> `done`), `S14`/`S15` (3rd coarse level NO-GO -> `done`), and the temporary `AGENTS.md` KRT DRC exception removed (`0` new DRC on all 29 boards).

Earlier questions and assumptions follow. Use the current decisions in section 3 of the plan.
- Placement (plan decisions 35 to 40, of 2026-11-23). Settled: which parts are placed (35),
  per region and per net (36), weighted wirelength with hard constraints (37), and that it
  waits until everything else in the plan is finished (40). Decision 39 now accepts published
  measurements of somebody else's board for item 155. Simulated temperatures cannot certify a
  part against its rating. Decision 38 covers cached lookups during the run from pcbparts.dev and
  Zenode. Lee has a Zenode subscription and a run may use as much of it as it needs.
  He has said that pcbparts.dev's terms allow a router anyone can run to call it. Open:
  Zenode's terms on the same point and both services' limits (not read yet; plan item 43
  reads them first); where the cache lives and what a run does when a
  service cannot be reached (38 has working assumptions); the weights, and which rules are
  hard (37); and a rule for assembly and rework access, which no input holds today (37). Item
  44 cannot be judged without boards whose currents are known from elsewhere: none is in the
  repository.
- Completeness (plan decisions 31 to 33; decision 30, parts off the board, is settled): whether
  coldfire and video stay measured with their pours stripped (31); what completion may cost in
  expansions (32: 25% in total is assumed; step S11 prices #112's negotiation tail on video);
  and the bar for a board that cannot be shown completable, which today means video and the last
  connection of StickHub (33, step C10).
- Decision 23: the content-keyed memo is not built, and stands unless he accepts a hash.
- Decision 15: real widths and clearances for the stand-in. Whether the ordinary rule corpus's
  high-voltage nets move to nets with the copper gap (it moves the gate's baselines).
- The "Claude VM" deploy key: remove it when it is no longer needed.
- FCRoute's paper (IEEE TCAD 42(3), 2023) is behind a paywall he has no access to; the
  literature page holds what its abstract and a later paper say.

## Findings to keep

Each is on a page of its own; this list says where to look. A figure timed on a cloud machine is
a screen, not a verdict (AGENTS.md, "Speed is measured on Lee's PC").

- On video, rip-up repair and the second chance after clean-up run no search at all: the
  second chance before them spends the whole work budget (93.8M expansions against 65M). Plan
  item 39.
- Before item 37 the reader split `"TA-101"-1` into two missing pins. With #78 merged, the
  session contains that net and KiCad and the router agree on coldfire’s open connections.
- The router can leave solder-mask bridges: with +1V8 routed first on StickHub (an experiment),
  KiCad reports 13 `solder_mask_bridge` violations where tracks pass under the logo on the
  mask layer. The default routing of the 8 demos has none. No item holds this; it is a rule the
  router does not know.
- About three quarters of the A* loop's legality tests are on neighbours the search then
  discards, on all 8 demos and two synthetic rule boards (#50; [docs/PERFORMANCE.md](docs/PERFORMANCE.md),
  "Legality tests a cost test placed first would skip"). A count, not a timing.
- Huge pages gave 1.14x on coldfire on the Linux cloud machine with identical output (#44,
  `bench/sweeps/2026-11-20_micro-ab/`). On Windows it takes code: item 34's `--large-pages`, measured on the PC at 1.05x to 1.10x on three demos (above).
- On the synthetic StickHub-rules-sealed, 46% of the time was the C library's `hypot`; #42 took
  it out of `norm()` for 1.38x to 1.52x on that board on the cloud machine
  (`bench/profiles/2026-11-20_stickhub-rules-sealed/`, `bench/profiles/2026-11-20_hypot-ab/`).
- Repeated searches are rare and exact (item 23, #39): a memo across the run has nothing exact
  to find.
- A weighted A* does not pay, and Jump Point Search does not fit
  (`bench/sweeps/2026-11-20_vm-hypot-avx2-weight/`; [docs/LITERATURE.md](docs/LITERATURE.md), "Third round").
- Threads exist only inside one batch of a negotiation pass, and a batch averages 1.43 nets on
  video (plan finding H2). On the PC the thread count changes nothing that one run per count
  can show (H8, H9; `bench/sweeps/2026-11-20_pc-first-sweep/`).
- The report is one struct, one JSON writer and one reader; every item that adds a counter
  touches all three (plan section 4, under the lane table).
- `segments_intersect` changed with #56: it rejects two segments whose bounding boxes are more
  than 1e-9 apart before it looks at orientations. Before that, two segments on one line could be
  reported as intersecting while far apart (a pair 38 mm apart is in `tests/test_geometry.cpp`).
  The new answer is the right one; no demo's session moved.
- `segments_intersect` can give a different answer when the ends of a segment are named in the
  other order, at the edge of `orient`'s tolerance (the tolerance is scaled from the first
  point). Found on 2026-11-21 by a test's walk: 1 pair in 200,000. Not fixed, and older than #56.
- Lee's PC reports its processor as "AMD Ryzen 9 9950X3D2 16-Core Processor" (read from the
  machine on 2026-11-21). Pages written before then call it a 9950X3D, among them
  `bench/sweeps/2026-11-20_pc-first-sweep/` and [docs/PERFORMANCE.md](docs/PERFORMANCE.md), "On Lee's PC"; those
  dated records are left as they were written.
- On macOS `os.killpg` raises `PermissionError` for a process group that is dead and not yet
  reaped; that failed a test twice on 2026-11-21 and is fixed (#57; AGENTS.md, "Traps").
- A far-off track is no longer fatal but is still slow: the tables it reaches are bounded at
  96 MB each. Sizing them by item count is kept for later in the plan's section 5, not an item.
- `tests/python/test_briefs.py` allows a dependency inside one step of the order of work, and
  does not check the order inside a lane (left as it is by #38).
- The DSN export runs in the IPC plugin's one thread (recorded as known in #34).
- For record 0014, KiCad Routing Tools was killed by signal 9 on video after 1022 s; the cause
  is not known.
- **TopoR, read on 2026-11-23** (Lee's request; nothing built, TopoR not run):
  [docs/TOPOR_COMPARISON.md](docs/TOPOR_COMPARISON.md) holds how it works (topology on a
  triangulation first, geometry as a taut string afterwards; a complete but illegal board in
  seconds, then optimisation; several results kept as a convex hull over length and vias), its
  features against HyperRoute's, 15 numbered gaps and six ideas to test. Its speed and quality
  figures are the vendor's: no independent benchmark was found.

## Latest measurements, and where each came from

- **31 December 2026.** [StudyPC](docs/BENCHMARKS.md#studypc-on-31-december-2026)
  recorded 2,805/2,835 in 156.08 s on the demos and 3,924/4,688 in 309.63 s
  on KRT. The [Actions comparison](docs/OTHER_ROUTERS.md#published-comparison-on-31-december-2026)
  used another revision. Its KRT count was 3,940/4,688. The [Apple results](docs/BENCHMARKS.md#apple-silicon-on-30-december-2026)
  use same-host ratios. [Linux scaling](docs/PERFORMANCE.md#tiled-video-scaling)
  gives counts and memory through 46,656 connections.

- **21 December 2026.** The [default records](docs/BENCHMARK_HISTORY.md) include route quality and clearance checks for both suites.
  KiCad 10.0.9 counted 2,805/2,835 on the demos (`pc/0035`) and 3,940/4,688 on KRT (`krt-boards/0028`).
  All 29 session hashes and expansion counts match the previous records. The PC was in use. These times give no speed comparison.

- **19 December 2026.** The [default records and lane comparison](bench/sweeps/2026-12-19_item94-escape-lanes/README.md)
  give 2,805/2,835 on the demos (`pc/0034`) and 3,940/4,688 on KRT (`krt-boards/0027`).
  The PC was in use with ordinary pages. Use the counts and DRC checks for comparison. These runs do not establish a speed difference.

- **Exclusive Step M2 PC qualification for `MC7`, `MC8`, `main --parallel-astar`, and 29-board Step `C12` (PR `#258` `713f881e`, 2026-12-16, [evidence](bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md)):** Lee's Ryzen 9 9950X3D2, AMD Clang `24.0.0git`, ordinary pages, KiCad `10.0.9`:
  - **Step `MC7` (item `79`, `#211` `c88f3d31`):** `MISSES KILL BAR` (`2/2` `.ses` SHA-256 bit-identical; `coldfire +8.57%` not resolved; `video -5.11%` not resolved, `endgame + second_chance` `-8.48%` vs `>= 20%`). Harmless opt-in behind `--parallel-astar`.
  - **Step `MC8` (item `80`, `#213` `4b9bb85c`):** `MISSES >= 8% KILL BAR` (`8/8` `.ses` SHA-256 & exp bit-identical; `0/8` resolved faster; `video -2.72%`, `coldfire -6.59%`, 8-demo median sum `-3.72%`).
  - **`main` (`90aaee99`) Default vs `--parallel-astar`:** `KEEP AS OPT-IN` — **`video` resolves `faster` (`80.417 -> 74.369 s`, `-7.52%` / `1.081×`, `3/3` wins; `endgame 1.42×`, `second chance 1.10×`)**, `2,803/2,835` (`+0` on all 8 demos), `1,461` vias, `0/8` new DRC; 8-demo median sum `-5.00%`.
  - **Step `C12` (item `87`, `#226` `405da094`, 29 boards × 4 configs = 116 KiCad `10.0.9` round-trips):** `0/116` DRC, `6/6` `1t == 32t` PASS — `--via-renegotiate` **DROP** (`0/41` commits, `+3.08%` exp); `--pass-rollback` **PROMOTE CANDIDATE** (`+7` on `haasoscope_pro_max_test`, `0/29` regressions, `+0.14%` exp); `--prune-unroutable` **KEEP as opt-in** (`+12` net, `orangecrab -8`, `+8.01%` exp); combined **DO NOT BUNDLE**.
- **Latest default-settings PC records `pc/0026` (8 KiCad demos) and `krt-boards/0019` (21 KRT boards), 2026-12-16** (PR `#239` `90aaee99` / `69c26b7`, exclusive PC slot, ordinary pages, AMD Clang `24.0.0git`, KiCad `10.0.9`; [pc/0026](bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json), [krt-boards/0019](bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json)):
  - **8 KiCad demos (`pc/0026`):** **`2,803 / 2,835`** (98.9%, `32` open, **`5/8` complete** incl. `coldfire 534/534` [`359` vias, `251.7M` exp, `31.32 s`]; opens: `video 1,432/1,458` [`26` open, `923` vias, `999.7M` exp, `75.20 s`], `StickHub 222/226` [`4` open], `interf_u 198/200` [`2` open]), **`1,461` vias**, **`1,301.8M` exp**, **`111.99 s` router time** (`113.65 s` wall), **`0/8` new KiCad `10.0.9` DRC**.
  - **21 KRT boards (`krt-boards/0019`):** **`3,932 / 4,688`** (83.9%, `756` open, **`10/21` complete** incl. `tigard 290/290`), **`1,711` vias**, **`3,799.4M` exp**, **`251.61 s` router time** (`257.26 s` wall), **`0/21` new KiCad `10.0.9` DRC**.
  - **Progression from `pc/0021`/`krt-boards/0014` (`1,307.4 s`) to `pc/0026`/`krt-boards/0019` (`363.6 s`, `3.60×` faster, `0/29` new DRC):** `pc/0022`/`krt-boards/0015` (`#252` `S12` `M=40M` stop rule: `2,792/2,835` in `256.27 s`, `3,935/4,688` in `564.26 s`) -> `pc/0023`/`krt-boards/0016` (`#254` `S8` `--wide-batch` default: `2,783/2,835` in `104.30 s`, `3,892/4,688` in `221.32 s`) -> `pc/0024`/`krt-boards/0017` (`#255` `C9` `--escape-planner` default: `2,803/2,835` in `117.07 s`, `3,892/4,688` in `226.46 s`) -> `pc/0025`/`krt-boards/0018` (`#235` `K2` Cause #3: `+40` KRT to `3,932/4,688` in `234.06 s`) -> `pc/0026`/`krt-boards/0019` (`#239` `C4`/`C5`: `2,803/2,835` in `111.99 s`, `3,932/4,688` in `251.61 s`).
- **Step S14 / S15 two-level scaling on `1×–16×` synthetic tiled `video` (PR #205, Plan item 31, 2026-12-15):** 21 timed runs on Lee's Ryzen 9 9950X3D2 (`--pin-main-cpu 20`, ordinary pages) across `1,458–23,328` connections with **`0` new KiCad 10.0.8 DRC across `17/17` checked boards**: coarse global stage stays `<= 1.371%` (`9.40 s / 685.48 s`, `2,361,248` coarse nodes, `99.64%` hit rate on `video-16x`) and peak RAM stays `<= 11.21 GiB` (`8.9%` of `126 GiB`), while `max_cells` (`60M`) coarsens the fine grid at `4×`/`8×`/`16×` (a fine-grid cap, not a coarse-graph scaling limit); 3-round M2 A/B on `video-2x` (`--wide-batch --global-route` vs `--wide-batch`) resolved `1.492×` faster (`249.85 -> 167.45 s`, `-45.66%` exp) at `-45` routed (`2,745` vs `2,790/2,916`). Third coarse level closed **NO-GO** (`N` left unset; item 31 closed `done 2026-12-15`). Phase P census at `16×` exposed `60.8%–70.6%` serial `endgame + second_chance`, `2 GiB` scratch throttling `16 -> 7` workers despite `701 MiB` paged slabs (`53K–81K` `slab_frees`), and pass-1 concurrency reaching `2,968` (`8×`) and `5,936` (`16×`).
- **Step S13 `--global-route` vs default across all 8 KiCad demos (PR #204 `c76daf1b`, Plan item 11, 2026-12-15, [evidence](bench/sweeps/2026-12-15_s13-global-route-8demos/README.md)):** 48-run exclusive-slot interleaved M2/M3 A/B (`--pin-main-cpu 20`, ordinary pages) on `main` `76149457`: `video` **`1.621×` faster** (`305.61 -> 188.49 s`, `-45.62%` exp, `-6` routed `1,423/1,458`), `pic_programmer` `1.190×` (`125/125`), while `coldfire` regressed **`0.505×` slower** (`34.06 -> 67.43 s`, `-7` routed) and `interf_u` regressed **`0.439×` slower** (`4.62 -> 10.53 s`, `+1` routed) due to post-negotiation `repair` blow-up; `0` new KiCad 10.0.8 DRC on all 8 demos and `1t == 32t` deterministic. Default promotion closed **NO-GO**; `--global-route` stays opt-in as-is (item 11 closed `done 2026-12-15`).
- **Exclusive M2 qualification for PR #199 (MC6a, all 29 boards) and PR #200 (MC5, 4 heavy boards) (PR #201 `c79bdf73`, 2026-12-15, [qualification report](bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification/README.md), [MC5 design report](bench/sweeps/2026-12-15_mc5-single-ccd-parallel-astar/README.md)):** 210 exclusive-slot ordinary-page runs (`--pin-main-cpu 20`):
  - **PR #199 (Step MC6(a) `d22b3b3d`, Zen 5 AVX-512 / AVX2 SoA exact-copper clearance):** `29/29` default + `2/2` `--wide-batch` `100%` exact `.ses` SHA-256 and expansion equality, `0` resolved slowdowns, `2.75×–6.35×` kernel micro-screen; end-to-end 8 demos `-1.56%` (`331.97 -> 326.79 s`, `not resolved`), `coldfire --wide-batch` `-3.44%` resolved (`12.958 -> 12.513 s`) — merged under Lee's relaxed memory/architecture keep criterion to finish item 78 alongside MC6(b) (`#195`).
  - **PR #200 (Step MC5 `76149457`, opt-in `--parallel-astar` single-CCD `Q=8` sharded parallel A*):** `2.57×–3.23×` pure A* on `coldfire`/`video` solo `>= 100K` searches, `1.26×` `video` / `1.46×` `ulx3s` / `1.44×` `glasgow_revC` faster `endgame` under `--wide-batch`, `1t == 4t == 8t == 32t` bit-identical determinism, `0` new KiCad 10.0.8 DRC; gated behind opt-in `--parallel-astar` (default OFF) to preserve `100%` SHA-256 bit-identity on default and plain `--wide-batch` (`video 1,420/1,458`), with `par_spin_wait` backoff, `hardware_concurrency()` cap, and safe Windows CCD pinning — finishing item 77 and Phase O.
- **Records `pc/0021` (8 KiCad demos) and `krt-boards/0014` (21 KRT boards), 2026-12-15** (PR #198 / Step K2 Cause #2 `plan_no_terminal_pad_access()` and wide-class neck-down propagation, `0cb3814`, merged at `ab7b391f`, Lee's PC, AMD Ryzen 9 9950X3D2, Windows 11 Pro, AMD clang 24.0.0git Release `-O3 -ffp-contract=off`, KiCad 10.0.8, 32 workers, ordinary pages, exclusive PC slot under Step M2 timing protocol; HyperRoute only, prior cross-router comparison reused; [pc/0021](bench/history/pc/0021_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-windows_0cb3814.json), [krt-boards/0014](bench/history/krt-boards/0014_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-krt-boards_0cb3814.json), [Step K2 Cause #2 evidence](bench/sweeps/2026-12-15_k2-cause2-no-terminal/README.md), [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md)):
  - **8 KiCad demos (`pc/0021`):** **2,798 / 2,835** connections routed by KiCad (exact match to `pc/0018` and `FULL_BASELINES` on all 8 demos; 40 off-board excluded on `multichannel_mixer`), **1,309 vias** (exact match to `pc/0018`), **1,332.9 M expansions** (`1,332,859,563`, exact match to `pc/0018`), **388.73 s** router time (`390.02 s` process time; single-run record seconds, not an interleaved A/B claim), **0 new DRC violations** on all 8 demos.
  - **21 KRT boards (`krt-boards/0014`):** **3,951 / 4,688** connections routed by KiCad (**`+102`** vs `krt-boards/0011`: `haasoscope_pro_max_test +28` to `346/544`, `rp2350_fpga_eensy_prePlane +25` to `176/227`, `tigard +23` to **`290/290` complete**, `watchy +19` to `177/192`, `orangecrab_ext_pll +7` to `540/735`; other 16 KRT boards exact match to `krt-boards/0011`), **`10/21` boards complete** (`737` KRT opens left; `no-terminal` opens cut **`202 -> 41`**, **`-79.7%`**), **1,691 vias** (`+116` vs `1,575`), **4,371.8 M expansions** (`4,371,762,545`), **918.65 s** router time (`921.32 s` process time; single-run record seconds), **0 new DRC violations** on all 21 boards.
- **Exclusive M2 qualification for Step M3 step 10, Hybrid MC3b (`#193`), and Step C8/C9 `video` A/B (PR #196 `2b50986d`, 2026-12-15, [evidence](bench/sweeps/2026-12-15_mc3b-m3step10-c8c9-qualification/README.md)):** 84 exclusive-slot ordinary-page runs on Lee's PC (`--pin-main-cpu 20`):
  - **Step M3 Ticket Step 10 (`PASS`, closes M3):** separate-day `2026-12-15` balanced `free` vs `cpu20` won **`3/3`** on `interf_u` (`+16.82%`, `6.332 -> 5.338 s`) and **`3/3`** on `coldfire` (`+16.05%`, `43.119 -> 36.303 s`, **`0.87%`** spread), with `ci_regression.py` and `determinism.py` 8/8 PASS.
  - **Hybrid Step MC3b (`#193` `fe54818a`, `KEEP`, closes item 75):** zero-overhead flat-vs-paged dispatch + `recycle_warm()` passed `<= 3%` `1t` overhead on all 4 boards (`coldfire +0.14%`, `ulx3s -1.14%`, `glasgow_revC +0.46%`, `video -5.12%`), delivered **`1.41×` (`-29.01%`, `93.01 -> 66.03 s`)** on `video` at default `2 GiB` (`4w -> 16w`, bar `>= 15%`), matched `16w` flat `24 GiB` within `+2.23%` (`64.59 -> 66.03 s`) at **`2.62×` less RAM** (`11,752 -> 4,492 MiB` Peak PF, `-36.54%` page faults), and stayed `100%` bit-identical across all modes and thread counts.
  - **Step C8 / C9 `video` A/B (`#192`):** `default` `283.70 s` vs `--escape-planner` `337.26 s` = **`1.189×`** (`+18.88%`, `slower`) for `+6` routed (`1,435/1,458`), `+40` vias (`942`), `1.20×` exp — completing the 3/4 Step C9 scorecard for Lee.
- **Step MC6(b) deterministic `--portfolio N` (PR #195 `924e203b`, 2026-12-14, [evidence](bench/sweeps/2026-12-14_mc6b-deterministic-portfolio/README.md)):** `in use` slot functional/DRC qualification (no wall-time claim) — `--portfolio 8` closed **`+40` additional KiCad 10.0.8-verified clean connections** across 11 incomplete boards (**`4.0×`** over `>= +10` kill bar, `0` new DRC on 11/11, `1t == 8t == 16t` exact `.ses` SHA-256, `--portfolio 1` bit-identical): `+17` demos (`StickHub 226/226` 100%, `coldfire 534/534` 100% `-9` vias, `interf_u 199/200` `-6` vias, `video 1,439/1,458` `-37` vias) and `+23` KRT (`ulx3s +7`, `haasoscope_pro_max_test +6`, `fb_t2q_pairs2 +5`, `glasgow_revC +4`, `rp2350_fpga_eensy_prePlane +1`, `watchy -5` vias).
- **Exclusive M2 qualification for Step MC2 (`#190`), Step S7 (`#191`), and initial MC3 (PR #194 `842c6d68`, 2026-12-14, [evidence](bench/sweeps/2026-12-14_mc2-s7-mc3-m2-qualification/README.md)):** 97 exclusive-slot ordinary-page runs (`--pin-main-cpu 20`): Step MC2 **PASS** (`layer-change reroute` `1t -> 8t` **`2.56×`** on both `video` `26.90 -> 10.53 s` and `coldfire` `7.71 -> 3.01 s`, `>= 2.5×` kill bar); re-scored Step S10 full late `8t` vs `1t` **`2.11×`** `video` / **`2.54×`** `coldfire` (closed short of `3.0×`); whole-board `--wide-batch` on `video` **`4.40×`** (`283.39 -> 64.43 s`, `15.4%` CPU) and `coldfire` `2.51×` (`36.41 -> 14.49 s`); initial pure-paged MC3 rejected for `+6.97%–7.41%` `1t` overhead (fixed by Hybrid MC3b in #193/#196).
- **Step C8 selective fine-pitch escape planning (PR #192 `9476c0f0`, 2026-12-14, [evidence](bench/sweeps/2026-12-14_c8-fine-pitch-pad-access/README.md)):** 4-sided hollow QFP filter + `gap <= w_def_` + dead-end 1-layer via omission: 8 demos **2,807 / 2,835** (`+9` vs `pc/0018`: `coldfire 534/534` `354` vias, `video 1,435/1,458` `+6` / `-320` vias / `-57.41%` exp vs C7), 8-demo vias **1,452** (`+10.92% <= +15%`), `0` new DRC across 8 demos + 5 key KRT (`haasoscope_pro_max_test` completes at `318/544`, `watchy` `0` DRC), `1t == 8t == 32t` deterministic.
- **Step S7 cutout edge-clearance DRC fix and `--wide-batch` floor recovery (PR #191 `f296b042`, 2026-12-14, [evidence](bench/sweeps/2026-12-14_s7-wide-batch-drc-floors/README.md)):** **`0/29` new KiCad 10.0.8 DRC** under `--wide-batch` (`watchy 6 -> 0` and `--escape-planner 7 -> 0`), `+33` routed connections recovered vs S5 (`6,599/7,523`, `-105` vias vs default; 8 demos `2,792/2,835`, `7/8` at/above default: `StickHub 224`, `interf_u 198 +1`, `coldfire 533 +2`, `video 1,420 +10`), `1t == 8t == 16t` deterministic, signed 9-board trade list recorded for Step S8.
- **Step MC4 offline Read-Set TLS replay screen (PR #189 `22f3de25`, 2026-12-14, [evidence](bench/sweeps/2026-12-14_mc4-tls-replay-screen/README.md)):** **NO-GO** (`0/3` target boards met `>= 60%` survival / `>= 1.80×` speedup: `video` `1.19×` / `15.8%`, `coldfire` `1.25×` / `27.5%`, `ulx3s` `1.58×` / `23.6%` at `W=8`; lockstep `< 1.0×` on all 5 boards); `tools/tls_replay.py` (99% coverage) archived.
- **Steps S9, S10 and MC1 `--wide-batch` thread/memory scaling (PR #187 `7d131e35`, 2026-12-14, [evidence](bench/sweeps/2026-12-14_s9-s10-mc1-wide-batch-scaling/README.md)):** exclusive-PC pinned (`--pin-main-cpu 20`, ordinary pages) `--wide-batch` scaling across `1t/4t/8t/16t/32t` on `video` and `coldfire` (35 runs, `1t==4t==8t==16t==32t` byte-identical): `video` negotiation hit `3.43×` at `4w` (`2 GiB` cap), **`5.01×`** at `8w` (`-31.6%` vs `4w` PASS) and **`5.86×`** at `16w` (`-41.5%` PASS, `-36.57%` exp), lifting `video` total vs pinned default `32t` (`239.81 s`) to **`3.31×` (`8w`)** and **`3.50×` (`16w`)**, then regressed at `32w` (`18.0 GiB` Peak Private Commit); exposed `39%–41%` serial `layer-change reroute`.
- **Opt-in `--escape-planner` records `pc/0020` and `krt-boards/0013` (Step C7, PR #186 `c818e5cb`, 2026-12-14):** Lee's PC, AMD clang 24.0.0git, KiCad 10.0.8, ordinary pages ([pc/0020](bench/history/pc/0020_2026-12-14_step-c7-items-15-and-29-escape-planner-on-windows_3ee6f87.json), [krt-boards/0013](bench/history/krt-boards/0013_2026-12-14_step-c7-items-15-and-29-escape-planner-on-krt-boards_3ee6f87.json), [Step C7 evidence](bench/sweeps/2026-12-14_c7-escape-planner-29boards/README.md)): 8 demos **2,799 / 2,835** (`coldfire 534/534` PASS, `video 1,427/1,458` `-2`), **1,791 vias** (`+36.82%` vs `1,309` in `pc/0018`, FAIL `<= +15%`), `0` demo DRC; interleaved A/B `video` **`2.60×` slower** (`638.20 s` vs `245.51 s`, FAIL); KRT `orangecrab_ext_pll` and `ulx3s` historical DRC fixed (`0`), but `watchy` `7` new `copper_edge_clearance` DRC and `haasoscope_pro_max_test` timed out at `1,200 s` (FAIL). Step C8 `pad_map.json` saved.
- **Step M3 CCD main-thread pinning sweep (PR #185 `db388ae7`, 2026-12-14):** 78 exclusive-PC runs across `interf_u`, `coldfire` and `video` ([Step M3 evidence](bench/sweeps/2026-12-14_m3-main-thread-pinning/README.md)): CCD1 `cpu20`/`cpu26` won **14 / 15** rounds per core (`+5.26%` to `+15.32%`), cut `coldfire` spread `5.4×` (`17.99% -> 3.32%`), caught live `1.315×` CCD0 regime flips, and deployed opt-in `tools/ab_bench.py --pin-main-cpu <N>` (normal OS scheduling remains default; ticket step 10 separate-day verification remains).
- **Opt-in `--wide-batch` records `pc/0019` and `krt-boards/0012` (Step S5, PR #184 `3ee6f87c`, 2026-12-14):** exclusive PC slot, ordinary pages ([pc/0019](bench/history/pc/0019_2026-12-14_step-s5-item-64-wide-batch-on-windows_73110c8.json), [krt-boards/0012](bench/history/krt-boards/0012_2026-12-14_step-s5-item-64-wide-batch-on-krt-boards_73110c8.json), [Step S5 evidence](bench/sweeps/2026-12-14_s5-wide-batch-29boards/README.md)): 8 demos **2,780 / 2,835** (`-18`, `1,285` vias, `0` new DRC), 21 KRT **3,786 / 4,688** (`-63`, `1,525` vias, `6` new `copper_edge_clearance` DRC on `watchy`, `0` on 28/29 boards); **`29/29` `1t==8t==32t` SHA-256 PASS**; interleaved A/B `video` **`2.73×`** (`139.05 s` vs `379.85 s`, capped at `4w` by default 2 GiB scratch), `coldfire` `1.31×`, `interf_u` `1.19×`; 10 boards below default routed floor handed to Step S7.
- **Records `pc/0018` (8 KiCad demos) and `krt-boards/0011` (21 KRT boards), 2026-12-14** (PR #157 / Step C6 Plan item 16 4-tier via reduction, 4-stage pull-tight and `#144` final-copper audit, `b29c7ad`, merged with `origin/main` `652045bc` post-C3 #164, post-K2 #168, post-S4 #182, post-S1 #181, post-S3 #180, post-S6 #146, Lee's PC, AMD Ryzen 9 9950X3D2, Windows 11 Pro, AMD clang 24.0.0git Release `-O3 -ffp-contract=off`, KiCad 10.0.8, 32 workers, ordinary pages, exclusive PC slot under Step M2 timing protocol; HyperRoute only, prior cross-router comparison reused; [pc/0018](bench/history/pc/0018_2026-12-14_pr-157-step-c6-item-16-via-reduction-and-pull-tight-on-windows_b29c7ad.json), [krt-boards/0011](bench/history/krt-boards/0011_2026-12-14_pr-157-step-c6-item-16-via-reduction-and-pull-tight-on-krt-boards_b29c7ad.json), [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md)):
  - **8 KiCad demos (`pc/0018`):** **2,798 / 2,835** connections routed by KiCad (exact match to `pc/0017` on all 8 demos; 40 off-board connections excluded on `multichannel_mixer`), **1,309 vias** (`−114` / `−8.01%` vs `1,423` in `pc/0017`: `interf_u` 88 → 66, `pic_programmer` 5 → 1, `StickHub` 51 → 49, `multichannel_mixer` 41 → 40, `coldfire` 287 → 251, `video` 951 → 902), **1,332.9 M expansions** (`1,332,859,563`, `+0.706%` vs `pc/0017`, every demo `+0.00%` to `+3.16%`), **324.09 s** router time (`325.37 s` process time; single-run record seconds, not an interleaved A/B claim), **0 new DRC violations** on all 8 demos, and the first rendered `#144` `Copper audit` table in `docs/BENCHMARK_HISTORY.md` (12,027 segments, 84 90° corners, 45 acute corners, 4 stubs, 85 vias in SMD pads, 7/31 width changes neck/other, 970.13 mm close-run).
  - **21 KRT boards (`krt-boards/0011`):** **3,849 / 4,688** connections routed by KiCad (20/21 exact match to `krt-boards/0010`; `haasoscope_pro_max_test` router-routed unchanged at 316/544 with identical pre-via-reduction expansions, KiCad `319 -> 318` from 1 fewer incidental through-via graze of an unrouted `GND` pad when `GND` dropped `65 -> 46` vias), **1,575 vias** (`−159` / `−9.17%` vs `1,734` in `krt-boards/0010`, every board improved or tied; combined 29-board total **`−273` vias**, `3,157 -> 2,884`, `−8.65%`), **2,428.6 M expansions** (`2,428,576,058`, `+0.375%` vs `krt-boards/0010`), **506.54 s** router time (`511.17 s` process time; single-run record seconds, not an interleaved A/B claim), **0 new DRC violations** on all 21 boards.
- **Records `pc/0017` (8 KiCad demos) and `krt-boards/0010` (21 KRT boards), 2026-12-14** (PR #164 / Step C3 Plan item 39 clean-component retention and bounded exact-hard starved clear-path recovery, `a3816ae`, merged with `origin/main` `33ab055b` post-K2 #168, post-S4 #182, post-S1 #181, post-S3 #180, post-S6 #146, Lee's PC, AMD Ryzen 9 9950X3D2, Windows 11 Pro, AMD clang 24.0.0git Release `-O3 -ffp-contract=off`, KiCad 10.0.8, 32 workers, ordinary pages, exclusive PC slot under Step M2 timing protocol; HyperRoute only, prior cross-router comparison reused; [pc/0017](bench/history/pc/0017_2026-12-14_pr-164-step-c3-item-39-starved-budget-recovery-on-windows_a3816ae.json), [krt-boards/0010](bench/history/krt-boards/0010_2026-12-14_pr-164-step-c3-item-39-starved-budget-recovery-on-krt-boards_a3816ae.json), [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md)):
  - **8 KiCad demos (`pc/0017`):** **2,798 / 2,835** connections routed by KiCad (`+6` vs `pc/0016`, zero losses: `coldfire` 530 → 531/534 `+1` at `−1,927` expansions / `−0.002%`, `video` 1,424 → 1,429/1,458 `+5` at `+3,026,459` expansions / `+0.260%`, all 6 other demos untouched with `+0` expansions; 40 off-board connections excluded on `multichannel_mixer`), **1,423 vias** (vs 1,407 in `pc/0016`), **1,323.5 M expansions** (`1,323,518,333`, `+0.229%` vs `pc/0016`), **363.95 s** router time (`365.51 s` process time; single-run record seconds, not an interleaved A/B claim), **0 new DRC violations** on all 8 demos.
  - **21 KRT boards (`krt-boards/0010`):** **3,850 / 4,688** connections routed by KiCad (`+17` vs `krt-boards/0009`, zero losses on any board: `fb_t2q_human` 115 → 121 `+6`, `orangecrab_ext_pll` 530 → 533 `+3`, `ulx3s` 687 → 690 `+3`, `fb_t2q_pairs2` 118 → 120 `+2`, `fb_t2q_fresh` 120 → 121 `+1`, `fb_t2q_pairs` 120 → 121 `+1`, `glasgow_revC` 743 → 744 `+1`), **1,734 vias** (vs 1,669 in `krt-boards/0009`), **2,419.5 M expansions** (`2,419,505,784`, `+0.753%` vs `krt-boards/0009`; all 13 non-starved boards unchanged from `krt-boards/0009`), **636.61 s** router time (`639.71 s` process time; single-run record seconds, not an interleaved A/B claim), **0 new DRC violations** on all 21 boards. Nine boards are complete; 838 connections remain open across 12 boards.
- **Records `pc/0016` (8 KiCad demos) and `krt-boards/0009` (21 KRT boards), 2026-12-14** (PR #168 / Step K2 Cause #1 boxed-in pad access, `8d4ec0d`, merged with `origin/main` `de30bff3` post-S1 #181, post-S3 #180, post-S6 #146, post-S4 #182, Lee's PC, AMD Ryzen 9 9950X3D2, Windows 11 Pro, AMD clang 24.0.0git Release `-O3 -ffp-contract=off`, KiCad 10.0.8, 32 workers, ordinary pages, exclusive PC slot under Step M2 timing protocol; HyperRoute only, prior cross-router comparison reused; [pc/0016](bench/history/pc/0016_2026-12-14_pr-168-step-k2-boxed-in-pad-access-on-windows_8d4ec0d.json), [krt-boards/0009](bench/history/krt-boards/0009_2026-12-14_pr-168-step-k2-boxed-in-pad-access-on-krt-boards_8d4ec0d.json), [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md)):
  - **8 KiCad demos (`pc/0016`):** **2,792 / 2,835** connections routed by KiCad (identical to `pc/0015`; 40 off-board connections excluded on `multichannel_mixer`), **1,407 vias**, **1,320 M expansions** (`1,320,493,801`, exact match to `pc/0015`), **397.09 s** router time (`398.72 s` process time; single-run record seconds, not an interleaved A/B claim — see S4 `#182` for interleaved S1/S3 verdicts), **0 new DRC violations** on all 8 demos.
  - **21 KRT boards (`krt-boards/0009`):** **3,833 / 4,688** connections routed by KiCad (`+190` vs `krt-boards/0008`, zero losses on any board: `ulx3s` 613 → 687 `+74`, `haasoscope_pro_max_test` 258 → 319 `+61`, `glasgow_revC` 701 → 743 `+42`, `orangecrab_ext_pll` 521 → 530 `+9`, `rp2350_fpga_eensy_prePlane` 148 → 151 `+3`, `watchy` 157 → 158 `+1`), **1,669 vias** (vs 1,464 in `krt-boards/0008`), **2,401.4 M expansions** (`2,401,424,589`; all 15 non-boxed boards unchanged from `krt-boards/0008`), **670.03 s** router time (`673.41 s` process time), **0 new DRC violations** on all 21 boards. Nine boards are complete; 855 connections remain open across 12 boards (`boxed-in` reduced 666 → 247 per [Step K2 evidence](bench/sweeps/2026-12-13_k2-boxed-in/README.md)).
- **Records `pc/0015` (8 KiCad demos) and `krt-boards/0008` (21 KRT boards), 2026-12-13** (PR #112 / item 40 step 20, `1e6664f`, merged into `main` at `95482ad`, Lee's PC, AMD Ryzen 9 9950X3D2, Windows 11 Pro, MSVC 19.52.37032.0 Release x64, KiCad 10.0.8, 32 workers, `--large-pages`, PC in use; HyperRoute only, prior cross-router comparison reused; [pc/0015](bench/history/pc/0015_2026-12-13_pr-112-item-40-check-agreement-on-windows_1e6664f.json), [krt-boards/0008](bench/history/krt-boards/0008_2026-12-13_pr-112-item-40-check-agreement-on-krt-boards_1e6664f.json), [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md)):
  - **8 KiCad demos (`pc/0015`):** **2,792 / 2,835** connections routed by KiCad (`+88` vs `pc/0014`, 40 off-board connections excluded on `multichannel_mixer`), **1,407 vias** (vs 1,049 in `pc/0014`), **1,320 M expansions** (`1,320,493,801` vs `987,152,504`), **638.1 s** router time (`640.1 s` process time, vs `179.6 s` router time in `pc/0014`; PC in use, not an interleaved timing comparison — step M5 profiles it), **0 new DRC violations** on all 8 demos. Open (43): `video` 1,424/1,458 (34 open; 1,162.2 M exp, 561.6 s router time), `coldfire` 530/534 (4 open; 116.0 M exp, 61.6 s; 534/534 with `--escape-planner`), `interf_u` 197/200 (3 open; 28.3 M exp, 8.6 s; accepted by Lee 2026-11-24 and 2026-11-30), `StickHub` 224/226 (2 open; 3.3 M exp, 1.0 s). The other four demos are complete.
  - **21 KRT boards (`krt-boards/0008`):** **3,643 / 4,688** connections routed by KiCad (`+118` vs `krt-boards/0007`, zero losses on any board), **1,464 vias** (vs 1,269 in `krt-boards/0007`), **1,814.3 M expansions** (`1,814,344,760` vs `1,954,258,174`, `-7.2%`), **509.3 s** router time (`516.2 s` process time, vs `342.4 s` router time in `krt-boards/0007`), **0 new DRC violations** on all 21 boards. Nine boards are complete; 1,045 connections remain open across 12 boards (`haasoscope_pro_max_test` 286, `orangecrab_ext_pll` 214, `ulx3s` 214, `glasgow_revC` 110, `rp2350_fpga_eensy_prePlane` 79, `watchy` 35, `fb_t2q_human` 24, `tigard` 23, `fb_t2q_pairs2` 21, `fb_t2q_fresh` 19, `fb_t2q_pairs` 19, `esp_prog` 1).
- **Records `pc/0014` and `krt-boards/0007`, 2026-12-13** (PR #113 / item 16 bounded via reduction, `5cb6797`, merged at `d65d7b4`, same machine, compiler and `--large-pages` setting, PC in use; [pc/0014](bench/history/pc/0014_2026-12-13_pr-113-item-16-bounded-via-reduction-on-windows_5cb6797.json), [krt-boards/0007](bench/history/krt-boards/0007_2026-12-13_pr-113-item-16-bounded-via-reduction-on-krt-boards_5cb6797.json)): 8 demos **2,704 / 2,835**, **1,049 vias** (`-11.8%` from 1,190), 987.2 M expansions, 179.6 s router time, 0 new DRC; 21 KRT boards **3,525 / 4,688**, **1,269 vias** (`-8.5%` from 1,387), 1,954.3 M expansions, 342.4 s router time, 0 new DRC.
- **Main-thread affinity and page backing on asynchronous `video` (#134, 2026-12-13, `fae8640`):** on the `KR_PERSISTENT_RT` build with ordinary pages in an exclusive PC slot, calibration noise was `0.73%`, pinning the main thread to CPU 20 (CCD1) won 11 of 12 counterbalanced pairs (`+5.52%` median saving), and Windows refused 3 of 4 large-page `nodes` blocks with error 1450 (only `66.60%` of bytes had large pages). Steps M1–M3 follow up.
- **Vulkan ray-query clearance index on `video` (#133, 2026-12-13, `c95189e`):** `KR_PERSISTENT_RT` (off by default) raised median `video` time from `154.821 s` to `170.822 s` (`+10.3%`) with byte-identical sessions; asynchronous batching fell within CPU round-to-round spread. Confirms item 19's no-go.

- **GCC 16.2.0 with libstdc++ against Clang 23.1.6, 2026-11-28** (Lee's PC, `main` `111d29b`, 3 interleaved rounds, all 8 demos, `--threads 32 --large-pages`, PC in use; `bench/sweeps/2026-11-28_gcc-vs-clang/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)): sum of medians 176.07 s against 176.09 s, no board resolved, every session and expansion count identical. The MinGW-w64 GCC build passes 353 of 353 tests with warnings as errors. Not kept as a change: the build stays Clang and C++20.

- **Item 24, differential study against `pcb-routing` (`21650e7`) and `fastroute` (`368a815`), 2026-11-23** (Lee's PC, KiCad 10.0.8, `main` `e5ae357`, not a timing benchmark; `bench/sweeps/2026-11-23_item24-differential-study/`, [docs/BENCHMARKS.md](docs/BENCHMARKS.md)):
  - `interf_u` (`198/200` vs `200/200` clean in both): both `/DONE` and `/MA10` pass fixed-grid `158.75 µm` `T1` (`2/2`, 0 existing violations) in both reference boards; ripping up `/DONE` + 2 explain blockers on our own board completes `/DONE` (`199/200`, 0 DRC), while `/MA10` needs multi-order re-negotiation so `/OE-`/`/MA0`/`/CS1-` flip to `bottom_copper` (item 14). Vias (`77` vs `45` `fastroute`): `42` vs `9` `th_only` (item 16).
  - `StickHub` (`224/226` vs `225/226`): HyperRoute misses `+1V8`, `pcb-routing` routes `+1V8` cleanly and misses `/U1D+`, `fastroute` routes `+1V8` (with 9 illegal `0.1124 mm` segments) and misses `/U5D-`; every connection is routed cleanly by at least one clean router, and fixed-grid `T1` (`71.43 µm`) routes both missed `+1V8` corner links (`5/7`, with 4 `+10 µm` pad hits at `0.1537–0.1593 mm`).
  - `coldfire` (`517/534` vs `pcb-routing --coarse-first --max-states 60000000` `527/534` clean): `pcb-routing` routes all 16 fine-pitch QFP misses cleanly (14/16 using `<= 1` via onto one inner layer; 13/16 pass fixed-grid `84.67 µm` `T1` in at least one reference board); both leave `GND` `C115-2` (item 39). Via gap (`297` vs `146`, `+151`): `signal | mid_route` `167` vs `71` (`+96`, 63.6%), `plane` `81` vs `32` (`+49`, 32.5%), `signal | escape` `48` vs `43` (`+5`, 3.3%).
  - `pic_programmer` (`125/125`): `8` of `9` vias are `th_only` (vs `0` `fastroute`, `3` `pcb-routing`), and `93.2%` of expansions (`4.95M` / `5.31M`) oscillate across 17 negotiation passes (item 28).
  - `video` (`1347/1458` vs `fastroute` `1458/1458`, `199+` `track_width` + `1` `clearance`): auditing `fastroute`'s paths for our 111 misses shows **40 (`36%`)** rely on illegal `< 0.20 mm` widths and **71 (`64%`: 62 fine-pitch, 5 no-blocker, 4 congestion)** use legal `>= 0.20 mm` widths throughout; vias (`707` vs `729`): HR has `+107` `signal | mid_route` (`462` vs `355`) and `+62` `plane` (`157` vs `95`), while `fastroute` uses `279` vs `87` `signal | escape`.
  - `multichannel_mixer-unrouted`: exact 40-connection agreement with `pcb-routing` (all 40 off board, decision 30), `34` vs `16` vias (`signal | mid_route` `16` vs `4`).

- **Item 30, integer (fixed-point) search costs and bucket queues (not kept), 2026-11-22** (`bench/profiles/2026-11-22_item30-search-costs/`, `bench/sweeps/2026-11-22_item30-integer-costs/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - Step 0 function profile across all 8 demos on Lee's PC (`main` `9ecbdb9`, Clang 23.1.6, `--large-pages`, PC in use): `open_list + via_walk` is `14.49%` on `coldfire` (`13.88% + 0.61%`), `19.79%` on `interf_u` (`18.47% + 1.32%`), `18.14%` on `video`, `15.99%` on `pic_programmer`, `15.70%` on `complex_hierarchy`, `15.33%` on `multichannel_mixer`, `11.16%` on `StickHub`, `11.36%` in-exe on `ecc83-pp` (`21.39%` on synthetic `interf_u-rules`). The `1e-4f` stale check in `search_window` was already replaced by `kFlagExpanded` in item 9, and `recent_via_near` was already cut to `0.00%–1.32%` by `#56`'s `since_via`.
  - Step 1 (`128/181` fixed-point `uint32_t`, `uint16_t hist_` `1/16`, `pres_` `1/256`, `RadixHeap`) and Step 2 (`FRadixHeap` and `DialRadixHeap<4096>`, both byte-identical to Step 1 across all 8 demos) in a 3-round interleaved PC A/B (`tools/ab_bench.py`, `--large-pages`): lost 14 routed connections across 4 demos (`interf_u` 198->193, `StickHub` 231->228, `coldfire` 525->523, `video` 1360->1356), took more passes on `complex_hierarchy` (9->10) and `multichannel_mixer` (10->11), and failed the 15% ns/exp bar (`interf_u` -6.5% / `coldfire` -12.4% unresolved / `video` +2.3% median; quiet-round `coldfire` -2.3%). Neither Step 2 queue beat `RadixHeap` (`FRadixHeap` +2.0% `coldfire`, +2.4% `video`; `DialRadixHeap<4096>` slower on 8/8 demos). Recorded as not kept and added to `AGENTS.md`'s ruled-out list; router code on `main` is unchanged.

- **Item 11, `--global-route` (opt-in), 2026-11-22** (`bench/sweeps/2026-11-22_item11-global-routing/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - All 8 demos on Lee's PC (Clang 23.1.6, KiCad 10.0.8, 32 threads, `--large-pages`, PC in use, 0 new DRC on all 8, 32t/1t deterministic, default routing unchanged): total expansions down **31.6%** (`982.7M` to `671.8M`), sum of 3-round interleaved medians **1.23x** (`210.12 s` to `171.41 s`, `-38.71 s`).
  - `video`: **-40.9%** expansions (`715.0M` to `422.8M`), **1.36x** faster (`149.09 s` to `109.35 s` median, `135,648` coarse nodes, `0.51 s` coarse stage), `1342/1458` (`-5`). `pic_programmer` **-39.6%** exp / **1.39x** (`125/125`); `multichannel_mixer` **-23.5%** exp / **1.14x** (`160/200`); `coldfire` **-10.8%** exp / 0.99x unresolved (`515/534`, `-1`); `complex_hierarchy` +33.6% exp / 0.70x (`112/112`); `interf_u` +8.9% exp / 0.91x unresolved (`189/200`, `-9`); `ecc83-pp` and `StickHub` skipped (`< 250k` cells/layer). Stays opt-in because no tested variant kept `interf_u` (`-3` to `-9` across all 8 variants) or hit `>= 1347` on `video` simultaneously with `-40%` expansions.

- **Item 33, counts 2 and 3, 2026-11-22** (`bench/sweeps/2026-11-22_item33-counts-2-and-3/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - Count 2 (`--count-target-failures`, 8/8 byte-identical `.ses`, equal at 1 and 4 threads, after item 9):
    failed-search share is down to **0.98%** on `coldfire` (`<=1k` 0.40%, `<=100k` 0.78%) and
    **2.91%** on `video` (`<=1k` 1.14%, `<=100k` 2.00%), because item 9's post-negotiation backward
    A* already exits early on boxed-in failures. Only `interf_u` keeps a large share (26.20% failed,
    13.83% `<=10k`, 23.37% `<=100k`, ~1.4% of the 8-demo expansion sum). Verdict: do not build a
    separate target-end probe.
  - Count 3 (`--pin-order prim|farthest|dsn`, 0 new KiCad DRC in all 24 runs): `prim` (2702/2875,
    982.7M exp) beats both `dsn` (2676/2875, 1.28x exp, worse on 7/8 boards) and `farthest`
    (2641/2875, 1.85x exp, worse on 8/8 boards). Verdict: keep Prim.

- **Item 27, 2026-11-22** (`bench/sweeps/2026-11-22_item27-pool-step1/`, [docs/PERFORMANCE.md](docs/PERFORMANCE.md)):
  - Creating threads was never the cost: at most 1301 threads in a run of video at about 80
    microseconds each on the PC, 0.10 s of 196.6 s. What 32 threads cost was their search state,
    sized at the start for all of them: 0.05 s to 0.23 s a board, all that the small boards lost.
  - From one sequential run replayed in expansions (the same on every machine): today's batches
    give at most 1.07x on video's negotiation with any number of workers; item 27's step 2
    (scheduling by dependence) at most 1.15x, a no-go; routing 32 nets side by side whatever
    their windows (item 12's ceiling) 5.17x at 8 workers, if it costs no extra pass.
  - 44% of video's expansions, 48% of coldfire's and 71% of interf_u's are outside negotiation.
  - On the PC (three interleaved runs, sessions identical): the pool is 1.15x to 1.24x faster at 32
    threads on three small boards, resolved; nothing else resolved. video at 1 thread measured 9%
    slower in three rounds and 2% faster in five more with the same binary: the machine.
  - Item 12's experiment (`bench/sweeps/2026-11-22_item12-snapshot-experiment/`): a no-go against
    its 5x bar. No schedule that keeps the routing allows more than about 1.4x on negotiation.
    Found on the way, in the router's own counts and unchecked by KiCad: one net at a time routes
    coldfire with 0.66x the expansions; keeping contending nets apart routes it with 0.80x and 3
    more connections.

- **Record 0013** (2026-11-19, 2-core cloud machine, every router re-run): HyperRoute 2698 of
  2875 routed, no new DRC violation on all 8 demos, 991 s; fastroute 2818 with 4 boards clean,
  2630 s; AutoRoute 2459 with 1 board clean, 622 s. [docs/BENCHMARKS.md](docs/BENCHMARKS.md) has the table.
- **Historical — Unrouted, 173 in `pc/0002` (item 9, 2026-11-22, before item 36 excluded 40 off-board pads and #112 cut demo opens to 43 in `pc/0015`):** video 111, multichannel 40, coldfire 18, interf_u 2, StickHub 2.
  Confirmed by KiCad's count on a cloud machine on 2026-11-22 (`a29d38c`), and classified by cause
  (`bench/sweeps/2026-11-22_completeness-gaps/`): multichannel's 40 all have a pad off the board
  (44 pads wholly outside the outline, none straddling; no other demo has one), so by decision 30
  it is 160/160 and the total 2702/2835.
- **Three experiments of the same day, none a change to the router** (same folder): coldfire with
  `--escape-planner` 532/534, 0 new DRC, 416 vias against 297, and video 1365/1458, 0 new DRC,
  1044 vias against 707 and 100.5% more routing expansions (1,433.8M against 715.0M; 97.7%
  more counting `--explain-unrouted`'s searches after routing); the work budget's floor raised
  from 65M to 400M in a local build routes 1 more on coldfire (517/534, 3.4% more expansions) and
  12 more on video (1359/1458, 38.6% more), 0 new DRC on both; with the pours kept, coldfire
  444/478, StickHub 97/128, interf_u 141/164 with 4 new violations.
- **Record `pc/0002` and 3-round PC A/B (item 9, 2026-11-22, Lee's PC, `624332c` merged with `main`
  `fb846e3`, Clang 23.1.6 `-O3 -ffp-contract=off`, KiCad 10.0.8, PC in use, HyperRoute only per
  decision 28):** 2702 of 2875 routed (`+4` on `interf_u`, `198/200`), 0 new DRC on all 8 demos,
  209.2 s total; total expansions down 34.45% (`coldfire` -34.45% to 192,474,031, `video` -36.25%
  to 715,031,871, all 8 boards down). Interleaved 3-round A/B vs `main` `fb846e3`
  (`bench/sweeps/2026-11-22_item-9-heuristic-ab/`): sum of medians 253.68 s to 202.79 s (1.25x,
  -50.89 s); `video` 1.31x (186.49 to 141.98 s), `coldfire` 1.15x (55.44 to 48.18 s),
  `complex_hierarchy` 1.10x (0.28 to 0.26 s); `interf_u` 0.90x (7.60 to 8.49 s while routing +4);
  the other four unresolved. `coldfire --escape-planner`: 532/534 by KiCad (+2), 0 new DRC,
  287,853,392 exp. All 8 demos deterministic across 32t/1t (`tools/determinism.py`).
- **Records 0014 and 0015** (cloud machine): the same routed counts; video 4.84% fewer
  expansions since item 23. [docs/BENCHMARK_HISTORY.md](docs/BENCHMARK_HISTORY.md) has every record.
- **The first sweep on Lee's PC** (2026-11-20, one run per thread count, the PC in use):
  interf_u 14.2 s to 19.5 s, coldfire 126.7 s to 156.1 s, video 420.2 s at 1 thread and 338.1 s
  at 8. One run per count resolves nothing under about 20%. [docs/PERFORMANCE.md](docs/PERFORMANCE.md), "On Lee's PC".
- **#56 on Lee's PC** (2026-11-21, measured by the session that wrote it: three interleaved
  rounds, all 8 demos, the PC in use, Clang 23.1.6 and not MSVC, `170c3ee` against `889d84c`):
  1.26x on video to 3.34x on StickHub, 1.41x on the sum of the medians, every session identical.
  `bench/sweeps/2026-11-21_astar-hot-path-ab/`. Not a benchmark record: item 35 is still to do.
- **#56 checked again on a cloud machine** (2026-11-21, GCC, `97149ec` against `f50f141`, one run
  each): the sessions and the expansion counts are the same on all 8 demos and on the synthetic
  interf_u-rules and StickHub-rules. Its seconds there are a screen and are not quoted.
- **#58 on Lee's PC** (2026-11-21, measured by the agent that wrote it: three interleaved
  rounds, all 8 demos, the PC in use, Clang 23.1.6, `4710c3d` against `9290c53`): 1.16x on video
  to 1.41x on ecc83-pp, 1.18x on the sum of the medians, every session identical.
  `bench/sweeps/2026-11-21_grid-via-stamp-ab/`. That is of the pull request before its review
  fixes. **A second A/B on the PC measured them after the fixes** (2026-11-21, 21:53 to 22:24 UTC,
  three interleaved rounds, all 8 demos, the PC in use, the build of `9290c53` against `8dab11c`):
  every session and expansion count identical, and no speed difference resolved on any board
  (ratios of medians 0.94x to 1.13x, all ranges overlapping). The same folder holds it
  (`review-fixes_runs.jsonl`, `review-fixes_summary.json`, and a section of its README).
- **#58 checked on a cloud machine** (2026-11-21, GCC, against `4710c3d`): the sessions and the
  expansion counts are the same on all 8 demos and the two synthetic rule boards, with
  `--escape-planner` on coldfire and at one thread; and `RouterOptions::self_check` finds no
  difference on any of them (917 comparisons on video).
- **Tests with #58** (cloud machine with KiCad 10.0.8, 2026-11-21, GCC, warnings as errors):
  `ctest` 198 of 198; the Python tests, 335 passed and 20 skipped.
- **Record `pc/0001` (item 35, 2026-11-21, Lee's PC, `0acc613`, Clang 23.1.6, KiCad 10.0.8, default
  settings, all 32 threads, HyperRoute only per decision 28):** 2698 of 2875 routed, 0 new DRC on
  all 8 demos, 268.0 s total (`ecc83-pp` 0.06 s, `complex_hierarchy` 0.35 s, `multichannel_mixer`
  1.12 s, `pic_programmer` 1.27 s, `StickHub` 1.94 s, `interf_u` 8.28 s, `coldfire` 58.27 s,
  `video` 196.67 s). Every board matches cloud record `0015` identically on routed counts, vias,
  track_mm, expansions and 0 new DRC. Filed in `bench/history/pc/`.
- **1t vs 32t spread and `video` determinism on Lee's PC (item 35, 2026-11-21, `tools/ab_bench.py`,
  3 interleaved rounds, all 8 demos, PC in use, `0acc613`, Clang 23.1.6):** sum of medians 273.00 s
  at 1 thread vs 267.70 s at 32 threads (1.02x; `video` 202.72 `[201.61..204.34]` vs 196.73
  `[193.74..205.44]`, `coldfire` 57.92 `[57.64..58.73]` vs 58.10 `[57.75..59.01]`, both not
  resolved; the 4 smallest boards are 1.07x–1.24x slower at 32t; at 32 threads the router's processor time
  equals its wall time, so the extra threads get almost no work; 8 threads were not measured). All
  8 demos (including all 6 runs of `video`) produced identical session hashes and expansions.
  `bench/sweeps/2026-11-21_pc-spread-1t-vs-32t/` and [docs/PERFORMANCE.md](docs/PERFORMANCE.md).
