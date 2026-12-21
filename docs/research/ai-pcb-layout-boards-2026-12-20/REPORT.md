# Turn AI PCB Benchmarks Into Deterministic Engineering Gates

## Executive Summary

- **Completion Is Not Correctness**: The repository's original **23 layouts** all pass their judges with **0 DRC violations and 0 unconnected items**, yet subsequent file-based checks expose power, thermal, signal-reference and assembly risks. Add engineering acceptance gates, not another generic routing algorithm. [1][1][12]
- **Rule Coverage Can Be Empty**: In the original NVMe kit, patterns such as `USB_D_P` did not match `/USB_D_P`; the USB2, USB_SS and PCIe classes consequently matched **zero nets**. Add resolved-rule coverage diagnostics before placement or routing. [33]
- **Connectivity Needs An Immutable Circuit**: `referee.py` independently checks pads, nets, land patterns, courtyards, fixed parts, outline and layers. Adopt this semantic input/output contract alongside your planned original-rule DRC gate. [29]
- **Loaded Voltage Beats Nominal Width**: A repository resistance-network calculation puts the tscircuit PD-hub board's second hub at **0.890-0.912 V** on a nominal **1.2 V** rail, below its **1.08 V** minimum, at **0.515 A per hub**. Make minimum voltage at every loaded supply pin a sign-off requirement. These are calculations, not bench measurements. [67][12]
- **Manufacturing Includes Process Options**: The fabrication checker distinguishes connectivity, process-limit failures and extra-cost via requirements. Even boards with no reported geometry-limit failures can require surcharged fabrication options. Extend your planned Gerber checker with an explicit fabrication-process contract. [12][38][38]
- **Tool Names Hide Execution Paths**: The Fable NVMe tscircuit run disabled its autorouter; the PD-hub tscircuit run stopped its native router and used Freerouting. Benchmark the actual backend and each workflow stage, not merely the application named in the prompt. [36][12][12]
- **Public Source Is Not One Licence Category**: Backplane, gpuroute, the mixelpixx MCP server and tscircuit publish MIT-licensed projects; TraceMaker and Freerouting use GPL licences; Sprocket is **FSL source-available**, not unrestricted OSI open source. Use process-isolated comparators and review redistribution terms. [7][11][5][49][9][47][68]
- **The Benchmark Itself Needs Permission**: The examined repository has **no licence file**, and GitHub reports `license: null`. Build a user-supplied-checkout adapter rather than vendoring its boards or judge code; read-only operation is not itself a blanket copyright permission. [25][32][24]

**Scope and evidence date.** This report is dated **20 December 2026**. Repository findings refer to the examined head, `afedc4a3609ed79e24eb3a4a68dcc72a877f2152`, whose latest commit is dated **18 December 2026**. Official tool pages are treated as project claims accessed on 20 December, not independent validation. The reference catalogue supplies URLs and dates for the cited source groups. [28]

**Evidence labels used below:** repository measurements are counts or timings reported from repository files/logs; repository calculations are numerical models of board files; AI reviews are hypotheses or document checks, not demonstrated hardware failures; project claims describe a tool's own documentation. All proposed benefits and build costs are my engineering estimates. I did not rerun these tools or build the boards.

## 1. The Exact Corpus: 23 Initial Layouts Plus Later Experiments

### Eight suites need different benchmark adapters

The GitHub description still says two boards and 21 layouts, while the root README describes **three boards and 23 initial layouts**. Neither is a complete inventory of the later nested experiments. Do not use the description as the benchmark manifest. [1][1][4][3]

| Suite | Starting point and task | Delivered runs | Source date |
|---|---|---|---|
| `buck/` | Fixed circuit: **24 V to 5 V, 5 A** synchronous buck; **25 parts**, **45 x 33 mm**, **4 layers**; placement and routing task | **11** initial layouts | Deposited 10 Dec 2026 |
| `iox32/` | Fixed circuit: **32-channel I2C** expander; **115 parts plus 4 mounting holes**, **215 connections**, **2 layers** | **10** initial layouts | Deposited 10 Dec |
| `nvme/` | Fixed circuit: USB-C to M.2 NVMe; **58 parts**, **110 x 28 mm**, **4 layers**, USB **10 Gb/s** and PCIe pairs | `astra-6.3_plain-kicad`, `fable-5.2_plain-kicad` | Added 12 Dec |
| `nvme/two-pass/` | Fresh runs from the original NVMe kit, followed by a self-critique/fix prompt | `astra-6.3_pass1`, `astra-6.3_pass2`, `fable-5.2_pass1`, `fable-5.2_pass2` | Added 14 Dec |
| `nvme/tscircuit/` | Equivalent fixed circuit in a native tscircuit starting kit; J1, J2 and H1 placed, the other **55 parts** unplaced | `fable-5.2_tscircuit` | Run/added 15 Dec |
| `nvme/prompt-start/` | Empty-folder design from a paragraph, not placement of an immutable supplied circuit | `astra-6.3_tscircuit`, `astra-6.3_tscircuit_autorouter`, `astra-6.3_kicad` | Runs 16 Dec; native-router addition 17 Dec |
| `pd-hub/` | Empty-folder USB-C PD hub design, including circuit and component choices | `astra-6.3_tscircuit`, `astra-6.3_kicad` | Reviews 17 Dec; deposited 18 Dec |
| `pd-hub/efforts/` | Same KiCad PD-hub prompt at low, medium, high, xhigh and max reasoning effort | Five reported settings; high reuses the original KiCad result, with four additional boards | Added 18 Dec |

Sources: the root README, suite results, directory inventories and commit history. The crucial distinction is **fixed-circuit physical design versus circuit generation**: only the former directly measures your placement/routing engine without another system designing the circuit first. [1][23][34][36][35][12][10][28]

### Exact initial run names and kit contents

The eleven `buck/boards/` directories are:

```text
cathode-pro_cathode
fable-5.2_plain-kicad
gemini-4-carbon_plain-kicad
gemini-4-neon_plain-kicad
opus-5.5_backplane
opus-5.5_freerouting
opus-5.5_gpuroute
opus-5.5_kicad-mcp-server
opus-5.5_plain-kicad
opus-5.5_sprocket
opus-5.5_tracemaker
```

`iox32/boards/` contains the same names **except `opus-5.5_gpuroute`**. These are agent-plus-tool runs, not eleven independently controlled router kernels. [22][63][1]

The three KiCad `start/` kits include `TASK.md`, `design.json`, `schematic.pdf`, `.kicad_pcb`, `.kicad_pro`, `.kicad_dru`, `.kicad_sch`, local symbol/footprint material, library tables and `judge/`. File stems are `buck`, `iox32` and `nvme_bridge`. The corresponding `boards/` directories contain finished projects and agents' reports; the kits retain the original starting state. [19][20][21][1]

The native tscircuit kit instead provides `index.circuit.tsx`, package/version material and its own task/judge setup. Its `design.json` and PDF express the equivalent circuit without relying on KiCad terminology. The original NVMe KiCad prompt is only **286 words**; it does not prescribe a routing implementation. [36][36][1]

The second-pass prompt is particularly useful as a regression protocol: analyze deficiencies, fix them, keep both checks passing, and document what was found, fixed and left. Its time allowance was **4 hours**. Your deterministic equivalent should use a fixed work budget and retain before/after artifacts. [31]

