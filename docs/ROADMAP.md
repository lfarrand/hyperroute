# HyperRoute roadmap

The [implementation plan](PLAN.md#4-the-items) sets priorities and dependencies.
This page records what the project has built and where measurements changed
the next steps. The early “Next” lists below describe decisions at the time.

## Merge Train 32 at 1 January 2027

Merge Train 32 (including [StudyPC Exclusive Slot 5](../bench/sweeps/2027-01-01_studypc-exclusive-m2-slot5/README.md) Blocks 0–4, Wave 10A, Wave 10B, and Wave 10C-1) completes 127 items across Phase AO (**321**), Phase BC (**402**), Phase CF (**740**, **741**, **743**), Phase CN
(**802**), Phase CO (**810**, **811**, **812**, **814**, **815**, **816**, **817**, **820**, **821**), Phase CP (**822**, **823**, **824**, **825**, **826**, **827**, **828**), Phase CR (**838**, **839**, **840**),
Phase CS (**846**, **847**, **849**, **850**, **851**, **852**, **854**, **855**, **856**, **858**, **859**, **862**), Phase CT (**863**, **864**, **865**, **866**,
**868**, **869**), Phase CU (**872**, **873**), Phase CV (**875**, **876**, **878**, **880**, **882**, **883**, **884**, **885**, **886**, **887**, **889**), Phase CW (**890**, **891**, **893**, **894**, **895**, **896**, **897**, **898**, **899**, **900**, **901**, **902**, **903**),
Phase CX (**904**, **906**, **907**, **908**, **909**, **910**, **912**, **913**, **914**, **915**, **916**, **917**), Phase CY (**918**), Phase DA (**920**), Phase DB (**926**, **927**, **928**,
**929**, **930**, **931**, **933**, **936**, **937**, **938**, **939**), Phase DC (**941**, **949**), Phase DE (**959**, **960**, **961**, **962**), Phase DF (**969**), Phase DG (**971**), Phase DH (**973**), Phase DJ (**981**, **982**, **984**), Phase DK (**985**, **986**,
**987**, **989**, **990**), Phase DL (**991**, **992**, **993**, **996**), Phase DM (**1004**, **1005**),
Phase DT (**1029**, **1030**, **1031**, **1034**, **1035**, **1037**, **1039**), and Phase DU (**1045**,
**1046**, **1047**), adds **Phase DV** (Wave 73, items **1048 to 1055**, and Decisions **55 and 56** for the unified dockable desktop workspace, retained GPU 2D board renderer, reproducible Windows installer, and off-by-default BYO-key frontier LLM adapter), and integrates six open or in-progress foundations (**819** project-open
Slot-0 NVMe prefix warm-up, greedy draft-verify decoding, and GPU revocation
verified on `ub-5` RX 7900 XTX Vulkan pending exclusive Pro 8B + Lite 1.7B,
Metal, and XDNA2 checks; **831** opt-in Arm64 worker/NEON/Accelerate trial with
29/29 byte-identical sessions and `110.75x` dense Schur on M5 Max pending
exclusive `video` timing and M4 Pro cross-check; **853** opt-in strict-search
efficiency controls staged for Slot 5B exclusive StudyPC Step M2 wall-clock
timing; **867** live 2D/3D MCAD pending exclusive `< 16 ms` timing; **874**
signed offline local-LAN Studio Render Hub mobile client pending live Wi-Fi
browser checks on physical iOS and Android devices; and **998** opt-in
`--learned-potential` certified integer search potential verified byte-identical
across all 29 boards and staged for Slot 5B exclusive StudyPC Step M2 timing),
bringing the plan to **1,055 items** with **891 done**.

- **Wave 10C-1 power-layer routing guard, streaming AI worker, placement bounds and closure, resumable tutorials, ADC quiet-window scheduling, boundary-scan proofs, and Phase DV planning (`904`, `920`, `855`, `856`, `913`, `961`, `973`, `1048–1055`).**
  Item **904** (Option A, approved by Lee on `2027-01-01`) enforces default
  protection of inner `power`-type layers across negotiation, endgame, repair,
  escape, and verification, reports outer `power` layers in `notes`, accepts
  explicit plan `"power_layer_allowlist"` grants and opt-in
  `--protect-outer-power-layers`, and keeps all `29/29` default benchmark
  sessions byte-identical (`6,729/7,523`, `5,007,410,822` expansions, `0` new
  KiCad `10.0.9` DRC violations). Item **920** upgrades `hyperroute-ai-worker`
  and the desktop Copilot panel with sequenced streaming tokens, live
  tool-progress pills, instant `Esc`/Stop cancellation that keeps verified
  net-check citations and cancels sandboxed `ngspice` cleanly, and speculative
  hover Ghost Diff pre-computation. Items **855** and **856** add verified
  exact dual-LP weighted HPWL lower bounds, `--roles-from` fixed-role vs
  free-role A/B placement comparison, finite-pose local certificates, opt-in
  `--place-closure` UCB1 routability closure (`--closure-prior`,
  `--decap-hold-mm`, `--decap-standoff-mm`), dynamic decoupling hinges, and
  movable footprint-owned keepouts (`457` CLI options / `449` GUI settings).
  Item **913** adds resumable state-verified 9-step First-Board and offline
  RC-filter SPICE quick-start tutorials inside the setup wizard. Item **961**
  co-schedules firmware tasks and precision ADC quiet windows verified against
  native SPICE (`>= 12 dB` sampling noise reduction), and Item **973** proves
  contention-free IEEE 1149.1/1149.6 boundary-scan and ICT transitions while
  holding connected actuators safe. Wave 73 (**Phase DV**, items `1048–1055`)
  records Lee's `2027-01-01` unified desktop UX, retained GPU 2D renderer,
  reproducible Windows installer, and opt-in BYO-key frontier LLM roadmap
  (Decisions `55` and `56`).

- **Wave 10B topological sketch/CDT routing, sub-16 ms incremental copper healing, local-LAN concurrent co-design, rolling-window phase HUD, and HDI via templates (`890`, `969`, `878`, `887`, `894`, `876`, `882`).**
  `TopologicalSketchRouter` unpacks unequal-pitch 16-net and 32-net BGA/connector
  bundles, untangles crossings, hugs obstacles at half-nm precision, and plans
  branching multi-trunk corridors with cut-capacity pre-checks and `0` live
  KiCad `10.0.9` DRC violations (`890`). Opt-in `--topological-cdt` (`451` CLI
  options / `443` GUI settings) pairs Constrained Delaunay cut-capacity search
  with checked native KiCad arc realization, cutting vias `2 -> 0` on both
  pin-field and curved-bus fixtures (`0` DRC violations, cross-platform
  byte-identical `1t == 4t`) and `3,145 -> 3,144` across the 29-board screen
  while preserving default octilinear sessions (`969`; constant-radius arcs
  approximate Euler bends with curvature changes at joins).
  `IncrementalCopperHealer` updates dirty sweep tiles in `2.7906 ms` median /
  `3.6053 ms` max across `162` four-worker steps on Apple M4 Pro with exact item
  `848` full-refill parity and `0` live KiCad `10.0.9` DRC violations (`878`).
  Opt-in local-LAN co-routing (`887`) and unified Schematic + Constraint Matrix
  + PCB co-design (`894`) deliver authenticated encrypted multi-seat sessions
  (`0` sockets by default under `[offline887]`), transactional locks,
  cross-domain conflict resolution, concurrent 10 mm strip DFM, deterministic
  project SHA-256 convergence across arrival orders, and `0` live KiCad `10.0.9`
  ERC/DRC/parity violations (multi-seat verification ran over authenticated TCP
  loopback). Exact wavefront rolling-window dynamic differential phase checks
  drive a four-bar live in-canvas routing HUD in `<= 0.317 ms` per preview
  (`876`), and reusable multi-layer HDI via templates (`HDI Auto`, `HDI Stack`,
  `HDI Stagger`, `VIPPO`, `HDI Pair`) stamp verified transitions in one gesture
  with dynamic layer-pair switching constraints and `0` live KiCad `10.0.9` DRC
  violations (`882`).

- **Wave 10A proof kernel, spatial redundancy, lockstep MCU/FPGA co-synthesis, counterfactual open/detour witnesses, Visual Design Time Machine, and PR concurrency (`962`, `971`, `960`, `852`, `982`, `918`).**
  `kr::hrproof::compile` and the standalone zero-dependency `hrproof-verify`
  kernel (`601` physical lines across v1 and v2, `< 2,000` LoC, `8.6`–`32.2 ms`)
  certify fabrication-tolerant clearance, geodesic creepage, single-fault
  barriers (`962`), and bounded sphere/cylinder/cone spatial separation across
  redundant channels with `0` live KiCad `10.0.9` DRC violations (`971`).
  `kr::cosynth` proves MCU/FPGA pad ownership from POR through sleep,
  co-synthesizes lockstep `CMSIS-SVD`/Zephyr `.dtsi`/Rust HAL/`XDC`/`LPF`/`PCF`
  updates, and confirms `66 mA -> 0 mA` shoot-through in native SPICE HIL with
  `0` live KiCad `10.0.9` DRC/ERC/parity errors (`960`). `--diagnose-opens`
  (`450` CLI options / `442` GUI settings) reports verified counterfactual
  repair-depth upper bounds on disposable copies without altering default
  sessions (`852`), and desktop **Explain my detour** / **Explain my via** runs
  single-lift causal replay and 3-net priority swaps through Ghost Diff with
  live KiCad `10.0.9` confirmation and exact Undo (`982`). **Design history**
  adds the offline multi-track Schematic/PCB/Setup Visual Design Time Machine,
  synchronized Before/After camera, atomic reversible Restore, and offline HTML
  export (`918`). All seven remaining PR-triggered GitHub workflows now cancel
  superseded PR runs automatically while keeping `main`, scheduled, and manual
  runs intact.

- **StudyPC Exclusive Slot 5 promotions (`847`, `321`, `984`, `402`).**
  Under Step M1/M2 ordinary-page isolation (`0.98%` `kit-dev-coldfire-xilinx_5213`
  calibration spread), `--audit-cuts` completed all eight KiCad `10.0.9` demos
  with zero false alarms, exact `1t == 4t` parity, and `344.53 ms` median on
  `video` (`< 1 s`, `847`); `tools/visual_report.py` filed before/after timings
  on `video.kicad_pcb` (`1.3289 s -> 2.4896 s`, `5/5` byte-identical, `321`);
  the 480-frame selected-net drag preview ran at `0.3068 ms` median p95 (`54.4x`
  under `16.7 ms`, `0` live KiCad `10.0.9` DRC violations, `984`); and all 16
  parametric STEP/GLB package families rendered on RX 9070 XT D3D11 at
  `105.02`–`105.37 fps` with zero KiCad STEP warnings and zero missing models
  (`402`). Blocks 5 and 6 (`745`, `998`, `853`) halted cleanly at `09:02:27 UTC`
  when an unrelated `hyperdrc` build started on StudyPC and stay staged for
  Slot 5B.

- **Temporal SMT power/reset verification, zero-blob change cards, interactive bus trunks, wide-bus swizzling, live net-preview, and signed mobile Studio (`959`, `996`, `883`, `899`, `984`, `874`).**
  `power_tree_smt` proves bounded power-up, power-down, brownout, and
  single-fault rail-loss sequences across tolerance corners, confirms clamp
  counterexamples in native SPICE, and synthesizes reversible supervisor ECOs
  (959). `hyperroute ci-card` (`src/ci_card.cpp`, `--card-base`, `--card-head`,
  `--card-repo`, `--card-out`) compares two local directories or local Git
  commits offline with live KiCad `10.0.9` parity/DRC, pin/firmware/I2C/tariff
  contracts, and opt-in cropped SVG output without touching inputs (996).
  Local Board adds interactive **Trunk** stroke bus routing (`883`) with
  contour hugging, ghost previews, single-step Undo/Redo, and `0` live KiCad
  `10.0.9` DRC violations on 8-net and 16-net buses. `wide_bus_swizzle`
  optimizes complete byte lanes and intra-byte `DQ` groups under strict strobe
  and ECC contracts with reversible Item `260` swap records (899). Live
  **Preview stackup** net auditing (`984`, closed in StudyPC Exclusive Slot 5)
  verifies limiting features and Ghost Diff Apply edits with `0` live KiCad
  `10.0.9` DRC violations, and the in-progress signed mobile Studio viewer
  adds seven camera/focus CLI options (`449` CLI / `441` GUI, `874`).

- **Design-intent contracts, live interactive routing, AgX/ACES Studio dock, Properties dock, build replay timeline, `.hremcomp` container, and pre-route pinout survival (`840`, `866`, `873`, `889`, `912`, `939`, `981`).**
  `ai_intent_watch` checks `.hrintent.json` contracts on each Watch revision,
  gates Item `815` Ghost Fixes, and appends hash-chained ECO records (840).
  `loop_removal` and `gui_interactive_router` add automatic redundant loop
  pruning (keeping locked copper and tagged rings) and live Local Board
  Walkaround/HugAndPush/PushAndShove/Gloss routing with stackup impedance
  width/gap binding and `0` live KiCad `10.0.9` DRC violations (866).
  `studio_photo`, `studio_post_stage`, and `gui_studio` add AgX/ACES tone
  mapping, local and optional OIDN 2 AOV denoising, four tabletop stages, `12`
  new `--studio-render` options (`438` CLI / `430` GUI), progressive Studio
  previews, and live StudyPC RX 9070 XT Vulkan RT AOV parity (873).
  `gui_inspector` binds the persistent Properties dock to active PCB tools and
  mixed multi-selections with single-step Undo (889). `native_build_replay`
  adds scrubbable step timelines, numbered canvas callouts, and targeted
  single-decision revision with downstream DRC verification (912).
  `em3d_blackbox_comp` exchanges zero-leakage `.hremcomp` archives across FDTD,
  Palace, and SBR with passive S-parameter and Huygens current checks (939).
  `preroute_pinout` ranks pre-route cut poses, certifies empty strip minimum
  layers with dual witnesses, and replays locked copper survival across approved
  pinouts with `0` live KiCad `10.0.9` DRC violations (981).

- **KiCad 10 IPC Local AI parity, canvas Command Bar, Studio STEP/PBR/solder pipeline, reusable Constraint Sets, and shop tariff/strip-feeder proof (`820`, `838`, `872`, `875`, `989`).**
  `kicad_plugin/hyperroute_ipc/ai_copilot.py` and
  `kicad_plugin/hyperroute_ipc/mcp_onboarding_bridge.py` bring KiCad 10 IPC
  Local AI to 1:1 desktop parity with Step 3 offline MCP onboarding and lock
  all `46` Full-App QA cases in `tests/full_app_qa.py` (820). `GuiCommandBar`
  adds `Ctrl+K` / `Cmd+K` and right-click radial actions in PCB and schematic
  editors with `< 50 ms` synthesis, live Item `815` Ghost Diff hover previews,
  and `0` live KiCad `10.0.9` DRC violations (838). `studio_component_pbr` and
  `studio_gpu_path_tracer` load KiCad STEP/VRML models with smooth barycentric
  normals, per-face PBR materials and markings, parametric fallbacks, and
  concave SAC305 solder fillets with live StudyPC RX 9070 XT Vulkan RT vs CPU
  parity (872). `cset_xnet_templates` and `cset_rules` add reusable
  `ECSet`/`PCSet`/`SCSet` templates with inheritance diffs, fabrication-floor
  guards, and approved multi-channel passive XNet discovery (875).
  `shop_tariff`, `panel_designs`, and `strip_feed` reconcile dated shop tariff
  surcharges, count distinct normalized panel designs, and prove contiguous
  tape-strip feeder schedules (989).

- **Inner copper layer editor & stack advisor, non-modal Constraint Matrix, one-cut/one-wire Rev B rework planner, and two-face via backdrill routing (`854`, `863`, `993`, `1047`).**
  `--copper-layers`, `--try-layers`, and `--layer-profiles` edit KiCad inner
  copper tables losslessly and evaluate approved production stackups on
  disposable copies with KiCad 10.0.9 DRC, SHA-256 provenance, and optional
  integer-cent `cost_delta` (854). Non-modal `GuiMatrixPanel` shares the
  Constraint Matrix and custom query-expression rule editor across PCB and
  Schematic windows with Item `599` formulas, CSV/TSV copy-paste, live syntax
  and fabrication-floor checks, clickable precedence traces, canvas/pin
  highlighting, and shared Undo/Redo (863). `kr::rework` enumerates safe
  de-energized one-cut, one-wire prototype repairs across tolerance limits and
  drives SHA-256-locked Rev B cleanup with KiCad 10.0.9 DRC and schematic
  parity checks (993). `ViaPadstack`, `import_tracks()`, and the span-aware
  router and verifier now preserve both top and bottom via backdrill tools,
  layer-specific hole clearances, and surviving plated spans (1047).

- **Optimize-My-Board Pareto explorer, sub-200 ms rule lens & `.kicad_dru` author, KiCad 10/Altium teardrop parity, and offline MSRI supply-risk simulator (`824`, `826`, `862`, `902`).**
  `pareto::optimize` explores five isolated copy-verified remediation paths
  using Fast Placement, approved Item `627` GNN congestion maps, bounded local
  A*, and EMC/SI/thermal/DRC scorecards with strict zero-DRC pruning and
  single-step Ghost Diff Undo (824). `GuiRuleLens` and `GuiRulePreview` tie
  compiled Item `598` DRU precedence traces and trace physics to the warm
  Slot-0 prefix and compile plain-English `.kicad_dru` rules with live copper
  highlighting and POSIX `kicad-cli` 10.0.9 disposable-copy verification (826).
  Full KiCad 10 and Altium Designer teardrop parity exposes 56 teardrop
  controls across CLI, GUI, plans, and the KiCad IPC plugin with `Zone`/`Arc`/
  `Track` styles, adaptive shrink-to-fit, routed-arc/T-junction/width-change
  support, `prefer_zone_connections`, high-speed guards, Altium preservation,
  and live desktop preview (862). `hyperroute-msri` and `kr::msri` evaluate
  Multi-Source Risk Index (`MSRI`), common-supplier/fab/commodity/region
  outages, lead-time P95, lifecycle horizons, and pinout-SHA-256-gated
  second-source trials offline from dated local snapshots (902).

- **Bench-to-board multimodal diagnosis and offline fabrication/supply cost-cliff optimizer (`825`, `827`).**
  Dropping a local FLIR thermal PNG, assembly optical PNG, or scope/TDR/near-field
  CSV capture with its SHA-256 `.bench` calibration file registers coordinates
  within `0.5 mm`, cross-probes both PCB and schematic, limits local `mtmd`
  vision corroboration to verified finding indices with deterministic C++
  fallback, and stages copy-verified Rev B Ghost Diff width or 10-ohm damping
  previews (825). Offline fabrication-tier and local BOM snapshot audits rank
  exact integer-cent and lead-time cliffs with SHA-256 input provenance, refuse
  absent/future/incomplete snapshots as `unassessed`, and verify second-side
  passive flips, trace widening, standard via replacements, and approved MPN
  swaps through Item `815` CPU DRC/SPICE/thermal/derating Ghost Diffs (827).

- **Ghost Diff-Before-Apply, Windows AppContainer ACL preflight, bring-up fixtures & SCPI lab scripts, and offline VLM datasheet digitizer (`815`, `821`, `828`, `839`).**
  Every desktop AI PCB, schematic, and Code-Mode 3D enclosure edit previews on
  an isolated copy with CPU DRC, ERC, SPICE, and thermal deltas, hard-blocking
  regressions with one-click Accept, Reject, and Undo (815). Windows runtime
  launchers and packagers automatically provision and verify least-privilege
  `HyperRoute.NativeAI` AppContainer RX access on worker binaries and DLLs and
  read-only access on staged `.hrpack` files (821). Finished boards emit
  pad-linked interactive bring-up guides, KiCad 10.0.9 DRC-checked pogo-pin
  fixture audits, and safety-guarded offline Python/SCPI lab scripts (828).
  Offline `mtmd` VLM page-crop digitization extracts pinouts, BGA maps,
  ratings, and curves behind visual bounding-box confirmation and deterministic
  sanity checks before committing to local project memory (839).

- **Local AI release runtime, Hardware Auto-Pilot, bounded engineering tools, visual lasso, quiet Watch Mode, HW-to-FW copilot, closed-loop PDF subcircuit synthesis, MBE/ReqIF governance, and desktop daily editing (`810`, `811`, `812`, `814`, `816`, `822`, `823`, `903`, `908`).**
  Source-built `lfarrand/llama.cpp`, `mtmd`, and ONNX Runtime `1.23.2` release
  SDKs and sandbox probes now pass across macOS arm64, Linux x64, and Windows
  x64 (810). Plain-English Hardware Auto-Pilot setup runs outside the UI thread
  with embedded Tier-2 GNN scoring, `kr_autopilot` Ed25519 checks, `FP16` KV
  defaults, and `< 100 ms` cancel latency (811). `hyperroute-ai-worker` executes
  bounded GBNF-constrained C++ engineering tool loops with copy-verified checks
  and clickable citations (812). Canvas-first drag-to-lasso visual inspection
  covers 2D PCB, schematic, 3D Quick Start, and thermal views with local `mtmd`
  crops and C++ spatial fallback (814). Watch Mode stays capped at three quiet
  hazard pills while `kr_studio_patch` verifies incremental multi-turn
  co-design edits without clobbering manual work (816). Local firmware trees
  reconcile against schematic/PCB pins with clickable anti-smoke checklists
  (822), and dropped IC datasheet PDFs synthesize Day-1/Year-N aged,
  `ngspice`-verified KiCad sub-sheets with bounding-box citations (823).
  Hash-chained ReqIF Digital Verification Records pair with Central Library
  Governance (IEEE 315/IEC 60617 multi-unit symbols, rename-safe UUID/SHA-256
  3D binding, chamfered TH `.hrpad` padstacks, and local library drift audits;
  903), and live desktop daily editing connects parametric quick-place,
  natural-order Tab-stepped value edits, arbitrary-angle `Ctrl+R` rotation
  previews, and strict measurement parsing to `GuiApp` (908).

- **Opt-in relaxed-clearance rescue (`846`).** `--relax-rescue` and
  `--legalize-subdivide-um` try open connections at 60%, 80%, and 100%
  clearance on copies, legalize coupled ladders with PBD and trust-region SQP,
  and verify full-clearance rules and pad connectivity before acceptance,
  closing `+42` net new KiCad `10.0.9` DRC-clean connections across `35` boards
  (`0` losses, `0` new violations, `29/29` default-off byte-identical).
- **Multi-channel rooms, 3D Z-axis insulation, timing budgets, SPICE WCA/optimizer, IP redaction, CAM-Compare/AOI, SPICE sandbox, 3D CMA/BEM, solver verification, Fast Placement, and cross-platform HIP CMake.**
  Parameterized `Repeat(Sheet, 1, N)` multi-channel compilation, exact
  `InRoom()` rule and workbook scopes, verified Copy Room Formats with filled
  polygon checks and single-step undo, and SHA-256-sealed offline Design
  Snippets support repeatable channel layouts (865). The offline F8 ActiveBOM
  and collaborative review panel binds local CSV, optional SQLite, and optional
  local Git part snapshots with breaking-change holds, versioned managed
  templates, repeated-sheet cross-probing, and conflict-preserving `CausalOpLog`
  review sessions (869). Inter-layer 3D Euclidean
  clearance and dielectric field checks validate integer-nm stackups and
  two-face via backdrills (864). Package and series delay budgets now survive
  interactive retuning, drag previews, and protocol qualification (740).
  One versioned stackup profile now drives rounded routed width, coupled pair
  gap, and per-net delay and weave bounds across outer and inner layers with
  protected floor checks and reloaded copper verification (741).
  Live and batch routed signal integrity screens report impedance steps,
  signed reflections, and parallel-aggressor coupling bounds on draft and
  saved copper without altering board grades or clearance limits (743).
  Whole-route cascaded TDR profiling (`--tdr-net`) and the desktop TDR
  inspector map selectable edge rates, Touchstone fixtures, and calibrated
  TDR/`S11` captures onto routed coordinates with explicit resolution and
  velocity uncertainty (802). The desktop Output Job and Drawing Studio adds
  variant `.hrjob` pipelines, live associative drawing refresh, and `kr_hrjob`
  offline PDF 1.4+ and 3D HTML assembly exports (868). Continuous in-routing
  live DFx checks refresh acid traps, copper and mask slivers, silkscreen over
  pads, native item 848 zone thermal spokes, and probe clearances on unsaved
  canvas transactions with exact `full_dfx` parity, witness jump boxes, and
  edit-invalidated suppressions (880).
  Deterministic SPICE sensitivity, Extreme-Value/RSS monotonicity checks,
  isolated `ngspice` model-stepping, and E12/E24/E96 parametric optimization
  report explicit bound violations and verify snapped tuples in `ngspice` (884).
  In-canvas continuous `Z0`/`Zdiff`, NEXT/FEXT, IR-drop, and return-path
  plane-void overlays paint per-interval Viridis/Cividis/Okabe-Ito heatmaps
  directly on the Local Board canvas with generation-guarded worker sync and
  bidirectional 2D/TDR/3D `Em3dCutout` cross-probing (885). Standalone `.hrpad`
  reusable padstack libraries and the native GUI Padstack Editor pin KiCad
  footprints by SHA-256 digest (`HRPAD.<pin>`), check embedded route/via
  keepouts, clearances, and annular rings before explicit diff approval, and
  support atomic rollback and snapshot export (886). Factory-floor DFM
  audits check all seven IPC-4761 via-protection types, all nine IPC Class
  `1/2/3` × Producibility `A/B/C` DFSC profiles, negative-plane photoresist
  slivers, through-hole wave depth and protrusion extremes, and every approved
  assembly-alternate MPN against native KiCad pads with SHA-256-pinned JSON
  and fail-closed `unassessed` handling (891).
  Recipient-specific STEP, IDX, ECXML, IPC-2581, and BOM CSV release packages
  pass an offline zero-leakage disclosure verifier with SHA-256 archive pinning
  (893). One-to-many adaptive circuit-block qualification adapts one logical
  block across distinct outlines, cutouts, keepouts, and stackups on the KiCad
  1 nm grid with Item 741 process rounding, exact feature margins, verified
  fail-closed `.kicad_pcb`/`.kicad_pro` exports, and `0` KiCad `10.0.9` DRC
  violations across all four qualified layouts (895). Fabricator CAM-Compare reconciles returned X2 copper and XNC drill
  files against design intent while 3D AOI/AXI raycasting checks solder-joint
  line of sight around tall rotated boxes and vertical cylinders (896).
  A docked interactive GUI Hazard Explorer cockpit aggregates native findings
  across 13 domains with zoomed witness diagrams, threaded comments, bulk
  SHA-256 change-sensitive waivers with single-step Undo, JSON audit-trail
  export, and cross-revision hazard diffing (897).
  Multi-domain shared-return ground-bounce solving, multi-port BGA pin-group
  PDN transient droop verified against live `ngspice 47`, pre-vs-post
  interface trial diffs, and fail-closed PCIe Gen 7 / CEI-224G / DDR5 CUDIMM
  compliance profiles run deterministically offline (898).
  Top-down multi-board system synthesis allocates logical blocks across boards
  and cables, validates CSV connector pinouts and physical conductor maps,
  stitches extracted passive channels into Item 801 reach checks, and
  reconciles bidirectional pin swaps with deterministic SHA-256 manifests (900).
  Automatic BCI-ROM thermal extraction (`0.4964%` max error across `h = 5..100
  W/(m² K)`), exact Joule-conserving JSON/ECXML/VTK spatial maps, schema-valid
  C99 FMI 2.0/3.0 co-simulation FMUs, and bounded IDF 3.0 mechanical exchange
  run deterministically offline (901).
  External `ngspice` and `Xyce` runs share one offline sandbox with `2 GiB`
  memory caps, model path/size guards, and stripped environments on Windows,
  macOS, and Linux (906). Project-wide `View Only` inspection locks
  (`.hr-view-only` and `--view-only`) block GUI, MCP, and CLI writes while
  arbitrary-angle 2D viewport rotation preserves exact hit-testing and board
  geometry (907). Drop-a-datasheet-folder offline local RAG indexes pinouts,
  ratings, thermal resistance, and layout rules with `[page, x0, y0, x1, y1]`
  click-to-verify inline PDF viewers (817). Approved manufacturer 2D
  land-pattern auditing (`--audit-land-patterns`, `--trusted-brands`,
  `--strict-land-patterns`) checks native KiCad pads against reviewed drawings
  with handedness-aware quarter-turn alignment, one-nanometre tolerance gates,
  and strict pre-routing refusal (850). Seeded broken-board physical DRC
  defect-injection parity (`kr_local_board_check --physical-drc`,
  `tools/drc_defect_parity.py`, and weekly advisory
  `.github/workflows/kicad-drift.yml`) achieved `100%` positive and negative
  parity across `151` mutated copies of four live KiCad `10.0.9` demos
  (`79 TP, 0 FN, 72 TN, 0 FP`) with root-cause dangling-stub, netless-via, and
  solder-mask bridge fixes in `src/board_audit.cpp` (849). Opt-in staggered-via
  differential-pair crossovers (`--diff-staggered-crossover`) exchange mirrored
  legs across layers without swapping pins or reversing heading, enforce
  continuous reference copper, return-via stitching, and local/final skew caps,
  and pass live KiCad `10.0.9` DRC (`0` violations) with `1t == 4t`
  determinism (851). Persistent physical-layer preferred routing directions
  (`--layer-dir`) and strict project router cost/avoidance profiles
  (`--router-profile`) steer search deterministically with `29/29`
  byte-identical default sessions when unset (909). Descriptive Undo/Redo
  history toasts with off-screen `Show` camera jumps and grouped local
  missing-library batch repair verify pin/pad compatibility and offer one-click
  byte-exact `Restore` (910). An embedded left-sidebar Project Files tree and
  strictly local offline Git panel browse fixed-drive project folders without
  links, block remote commands and child helpers, guard branch switches against
  unsaved board, preview, and schematic edits, reload clean editors after
  checkout, summarize HEAD diffs via Time Machine, and manage local
  `hyperroute-kicad` merge-driver setup (914). Live viewer stall-freeze
  rejected-path inspection, framed zstd/JSONL replay (`--live-record`,
  `--live-replay`), `128x128` work/history `HeatGrid` overlays, and the
  zero-curses `hyperroute tui` options/jobs browser record negotiation events
  without altering route bytes or expansion counts (858). Bidirectional Simple
  Route JSON (`--srj-in`, `--srj-out`), `external_bench.py srj`, and the
  optional `-DKR_BUILD_PYTHON=OFF` GIL-released `pybind11` `hyperroute` module
  match CLI sessions byte for byte with explicit exclusion counts (859). Switchable HyperRoute, KiCad 10, Altium two-key chord,
  and EAGLE command-alias desktop keymaps add a foreground chord-hint HUD,
  validated clipboard JSON override import/export, and modal text-input
  protection (915). Forward-compatible KiCad 11 preview parsing, streaming
  audits, and fail-closed edit guards preserve all six preview primitives
  verbatim while keeping Decision 42 defaults on KiCad 10.0.9 (916). Offline
  bidirectional tscircuit Circuit JSON board interchange (`--circuit-json-in`,
  `--circuit-json-out`, and `tools/tscircuit_bridge.py`) converts full boards
  with `<= 0.001 um` pad parity, mandatory explicit loss/approximation reports,
  zero network calls, and `0` KiCad `10.0.9` DRC violations across two
  roundtrip cycles (917). Physics-driven Palace AMR tracks adjacent-mesh
  complex `delta_s_max`, meshes 2nd-order curvilinear geometry (`49.93` ohm
  vs `49.97` ohm analytic coax), samples Item `650` dispersive/roughness
  materials, and validates PROM fast sweeps with independent out-of-sample
  holdouts (`0.000088` max error on live Palace `0.20.0.post2`, 926). Native 2.5D-to-3D integer-nm layered ECAD meshing,
  hierarchical SHA-256-cached component sub-domains, swept bondwire and
  solder-ball stitching, and direct coarse/fine Palace MSH2 emission bypass
  Gmsh `BooleanFragments` with verified `<= 0.01` S-parameter parity (927).
  Native 3D RWG-MoM Characteristic Mode Analysis tracks
  chassis resonances, feed rankings, and PEC scattering while an isolated
  `Bempp-cl` worker handles open-region metallic meshes above `3,000` interior
  edges and refuses finite dielectric stacks (930). General 3D EM Optimetrics
  binds FDTD, Palace, openEMS, and PyPEEC through `audit_em3d_run`, records
  canonical SHA-256 sweep manifests, retains failed and censored trials in
  Sobol/LHS yield, enforces clearance checks and increased fine-mesh element
  counts on optimization holdouts, computes multi-region reciprocity material
  slopes from one solve, and binds `tune` to opaque `VerifiedRadius` limits
  (933). Full-wave 3D FEM Eigenmode
  analysis via Palace (`--mode Eigenmode`) solves arbitrary cavities, shield
  cans, and SIW resonators with analytically verified frequency (`0.0059%`)
  and unloaded `Q_u` (`0.150%`), loss participation ratios, DC pole rejection,
  and convergence gating (928). BVH-accelerated GO+PO+PTD Shooting-and-Bouncing
  Rays links directly to Item 711 polarized Huygens sources with `>= 1 lambda`
  gap guards and bit-identical `1t == 4t` execution (936). Bent rigid-flex 3D
  cylindrical `kr.em3d.cutout` v3 exports map Item 673 folds directly into
  Bernstein-certified quadratic curvilinear Gmsh meshes and live Palace
  `0.20.0` `5 GHz` WavePort and `180 deg` U-fold coupling solves (937). The programmable 3D
  EM Fields Calculator evaluates sandboxed AST expressions with strict MKS
  unit checking and PML exclusion over saved tetrahedral and FDTD phasor
  solutions (938). Automated 2D wave-port clipping, driven-mode far-face
  termination matching, complex-`gamma(f)` de-embedding, Kurokawa
  renormalization, and Modal/Terminal exports passed live Palace `0.20.0`
  qualification across `49` tests (`0.39911%` `Z0`, `0.10072%` `eps_eff`,
  `TE10`/`TE20` dispersion, and `0.00000230` `Offset` recovery, 929). Periodic
  Floquet unit-cell mesh checks, oblique TE alignment, convergence gating, and
  memory-bounded `2x2`–`8x8` finite-array active-S synthesis passed live Palace
  `0.20.0` qualification across `45` tests (`0.00075515%` Fresnel reflection,
  `0.00016447%` transmission, `30 deg` scan blindness, `1.47e-10` active S, and
  `2.24e-8 dB` embedded field, 931). Headless daily editing controllers
  (`parse_quick_place`, `ValueTabs`, `GuiRotationCard`, strict
  `edit_measurement`, 908) remain an open foundation pending desktop `GuiApp`
  wiring. A six-domain blind
  pre-registered multiphysics evaluation harness checks Class A/B/C benchmarks
  with singularity and resonance guards, SHA-256 miss ledgers, and
  `--check-tier-slip` CI gating (941). One composable cross-physics 3D field
  dataset pipeline connects FDTD, Palace, thermal transient, and saved phasor
  solutions with exact vector-parity symmetry unfolding, dual-side
  discontinuous interfaces, `max_field_mb` bounded sweep retention, and live
  Palace `0.20.0` crossing-mode tracking (949). Fast Placement supports mid-solve
  cancellation, explicit rip-up-affected-nets on tracked boards, and exact DSN
  polygon pad rendering and hit-testing (1045). `src/amd_bvh_hip.hip` now loads
  HIP RT dynamically on Windows and POSIX, and `cmake/HyperRouteHip.cmake`
  shares one SDK check across opt-in HIP backends without changing CPU defaults
  (1046).
- **Connector, variant/I²C startup, fuse/footprint, tooling/fixture replay, cold-board, probe, fault-trace, AXI dose, and live 2D/3D MCAD foundation.**
  New audits check connector mating poses, common-tilt hot-plug contact
  order, switches, discrete devices, biased capacitors, and crystal loads (985),
  compare fitted variant circuits and solve multi-reset I²C startup sequences
  (986), compare fuse clearing I²t bands against copper damage limits and
  color-specific footprint process rules (987), replay immutable stencil foils
  and drilled ICT test fixtures across full tolerance limits on revised boards
  (990), generate non-authorizing isolated low-voltage cold-board bench sheets
  with current-limit intervals and charge-conserving rebound (991), expose
  isolated-fixture probe shorts, loaded waveforms, missed pulses, and in-line
  probe land limits (992), trace partial-discharge sites, directional Ethernet
  PTP one-way delays, and correlated contact interruptions to silent upsets
  (1004), schedule moisture-sensitive reel lots and select minimal calibrated
  X-ray inspection views with independent verification (1005), replay ordered
  sensor assembly travellers for wash, ultrasound, conformal coating, presolder
  bake, and port seals per fitted package revision (1029), track
  outward-rounded cumulative AXI X-ray die-dose intervals in `mGy(Si)` per
  serialized unit and installed memory lifetime (1030), trace direct,
  reflected, and through-board optical paths in WLCSP and bare silicon against
  spectral, angular, and blinded-trial attribution limits (1034), compile
  offline adaptive 1-RDL lithography escape-window corrections from panel
  fiducials and post-mold die marks with external lands fixed and machine
  exposure disabled (1035), audit buffered two-face femtoamp guards, loaded TIA
  `C_in` phase margin in native SPICE and live `ngspice 47`, and signed two-leg
  Seebeck thermal EMF in microvolts (1037), and gate irreversible bond burial
  on the last qualified optical, acoustic, or electrical probe access with
  separate structural and electrical coverage (1039).
  Enclosure Studio also gains the live `2`/`3` 2D/3D PCB canvas, offline
  STEP/GLB import, incremental 3D BVH collision with exact convex overlap
  volumes, interactive rigid-flex fold scrubbing, and docked IDX review panel
  (867, open pending an exclusive `< 16 ms` timing run).

## Merge Train 31 at 31 December 2026

Merge Train 31 completes 26 items across Phase CF (**739**, **742**, **744**,
**746**, **747**), Phase CN (**792**, **793**, **794**, **795**, **796**,
**797**, **798**, **799**, **800**, **801**, **803**, **804**, **805**, **806**,
**807**, **808**, **809**), Phase CS (**845**, **848**), and Phase DU (**1043**,
**1044**), bringing the plan to **1,047 items** with **764 done**.

- **Native exchange, backdrills, rigid-flex, `.hyp` export, physical DRC, in-memory zone refill, cross-platform I/O, and project symbols.**
  Boards now preserve native net chains with named paths (739), keep both top
  and bottom via backdrill cuts through editing and verification (742; importer
  follow-up tracked under item 1047), enforce regional rigid-flex layer stacks
  during search and verification (744), qualify assisted copper edits before
  approval (746), and export checked routed `.hyp` files via `--export-hyp`
  (747). Benchmark, CI, and packaged KiCad plugin DRC tools now compare
  physical findings across rebuilt UUIDs and fail closed on incomplete or
  cap-saturated reports (845). An integer-nanometre KiCad-10-parity in-memory
  copper zone refiller accelerates internal trial refills and supports opt-in
  `--protect-thermal-spokes` spoke reservation while keeping `kicad-cli`
  authoritative for sign-off (848). Cross-platform file publication, symlink checks,
  and Windows rename retries are hardened in the GUI runner, Prompt Studio, and
  design-block publisher (1043). The CLI and schematic editor can generate
  `HyperRoute.kicad_sym` with all 30 built-in symbols and register it in
  `sym-lib-table` without clobbering user entries (1044).
- **Electrical, protection, EMC, thermal, and high-speed audits.** New verified
  checks cover cross-domain back-powering and POR hold (792), 2D shunt spreading
  and PWM sampling (793), mains MOV runaway and fuse clearing (794), connector
  shell ESD bonding and return corridors (795), 2D surface flux/humidity
  leakage (796), bootstrap UVLO and ZVS boundaries (797), inductor stray-field
  pickup, ferrite bias, spiral cutouts, and near-field scans (798), electrolytic
  seal-life caps and Day-1/Year-N aged rail verification via `--aging-years`
  (799), three-terminal feedthrough ESL (800), xSignal high-speed reach,
  repeater topology, ESD capacitance, snapback, and choke mode conversion (801),
  RF antenna tees, coaxial switch contacts, and U.FL jumper crossover (803),
  broadband two-ended PoC choke-ladder isolation, anti-resonance holes, and
  DC bias saturation (804),
  SAC305 soldering liquidus envelopes, via thermal-relief penalties, and
  isolated AlN thermal-jumper rankings (805), coupled MIPI C-PHY 3-wire trios
  and combo pinouts (806), nonuniform SSC receiver and tracking-CDR eye replay
  (807), I2C/I3C buses, aged optocouplers, rated zero-ohm jumpers, and bench
  FIFO capture integrity (808), and isolated battery, SIMO, thermoelectric, and
  UHF RFID calculators (809).
- **Open-item foundations (defaults unchanged).** Opt-in `KR_APPLE_CPU_TRIAL`
  stays `OFF` by default while item 831 awaits exclusive M5 Max and M4 Pro
  timing runs. Read-only `--audit-cuts` and `--cut-max-gap-mm` check planar
  cut capacity and advisory board crossing slack while item 847 awaits an
  exclusive `< 1 s` StudyPC timing check. Track C1 adds board-grounded local
  copilot checks and the **HyperRoute: Open Copilot** KiCad 10 IPC action while
  items 1021 and 1022 await installed worker packaging and live qualification.
  Track C3 adds the offline `tools/ai_rlvr_distill.py` harness and M4 Pro sweep
  while item 968 awaits real-tier qualification.

## Merge Train 30 at 31 December 2026

At `42e19c128` the default router is deterministic, multi-core and CPU based.
The KiCad 10 IPC plugin runs the round trip in the editor. The standalone
desktop app can launch jobs and inspect boards. [Native formats](CROSS_FORMAT.md)
include supported KiCad, Altium and Allegro inputs. Session checks still need
confirmation inside the licensed destination editors.

- **Desktop distribution.** Commit `8dd447f21` added [GUI ZIPs](USER_GUIDE.md#standalone-desktop-archives)
  for Windows x86-64, Linux x86-64 and macOS arm64. The workflow collects
  them separately. Tag publication still selects the nine CLI and plugin ZIPs.
  Verify publication and the Python helpers for prompt generation before release.
- **Qualification.** The [four StudyPC slots](BENCHMARKS.md#four-overnight-slots)
  recorded 6,729/7,523 connections, 15 complete boards, 465.71 s in one default
  pass and no new errors on the 29 development boards. The [six larger boards](PERFORMANCE.md#slot-4-large-boards-and-interactive-work)
  exposed the `polarfire-som` drill floor. The [sealed decisions](BENCHMARKS.md#sealed-evaluation-log)
  keep the variant portfolio optional and retain current defaults.
- **Hardware.** Zen 5 vector operations, RX 9070 XT HIP and Vulkan kernels,
  Studio ray tracing and [Mac field solvers](BENCHMARKS.md#apple-silicon-on-30-december-2026)
  have measured workloads. The CPU verifier remains authoritative. The
  [tiled Linux study](PERFORMANCE.md#tiled-video-scaling) reached 46,656
  connections and identified clean-up as the fastest-growing phase.
- **Build checks.** The item 146 Linux x86-64 record (`948cfc4ab`) checked
  hardened libstdc++, 12 golden hashes, GUI analysis with clang-tidy-18 and
  eight AVX2 mutations. Tests caught all eight. AVX-512 was outside the audit.
  Full CTest still reported two failures in the hardened build and one in the
  ordinary build. This record alone cannot clear release checks.

## Work ahead

The [plan](PLAN.md#4-the-items) covers **1,047 items across Phases A–DU**, with 782 done.

First correct the drill minimum and repeat the failing round trip. Investigate
corridor profiling overhead, clean-up growth and the cost of the last open
connections. Keep changes to defaults subject to all-board DRC and connectivity
checks. Some Merge Train 30 engines have library tests but still need editor
integration. See the [architecture notes](ARCHITECTURE.md#integration-at-merge-train-30).

| Phase | Items | Remaining work |
|---|---|---|
| DA | 920–925 | Connect streaming, cancellation, change previews, missing-input prompts and pack setup to one desktop workflow. |
| DB and DC | 926–950 | Integrate and validate field solvers, meshing, packaging reliability and multiphysics results against independent references. |
| DD | 951–958 | Bring spatial questions, fast local queries, progressive checks, review, citations and session recovery into the editor. |
| DS | 1021–1028 | Verify Local AI in the installed GUI and KiCad 10 plugin, then add offline evidence replay and privacy controls. |
| DT | 1029–1042 | Test the [Parallel CLI proposals](research/hyperroute-parallel-cli-blindspots-2026-12-31/NOTES.md) in three waves. See the [planning horizons](#three-planning-horizons). |
| DU | 1045–1047 | Fix remaining verified placement preview, HIP portability, and two-face backdrill importer follow-ups from PRs `#486` to `#504` (items 1043 and 1044 done). |

### Local AI from Round 5 to Round 6

The [Local AI audit](research/hyperroute-local-ai-ux-audit-2026-12-31/NOTES.md)
maps 15 actions to Phase DS and items 813 and 968.

- **Wave 67 (1021–1025).** Inspect the selected object before setup, show
  which checks ran and share one worker. Verify interruption, source jumps,
  review and one-step Undo in installed hosts. Test the first 60 seconds
  with 12 new designers.
- **Wave 68 (1026–1028).** Replay an answer across revisions, offer a
  RAM-only consultation and reproduce a verified error with synthetic data.
  Keep confidential sessions out of history and export.

The [M5 Max Round 5 record](../bench/sweeps/2026-12-30_v8-optionb-r5-m5max/README.md)
shows more correct answers overall for each export. Lite, Fast and MoE lost
answers their parents got right. Pro guessed missing facts and failed Auto-Fix.
**None qualified.** The [RX 7900 XTX release check](../bench/sweeps/2026-12-30_ai-live-qual-ub5-rx7900xtx/README.md)
also failed its policy check. The desktop worker and a release-approved model
are separate deliverables.

Round 6 needs new independent evaluation material, no regressions, grounded
citations, safe refusal and verified edit, undo and rollback behaviour. Do not
reuse the retired evaluation set. Hardware checks and offline signing still
apply. Item 968 proposes training smaller models on verifier-checked examples
from other tiers and using reinforcement learning with verifiable rewards
(RLVR). This work is planned. It does not activate learning on a user's board.

## HyperRoute 2030+

These five proposed phases follow the [vision study](research/hyperroute-2030-vision-2026-12-30/NOTES.md).
The item ranges identify scope and carry no release date.

| Phase | Items | Planned outcome |
|---|---|---|
| DE | 959–964 | Check power sequencing, firmware and FPGA pin ownership and sampling windows. Carry fabrication proofs with reusable designs and merge board changes by meaning. |
| DF | 965–968 | Connect local instruments, calibrate simulations from measurements, select test coupons and train models against verified results. |
| DG | 969–971 | Explore curved routing, integrated passives and redundant channels with physical separation guarantees. |
| DH | 972–976 | Design test fixtures and boundary-scan vectors, qualify replacements, model solder yield and support repair. |
| DI | 977–980 | Extend routing to chiplet interposers, photonics, conformal structures and extreme environments. |

## Three planning horizons

On 31 December 2026 eight reviews added [40 open items](PLAN.md#three-planning-horizons-31-december-2026).
The [proposal index](research/hyperroute-vision-2026-12-31/NOTES.md)
maps 107 suggestions to Phases DJ–DR. Two Parallel CLI sweeps added 14 more
items in Phase DT. The 24 suggested changes to existing tests have no new
item numbers. The horizons guide research and development. Release dates remain open.

| Horizon | Phase | Wave | Items | Planned outcome |
|---|---|---:|---|---|
| Short term (2 weeks to 3 months, v0.2–v0.4) | DJ | 58 | 981–984 | Route choices in the editor. Show the cost of a choice before committing copper. Keep the routing evidence separate from the interactive preview. |
| Short term (2 weeks to 3 months, v0.2–v0.4) | DK | 59 | 985–990 | Assembly and fabrication checks before ordering. Find a concrete failure on the selected build, price the correction and check whether the workshop can reuse existing tools. |
| Short term (2 weeks to 3 months, v0.2–v0.4) | DL | 60 | 991–996 | First power, repair and review. Use the same revision and variant for bench predictions, repair drawings, offline handoff and change review. |
| Medium term (3 to 18 months) | DM | 61 | 997–1000 | Route bounds and signal integrity. Test a bound against exact small instances before using it to guide search or reduce the number of field solves. |
| Medium term (3 to 18 months) | DN | 62 | 1001–1005 | Drive electronics, field failures and production. Trace a measured failure to a design choice or a production step. Keep the conditions under which that conclusion holds. |
| Medium term (3 to 18 months) | DO | 63 | 1006–1008 | Safety cases and hardware assurance. Connect claims to evidence, expose missing coverage and limit what leaves the project. |
| Longer term (18 months to 5+ years) | DP | 64 | 1009–1013 | Patterned surfaces and package interfaces. Design copper, cooling and signal paths together, then check the manufactured geometry against independent measurements. |
| Longer term (18 months to 5+ years) | DQ | 65 | 1014–1017 | Moving circuits and specialized devices. Model the path between operating states. Verify the delivered electrical or field response over the full sequence. |
| Longer term (18 months to 5+ years) | DR | 66 | 1018–1020 | Manufacture, recovery and product service. Compile a product promise into manufacturing, operating and recovery steps that a second team can replay. |
| Short term (2 weeks to 3 months) | DT | 69 | 1029–1033 | Check sensor handling, cumulative X-ray dose and sleep current. Constrain Local AI tokens and test compiled rules against the interpreter. |
| Medium term (3 to 18 months) | DT | 70 | 1034–1038 | Trace light-induced faults, correct measured die shift, check isolation and precision inputs, and confirm layout intent before adapting repeated rooms. |
| Longer term (18 months to 5+ years) | DT | 71 | 1039–1042 | Check access before bonding and film deposition on cold optics. Test dense GPU products and ultrasonic links through sealed metal walls. |

## Track width and clearance (item 499, 26 December 2026)

A [route stage](USER_GUIDE.md#track-widths-and-clearances) can use a nominal value above each minimum.
This lets a track cross a narrow channel and return to its nominal width.
The plan report identifies each section below target.

## Topology lock (item 500, 26 December 2026)

The [native board API](USER_GUIDE.md#move-one-bend-with-a-topology-lock) can move one bend to increase clearance.
It keeps the path on the same side of each obstacle. KiCad locks stay rigid.

## Mask and paste openings (item 446, 26 December 2026)

The [aperture check](USER_GUIDE.md#check-mask-and-paste-openings) compares each face of the board with the actual KiCad plots.
It can find a change in shape when the pad center stays in the same position.

## Differential pair names (item 447, 26 December 2026)

The [pair check](USER_GUIDE.md#check-differential-pair-names) reports differences between HyperRoute and KiCad.
KiCad can omit the gap check for a pair that HyperRoute accepts. The check preserves the original names and pair intent.

## Schematic viewer (item 419, 26 December 2026)

The [desktop viewer](USER_GUIDE.md#edit-a-schematic) shows each use of a child sheet in the tree.
The full sheet path identifies the instance. The viewer keeps a separate view for each path.

## Local PCB workspace (items 415 and 416, 26 December 2026)

The [desktop workspace](USER_GUIDE.md#edit-a-local-board) shows the board and its layers beside the document tools.
The inspector and the board property controls use the same undo history. Item 417 will supply the upper 3D view.

## Copper density and layer symmetry (item 269, 25 December 2026)

The [board audit](USER_GUIDE.md#review-copper-density-and-layer-symmetry) shows each copper layer after a zone refill.
It compares opposite cells, layer totals and dielectric gaps. Use these results for review only.

## KiCad 10 custom rules (item 374)

The placement loop and cross-format router use the native rule engine. The engine
recognizes board layer names, separates via kinds and checks the minimum via drill.
See [the user guide](USER_GUIDE.md#custom-rules-in-a-native-job) for unsupported conditions
and checks that still need KiCad.

## Done: v0.1, correct CPU baseline
- Clean-room DSN reader and SES writer; KiCad 10 round trip verified.
- Grid router with negotiated congestion, through vias and exact clearance enforcement.
- Exact verifier; zero new KiCad DRC violations on the demo set.
- KiCad harness and benchmark runner; about 95% unit-test line coverage.

## Floorplan signals

Item 349 added pin groups and bus counts to the input floorplan.
The report keeps the groups that do not fit in the picture.
The placer does not use the angles or crossings to move parts.

Item 464 added [row guides](USER_GUIDE.md#check-a-row-of-parts) to the floorplan.
The check measures the body of each part against its slot. A named vacancy keeps its pitch.

## Connector placement

Item 103 added edge selection from block regions and outward rotation from the
footprint body and pad bounds. The floorplan can override both decisions.
The placement report records the selected edge and the reason for the turn.

## Compare board revisions

Item 109 added `--board-facts FILE` for Git. It groups copper by net name.
A change to the order of board items leaves the summary unchanged.

## Layout reuse for board revisions

Item 101 added an optional placement command for board revisions.
It keeps legal poses or moves the new placement toward the old layout.
Items 46 and 61 still use reference-free placement for evaluation.

## Next: quality
1. ~~Neck-down at pads~~ (done: `--neckdown-um`).
2. ~~Planes and pours~~ (done: `--skip-net`, `--keep-pours` in the harness, and plane fan-out
   for pads off the pour layer). Next: keep room for thermal spokes around pour-net pads on
   the pour layer, and route pads that tracks cut off from the pour.
3. ~~Per-connection rip-up instead of whole nets in the endgame~~ (done).
4. ~~Wire keepouts that still allow vias~~ (done, and the harness now writes track-only and
   via-only rule areas as `wire_keepout`/`via_keepout` instead of KiCad's full `keepout`).
5. ~~Post-route clean-up~~ (done: a via-removing reroute pass, and pull-tight with 45° doglegs).

## Next: speed (the goal of the project)
1. ~~Profile and tighten the A* inner loop~~ (done: via-legality cache, single-cell fast
   paths, reused heap; interf_u 42 s → 26 s with byte-identical output).
2. ~~Route independent nets in parallel~~ (done: deterministic batches of disjoint windows).
   Next: run the endgame in parallel too, and choose batches by congestion rather than order.
3. ~~Profile the 4-layer boards~~ (done: about 88% of video's time was A*, in a few dozen
   searches that flood large windows) and ~~coarse-grid corridors~~ (done: video's first pass
   2.5x faster). Next: run the endgame in parallel, and order and batch nets by congestion.
4. Then GPU: the CPU router is the reference to beat. Candidate first kernel is wavefront
   expansion within a window (see `docs/research/grok-handover`), on Vulkan or wgpu so one
   kernel covers the AMD card on Windows and Apple Silicon.
5. ~~Benchmark against other autorouters~~ (done: Freerouting, fastroute, AutoRoute and KiCad
   Routing Tools, each at its latest version, recorded as the baseline in
   [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md); see [BENCHMARKS.md](BENCHMARKS.md)).
   hyperroute is the only one with zero new DRC violations, and the fastest to finish
   coldfire, but Freerouting and fastroute complete interf_u cleanly (200 vs 188), and
   fastroute routes more of video (1458 vs 1351, with track-width violations). Next: close those gaps without giving up DRC-clean output,
   and benchmark each routing change against the latest of the others
   (2026-11-19, record 0013: pcb-routing joined the comparison, and it too leaves no new DRC
   violation on the six boards it finishes, routing interf_u 200/200; "the only one" above is
   as found on 2026-11-17)
   (`tools/other_routers.py update` + `bench.py --others` + `tools/bench_history.py record`).

## Next: close the gaps to the other routers (planned 2026-11-17)
1. ~~Failure diagnostics~~ (done: `--explain-unrouted` names, per unrouted pad, the nets on its
   least-conflicting path, the congestion there and the stage that lost it). Used on interf_u,
   it found two things: a legal 84 mm detour the no-sharing second chance couldn't see (now a
   penalised whole-board pass), and our 10 µm margin between our own tracks, which Freerouting's
   clean route undercuts 142 times (now `--routed-margin-um`, 1 µm). Rip-up repair moves the nets
   in the way. interf_u 188 → 193 and StickHub 215 → 224 (of 226), still DRC-clean; video
   1351 → 1343 and coldfire 2x slower are the costs.
   **Not reached:** interf_u 200/200. The 7 left are on the PGA (U9) and the bus connector;
   each needs 2-7 nets moved at once, and deeper repair (depth 3, 6 blockers) found nothing.
   That points at negotiation quality around the PGA rather than the endgame.
2. ~~Benchmark regression gate in CI~~ (done: five demo boards on every push and PR, failing
   on fewer routed connections, any new DRC violation, A* expansions over 5% above the
   baseline, wall time over 1.5x, or any difference between runs and thread counts; see
   [BENCHMARKS.md](BENCHMARKS.md#the-regression-gate)). The `--explain-unrouted` blocker
   search now also allows for the diagnosed net's own clearance zone.
3. ~~Escape planner for fine-pitch parts~~ (done, opt-in: `--escape-planner`). Every pin of a
   fine-pitch part gets a reserved stub and via (straight or dog-leg, alternately outward and
   inward, most constrained pins first), kept only where a connection uses it. KiCad's count,
   0 new DRC: coldfire 514 → 529/534, video 1343 → 1362/1458; StickHub, interf_u and the rest
   unchanged (StickHub's QFN takes too few escapes to be planned). The cost is vias (coldfire
   273 → 406, video 705 → 1005) and, on video, time (913 → 1872 s; coldfire gets faster,
   300 → 207 s), so it is off by default.
   **Not reached:** coldfire 534/534 (5 left). The pins left are ones whose escape exists but whose way
   out on the inner layers is taken: at 0.5 mm pitch a 0.6 mm via every other pin leaves no
   room for a track between vias. Smaller vias (where the fab allows) or negotiation that knows
   about escapes (item 4) are the next levers. interf_u's PGA is 0.1-inch pitch, so the planner
   doesn't apply there.
4. Endgame and repair in parallel, nets batched by congestion: video under 300 s.
5. video to full completion. 6. Post-route via minimisation. 7. Own boards and rule fidelity
   (re-planned as the next item after the gate; part 1 done: custom `.kicad_dru` clearance and
   width minimums reach the router as floors, a rule-fidelity corpus of demo variants with
   POWER-width and 1.5 mm HV-clearance rules is in the CI gate, and the gate fails a net routed
   without its class width. Still to do: Lee's own boards as a second corpus).
8. Incremental routing and the plugin in the GUI. 9. GPU spike with a go/no-go. 10. v0.2.

## Done under the 20-item plan
- **Item 1, the dense-negotiation branch (2026-11-18).** A penalised whole-board search can
  find a path clean by its own vertices that still sits inside a wider net's clearance; the
  cells near that net's conflicting vertices are barred and the search runs again (at most 6
  times). Incomplete nets get the penalised passes once more after clean-up. interf_u 193 → 194
  (/PROG-), 15% more expansions there; the other boards route the same. `--explain-unrouted`
  now checks that direction too and names such a net (`reverse_cells`). The negotiation
  tuning flags (`--pres-growth`, `--hist-increment`, `--astar-weight`) are documented; the
  sweep found no better setting for any of them.
- **Item 2, checks that nothing performed (2026-11-18).** The options are checked against the usage
  text and the README, the version is written once and a release tag must match it, three golden
  sessions must hash the same on Linux, Windows and macOS (they do), the plugin's live flow and a
  Python coverage floor run in the KiCad job, coldfire with the escape planner is gated weekly, and
  MSVC warnings are errors. Each check was seen to fail on a deliberately broken build.
- **Item 4, `router.cpp` split (2026-11-18).** The 3,700-line router is one class declared in
  `src/router_internal.hpp`, with its threading rules, and defined over eight files by stage: the
  run and diagnostics, grid, search, negotiation, endgame, repair, escape planner and clean-up.
  Sessions and work counts are byte-identical on all 8 demos, and the time is unchanged.
- **Item 6, incremental routing (2026-11-19).** Existing copper joins the pads it touches: those
  connections count as routed, a new connection may end on an existing track part-way, and
  `--only-nets`, `--only-parts`, `--reroute-nets` and `--drop-dangling` choose what is routed and
  removed. Moving one part on coldfire and re-routing takes 0.8 s instead of 380 s, with no new
  DRC violation and nothing else changed. Boards without tracks route exactly as before.
- **Item 8, A* memory layout and open list (2026-11-19).** A radix-heap open list on 64-bit keys,
  each node's search state in one 32-byte record, and division-free decoding. Output is
  byte-identical; single-threaded interf_u is 1.31x faster and video 1.25x, short of the plan's
  1.8x (why is in the plan). With two threads the 8 demos take 887 s instead of 1468 s.
- **Item 21, checks that nothing performed, second round (2026-11-19).** The libFuzzer harness is
  built and run in CI, and on its first run found that one existing track far from the board made
  the pull-tight index ask for gigabytes; every bucket table is now bounded by one function. The
  release build can be tried without publishing, and each of its six zips is checked for its own
  contents and a working binary. The weekly gates also run on pull requests that touch their
  source. The one test that waited for the clock no longer does (`cancel_poll_ms`). The briefs
  test checks the required checks, the architecture page's file list and the research archive's
  table against the repository.
- **Item 26, a gate on all 8 demos (2026-11-19).** `full-gate.yml` routes every KiCad demo at
  default settings and holds it to `FULL_BASELINES`: weekly, by hand, and on a pull request that
  edits the baselines. 13 to 17 minutes on a GitHub runner. Until now nothing gated default
  coldfire, video or multichannel. A release needs a green run at the commit being tagged.
- **Item 7, a plugin on KiCad's IPC API (2026-11-19, in progress).** `kicad_plugin/hyperroute_ipc`,
  beside the SWIG plugin: Route unrouted, Route selected nets, Re-route selected parts, Explain
  unrouted. The result is one commit (one undo), read from the session without `pcbnew`
  (`tools/session_copper.py`); the DSN export still goes through `pcbnew`, in a helper process,
  because KiCad 10's API cannot export. Run against a real KiCad 10.0.8 PCB editor with no
  screen, in CI (`tools/ipc_headless_check.py`). Not yet used in KiCad's window by a person, nor
  on Windows: that check on the PC is what keeps the item open.
- **Item 25, corpus tooling and a synthetic stand-in (2026-11-19).** `tools/bench.py --boards`
  routes a folder of KiCad projects with their own rules, `tools/corpus.py` writes its manifest,
  and `tools/bench_history.py record --series` keeps it apart from the demos. The rule corpus
  no longer puts its high-voltage class on fine-pitch pins, which did not make StickHub-rules
  fast (193 s against 248 s). A synthetic stand-in made from the demos is recorded
  as the series `synthetic-hv`: 0 new DRC on all of them. It is not evidence about real boards.
  Since 2026-11-20 it has 19 boards: an HV clearance step is made only where a net has that much
  copper gap, its sources are pinned by hash, and `bench.py` can explain what is left unrouted
  and reads each result against the board's own routing.

- **Item 38, benchmark gap reporting (2026-11-23).** Explained runs classify KiCad open connections,
  retain unmatched evidence from both KiCad and the router, and record the per-board counts.
  PC record `pc/0007` accounts for all eight demos.

## Checked, nothing to do
- Per-layer widths and clearances: KiCad 10's DSN export writes none (only class width and
  clearance, plus `smd_smd` pad-to-pad clearances, which the reader already handles), so
  supporting Specctra `layer_rule`s would not help KiCad users. Custom `.kicad_dru` rules
  aren't exported either: the harness and plugin now translate the clearance and track-width
  minimums they can into rule floors (item 7 below).

## Next: escape routing
coldfire's 24 remaining misses are all on one LQFP-100 (0.5 mm pitch). Negotiation plateaus
at about 74 nets in conflict around it: 80 passes reach 520 of 542 against 516 with 40, and a
cheaper via (`--via-cost 4`) reaches 517. That points at an escape planner: reserved fan-out
stubs (and vias on 4-layer boards) from fine-pitch pads, which other nets can't take, routed
before negotiation.

## Later
Blind, buried and micro vias (partial-span padstacks); differential pairs; length matching;
~~a KiCad plugin that runs the round trip from inside the PCB editor~~ (done:
`kicad_plugin/`, with progress and cancel).