### Provenance is useful, but not a reproducible execution archive

The repository says the initial agents received the same circuit, footprints, rules and task. Nevertheless, Backplane, Sprocket and Cathode supplied their own agents/prompts/skills. The repository excludes agents' own scripts, full session logs and time-lapse records, so it cannot establish a complete backend execution trace for every result. [1][1][1]

I found closely related first-person material, but **did not establish an explicit identity/link chain from the examined GitHub profile to every external author account**:

| Primary external material | Date | What it contributes | Attribution limit |
|---|---|---|---|
| Michael W., `@Michaelskywal`, buck-layout X thread | 6 Dec 2026 | Same four-model comparison; simulated hot-loop and copper-temperature tradeoffs | Strongly related experiment; the examined post does not by itself prove GitHub account ownership |
| Michael Walker, *How an AI agent sees a board*, Near Field Notes, Note 71 | 3 Dec | Explains file/API/render/DRC views; documents copper loops and stacked-track cleanup | Studies LOAD-16, not the fixed benchmark kits |
| Michael Walker, *How an AI agent routes a board*, Note 72 | 5 Dec | Distinguishes typed critical geometry, routing algorithms and agent orchestration | Adjacent technical write-up, not a complete runner for this repository |
| Michael Walker, *How an AI agent places a board*, Note 74 | 6 Dec | Explains scripted placement, block fit, density, decoupling distances and routing consequences | Again LOAD-16; no direct substitute for this benchmark's protocol |

Sources identify the article author and revision dates explicitly. Treat these as surrounding ecosystem evidence, not proof that their numerical results apply to all repository boards. [45][45][69][69][70][71]

For example, the X thread reports a **1.21 nH** lowest hot-loop result for Fable, but also its hottest copper at about **87 deg C above ambient**, versus about **71 deg C** for Opus and Carbon at **5 A**. Those are author-reported simulations from one run per model, not physical measurements; they illustrate why a single loop-size objective is insufficient. [45][45][45]

### No repository licence means no vendoring assumption

The examined recursive tree contains no licence-like file, and repository metadata reports `license: null`. GitHub's official guidance says that without a licence, default copyright restrictions apply; public visibility does not grant general redistribution or derivative-work rights. [25][32][24]

**Recommended boundary:** publish only your independently written adapter, manifest schema and synthetic tests. Accept a user-supplied local checkout, record its commit, work in a separate directory, and invoke upstream judges as external programs where the user has the necessary rights. Do not bundle boards, judge scripts, modified kits or large extracts of reports without permission; request an explicit licence before making this a redistributable benchmark package. This reduces coupling but is not legal advice or an automatic exemption.

## 2. Three Judge Gates Expose Different Kinds Of Cheating

### Preserve circuit identity separately from clearance correctness

| Gate | What the examined implementation establishes | What it does not establish | Increment beyond your current plan |
|---|---|---|---|
| `referee.py --finished` | References; pad names, positions in part coordinates, sizes, shapes, corner radii, drills, plating and copper side; courtyard identity; pin/net partition; outline/layers; fixed-part poses; placement containment and courtyard overlap | Correct selected component/package, adequate power delivery, SI or physical operation | Semantic input/output invariant checking, independent of the router's internal objects |
| `same_rules_drc.py` + `test_rules.json` | Runs KiCad on a temporary copy with the benchmark's canonical project rules, custom rules and stackup; refills zones; reports violations and opens | Whether the canonical rules encode all electrical intent, or whether a net-class pattern matches anything | Separate original-project and canonical-benchmark rule gates, with resolved-rule coverage |
| `iox32/start/judge/score.py` | Reports drawn track/arc length, per-layer totals, vias, tracks and zones; ranks passing outputs by length and then vias | Effective electrical path through pours, thermal quality, current capacity or topology quality | A transparent secondary score after correctness gates, not the primary objective |

Sources: judge files deposited with the kits, 10-12 December 2026. `score.py` counts drawn geometry; overlapping copper can be counted more than once, so it should not be interpreted as a union-of-copper or electrical-distance metric. [29][30][30] Source: score.py, examined repository snapshot dated 18 December 2026.

The referee's useful implementation detail is **pad-derived rigid fitting**, rather than trusting footprint origins or arbitrary object IDs. It allows rotation but not mirroring. Its declared tolerances are **0.002 mm** for geometry, **0.01 mm** for fixed positions and **0.05 degrees** for rotation; positive-area courtyard overlap fails, while touching is allowed. These tolerances are benchmark choices, not recommended universal manufacturing tolerances. [29][29][29]

Your independent exact-clearance verifier would not detect a router deleting a pad or shrinking a courtyard before verifying its own output. A separately parsed canonical circuit/footprint manifest closes that gap. Rule edits belong in the companion rule-provenance gate; they are not all covered merely by running the referee.

The same-rules checker deliberately works on temporary copies and runs KiCad with zone refill and all severities. It also has explicit exclusions for categories such as unavailable library links/mismatches and selected text or paste-only-pad findings. Preserve both retained and set-aside results: a published benchmark zero is not necessarily a literal zero across every raw KiCad message category. [30][30][30]

### The NVMe slash bug deserves a dedicated pre-flight test

The supplied project used patterns without the hierarchy prefix: `USB_D_P` versus the board net `/USB_D_P`. **USB2, USB_SS and PCIe matched no nets.** Of the five Power patterns, only the three unprefixed rails `VBUS`, `+3V3` and `+1V0` matched. Fable noticed the problem and manually set pair widths/gaps; the kit remains preserved as received. [33]

This was not exposed by ordinary DRC: the classes shared the same **0.1 mm clearance**, and the results remained clean when the pattern issue was examined. Do not silently normalize all names or rewrite the historical fixture. Instead, report each pattern's match count, each net's resolved class, competing/shadowed matches, and likely near matches such as a missing leading slash. Semantic net-name normalization in a referee must not conceal a rule resolver's different matching semantics. [33][29]

## 3. Fabrication Sign-Off Must Test Copper, Parsers And Process Options

### The Gerber judge is independent, but not mathematically exact

The later `judge_gerber` takes what a fabricator receives: copper/mask/paste/profile Gerbers, Excellon drill files and the intended netlist. It reconstructs copper geometry and interlayer connectivity rather than trusting KiCad connectivity or Gerber X2 net-name attributes. Unsupported reader constructs raise errors rather than being silently skipped. [37][39]

An important distinction: the main checker uses polygonal geometry; the independent Gerbonara comparison is a second rendering/geometry path. It is misleading to call the entire judge simply a raster extractor. The reader approximates round shapes with **96-sided polygons**, uses **0.0005 mm** arc chord tolerance, and the judge declares **0.001 mm** measurement tolerance. This is valuable independent evidence, but it does not replace your exact continuous-geometry verifier. [39][37][65]

The Gerbonara cross-check reports matching areas and **0.0 mm2** image-difference area for the examined copper layers of the two original NVMe prompt-start boards. That is fixture-specific differential validation, not proof of parser correctness for every Gerber primitive or exporter. [62]

### Five seeded faults provide a concrete validation contract

| Seeded mutation in `seed_faults.py` | Expected detection | Why it matters to your planned reader |
|---|---|---|
| Cut a narrow track | Open, localized near the cut | Tests real copper continuity rather than net labels |
| Bridge pads on different nets | Short | Tests island merging and intended-net comparison |
| Move a pad to violate spacing | Geometry/spacing failure | Tests DFM independently of connectivity |
| Remove a plated hole | Interlayer open | Tests drill-dependent connectivity |
| Connect an isolated inner-layer island to another net | Short | Tests hidden copper islands, not just visible traces |

These are the generator's intended assertions. I verified the five fault types in the source, but did **not** find sufficient registered result evidence to claim a reproduced five-for-five detection run. Port the mutation ideas into your own synthetic fixtures rather than copying the unlicensed script. [50][50]

The checker also reruns connectivity after removing copper narrower than the minimum allowed width. That is a particularly useful extension to your pour work: a connection through a fragile sliver should not count as robust completion merely because geometric overlap exists. [37]

### A dated fabrication profile must distinguish limits from surcharges

The repository's JLCPCB profile says it was retrieved on **16 December 2026** for the specified multilayer process. Representative entries are:

| Profile item | Repository value or condition | Interpretation |
|---|---|---|
| Minimum track/spacing | **0.09 mm** for the profile | Process-specific, not a universal KiCad rule |
| Minimum via hole/diameter | **0.15/0.25 mm**, with additional conditional options | Board thickness and selected process matter |
| PTH annular ring | **0.15 mm absolute**, **0.20 mm recommended** | Recommendation and hard limit are different |
| Via-hole / pad-hole spacing | **0.20 / 0.45 mm** | Drill geometry needs separate checks |
| Small-via surcharge | **0.10 or 0.15 mm holes**; also **0.20/0.25 mm holes** with diameter below **0.45 mm** | Geometrically acceptable can still cost more |
| Filled/capped via requirements | Filling and plating-over options, including via-in-pad implications | An assembly/process selection, not just a connectivity property |

These are repository-transcribed fabrication requirements, **not a current quotation or independently refreshed vendor price list**. Keep the profile dated and selectable, and emit required options separately from hard failures. [38][38]

The consequences are visible in the reports. The three NVMe prompt-start boards have **5, 3 and 1** reported factory-limit misses respectively; the KiCad result also has **89 vias inside pads** needing filled/capped treatment. For the original PD-hub comparison, both boards have zero extracted opens/shorts, but the KiCad result has **2** reported geometry-limit misses, and both designs require extra-cost via options. [35][12]

## 4. Loaded Rails And Topological Channels Beat DRC-Only Completion

### Turn the 0.89 V example into a per-pin acceptance test

`pd-hub/checks/voltage_1v2/solve.py` models tracks, filled copper, pads and vias as a resistor network. The generalized effort-suite `solve_one.py` reuses that model for other hub boards. The assumptions include a **0.02 mm** sheet discretization, ideal **1.200 V** source at the inductor pad, **35 um outer copper**, **15.2 um inner copper**, **20 um via walls**, copper at **20 deg C**, and equal current sharing across the modeled hub supply pins. Ground-return drop is omitted. [64][51]

| Original PD-hub board | Calculated hub-pin voltage at 0.515 A per hub | Comparison with 1.08 V minimum |
|---|---|---|
| tscircuit, U1 | **0.950-1.024 V** | Below minimum |
| tscircuit, U2 | **0.890-0.912 V** | Substantially below minimum |
| KiCad, U6/U7 | Approximately **1.196-1.197 V** | Above minimum in this model |

These are **repository calculations from designed copper**, not hardware measurements. The ideal source, room-temperature resistivity and omitted return drop make this an incomplete electrical sign-off model, but they do not explain away the large modeled tscircuit deficit. [67][12]

The concrete defect is not simply "thin tracks": the tscircuit review identifies **0.11 mm** power paths feeding substantial loads, including the shared low-voltage rail. Conversely, the low-power I/O-expander report uses **0.15 mm** tracks with pours carrying supply current; that is not evidence of the same failure. Gates need load and voltage context, not a blanket width alarm. [8][54]

For your existing DC/thermal work, add a sidecar contract containing source tolerance, port/load states, per-device current, participating supply pins, `V_min`, return network and temperature assumptions. Report minimum voltage **at every relevant pin**, not just an average rail voltage or source-to-load-center resistance. Serialize solver assumptions and use deterministic ordering, convergence/rounding rules and a decision guard band; a sparse floating-point solver is not automatically cross-platform bit-identical.

### More effort improved some results, but did not establish a reliability curve

All five PD-hub effort settings report zero extracted Gerber opens/shorts. Nevertheless, the low-effort review finds the USB-A power function fatally compromised by a component/package problem, and its loaded rail is marginal. Each setting is only one run. [10][10][60]

| Effort | End-to-end time | Token-cost estimate | Worst planar pair mismatch | Calculated 1.2 V pin range | Factory-limit misses | Worst AI-review finding |
|---|---:|---:|---:|---:|---:|---|
| Low | **26.0 min** | **$9.90** | **1.90 mm** | **1.061-1.099 V** | **0** | Fatal: both USB-A ports get no power |
| Medium | **24.9 min** | **$9.00** | **6.02 mm** | **1.169-1.194 V** | **3** | Two serious findings |
| High | **35.4 min** | **$13.19** | **0.56 mm** | **1.196-1.197 V** | **2** | One serious finding |
| Xhigh | **47.2 min** | **$18.65** | **0.222 mm** | **1.177-1.184 V** | **1** | One serious finding |
| Max | **53.9 min** | **$23.69** | **0.023 mm** | **1.177-1.193 V** | **0** | No serious finding; 15 minor |

Source: effort results, added 18 December. Costs are estimates from token counts and published API list prices, not marginal subscription bills; high reuses the original run. None was built, and the signals were not simulated. Medium being worse than low on some metrics is evidence against treating effort as a monotonic quality guarantee. [10][10][10]

All five runs reportedly wrote their own C++ routers during execution. That makes this a study of agent-generated engineering workflows, not a controlled comparison of a stable routing implementation at five deterministic work budgets. [10]

### Measure whole channels through capacitors and switches

`pair_lengths.json` follows **chip-to-connector paths through coupling capacitors and switch chips**, including both USB-C plug orientations: **20 channel entries per board**. That is a better acceptance target than matching isolated named nets. It reports planar geometry, not a complete package/via propagation-delay model. [43]

For the original PD-hub comparison, the reported median/worst planar mismatch is about **1.97/5.24 mm** for tscircuit versus **0.20/0.56 mm** for KiCad. Both have paired long runs, but the tscircuit paths split and cross layers near switches/connectors. No signal simulation establishes whether either board meets a particular eye mask. [12]

Extend your existing coupled-pair and SI features with a **channel topology graph**: approved P/N mappings through components, both plug states, unmatched stubs, transitions, reference-plane coverage and explicit unknown package delays. Do not equate tiny drawn skew with a proven high-speed link.

## 5. Failures That Survived Connectivity Become Specific Audit Fixtures

### Reviews identify useful obligations, not certified hardware verdicts

The later `review_*.md` files explicitly identify themselves as AI reviews, generally not checked line by line by a person. Their strongest evidence is a reproducible package, pin, net or geometric discrepancy; thermal, ringing, startup and SI predictions remain hypotheses unless separately modeled or tested. [8][13][59][57][60]

| Board or experiment | Concrete surviving concern | Appropriate deterministic check or constraint |
|---|---|---|
| Buck, plain Opus report | Long lower-gate/ILIM paths, unequal input-capacitor loops, a long control-supply feed; via-in-pad and solid connector-plane joints also noted | Named critical-loop/path budgets; sense-path separation; assembly-option and thermal-relief obligations |
| I/O expander, plain Opus report | About **0.7 mm** VDD-pour neck, vias close to SMD pads, hidden reference designators | Loaded neck analysis, assembly clearance and deliverable/silkscreen audits; do not label low-power thin traces automatically unsafe |
| NVMe two-pass | Remote decouplers, reference-plane cuts, split-pair geometry, switch stubs and multiple transitions persisted despite clean DRC | Electrical-path decoupling audit; post-refill reference coverage; channel-level stub/transition accounting |
| NVMe prompt-start, tscircuit | BOM specifies a **208-mil** flash package while the land pattern is **150-mil**; derated capacitance and missing local HF bypassing also questioned | Selected-MPN/package contract; effective-capacitance metadata and pin-level bypass obligations |
| NVMe prompt-start, KiCad | Nonexistent inductor part number `XAL4020-472MEC`; ESD/current-limit omissions and reset/replug risks | BOM existence/approved-part check; functional protection/reset checklist, separate from routing correctness |
| PD-hub, tscircuit | Power/ground necks of **0.11 mm**, very sparse ground-plane attachment, weak heat paths; SD switch semantics questioned | Current-density bottleneck and plane-attachment checks; thermal-network obligations; typed connector-switch pin functions |
| PD-hub, KiCad | Missing **100 nF** converter bypass capacitors, constrained via/return paths, imperfect Kelvin sensing, reverse-polarity/power-state issues | HF loop and local return constraints; sense-tap parasitic budget; power-state/absolute-maximum assertions |
| PD-hub, low effort | Incorrect power-switch component/package combination; rail undervoltage; required-ground/test pins left open | Package compatibility plus functional-pin contracts; do not accept schematic/PCB agreement as proof of component correctness |

Sources: deposited agent reports for buck/iox32; NVMe second-pass reports; reviews dated 16-18 December. These findings extend your planned intent, DC, thermal, SI and manufacturing audits with concrete fixtures rather than proposing those capabilities again. [53][54][58][55][59][59][57][8][13][60][60]

### The NVMe second pass reveals what a useful repair loop must preserve

| Model's second pass | Findings and repairs recorded by the agent | Residual risks still recorded |
|---|---|---|
| Fable | Moved one decoupler close to supply pins; moved crystal routing inward; adjusted widths for split differential sections; reduced USB2 drawn mismatch from **3.3 to 1.0 mm**; enlarged regulator copper | Four decouplers remained **5-9 mm** away; TX2 retained three via pairs and one-sided tuning bumps; part of USB2 still referenced VBUS rather than ground; switch stubs remained |
| Astra | Found CC1 cutting ground beneath USB RX1; rerouted and reshaped pours; reduced one supply connection from **5.43 to 1.31 mm** of copper; reinforced supply copper | TX2 still had three vias per leg; USB2 detoured through a switch; impedance, ESD, startup and full-load thermal behavior remained unconfirmed |

Sources: pass-two reports, deposited 14 December. Both remained judge-clean; neither report supplies full SI/thermal validation. Astra's reported sub-**0.001 mm** drawn pair skew must therefore not be interpreted as equivalent electrical delay or proven link margin. [58][58][55]

The important repair objective is not "reduce vias at all costs." The repository's second-pass tables show via counts increasing from **180 to 187** for Fable and **208 to 226** for Astra while the agents addressed other deficiencies. Preserve a vector of electrical and manufacturing obligations during repair rather than optimizing a single count. These are single runs, not evidence that adding vias generally improves boards. [34]

### Make the power/thermal audit topology-aware

The PD-hub tscircuit review counts only **7 ground vias out of 635 total**, compared with **297** ground vias on the KiCad board. More specifically, it identifies a converter PGND connection through a single approximately **0.11 mm x 2 mm** trace, without a nearby ground via, and missing thermal-plane attachment. Counts alone are weak; the location and connected copper network are the actionable facts. [8][12]

The KiCad review identifies sense connections that include unwanted milliohms, missing local converter bypass capacitors and pins driven while their local supply can be off. Those are good candidates for declared constraints: maximum parasitic resistance between a shunt and sense pins, mandatory local capacitor/return loops, and allowable pin voltages in each power state. A generic route-length or clearance score cannot express them. [13]

Some circuit-generation defects cannot be inferred reliably from geometry. Missing firmware, uncertain blank-flash behavior, protection choices and startup sequencing need user-supplied intent or trusted component metadata. The NVMe reviews explicitly leave blank-flash behavior unresolved; do not convert that uncertainty into a claimed demonstrated failure. [59][59][57][57][57]

## 6. Eight Tools: Which Ones Are Real CLI Comparators?

### Separate algorithmic routers from agent workspaces

| Tool | Public/licence status as examined 20 Dec 2026 | Technical role and pour handling | Automated comparison recommendation |
|---|---|---|---|
| **Cathode / cathode-pro** | Commercial service; no public router implementation or general headless CLI verified | Own agent/model; product claims component selection through schematic/layout; delivered boards contain pours | Retain published artifacts as external workflow results; do not pretend to have a reproducible local router baseline |
| **Sprocket** | Public source under **FSL 1.1, Apache-2.0 future licence**; competitive-use restrictions mean source-available, not unrestricted open source | General agent with desktop, CLI and server; `sprocket run` supports automation; delivered layouts include pours | Possible agent-workflow adapter with credentials/network; review FSL terms before competitive use, redistribution or code reuse |
| **Backplane** | **MIT workspace**; KiCad fork and dependencies have their own licensing | Agentic hardware workspace, Bun hub and forked KiCad IPC; agent edits files and CAD state | Agent-workflow comparison, not a verified single-command headless routing kernel |
| **gpuroute** | **MIT** | Project describes PathFinder routing with CUDA/HIP and C++ CPU backend; JSON export/route/import; importer writes tracks, arcs, vias and power pours | Strong new local comparator; start with CPU backend and pin exporter/importer plus refill/DRC stages |
| **TraceMaker** | **GPL-3.0-or-later**; examined README advertises release **0.12.1** | C++20 placer/router; native KiCad files, route/inspect/DRC CLIs; explicit pour and zone-handling options | Direct CLI baseline, if not your own engine; use external process and respect GPL obligations if incorporating code |
| **Freerouting** | **GPL-3.0** | Algorithmic router, DSN input and SES output; GUI/CLI/API; MCP integration is optional orchestration | Direct route-only baseline; keep placement, DSN/SES conversion and KiCad pour/refill separate |
| **mixelpixx KiCad MCP server** | **MIT** | Python/TypeScript tool server around KiCad APIs; includes Freerouting integration; not itself an independent routing algorithm | Agent/API workflow comparator; log the actual routing backend and commands |
| **tscircuit** | **MIT** core project | Code-first React/TypeScript circuit engine and `tsci` CLI with built-in routing; can be scripted by an LLM but is not inherently an LLM router | Feasible native-backend comparator; fixed-circuit conversion must pass semantic/geometry invariants and forbid unrecorded fallback |

Sources are the official projects/products, accessed 20 December. Do not transfer a top-level licence automatically to every dependency, hosted service or KiCad fork. [6][6][44][68][7][7][11][11][11][9][40][47][47][5][49][49]

Useful command boundaries already exist: `tracemaker route ...`, `java -jar freerouting.jar -de input.dsn -do output.ses`, gpuroute's export/route/import pipeline, and `tsci`. Sprocket's CLI automates an agent session; it is not equivalent to these algorithm-only commands. Backplane's public workspace should likewise not be labeled closed merely because its benchmark run used a product-specific agent. [40][47][48][49][68][7]

The gpuroute project also claims **109/109** clean PCBWorld-Bench results and **0.81 seconds/board mean on an RTX 5080**. That is a maintainer-reported router benchmark, not independent evidence and not comparable to the end-to-end agent times below. Its deterministic JSON-output claim likewise needs your own cross-platform/backend test. [11][11][11]

### What the repository actually measured in buck and iox32

Each cell below is **end-to-end minutes / reported dollar cost / vias / pours**. Time and cost come from run logs; geometry counts come from judges. These are repository-reported workflow results, **one run each**, not isolated router runtimes. [1][1]

| Run/tool | Buck: min / $ / vias / pours | Iox32: min / $ / vias / pours |
|---|---:|---:|
| Cathode Pro | **7.7 / 2.39 / 29 / 5** | **11.7 / 3.75 / 35 / 2** |
| Sprocket + Opus | **25.2 / 6.62 / 287 / 9** | **313.0 / 14.09 / 63 / 2** |
| Backplane + Opus | **29.9 / 7.93 / 109 / 8** | **74.7 / 17.16 / 57 / 3** |
| gpuroute + Opus | **41.9 / 9.67 / 144 / 11** | Not tested here |
| TraceMaker + Opus | **33.0 / 8.41 / 159 / 11** | **82.1 / 12.49 / 75 / 2** |
| Freerouting + Opus | **59.2 / 10.18 / 133 / 9** | **229.2 / 10.48 / 51 / 3** |
| mixelpixx MCP + Opus | **29.6 / 7.55 / 84 / 8** | **236.9 / 18.15 / 76 / 2** |
| Plain Opus | **28.7 / 6.93 / 207 / 9** | **123.5 / 13.26 / 73 / 2** |
| Plain Fable | **65.8 / 21.17 / 200 / 9** | **128.8 / 40.49 / 58 / 2** |
| Plain Gemini Carbon | **54.7 / 9.53 / 112 / 12** | **151.0 / 27.35 / 32 / 4** |
| Plain Gemini Neon | **28.7 / 4.98 / 143 / 11** | **96.3 / 18.69 / 40 / 2** |

Sources: original result tables, deposited 10 December. All rows pass their published judges, but different agents, prompts, placement and repair work make this unsuitable for declaring the fastest routing kernel. Cathode's subscription-derived allocation and Sprocket's API-price estimate are not directly equivalent cost measures. [1][1][56]

Nor does via count alone rank quality: the iox32 reports show drawn lengths ranging from **524.3 mm** for plain Fable to **954.4 mm** for Cathode, while the smallest via count is Carbon's **32**. Connectivity, geometry length, vias, pours and electrical obligations must remain separate metrics. [56][56]

### File conversion and backend substitution must be visible

Backplane, Sprocket and Cathode used newer KiCad file formats; the repository converted their outputs with `kicad-cli pcb downgrade` to KiCad 10 format before judging. Add pre/post-conversion semantic and copper-geometry checks, and retain both original and converted artifacts. A downgraded file passing DRC does not establish that the transformation preserved every intended feature. [1]

The tscircuit evidence requires three distinctions:

| Experiment | What actually happened | Valid conclusion |
|---|---|---|
| Fixed-kit NVMe, Fable, **15 Dec** | tscircuit **0.0.3362**; **50.9 min**, **336 vias**, **96 pours**; agent disabled routing with `routeRemaining={false}` and supplied its own geometry | Tests tscircuit as a code-first authoring/export platform, not its native router |
| NVMe prompt-start, **16-17 Dec** | Separate ordinary and explicitly native-autorouter runs, plus KiCad; the native-router result is separately preserved | A native-router adapter is feasible, but the circuit-generation task is not a fixed-placement routing comparison |
| PD-hub, **17 Dec** | tscircuit **0.0.3368**; agent started and stopped its router twice, then used Freerouting and scripted work | The resulting board cannot establish native tscircuit router quality or runtime |

The fixed-kit tscircuit export also required the judge to correct two rotated-pad drill offsets and two plated-pad corner-radius issues. This is a concrete reason for round-trip footprint/drill invariants, not evidence that every export is defective. [36][36][36][35][35][12][12][12]

## 7. Synthesis: Add Acceptance Contracts, Not Another Router

### Use three tracks with explicitly different claims

| Evaluation track | Hold fixed | What it can establish | Main risk |
|---|---|---|---|
| **Route-only** | Placed board, rules, stackup, copper policy and conversion pipeline | Router completion, electrical/geometric quality and work/runtime tradeoffs | Converters or pour handling can dominate the apparent router result |
| **Place-route-pour** | Original fixed circuit, footprints, locked parts, outline, rules and work budget | Your full physical-design loop against the unplaced kits | A placement improvement can worsen thermal, SI or manufacturing obligations |
| **From-prompt design** | Prompt and evaluation brief, while recording selected parts and circuit | Agent/system design capability | Not attributable to the router; circuit errors and missing intent can dominate |

This separation follows the repository's own distinction between fixed kits and empty-folder experiments, and its explicit warning that model-plus-tool workflows are not like-for-like router tests. [1][35][12]

For the first two tracks, use the following gate order: **parse and resolve rules; verify immutable circuit/geometry; place/route/pour; refill and reverify; run original and canonical KiCad DRC; inspect exported fabrication connectivity/process requirements; evaluate loaded power and channel/placement obligations**. Preserve raw findings, exclusions, assumptions and stage provenance rather than compressing everything into a single score.

Your deterministic core is an advantage here. Keep its expansion-count budgets and fixed commit order, but distinguish bit-identical engine artifacts from external KiCad/exporter reports that may need canonicalization. Record tool versions, input/output hashes, rule coverage, stage-level timing, peak memory, actual backend and hardware; use repeated runs before making performance or reliability claims.

The highest-value extension is therefore a **machine-readable obligation manifest** attached to your existing capabilities: immutable pads/courtyards, resolved rules, load states and `V_min`, channel paths, required reference copper, decoupling/return loops, selected fabrication options and component-package identity. A repaired board passes only when it preserves those obligations, not merely when the ratsnest disappears.

## 8. Ranked Engineering Additions And Cheapest Falsification Tests

**Cost definitions:** small = localized audit/adapter work; medium = a new subsystem boundary or substantial integration; large = broad metadata/intent infrastructure. These are my relative incremental estimates against the engine you described, not staffing quotations. For independently implemented checks with synthetic fixtures, no new third-party code licence is inherently required; upstream boards/scripts and comparator dependencies remain subject to their own terms.

| Rank | Recommendation and repository evidence | Needs from your engine | Expected benefit | Cost | Principal risk, including licence | Cheapest confirming or falsifying experiment |
|---:|---|---|---|---|---|---|
| **1** | **Resolved-rule coverage pre-flight**: NVMe fast-net classes matched zero nets. [33] | Actual KiCad pattern semantics; per-pattern/per-net resolution report | Catches silent loss of intended electrical constraints before work starts | **Small** | False positives for intentionally dormant patterns; never silently rewrite hierarchy names | Synthetic `/USB_D_P` net with `USB_D_P` pattern: require a zero-match warning and correct near-match suggestion |
| **2** | **Immutable artifact referee**: pads, nets, courtyards, fixed poses, outline and layers are independent gates. [29] | Separately parsed canonical manifest; rigid footprint comparison; rule snapshot linkage | Prevents accidental or adversarial "completion" by changing the problem | **Medium** | Legitimate footprint edits need explicit authorization; do not copy unlicensed referee code | On your own fixture, delete a pad, change a net, move a fixed connector and shrink a courtyard; every mutation must fail independently of DRC |
| **3** | **External fixed-kit adapter**: original 23 boards plus unplaced starts and upstream judges. [1] | User-supplied checkout, pinned commit, isolated workspace, stage manifest | Adds placement-and-pour evaluation beyond current route-only corpora | **Medium** | No benchmark licence; external operation is not blanket permission; do not redistribute fixtures | With appropriate rights, run one buck kit in route-only and place-route-pour modes, invoking unchanged upstream judges and recording all artifacts |
| **4** | **Per-pin loaded-rail `V_min` gate**: calculated **0.890-0.912 V** versus **1.08 V**. [67][12] | Existing DC solver plus load-state/pin/current/source/temperature contract | Converts connectivity into a meaningful power-delivery requirement | **Medium** | Incorrect loads or idealized return/source assumptions; floating-point reproducibility | First validate a synthetic sheet/via network against an analytic resistor case; then compare a local authorized PD-hub fixture with the repository calculation |
| **5** | **Gerber mutation and differential-parser harness**: five seeded faults and Gerbonara comparison. [50][65] | Planned fabrication reader, independent intended-net manifest, fail-closed parsing | Tests whether exported-copper verification actually detects faults | **Medium** | Shared parser mistakes and unsupported primitives; upstream script licence absent, dependency terms separate | Create your own five small Gerber/drill mutations; require the intended open/short/spacing result, then compare rendered geometry with an independent parser |
| **6** | **Fabrication process/surcharge contract**: small vias and via-in-pad require selected options. [38] | Dated fab profiles; drill/pad/mask classification; required-option output | Prevents "DRC clean" from hiding an unorderable or unexpectedly expensive process | **Small** | Vendor capabilities change; do not present a geometry flag as a current price quote | One synthetic board with small vias, via-in-pad and an ordinary control via; verify distinct hard-fail, surcharge and option-required outputs |
| **7** | **Post-refill reference-plane coverage**: CC1 cut ground beneath NVMe RX1; some paths referenced VBUS. [55][58] | Filled-copper geometry and stackup; sampled/exact channel coverage; transition-return checks | Catches SI damage introduced by pours or later repairs | **Medium** | Reference quality is frequency dependent; thresholds need declared intent | Cut a narrow slot beneath a known pair, then refill/repair; require a localized coverage failure and its removal |
| **8** | **Whole-channel pair audit**: paths span capacitors, switches and both plug orientations. [43] | Typed channel graph; P/N mapping, stubs, transitions and explicit unknown delays | Prevents isolated-net matching from hiding a bad end-to-end channel | **Medium** | Missing package models; planar equality is not delay equality | Synthetic pair through a capacitor and switch: inject a stub, a P/N mapping error and a layer detour; require three distinct findings |
| **9** | **Electrical-path decoupling and HF-loop obligations**: remote NVMe caps and missing converter bypassing. [58][13] | Pin/capacitor roles; routed supply-and-return path geometry; component metadata | Makes placement and repair respect local current loops, not center distance alone | **Medium** | Loop-inductance proxies are not full EM analysis; capacitance needs bias/temperature metadata | Two placements with equal Euclidean cap distance but different return paths: the audit must prefer the electrically shorter loop |
| **10** | **Robust pour necks and thermal-plane attachment**: width-eroded connectivity and weak PGND/heat paths. [37][8] | Existing pours/DC/thermal solver; bottleneck graph; local plane/via obligations | Repairs electrically fragile pours and thermally isolated power pads | **Medium** | Extra copper/vias can violate SI or fabrication intent; heat models remain approximate | Use a synthetic connected sliver and isolated exposed pad: require robust-connectivity and thermal-attachment failures, then verify repair preserves clearance |
| **11** | **Kelvin-sense and power-state assertions**: parasitic sense resistance and powered pins on disabled supplies. [13] | Sense-node roles, resistance extraction, declared power states and pin limits | Catches early current limiting and back-power risks invisible to DRC | **Medium** | Cannot infer all IC semantics safely; require explicit trusted metadata | Add known milliohms to one sense leg and drive a pin while its supply is off; both assertions must trip |
| **12** | **Selected-package and functional-pin contract**: flash body-width mismatch and PD-hub power-switch package error. [59][60] | MPN/package metadata, pin roles, required-ground and port-function obligations | Separates schematic/PCB agreement from actual assembly and function | **Large** | Metadata quality and datasheet redistribution rights; avoid claiming autonomous circuit certification | Own synthetic MPN/package manifest: swap only the package, then leave a required-ground pin open; require separate package and function failures |
| **13** | **Conversion/downgrade round-trip invariants**: newer KiCad formats and corrected tscircuit drill offsets. [1][36] | Canonical pads/drills/nets/copper comparison before and after conversion | Stops exporter or downgrade changes from being attributed to the router | **Small** | Harmless formatting differences must not fail; third-party exporter versions must be pinned | Round-trip a synthetic rotated slotted/PTH footprint, arc, zone and fixed connector through each supported conversion |
| **14** | **Licence-isolated CLI comparators with backend provenance**: gpuroute/TraceMaker/Freerouting/tscircuit are automatable, but agent fallbacks blur attribution. [48][47][36][12] | External process adapters, pinned versions, actual command/backend log, common refill/judging | Produces credible kernel and workflow comparisons without contaminating core code | **Medium** | GPL incorporation obligations, FSL restrictions, cloud credentials and API drift; benchmark data remains unlicensed | Start with gpuroute CPU and Freerouting on one synthetic placed board; reject any run whose actual backend or stage outputs are not recorded |

The fastest useful sequence is **1, 2, 3, then 4-6**: detect lost intent, prevent problem mutation, establish the adapter, then attach independent power and fabrication gates. The later items deepen obligations already present in your engineering plan rather than replacing your deterministic routing architecture.

## 9. What I Searched For And Did Not Establish

- **A repository licence grant:** no licence file in the examined tree and no detected licence in GitHub metadata. I did not establish permission to redistribute boards, judge code or derivative benchmark packages.
- **A complete reproducible runner:** the repository explicitly excludes agent scripts and full session logs. I did not establish exact backend commands, retries, seeds and stage timings for every published layout. [1]
- **A direct author-identity chain:** related X and Near Field Notes material exists, but I did not establish an explicit link proving that every examined account is controlled by `mgwalkerjr95`.
- **A direct Hacker News discussion of this exact repository:** related KiCad/MCP and AI-board-design discussions surfaced, but I did not verify a thread specifically discussing this repository's results.
- **A companion repository containing the missing benchmark orchestration:** no verified public runner/session archive was found. Other repositories on the profile do not establish that connection.
- **Hardware validation of the reviewed I/O-expander, NVMe and PD-hub results:** the repository says these were not built; the PD-hub voltages are calculations and the reviews are not bench tests. [1][12][10]
- **Complete high-speed, thermal, EMI or converter-stability sign-off:** no eyes/BER measurements or comprehensive SI/thermal/stability validation was established for these designs. Clean geometry and tiny drawn skew do not supply that evidence. [13][58][10]
- **A reproduced five-for-five seeded-fault result:** the five mutation types and assertions were verified in source, but I do not claim an independently rerun detection rate.
- **A public Cathode router implementation or verified general headless CLI**, or a verified single-command Backplane PCB-routing kernel. This is not proof that private APIs or later releases cannot provide them.
- **Native tscircuit routing attribution for the fixed-kit Fable or PD-hub results:** their documented execution paths explicitly preclude that conclusion. The separately preserved native-router experiment should not be conflated with them. [36][12]
- **Cross-platform/thread/backend determinism validation of every comparator:** project claims are not substitutes for your own byte-identity tests.

## References

Repository links below refer to the examined snapshot ending **18 December 2026**, accessed **20 December 2026**, unless a more specific date is stated. Official undated project pages were accessed **20 December 2026**.

### Corpus, chronology and rights

- [Repository README and initial result tables](https://github.com/mgwalkerjr95/ai-pcb-layout-boards), original deposit **10 December**, expanded thereafter.
- [Commit history](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/commits/main/) and [examined head](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/commit/afedc4a3609ed79e24eb3a4a68dcc72a877f2152), latest commit **18 December**.
- [Repository metadata](https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards), [recursive tree](https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards/git/trees/main?recursive=1), and [GitHub licensing guidance](https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/customizing-your-repository/licensing-a-repository), checked **20 December**.
- Starting kits: [buck](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/buck/start), [iox32](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/iox32/start), [NVMe](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/nvme/start), deposited **10, 10 and 12 December** respectively.
- [Iox32 results](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/RESULTS.md), **10 December**; [NVMe results](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/RESULTS.md), **12 December**.
- [NVMe two-pass results](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/RESULTS.md) and [second prompt](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/SECOND_PROMPT.md), **14 December**.
- [NVMe tscircuit results](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/tscircuit/RESULTS.md), **15 December**; [NVMe prompt-start results](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/RESULTS.md), **16-17 December**.
- [PD-hub results](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/RESULTS.md), reviews **17 December**, deposited **18 December**; [effort results](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/efforts/RESULTS.md), **18 December**.

### Judges, calculations and reviews

- [Referee](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/start/judge/referee.py), [same-rules DRC](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/start/judge/same_rules_drc.py), [iox32 score](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/start/judge/score.py), deposited **10 December**; [NVMe canonical test rules](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/start/judge/test_rules.json), **12 December**.
- [Gerber judge](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/judge_gerber/judge.py), [reader](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/judge_gerber/gerber.py), [JLCPCB limits](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/judge_gerber/limits_jlcpcb.json), profile retrieved **16 December**, present in **18 December** snapshot.
- [Seeded faults](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/judge_gerber/seed_faults.py), [Gerbonara cross-check](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/judge_gerber/crosscheck_gerbonara.py), [cross-check output](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/judge_gerber/crosscheck_gerbonara.json), **16-17 December** suite.
- [Original 1.2 V model and outputs](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/pd-hub/checks/voltage_1v2), **17 December** analysis; [generalized effort solver](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/efforts/checks/voltage_1v2/solve_one.py), **18 December**.
- [End-to-end pair lengths](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/pair_lengths.json), **17 December** analysis.
- [Buck Opus report](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/opus-5.5_plain-kicad/REPORT.md) and [iox32 Opus report](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/opus-5.5_plain-kicad/REPORT.md), deposited **10 December**.
- [Fable pass-two report](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/boards/fable-5.2_pass2/REPORT.md) and [Astra pass-two report](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/boards/astra-6.3_pass2/REPORT.md), deposited **14 December**.
- [NVMe prompt-start tscircuit review](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/review_tscircuit.md) and [KiCad review](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/review_kicad.md), **16 December**.
- [PD-hub tscircuit review](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/review_tscircuit.md), [KiCad review](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/review_kicad.md), **17 December**; [effort-suite reviews](https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/pd-hub/efforts/checks), **18 December**.

### Related author material and official tools

- [Michael W. buck thread](https://x.com/Michaelskywal/status/2129638626548236782), **6 December 2026**.
- Michael Walker, Near Field Notes: [How an AI agent sees a board](https://nearfieldnotes.com/notes/ai-sees-a-board/), **3 December**; [How an AI agent routes a board](https://nearfieldnotes.com/notes/ai-routes-a-board/), **5 December**; [How an AI agent places a board](https://nearfieldnotes.com/notes/ai-places-a-board/), **6 December**; all Rev 1.
- [Cathode](https://cathode.ai/), official product description; accessed **20 December**.
- [Sprocket product](https://usesprocket.dev/), [public repository](https://github.com/spikonado/sprocket), [licence](https://github.com/spikonado/sprocket/blob/main/LICENSE.md); accessed **20 December**.
- [Backplane](https://github.com/BackplaneWorks/Backplane) and [KiCad fork](https://github.com/BackplaneWorks/Backplane_KiCad); accessed **20 December**.
- [gpuroute repository](https://github.com/mikehoyer/gpuroute) and [PyPI documentation](https://pypi.org/project/gpuroute/), release information dated **14 December 2026**; accessed **20 December**.
- [TraceMaker](https://github.com/DingoOz/TraceMaker) and [CLI reference](https://github.com/DingoOz/TraceMaker/blob/main/docs/reference/cli.md); accessed **20 December**.
- [Freerouting](https://github.com/freerouting/freerouting) and [CLI documentation](https://github.com/freerouting/freerouting/blob/master/docs/command_line_arguments.md); accessed **20 December**.
- [mixelpixx KiCad MCP server](https://github.com/mixelpixx/KiCAD-MCP-Server); accessed **20 December**.
- [tscircuit](https://github.com/tscircuit/tscircuit), [CLI](https://github.com/tscircuit/cli) and [agent skill](https://github.com/tscircuit/skill); accessed **20 December**. Repository experiment versions are identified separately above.

## References

1. *GitHub - mgwalkerjr95/ai-pcb-layout-boards: Finished boards from a test of AI agents doing PCB layout in KiCad: two test boards, 21 layouts, the starting kit and the judge. · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards
2. *mgwalkerjr95 · GitHub*. https://github.com/mgwalkerjr95
3. *ai-pcb-layout-boards/pd-hub at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/pd-hub
4. *ai-pcb-layout-boards/nvme at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/nvme
5. *GitHub - mixelpixx/KiCAD-MCP-Server: KiCAD MCP is a Model Context Protocol (MCP) implementation that enables Large Language Models (LLMs) like Claude to directly interact with KiCAD for printed circuit board design. · GitHub*. https://github.com/mixelpixx/KiCAD-MCP-Server
6. *Cathode · Design your circuit board with AI*. https://cathode.ai/
7. *GitHub - BackplaneWorks/Backplane: Agentic hardware development with KiCad, written in Rust · GitHub*. https://github.com/BackplaneWorks/Backplane
8. *ai-pcb-layout-boards/pd-hub/checks/review_tscircuit.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/review_tscircuit.md
9. *GitHub - DingoOz/TraceMaker · GitHub*. https://github.com/DingoOz/TraceMaker
10. *ai-pcb-layout-boards/pd-hub/efforts/RESULTS.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/efforts/RESULTS.md
11. *gpuroute · PyPI*. https://pypi.org/project/gpuroute/
12. *ai-pcb-layout-boards/pd-hub/RESULTS.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/RESULTS.md
13. *ai-pcb-layout-boards/pd-hub/checks/review_kicad.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/review_kicad.md
14. *ai-pcb-layout-boards/nvme/two-pass at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/nvme/two-pass
15. *ai-pcb-layout-boards/nvme/tscircuit at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/nvme/tscircuit
16. *ai-pcb-layout-boards/nvme/prompt-start at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/nvme/prompt-start
17. *ai-pcb-layout-boards/pd-hub/checks at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/pd-hub/checks
18. *ai-pcb-layout-boards/pd-hub/efforts at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/pd-hub/efforts
19. *ai-pcb-layout-boards/buck/start at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/buck/start
20. *ai-pcb-layout-boards/iox32/start at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/iox32/start
21. *ai-pcb-layout-boards/nvme/start at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/nvme/start
22. *ai-pcb-layout-boards/buck/boards at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/buck/boards
23. *ai-pcb-layout-boards/nvme/boards at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/nvme/boards
24. *Licensing a repository*. https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/customizing-your-repository/licensing-a-repository
25. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards
26. *ai-pcb-layout-boards/nvme/start/design.json at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/start/design.json
27. *ai-pcb-layout-boards/nvme/start/judge/test_rules.json at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/start/judge/test_rules.json
28. *Commits · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/commits/main/
29. *ai-pcb-layout-boards/buck/start/judge/referee.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/start/judge/referee.py
30. *ai-pcb-layout-boards/buck/start/judge/same_rules_drc.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/start/judge/same_rules_drc.py
31. *ai-pcb-layout-boards/nvme/two-pass/SECOND_PROMPT.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/SECOND_PROMPT.md
32. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards/git/trees/main?recursive=1
33. *ai-pcb-layout-boards/nvme/RESULTS.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/RESULTS.md
34. *ai-pcb-layout-boards/nvme/two-pass/RESULTS.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/RESULTS.md
35. *ai-pcb-layout-boards/nvme/prompt-start/RESULTS.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/RESULTS.md
36. *ai-pcb-layout-boards/nvme/tscircuit/RESULTS.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/tscircuit/RESULTS.md
37. *ai-pcb-layout-boards/pd-hub/checks/judge_gerber/judge.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/judge_gerber/judge.py
38. *ai-pcb-layout-boards/pd-hub/checks/judge_gerber/limits_jlcpcb.json at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/judge_gerber/limits_jlcpcb.json
39. *ai-pcb-layout-boards/pd-hub/checks/judge_gerber/gerber.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/judge_gerber/gerber.py
40. *TraceMaker/docs/reference/cli.md at main · DingoOz/TraceMaker · GitHub*. https://github.com/DingoOz/TraceMaker/blob/main/docs/reference/cli.md
41. *Can AI design circuit boards yet? | Hacker News*. https://news.ycombinator.com/item?id=49569366
42. *AI-assisted PCB design for KiCad 10 | Hacker News*. https://news.ycombinator.com/item?id=50085553
43. *ai-pcb-layout-boards/pd-hub/checks/pair_lengths.json at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/pair_lengths.json
44. *Sprocket | The best AI agent for building real products*. https://usesprocket.dev/
45. *Michael W. on X: "The models are Claude Fable 5.2, Claude Opus 5.5, Gemini 4 Carbon and Gemini 4 Neon. Each got the same schematic, footprints and design rules, and worked with no person helping. These are the four boards." / X*. https://x.com/Michaelskywal/status/2129638626548236782
46. *api.github.com*. https://api.github.com/users/mgwalkerjr95/repos?per_page=100
47. *GitHub - freerouting/freerouting: Advanced PCB auto-router · GitHub*. https://github.com/freerouting/freerouting
48. *GitHub - mikehoyer/gpuroute: GPU-accelerated PCB autorouter, placer, BGA/QFN fanout, and physics sign-off toolkit for KiCad 7/8/9 (CUDA, ROCm HIP, CPU) · GitHub*. https://github.com/mikehoyer/gpuroute
49. *GitHub - tscircuit/tscircuit: Create real electronics with Typescript and React · GitHub*. https://github.com/tscircuit/tscircuit
50. *ai-pcb-layout-boards/nvme/prompt-start/checks/judge_gerber/seed_faults.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/judge_gerber/seed_faults.py
51. *ai-pcb-layout-boards/pd-hub/efforts/checks/voltage_1v2/solve_one.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/efforts/checks/voltage_1v2/solve_one.py
52. *ai-pcb-layout-boards/buck/start/TASK.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/start/TASK.md
53. *ai-pcb-layout-boards/buck/boards/opus-5.5_plain-kicad/REPORT.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/opus-5.5_plain-kicad/REPORT.md
54. *ai-pcb-layout-boards/iox32/boards/opus-5.5_plain-kicad/REPORT.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/opus-5.5_plain-kicad/REPORT.md
55. *ai-pcb-layout-boards/nvme/two-pass/boards/astra-6.3_pass2/REPORT.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/boards/astra-6.3_pass2/REPORT.md
56. *ai-pcb-layout-boards/iox32/RESULTS.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/RESULTS.md
57. *ai-pcb-layout-boards/nvme/prompt-start/checks/review_kicad.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/review_kicad.md
58. *ai-pcb-layout-boards/nvme/two-pass/boards/fable-5.2_pass2/REPORT.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/two-pass/boards/fable-5.2_pass2/REPORT.md
59. *ai-pcb-layout-boards/nvme/prompt-start/checks/review_tscircuit.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/review_tscircuit.md
60. *ai-pcb-layout-boards/pd-hub/efforts/checks/review_low.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/efforts/checks/review_low.md
61. *Near Field Notes: a field guide to circuit boards*. https://nearfieldnotes.com/
62. *ai-pcb-layout-boards/nvme/prompt-start/checks/judge_gerber/crosscheck_gerbonara.json at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/judge_gerber/crosscheck_gerbonara.json
63. *ai-pcb-layout-boards/iox32/boards at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/iox32/boards
64. *ai-pcb-layout-boards/pd-hub/checks/voltage_1v2/solve.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/voltage_1v2/solve.py
65. *ai-pcb-layout-boards/nvme/prompt-start/checks/judge_gerber/crosscheck_gerbonara.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/nvme/prompt-start/checks/judge_gerber/crosscheck_gerbonara.py
66. *ai-pcb-layout-boards/pd-hub/checks/REVIEW_BRIEF.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/REVIEW_BRIEF.md
67. *ai-pcb-layout-boards/pd-hub/checks/voltage_1v2/v12.json at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/pd-hub/checks/voltage_1v2/v12.json
68. *GitHub - spikonado/sprocket: The best AI agent for hardware and software · GitHub*. https://github.com/spikonado/sprocket
69. *How does an AI agent see a KiCad board?*. https://nearfieldnotes.com/notes/ai-sees-a-board
70. *How does an AI agent route a KiCad board?*. https://nearfieldnotes.com/notes/ai-routes-a-board
71. *How does an AI agent place the parts on a KiCad board?*. https://nearfieldnotes.com/notes/ai-places-a-board
