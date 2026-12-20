# Cathode's PCB Results: Deterministic Features Worth Building

## Executive Summary

- **Copy The Electrical Structure, Not An Undocumented Router**: Cathode's public `buck` result has **29 vias**, versus **84-287** in the other published runs. Its report and board file expose local power polygons, a top-side switch-node bridge, and parallel output copper. They do not disclose a superior search algorithm. -> Prioritize terminal-aware copper and return-path constraints, not another A* tuning exercise. [8][17][39]
- **Fast Completion Is Not Minimum Wirelength**: On `iox32`, Cathode finishes in **11.7 minutes**, but its **954.4 mm** of track is longer than every other listed result. -> Add ordered-channel placement as an explicit, selectable objective rather than equating visually organized placement with routing optimality. [8][18]
- **Five Pours Conceal A Richer Primitive**: The buck file contains **five zone objects**, including a four-layer ground object and a two-layer parallel-output object. -> Represent related polygons, their terminals, layer membership, connection policies, and stitching obligations as a coherent zone family. [39]
- **Zero DRC Is Not Power Sign-Off**: Cathode's buck report explicitly leaves switching-loop inductance, switch-node ringing, and copper voltage drop and temperature rise at **5 A** unsimulated and unmeasured. -> Add commutation-loop intent and calibrated inductance assessment; reuse your existing DC/thermal solver rather than building another one. [17]
- **Desktop Does Not Mean Offline AI**: Cathode distributes a desktop editor, but its privacy policy says hosted requests pass through its gateway to model providers. Enterprise private deployment is a separate offering. -> Treat its artifacts as inspiration for local deterministic primitives, not its hosted agent architecture as a dependency. [11][36][7]
- **Source Availability Is Component-Specific**: Cathode offers corresponding source for its modified KiCad-derived component under GPLv3-or-later and identifies other components as proprietary. -> Preserve a clean-room boundary; neither assume the entire product is open source nor allege that no source offer exists. [11]
- **Benchmark Dollars Are Estimates, Not Token Bills**: The published **$2.39** and **$3.75** are Cathode-provided run figures based on its Pro tariff. The December 10 author thread mentions **$99/month**; the current pricing page shows **$100/month**. -> Keep historical benchmark estimates separate from current subscription pricing. [8][43][6]
- **Provenance Remains Incomplete**: Official legal documents identify **Cathode Labs, Inc.** and are dated **November 18, 2026**. Named founders and an exact launch date were not established. -> Attribute the product to the company, not to the independent benchmark author or an unrelated namesake. [35][36]

**Scope and dates.** This report is current to **December 20, 2026**. The dated Cathode-specific material located is from **November-December 2026**; no verified Cathode technical publication from late 2025 or earlier was found. Official pages and repository files without publication dates are labeled **undated, observed December 20, 2026** in References. Benchmark measurements below are the independent author's published results, not fresh reruns for this report. Recommendations, implementation costs, and expected benefits are my engineering proposals, not measured Cathode capabilities.

## 1. Cathode Labs, Desktop Distribution, And Subscription Economics

### Provenance: A company is identified, individual builders are not

Cathode's Terms and Privacy Policy identify the service provider as **Cathode Labs, Inc.**, covering cathode.ai, the desktop application, accounts, and hosted AI features. Both documents say **last updated November 18, 2026**. The examined public material does not identify individual founders, principal engineers, or an originating research group. [35][36]

The official `@cathodeai` profile says it joined X in **November 2026**. A **December 12, 2026** vendor post invites people to try Cathode while quoting the independent benchmark discussion. These establish a public presence, not a defensible exact launch date. Michael Walker, who publishes Near Field Notes and the benchmark commentary, is an evaluator here; the evidence does not identify him as a Cathode founder. [41][42][20]

The public product surface consists principally of the main product page, pricing, downloads, legal pages, one vendor case study, and a resources area containing **15 calculators and guides**. The `/demo` page is a sales-contact form, not an engineering demo transcript. I did not locate a public technical manual, release-note archive, detailed changelog, documented agent-tool schema, or attributable founder engineering write-up. [24][3][33]

### Distribution and licensing: A modified KiCad component, not merely a website

Official downloads are a macOS Apple-silicon `.dmg`, Windows 10/11 x64 `.exe`, and Linux x86_64 beta AppImage. Downloading needs no account; the application subsequently asks the user to sign in to connect a workspace. [11]

The benchmark task identifies the tested application as **Cathode 0.1.1185, built on KiCad 10.99**. That is evidence about the benchmark build, not a claim that 0.1.1185 is the latest release. Officially, Cathode offers corresponding source for its **modified KiCad-derived component**, while describing other components as proprietary and separately licensed. [19][11]

KiCad's licensing page states that most of its source is GPLv3-or-later and reproduces the obligations for conveying modified covered works and object code with corresponding source. Cathode's source offer therefore matters. However, the archive's contents and the proprietary/GPL component boundary were not audited here, so neither compliance nor noncompliance is established. The actual derivative-work and integration boundary matters; the mere presence of a proprietary service does not settle that question. [16]

### Current plans, observed December 20, 2026

| Plan | Published monthly price | Included credits | Published model/speed/features |
|---|---:|---:|---|
| Hobby | **$24** | **500** | Pro agent model, all thinking levels, standard speed, email support; marketed for 2-4-layer boards. [6] |
| Pro | **$100** | **2,500** | Pro and Lite agent models, all thinking levels, Fast mode, live BOM pricing, email support; marketed for 6+ layers. Superfast is advertised through **March 1, 2027**. [6] |
| Teams & Enterprise | Custom | Pooled team credits | Everything in Pro plus Max mode/priority support, Fast/Superfast, shared libraries, administration/SSO/billing, own-model and private-deployment options, and organizational data terms. [6] |

The layer descriptions are marketing positioning, not demonstrated hard editor limits. All plans include the editor, Parts, and agent; prices are USD plus applicable tax. [6]

Credits refresh every **30 days** without rollover. Faster modes consume credits faster. When credits run out, the agent pauses but manual editing remains available. Annual billing advertises savings of up to **20%**, paid annually, while credits still refresh every 30 days. First-time subscribers can take a **7-day** trial with a payment method and must cancel before its end to avoid billing. [6]

No public credit-to-token conversion, fixed price per completed board, or priced overage schedule was located. The current Pro/Lite model labels also should not be treated as disclosures of model architecture or training provenance.

### Hosted execution and project-data implications

Cathode's Privacy Policy explicitly says hosted requests transmit relevant content through its gateway to model providers; it lists integrations including OpenAI. This does not establish that every Pro request uses a particular OpenAI model, nor that Cathode trained a foundation model from scratch. [36]

The standard service terms permit retention and use of hosted chats, tool calls/results, and actions for product development, evaluation, and training. They also permit collection of project files opened in Cathode, including files the agent never reads, but not arbitrary collection of every file on the computer. The policy sets **no fixed expiration** for hosted chats, collected project files, or evaluation/training datasets. Designs remain the user's, and the terms do not authorize public release of private designs or providers' independent training for their own products. [35][36]

**Decision:** Cathode is a useful artifact-producing comparator, but the consumer desktop application is not evidence of an offline agent. Your zero-cloud requirement points toward reproducing explicit board semantics, not integrating its service.

## 2. Public Comparisons: Strong Completion Results, Limited Experimental Control

### The independent two-board Cathode benchmark

The central public evidence is `mgwalkerjr95/ai-pcb-layout-boards`. Repository metadata records creation on **December 10, 2026** and a last push on **December 18, 2026**. Each agent receives the same board-specific schematic, footprints, rules, task, and unplaced board without human assistance. However, Cathode, Backplane, and Sprocket use their own agents, prompts, and skills, so this is not a controlled router-only or model-only comparison. Each row is **one run**. [31][8]

All rows below pass the published judge with **0 DRC violations and 0 unconnected items**, abbreviated `0+0`. Costs use mixed accounting: Cathode's figures are its own Pro-plan estimates, and Sprocket's are API-price estimates; they are not uniformly independently metered token bills. [8]

### `buck`: All published runs

| Model / tool | Minutes | Reported cost | Track segments | Vias | Zone objects |
|---|---:|---:|---:|---:|---:|
| **Cathode Pro / Cathode** | **7.7** | **$2.39** | **85** | **29** | **5** [8] |
| Claude Opus 5.5 / Sprocket | 25.2 | $6.62 | 71 | 287 | 9 [8] |
| Gemini 4 Neon / plain KiCad | 28.7 | $4.98 | 101 | 143 | 11 [8] |
| Claude Opus 5.5 / plain KiCad | 28.7 | $6.93 | 71 | 207 | 9 [8] |
| Claude Opus 5.5 / KiCad MCP server | 29.6 | $7.55 | 62 | 84 | 8 [8] |
| Claude Opus 5.5 / Backplane | 29.9 | $7.93 | 71 | 109 | 8 [8] |
| Claude Opus 5.5 / TraceMaker | 33.0 | $8.41 | 132 | 159 | 11 [8] |
| Claude Opus 5.5 / gpuroute | 41.9 | $9.67 | 60 | 144 | 11 [8] |
| Gemini 4 Carbon / plain KiCad | 54.7 | $9.53 | 111 | 112 | 12 [8] |
| Claude Opus 5.5 / Freerouting | 59.2 | $10.18 | 103 | 133 | 9 [8] |
| Claude Fable 5.2 / plain KiCad | 65.8 | $21.17 | 83 | 200 | 9 [8] |

Cathode is the fastest listed buck run and uses the fewest vias. But the repository deliberately does **not** rank buck layouts by track length because much of their current-carrying copper is in pours; segment counts alone are similarly incomplete. [8]

### `iox32`: All published runs

| Model / tool | Minutes | Reported cost | Track length, mm | Segments | Vias | Zones |
|---|---:|---:|---:|---:|---:|---:|
| **Cathode Pro / Cathode** | **11.7** | **$3.75** | **954.4** | **449** | **35** | **2** [8] |
| Claude Opus 5.5 / Backplane | 74.7 | $17.16 | 625.0 | 259 | 57 | 3 [8] |
| Claude Opus 5.5 / TraceMaker | 82.1 | $12.49 | 843.9 | 504 | 75 | 2 [8] |
| Gemini 4 Neon / plain KiCad | 96.3 | $18.69 | 816.8 | 461 | 40 | 2 [8] |
| Claude Opus 5.5 / plain KiCad | 123.5 | $13.26 | 606.8 | 277 | 73 | 2 [8] |
| Claude Fable 5.2 / plain KiCad | 128.8 | $40.49 | 524.3 | 254 | 58 | 2 [8] |
| Gemini 4 Carbon / plain KiCad | 151.0 | $27.35 | 772.5 | 668 | 32 | 4 [8] |
| Claude Opus 5.5 / Freerouting | 229.2 | $10.48 | 813.0 | 561 | 51 | 3 [8] |
| Claude Opus 5.5 / KiCad MCP server | 236.9 | $18.15 | 669.5 | 927 | 76 | 2 [8] |
| Claude Opus 5.5 / Sprocket | 313.0 | $14.09 | 645.7 | 365 | 63 | 2 [8] |

Cathode is fastest, but has the **longest** track total. It also does not have the minimum via count: the Carbon/plain-KiCad row has **32**, versus Cathode's **35**. This is useful counterevidence against treating completion speed, visual organization, wirelength, and via count as interchangeable quality measures. [8]

The detailed score is **954.353 mm**, comprising **660.769 mm F.Cu** and **293.584 mm B.Cu**, with **449 segments, no arcs, 35 vias, and two zones**. The independent referee counts **119 parts, 338 pads, and 111 nets**. The task includes four mounting holes in that part count; the X discussion describes a 115-part board. [13][14][43]

### Author commentary and the vendor's separate race

Michael Walker's **December 10** X thread reports the same Cathode comparison in rounded form: approximately **12 minutes/$3.75** for the I/O board and **8 minutes/$2.39** for buck. It explicitly warns that the agents are not like-for-like and that the new boards were not simulated or built. It also identifies Cathode's I/O board as having the most track. [43]

The official, undated **two-hour PCB race** case study is a separate vendor experiment: an STM32F042 USB-C board with a 3.3 V regulator and LED, **34 x 25 mm**, **19 parts**, and two layers. Cathode claims component selection, schematic creation, routing, ERC/DRC, and manufacturing outputs in **15 minutes 47 seconds**. Its advertised **7.6x** compares that time against the video's **two-hour limit**, not a controlled measurement of an otherwise identical human workflow. The page says an accelerated agent mode may not be publicly available and the board had not been manufactured. [12]

Near Field Notes' December **3**, **5**, and **6** articles discuss how terminal-based agents see, route, and place boards. They are useful surrounding engineering commentary, but do **not** document Cathode's internal implementation. Likewise, Walker's earlier December 6 buck simulations concern other named model runs, not Cathode; their thermal or inductance results must not be transferred to Cathode's board. [20][21][29][5]

**Decision:** The public evidence supports a promising product-level completion result on two small boards, not a general routing-performance claim, statistical reliability result, or hardware qualification. The repository contains boards and reports but not the agents' scripts, complete sessions, or time-lapses needed to reconstruct the algorithms. [8]

## 3. Buck Case Study: Local Power Copper Is The Distinctive Artifact

The Cathode buck retains the supplied **45 x 33 mm**, four-layer outline, fixed J1/J2 positions, and all **25 parts on top**. Its report says the schematic, land patterns, nets, and pin assignments remain unchanged. The independent referee confirms the preserved circuit and geometry, with **75 pads, 15 nets**, no unrouted connections, and no courtyard overlaps. [17][15]

The significant decision is not merely to route power with wider tracks. Cathode's report places C1-C3 beside Q1/Q2, closes the input switching loop with wide top-side VIN/GND copper, and joins the FETs to L1 through a top-side SW pour **without a load-current via transition**. The serialized board corroborates deliberately named, local power zones. [17][39]

### The five actual zone objects

| Serialized zone name | Net | Layer membership | Concrete significance |
|---|---|---|---|
| `Output bus` | `/VOUT` | F.Cu | Local output copper; priority 3. [39] |
| `Compact SW bridge` | `/SW` | F.Cu | Local switch-node bridge; priority 4. [39] |
| `Input hot-loop feed` | `/VIN` | F.Cu | Local input feed; priority 3. [39] |
| `Ground return and heat spreading` | GND | F.Cu, In1.Cu, In2.Cu, B.Cu | One multilayer zone object over the board polygon. [39] |
| `Parallel output bus` | `/VOUT` | In2.Cu, B.Cu | One multilayer output object; priority 3. [39] |

Thus, **five zones does not mean five single-layer polygons or five filled islands**. The useful transferable primitive is a relationship among terminals, local polygons, layer sets, and stitching, rather than simply a smaller count of zone records.

The local power-zone records expose explicit `connect_pads yes` settings and clearances; the parallel output record uses **0.26 mm** while the listed top-side power zones use **0.24 mm**. These are observable board parameters, not evidence of the synthesis procedure that selected them. [39]

The output arrangement combines the F.Cu pour with parallel In2.Cu/B.Cu copper, fed by **five vias at L1**. The raw file contains the five `/VOUT` vias at that location with **0.6 mm diameter and 0.3 mm drill**. This is much more specific than a generic instruction to add thermal vias: it establishes a load-transfer location and a related multilayer copper family. [17][39]

### Gate returns, quiet sensing, and assembly cues

The report says HG and its **SW return** run side by side on top. LG crosses on an inner layer, with ground vias at both driver and low-side-FET ends. C7/C8 are near the driver, and the feedback VOUT tap is taken at C6 away from SW. These are distinct electrical roles that a net-only clearance router cannot infer safely from connectivity alone. [17]

The report also identifies voltage/polarity labels and pin-1 cues for U1/Q1/Q2. The raw board includes labels such as `18-30 V IN`, `5 V / 5 A OUT`, `+`, and `GND`. This supports a semantic assembly-label audit, not just silkscreen clearance checking. [17][39]

### What this board does not establish

The report explicitly says **loop inductance, SW ringing, copper voltage drop, and temperature rise at 5 A were not simulated or bench-measured**. Although the task describes physical performance criteria, that is a requirement, not proof the analysis happened. No specific Cathode buck electrical or thermal defect was independently established in the examined material. [17][19]

**Decision:** The buck is a strong source of concrete intent and geometry examples. It is not evidence that 29 vias is thermally sufficient, that the switching loop has a particular inductance, or that the board actually delivers 5 A acceptably. A clean-room implementation should make those obligations explicit and independently checkable.

## 4. Iox32 And The Public Architecture: Observable Behavior Versus Unknown Internals

The I/O case demonstrates a different strength. Cathode reports placing both expanders near their **100-ohm resistors**, arranging **32 LEDs in channel order**, routing most channels on the front, and using selected back-side runs to avoid loops around J1. It preserves J1-J4 and H1-H4 at their fixed locations. [18]

Both sides receive ground pours, with vias where otherwise isolated ground regions need a return. The raw file contains distinct F.Cu `Top ground fill` and B.Cu `Ground plane` objects. Unlike buck's local power-copper construction, this is principally a repeated-channel placement and routing problem with conventional two-sided ground fill. [18][32]

The counterpoint is its long routing result. Channel order can improve inspection and correspondence to a connector or user interface, but the published measurements do not prove it minimizes copper. The useful deterministic addition is therefore a **declared channel-order constraint**, with its routing cost exposed, rather than an unconditional preference for neat arrays. [18][13][8]

### End-to-end tool-surface findings

| Area | Concrete public evidence | What remains undisclosed or unproven |
|---|---|---|
| Component selection and stock | Vendor says it searches **18 million parts**, compares DigiKey/Mouser/JLCPCB/Arrow stock and prices, and selects in-stock parts to fit a specification. [7] | Stock refresh interval, package-equivalence rules, distributor substitutions, and availability guarantees. |
| Symbols, footprints, 3D | Vendor offers direct placement of symbols, footprints, and 3D models, and creation of missing CAD from a datasheet. [7] | The pin-table extraction, land-pattern verification, tolerances, model-origin/orientation checks, and independent validation procedure. |
| LCSC and pin mapping | The buck file contains LCSC properties; the benchmark preserves supplied nets and land patterns. [39][17] | Presence of a supplier identifier is not proof Cathode checked live LCSC stock or verified symbol-to-footprint pins against a manufacturer datasheet. |
| Schematic and electrical intent | Vendor says it reads each part's datasheet and builds supporting circuitry. Buck's delivered report discusses hot loops, gate returns, local capacitors, and a quiet feedback tap. [7][17] | No public typed constraint schema, extraction algorithm, confidence model, or proof that these relationships are represented internally rather than reasoned about by the agent. |
| Functional blocks and placement | Delivered artifacts demonstrate a compact buck power stage and ordered expander/resistor/LED channels. Benchmark checks include fixed placement and courtyard overlap. [17][18][23] | No documented block-group object, relative-alignment operator, array command, legalization API, or general keepout strategy. |
| Copper synthesis | Raw buck records demonstrate local named zones, priorities, connection settings, multilayer zone objects, and a via-fed output family. [39] | No published polygon-generation algorithm, objective function, current-field optimizer, or automatic stitching-site selection method. |
| Routing implementation | Both reports say Cathode's KiCad tools performed routing, vias, and zone work without an external layout/routing script. [17][18] | Whether those tools invoke PNS push-and-shove, a custom geometric/topological router, C++ primitives, Python, or another implementation. The reports do not identify this. |
| Fine pitch, high speed, swaps | Buck demonstrates specific return-aware layer transitions. [17] | No located Cathode-specific BGA escape benchmark, high-speed/differential-pair validation, pin-swap/gate-swap representation, or published return-via policy for arbitrary high-speed nets. |
| Visual and human review | Vendor provides a full schematic/PCB editor with manual edits followed by agent continuation. Both benchmark reports claim visual review. [7][17][18] | No documented rasterized-layer inspection pipeline, semantic design diff, anchored review annotations, issue disposition workflow, or rule-explanation API. |

The distinction matters: **an output demonstrates that a result can be produced, not the internal operator that produced it**. In particular, neither KiCad ancestry nor a successful board proves use of PNS.

The same caution applies to public Python examples in Near Field Notes. Those articles describe other terminal-agent workflows; importing their grid router, plotting scripts, or KiCad API limitations into a description of Cathode would conflate separate systems. [20][21][29]

**Decision:** Design your own small, explicit board-intent vocabulary. Cathode supplies useful behavioral examples, but no public tool specification reliable enough to clone as an API.

## 5. Verification And KiCad Interoperability: Preserve Meaning, Not Just Parsability

### What the delivered checks actually cover

The benchmark referee compares the finished board against `design.json`: parts, pad identifiers and geometry, drills/plating/copper-side properties, pin-to-net assignments, outline/layer count, fixed component poses, and finished placement conditions including courtyard overlap. Its canonical comparison is valuable, but it validates preservation of the supplied circuit, not whether the supplied circuit or footprint was correct against the datasheet. [23]

The published independent judge records **0 violations/0 unconnected** for both Cathode boards under the common rules. Cathode's reports additionally record stock KiCad **10.0.8** DRC with schematic parity at **0 violations, 0 unconnected items, and 0 parity issues** after conversion. Those parity outcomes are report statements; the separate `judge.txt` files provide the common-rule/referee outputs. [15][13][17][18]

The task's command is concrete:

```text
kicad-cli pcb drc --schematic-parity buck.kicad_pcb
```

KiCad documents `--schematic-parity` as testing parity between the PCB and schematic. It is not an electrical-performance simulation. [19][38]

The vendor race claims ERC and DRC, but neither it nor the benchmark reports disclose a complete custom silkscreen, thermal, current-loop, or library-verification implementation. Visual review is reported; its image generation and automated acceptance criteria are not documented. [12][17][18]

### The 10.99 to 10.0 conversion is a real workflow boundary

| Stage | Observed version or operation | Consequence |
|---|---|---|
| Tested desktop | Cathode **0.1.1185**, KiCad **10.99** base. [19] | This identifies the tested build, not every release. |
| Native saved PCB | `(version 20261031)`; task says stock KiCad **10.0.8** CLI/Python/judge cannot read it. [19] | Native save is not directly benchmark-compatible. |
| Conversion | Benchmark `tools/kicad-v10` invokes Cathode's own `kicad-cli pcb downgrade`; final `install` rewrites the deliverable. [19] | Do not assume this is a command present in stock KiCad 10.0.8. |
| Delivered board | `(version 20260206)` while retaining `generator_version "10.99"`. [39][32] | File-format version and generator version are different facts. |
| Schematic parity | Iox report says its schematic downgrade changed only that schematic's format version before stock checking. [18] | This specific success is not a general license to downgrade arbitrary schematics by editing a header. |

KiCad's generated developer documentation independently lists `20261031` as the current board-format constant on a page generated **December 18, 2026**. It corroborates the format identifier, not Cathode's internal architecture. [40]

The benchmark demonstrates a bundled KiCad CLI and a conversion helper. I did **not** locate a supported headless **Cathode agent** CLI or public agent API. Those are different claims.

**Decision:** Your existing referee and original-rules checks should remain as planned. The additional lesson is a feature-aware round-trip gate: preserve zone layer membership, pad connection behavior, geometry, and schematic relationships across serialization, not merely the ability to reopen a file.

## 6. Nine Incremental Capabilities For A Deterministic C++20 Engine

These are proposed additions, not claims about Cathode internals. Costs are relative engineering estimates assuming reuse of your existing geometry, placement, routing, DC/thermal, and review infrastructure. No numerical performance improvement is asserted before testing.

A common foundation is a local, versioned intent sidecar or KiCad-property schema populated by a human or an approved deterministic recognizer. It should name exact pads, physical taps, channel identities, copper families, and limits. Ambiguous schematic/datasheet interpretation should require approval, not a model call inside the loop.

All candidates must use canonical object ordering, stable tie-breaks, counted work budgets, and reproducible numerical reductions. Keep the existing zero-new-DRC gate. They do not require finer grids, a different queue, GPU search, speculative commits, or another negotiation schedule.

**Common licensing boundary:** implement behavior independently from the functional observations below. Cathode's proprietary code is not a source of reusable implementation. The benchmark repository's metadata reports no declared license; obtain permission before redistributing its files as fixtures, or reproduce the test geometry in an independently authored fixture. Cathode's offered GPL component source is a separate, license-governed reuse path, not a clean-room shortcut. [31][11]

### R1. Terminal-aware copper bridges and linked multilayer zone families

**Evidence and proposed addition.** Cathode's buck uses a local F.Cu SW bridge, a local F.Cu output bus, and a related In2.Cu/B.Cu output object fed by five vias near L1. Its raw file makes those objects and their relationships inspectable. [17][39]

Add a primitive that binds a polygon to **required pad terminals**, an allowed layer set, forbidden load-current transitions, a pad-connection policy, neck constraints, and related polygons/stitch sites. Your current pour solver then constructs or repairs geometry that satisfies that contract. This is not another automatic-pour feature: the new part is the cross-object electrical obligation, including whether an apparent geometric bridge actually fills and contacts the intended terminals.

- **Requirements:** terminal-to-filled-copper incidence; deterministic polygon candidate ordering; family-level layer and overlap constraints; actual via/barrel connectivity; reuse existing DC/thermal extraction to assess the result. Resolve individual via current sharing if your current solver does not already do so.
- **Expected benefit / board class:** fewer avoidable power transitions and fewer accidental necks on buck, PMIC, motor-driver, and high-current interface boards.
- **Cost:** **medium**, assuming the existing pour machinery can accept constraints.
- **Technical risk:** oversized SW copper, difficult competing priorities, and geometrically connected but poorly current-fed parallel layers. **Licensing risk:** low for an independent implementation; do not copy the benchmark file into distributed tests without permission.
- **Cheapest falsification:** author a fixed-placement buck fixture with a same-layer bridge and parallel output layers. Compare constrained and ordinary pours. Kill or narrow the feature if the existing pour representation already expresses these obligations, or if it cannot improve the intended current path without creating new DRC or clearance-neck failures.

### R2. Gate-drive and return-path contracts, distinct from differential pairs

**Evidence and proposed addition.** Cathode's HG travels beside **SW**, while LG uses an inner crossing with GND vias at both ends. This is a role-specific return relationship, not a conventional differential-pair declaration. [17]

Represent the gate source/sink and return source/sink separately, with a permitted separation envelope and paired layer-transition obligations. Reuse coupled-path search where helpful, but do not impose differential impedance or length matching merely because two conductors should remain adjacent. The high-side return's identity is especially important: treating it as generic ground would encode the wrong circuit intent.

- **Requirements:** pad-role annotations, paired endpoint topology, corridor separation checks, and transition witnesses at the driver and transistor ends.
- **Expected benefit / board class:** more predictable gate-loop geometry in synchronous converters, half bridges, and motor drivers.
- **Cost:** **medium**.
- **Technical risk:** incorrect source/Kelvin-source identification and overly rigid pairing around obstacles. **Licensing risk:** independent endpoint/geometry logic avoids Cathode code; use your own half-bridge fixture.
- **Cheapest falsification:** create two DRC-clean versions of one gate loop, one with a close return and one with a distant or incorrectly transitioned return. The checker must distinguish them without imposing irrelevant differential-pair constraints. Kill the route-generation part if auditing alone captures the useful benefit.

### R3. Physical Kelvin taps and role-aware decoupling hierarchy

**Evidence and proposed addition.** Cathode's buck report distinguishes the C1-C3 input-loop capacitors, local driver capacitors C7/C8, and a feedback tap at C6 away from SW. Those are more precise relationships than a net class or a generic capacitor-to-IC distance. [17]

Add a `SenseTap` relationship naming the actual physical tap pad or copper region, together with excluded shared load-current paths. Add capacitor roles that constrain the relevant pin-to-capacitor-to-return path rather than just component-centroid distance. Reuse the DC graph for shared-impedance reasoning; do not add another generic loaded-pin voltage-drop gate.

- **Requirements:** physical branch points in the copper graph; pad-to-pad path witnesses; role-specific local-loop constraints; optional SW exclusion region for approved quiet nets.
- **Expected benefit / board class:** catches same-net but physically poor feedback, current-sense, reference, and driver-supply connections in power and precision-analog boards.
- **Cost:** **medium**.
- **Technical risk:** a declared tap may be wrong, or multiple copper paths may make a simple tree interpretation invalid. **Licensing risk:** use approved pin-role data and independently authored constraints, not copied datasheet diagrams or proprietary libraries.
- **Cheapest falsification:** hold the netlist fixed and move a feedback connection from the output-capacitor pad to a load-current segment. Both versions should pass ordinary connectivity/DRC; only the latter should violate the tap contract. If your current physical graph cannot distinguish them, start with the audit before attempting placement optimization.

### R4. Ordered-channel placement macros with an explicit wirelength trade-off

**Evidence and proposed addition.** Cathode's I/O board places expanders near resistor groups and orders 32 LEDs by channel, yet produces the longest track total in the comparison. That combination supports exposing channel organization as intent, not silently treating it as an optimum. [18][8]

Create a repeated-channel macro with member roles, channel indices, allowed rotations, ordered anchors, and relative placement constraints. Let the analytical placer legalize the macro against courtyards and fixed connectors, then report the routing penalty of enforcing the order. Keep an unconstrained or softly constrained alternative available.

- **Requirements:** deterministic repeated-subgraph recognition or explicit user grouping; canonical channel identities; relative-offset/alignment constraints; legalizer support; route-cost comparison.
- **Expected benefit / board class:** LED arrays, I/O expanders, repeated sensor channels, resistor banks, and connector breakout boards where channel order aids assembly and diagnosis.
- **Cost:** **medium**.
- **Technical risk:** prettier placement can worsen crossings, length, or access to fixed connectors. **Licensing risk:** independently implement the grouping and layout rules; no Cathode tool syntax is available to reuse.
- **Cheapest falsification:** use a small repeated-channel fixture and compare free placement, hard ordering, and soft ordering under the same routing budget. Retain the feature only if its assembly/review benefit is real and its routing penalty is visible and acceptable; reject it as a default if it systematically worsens the board.

### R5. Local ground-island return obligations after actual fill

**Evidence and proposed addition.** The I/O report explicitly adds vias where isolated ground regions need a return. Buck also places return vias at specific gate-loop endpoints. These are local obligations, not simply a desire for one globally connected GND net. [18][17]

After fill, build a graph of actual copper components and their via/pad links. For a region serving a declared local return role, require an acceptable connection to the intended reference backbone and, where specified, a nearby layer-transfer return. A long GND connection elsewhere should not automatically discharge that obligation.

- **Requirements:** filled-island identities, reference-backbone annotations, local path/detour metrics, and deterministic candidate stitching sites. This is separate from the planned merged-antipad audit.
- **Expected benefit / board class:** fragmented two-layer ground fills, mixed-signal boards, and power stages with local gate or decoupling returns.
- **Cost:** **medium**.
- **Technical risk:** false positives when a return is deliberately isolated or when a chosen geometric metric poorly represents high-frequency behavior. **Licensing risk:** ordinary independent graph/geometry work; use self-authored fill fixtures.
- **Cheapest falsification:** remove or relocate a return stitch while retaining a distant DC connection to GND. The audit should identify the lost local return without declaring every narrow ground peninsula defective. If it only duplicates your existing connectivity/SI checks, do not add a second checker.

### R6. Commutation-loop geometry and calibrated inductance evidence

**Evidence and proposed addition.** Cathode's buck report explicitly leaves loop inductance and SW ringing unresolved. Its compact SW bridge is a plausible design decision, but the report gives no physical measurement proving the resulting loop quality. [17]

Introduce an explicit, phase-specific commutation-loop definition with ordered terminals and outgoing/return conductors. Begin with checkable geometry: same-layer continuity, loop extent, return displacement, and unintended transitions. Only then add a calibrated inductance estimate using actual copper and stackup. Your existing DC/thermal solver is reused for resistive/thermal questions, not presented as an inductance model.

- **Requirements:** operating-phase annotations, package/connection assumptions, filled-copper extraction, reproducible integration/linear algebra, and declared applicability bounds. Missing edge rates or package parasitics should produce an uncertainty statement, not a ringing sign-off.
- **Expected benefit / board class:** distinguishes DRC-clean switch-mode power layouts that ordinary wirelength or via metrics cannot meaningfully rank.
- **Cost:** **large** for credible inductance extraction; the geometric audit is a smaller first stage.
- **Technical risk:** false numerical precision, omitted package inductance, and frequency-dependent return redistribution. **Licensing risk:** choose equations and any numerical implementation under a documented compatible license; no Cathode internal solver is publicly available to copy.
- **Cheapest falsification:** compare a few independently authored loops with intentionally varied area, return spacing, and layer transitions against an analytic or trusted local numerical reference. Stop before integrating a placement objective if the model cannot rank these controlled cases reliably. Do not claim a 5 A or EMI qualification from geometry alone.

### R7. Feature-aware KiCad downgrade and round-trip proof

**Evidence and proposed addition.** Cathode's benchmark requires conversion from `20261031` to `20260206`, and the delivered files preserve multilayer zones while retaining a 10.99 generator string. The I/O schematic also needs separate treatment before parity checking. [19][39][18]

Add a capability manifest and a canonical semantic signature before and after format conversion. Cover zone layer sets, connection policy, priorities, pad transforms, holes, electrical connectivity, and schematic relationships. Explicitly reject unsupported or lossy transformations instead of merely lowering a version number.

- **Requirements:** version-feature tables, canonical board/schematic representation, geometry and connectivity comparison, and a machine-readable loss report. Extend the existing referee only where it lacks these serialization semantics.
- **Expected benefit / board class:** protects all imported/exported KiCad projects, especially files crossing development and stable formats.
- **Cost:** **medium**.
- **Technical risk:** a converter can preserve netlists while changing fill behavior or geometry. **Licensing risk:** independent parser/converter logic is the clean-room path; reusing Cathode/KiCad conversion code requires its actual license obligations.
- **Cheapest falsification:** round-trip a small fixture containing a multilayer zone, nondefault pad connection settings, and transformed pads. Refill and compare physical signatures and parity. If the test cannot detect a deliberately dropped layer or connection setting, it is not yet a useful gate.

### R8. Semantic polarity and pin-1 witnesses on silkscreen

**Evidence and proposed addition.** Cathode's buck adds voltage/polarity labels and pin-1 cues, and the serialized board exposes the corresponding text. A clearance-clean `+` can still identify the wrong terminal. [17][39]

Add semantic label anchors tied to approved connector pin roles and component orientation. Generate or audit the annotation's meaning as well as its clearance: which pad it identifies, whether mirroring changes the interpretation, and whether a human can distinguish the intended terminal. This is narrower than another generic silkscreen manufacturing audit.

- **Requirements:** trusted polarity/pin-role metadata, geometric label anchors, side/mirror transforms, and ambiguity checks.
- **Expected benefit / board class:** assembly and bring-up of power connectors, polarized parts, and manually assembled prototypes.
- **Cost:** **small**.
- **Technical risk:** an incorrect library role can generate a confidently wrong marker. **Licensing risk:** use approved metadata and your own glyph/layout logic; do not import proprietary symbol libraries.
- **Cheapest falsification:** flip a `+` or pin-1 marker on an otherwise DRC-clean fixture. The semantic audit must reject it while accepting a correctly mirrored underside annotation.

### R9. Constraint-linked review bundles, not another viewer

**Evidence and proposed addition.** Cathode's reports combine claimed visual review, successful geometric checks, and explicit unresolved physical questions. The public record does not expose a structured review object linking those claims to exact board geometry. [17][18]

Extend your planned plugin/browser with a deterministic evidence bundle: stable object IDs, net-isolated layer views, before/after geometry changes, constraint witnesses, tool/version provenance, and unresolved-assumption annotations. A reviewer should be able to select a gate-return or sense-tap obligation and see its exact pads, conductors, and analysis status. This is an audit artifact, not a claim that raster images certify electrical behavior.

- **Requirements:** canonical SVG/geometry export, issue-to-object links, stable ordering, and explicit states such as checked, violated, or not evaluated.
- **Expected benefit / board class:** faster handoff and review of all automated layouts, especially power and mixed-signal boards where DRC omits important intent.
- **Cost:** **small**, assuming reuse of the existing viewer and preview work.
- **Technical risk:** attractive images can hide missing analysis; the bundle must display uncertainty and stale-result invalidation. **Licensing risk:** generate your own artifacts and UI rather than copying Cathode assets.
- **Cheapest falsification:** seed a wrong physical feedback tap or missing local return into a DRC-clean fixture. Compare a plain DRC report with the constraint-linked bundle in a blinded review. Retain only views that help reviewers identify the actual seeded problem.

## 7. Synthesis: Separate Intent, Geometry, And Evidence

| Case or strategy | Mechanism visible in public evidence | Scope and evidence strength | Trade-off and time horizon |
|---|---|---|---|
| Cathode buck | Local power zones, related multilayer output copper, return-aware gate routing. [17][39] | One small four-layer board; independent geometry/rule pass, agent-described intent, no reported electrical/thermal validation. [15][17] | **7.7-minute** completion and low via count are attractive, but do not resolve 5 A heating or ringing. [8][17] |
| Cathode iox32 | Ordered channels, nearby resistors, front/back routing, ground-island stitching. [18] | One small two-layer board; independent connectivity/rule/length measurements. [13] | **11.7-minute** completion, but **954.4 mm** is the longest listed routing result. [8] |
| Cathode STM32 vendor race | Claimed end-to-end part selection, schematic, layout, checks, manufacturing output. [12] | Vendor demonstration, accelerated mode, unmanufactured board. [12] | **15:47** is compared with a two-hour challenge limit, not an identical controlled workflow. [12] |
| Your deterministic extension strategy | Explicit terminal, return, tap, channel, and serialization contracts; independent witnesses. | Proposed engineering work, not a measured Cathode result. | Less interpretive flexibility than an agent, but reproducible acceptance conditions and no cloud/model dependency. |

The non-obvious lesson is that Cathode's most transferable achievement is **choosing useful board structures**, not necessarily finding shorter paths. The buck benefits from treating some connections as copper regions and paired returns; iox32 shows that organized channels can coexist with a poor wirelength score. Those objectives should therefore be exposed separately rather than collapsed into one routing cost.

A second tension is between **low via count and physical adequacy**. The buck's 29 vias are a concrete result, but the same report leaves thermal and inductive behavior unresolved. Your engine already has much of the resistive/thermal foundation; its opportunity is to connect that analysis to explicit physical intent and show which obligations remain untested. [8][17]

Finally, artifact openness and implementation openness differ. Cathode supplies editable KiCad results and a GPL source offer for one component, but no located public specification of its agent tools or routing architecture. A clean-room roadmap should therefore use the board files to define falsifiable requirements, not infer undocumented algorithms or depend on its hosted service. [7][11][8]

**Bottom line:** keep your deterministic router and existing roadmap. Add a small, explicit electrical-intent layer above it, make local copper and return relationships first-class, and attach evidence to the resulting geometry. Nothing in the public Cathode evidence justifies reopening the rejected grid, queue, GPU, speculation, or compiler-optimization experiments.

## 8. Ranked Build Queue And Unresolved Public Evidence

The ranking below is my assessment of incremental value for your stated engine, not a Cathode benchmark score. Costs assume reuse of your current infrastructure.

| Rank | Incremental capability | Cost | Why it earns a place | First kill/confirm experiment |
|---:|---|---|---|---|
| **1** | Terminal-aware copper bridges and multilayer zone-family contracts | **medium** | Most concrete artifact-level distinction; captures SW/output structures beyond generic pours. [39] | Fixed buck fixture: verify required terminal contact, no forbidden load transition, and actual filled necks. |
| **2** | Gate-drive/return contracts | **medium** | Captures HG-SW and LG-GND endpoint semantics that ordinary differential-pair constraints do not. [17] | DRC-clean close-return versus displaced-return mutation. |
| **3** | Physical Kelvin taps and decoupling hierarchy | **medium** | Detects same-net physical mistakes invisible to circuit-preservation checks. [17] | Move feedback from capacitor pad to load-current copper without changing the netlist. |
| **4** | Ordered-channel placement macros | **medium** | Reproduces an observed organizational strength while exposing the wirelength penalty. [18][8] | Free versus hard/soft ordered placement on a repeated-channel fixture. |
| **5** | Filled-island local-return obligations | **medium** | Adds a local return requirement beyond global GND connectivity. [18] | Remove a local stitch while preserving a distant DC connection. |
| **6** | Commutation-loop geometry and calibrated inductance evidence | **large** | Addresses an explicitly open Cathode power-sign-off question. [17] | Controlled loop geometries must rank correctly against a trusted local reference. |
| **7** | Feature-aware downgrade/round-trip gate | **medium** | Protects zone and schematic semantics across the demonstrated format boundary. [19][18] | Deliberately drop a zone layer or connection setting during conversion; require detection. |
| **8** | Semantic polarity/pin-1 witnesses | **small** | Converts assembly cues from decorative text into checked meaning. [17] | Flip a label while keeping the board DRC-clean. |
| **9** | Constraint-linked review bundle | **small** | Makes checked versus unassessed intent visible without building another viewer. [17] | Blinded review of seeded same-net intent defects. |

Start with ranks 1-3 as one coherent intent-to-copper slice. Rank 6 is valuable but should begin as an honest geometric audit, not an uncalibrated numerical sign-off.

### What I searched for and did not find

- **Named founders, principal authors, funding provenance, and an exact launch date** attributable to cathode.ai. The company identity, November legal dates, November X join date, and December public posts are established; they do not fill those gaps.
- **Cathode-specific late-2025 or older technical material.** No such dated publication was established.
- **A public Cathode GitHub organization, engine repository, tool implementation, routing paper, detailed documentation, changelog, or release-note archive.** A GPL corresponding-source offer does exist; its archive contents were not audited.
- **A supported headless Cathode-agent CLI or public agent API.** The bundled KiCad CLI and benchmark conversion helper are established and are not the same thing.
- **PNS integration details, custom topological-router details, implementation-language boundaries, or a deterministic routing-kernel specification.** The delivered-board reports do not identify these.
- **A documented constraint language** for hot loops, Kelvin taps, gate returns, decoupling hierarchy, channel macros, pin swaps, gate swaps, or automatic functional-block extraction.
- **A reproducible datasheet-to-library verification process** covering pin tables, footprint-to-symbol mappings, land-pattern tolerances, 3D alignment, and supplier-stock freshness. Marketing claims and preserved supplier properties are not that process.
- **Cathode-specific BGA, DDR, RF, high-speed differential-pair, or broad fine-pitch escape evaluations**, or a repeated-seed statistical completion study.
- **Cathode hardware measurements or independent electrical/thermal qualification** for these boards, including buck loop inductance, ringing, temperature rise, and loaded voltage drop. No confirmed Cathode-specific electrical defect was found either.
- **Additional Cathode benchmark entries** in the inspected ProtoFlow benchmark library, Koppar autorouter benchmark, or Quilter's PCB-test roundup; none were located. Searches around PCBWorld/PCBBench likewise did not establish a Cathode result. These are search outcomes, not proof that no unindexed result exists. [30][28][27]
- **A Cathode-specific Hacker News engineering launch/write-up**, complete benchmark sessions, or a public raster-review/semantic-diff/annotation specification. The benchmark explicitly omits agents' scripts, session logs, and time-lapses. [8]
- **A token-price schedule, token counts for the runs, credit-to-token conversion, or fixed per-board tariff.** The published run-dollar estimates should not be presented as those missing measurements. [8][6]

## References

Dates below are publication/update dates where exposed. **Undated, observed 2026-12-20** means the source did not establish its publication date; it is not being assigned a 2026 publication date.

### Official Cathode product, legal, and distribution sources

- **Product page** - undated, observed **2026-12-20**. https://cathode.ai/ [7]
- **Pricing** - undated, observed **2026-12-20**. https://cathode.ai/pricing [6]
- **Downloads and source offer** - undated, observed **2026-12-20**. https://cathode.ai/download ; offered source archive: https://cathode.ai/api/desktop-source [11]
- **Terms of Use** - last updated **2026-11-18**. https://cathode.ai/terms [35]
- **Privacy Policy** - last updated **2026-11-18**. https://cathode.ai/privacy [36]
- **Two-hour PCB race case study** - undated, observed **2026-12-20**. https://cathode.ai/case-studies/two-hour-pcb-race [12]
- **Sales demo page** - undated, observed **2026-12-20**. https://cathode.ai/demo [33]
- **Resources and sitemap** - undated, observed **2026-12-20**. https://cathode.ai/resources/ ; https://cathode.ai/sitemap.xml [3][24]
- **Official X profile** - profile says joined **2026-11**; observed **2026-12-20**. https://x.com/cathodeai [41]
- **Official invitation quoting benchmark** - **2026-12-12**. https://x.com/cathodeai/status/2131677448584753546 [42]

### Independent benchmark and delivered artifacts

- **Benchmark README/results** - undated current file, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards [8]
- **Repository metadata** - created **2026-12-10**, last pushed **2026-12-18**, observed **2026-12-20**. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards [31]
- **Michael Walker's Cathode comparison thread** - **2026-12-10**. https://x.com/Michaelskywal/status/2131164282494873602 ; limitations post: https://x.com/Michaelskywal/status/2131164331156848699 [43]
- **Buck task/build/conversion instructions** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/cathode-pro_cathode/TASK.md [19]
- **Buck agent report** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/cathode-pro_cathode/REPORT.md [17]
- **Buck independent judge output** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/cathode-pro_cathode/judge.txt [15]
- **Buck raw PCB** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/raw/refs/heads/main/buck/boards/cathode-pro_cathode/buck.kicad_pcb [39]
- **Iox32 task** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/cathode-pro_cathode/TASK.md [14]
- **Iox32 agent report** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/cathode-pro_cathode/REPORT.md [18]
- **Iox32 independent judge/score output** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/cathode-pro_cathode/judge.txt [13]
- **Iox32 raw PCB** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/raw/refs/heads/main/iox32/boards/cathode-pro_cathode/iox32.kicad_pcb [32]
- **Independent referee source** - undated repository artifact, observed **2026-12-20**. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/start/judge/referee.py [23]

### Related commentary, upstream documentation, and comparison searches

- **Near Field Notes, How an AI agent sees a board** - **2026-12-03**. https://nearfieldnotes.com/notes/ai-sees-a-board/ [20]
- **Near Field Notes, How an AI agent routes a board** - **2026-12-05**. https://nearfieldnotes.com/notes/ai-routes-a-board/ [21]
- **Near Field Notes, How an AI agent places a board** - **2026-12-06**. https://nearfieldnotes.com/notes/ai-places-a-board/ [29]
- **Earlier four-model buck thread, not Cathode** - **2026-12-06**. https://x.com/Michaelskywal/status/2129638626548236782 [5]
- **Predictable Designs original human challenge** - publication date not established, observed **2026-12-20**. https://www.youtube.com/watch?v=t9357se5FH4 ; linked by Cathode's case study. [12]
- **KiCad licensing** - undated current page, observed **2026-12-20**; upstream legal background, not a Cathode launch source. https://www.kicad.org/about/licenses [16]
- **KiCad CLI documentation** - undated current documentation, observed **2026-12-20**. https://docs.kicad.org/master/en/cli/cli.html [38]
- **KiCad board-format developer reference** - generated **2026-12-18**. https://docs.kicad.org/doxygen/pcb__io__kicad__sexpr_8h.html [40]
- **Other inspected benchmark collections** - ProtoFlow and Koppar pages observed **2026-12-20**; Quilter roundup published **2026-10-27**. https://www.protoflow.ai/benchmarks ; https://github.com/Koppar-AI/autorouter-bench ; https://www.quilter.ai/blog/gpt-6-astra-pcb-test-results [30][28][27]

## References

1. *Near Field Notes: a field guide to circuit boards*. https://nearfieldnotes.com/
2. *ai-pcb-layout-boards/buck/boards at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/buck/boards
3. *Electronics calculators and guides · Cathode*. https://cathode.ai/resources/
4. *ai-pcb-layout-boards/iox32/start at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/iox32/start
5. *Michael W. on X: "The models are Claude Fable 5.2, Claude Opus 5.5, Gemini 4 Carbon and Gemini 4 Neon. Each got the same schematic, footprints and design rules, and worked with no person helping. These are the four boards." / X*. https://x.com/Michaelskywal/status/2129638626548236782
6. *Pricing: Cathode*. https://cathode.ai/pricing
7. *Cathode · Design your circuit board with AI*. https://cathode.ai/
8. *GitHub - mgwalkerjr95/ai-pcb-layout-boards: Finished boards from a test of AI agents doing PCB layout in KiCad: two test boards, 21 layouts, the starting kit and the judge. · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards
9. *ai-pcb-layout-boards/iox32/boards/cathode-pro_cathode at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/iox32/boards/cathode-pro_cathode
10. *ai-pcb-layout-boards/buck/boards/cathode-pro_cathode at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/main/buck/boards/cathode-pro_cathode
11. *Download: Cathode*. https://cathode.ai/download
12. *Design boards 7.6× faster · Cathode*. https://cathode.ai/case-studies/two-hour-pcb-race
13. *ai-pcb-layout-boards/iox32/boards/cathode-pro_cathode/judge.txt at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/cathode-pro_cathode/judge.txt
14. *ai-pcb-layout-boards/iox32/boards/cathode-pro_cathode/TASK.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/cathode-pro_cathode/TASK.md
15. *ai-pcb-layout-boards/buck/boards/cathode-pro_cathode/judge.txt at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/cathode-pro_cathode/judge.txt
16. *Licenses*. https://www.kicad.org/about/licenses
17. *ai-pcb-layout-boards/buck/boards/cathode-pro_cathode/REPORT.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/cathode-pro_cathode/REPORT.md
18. *ai-pcb-layout-boards/iox32/boards/cathode-pro_cathode/REPORT.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/cathode-pro_cathode/REPORT.md
19. *ai-pcb-layout-boards/buck/boards/cathode-pro_cathode/TASK.md at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/cathode-pro_cathode/TASK.md
20. *How does an AI agent see a KiCad board?*. https://nearfieldnotes.com/notes/ai-sees-a-board/
21. *How does an AI agent route a KiCad board?*. https://nearfieldnotes.com/notes/ai-routes-a-board/
22. *cathode.ai*. https://cathode.ai/robots.txt
23. *ai-pcb-layout-boards/buck/start/judge/referee.py at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/start/judge/referee.py
24. *cathode.ai*. https://cathode.ai/sitemap.xml
25. *ai-pcb-layout-boards/iox32/boards/cathode-pro_cathode/iox32.kicad_pcb at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/iox32/boards/cathode-pro_cathode/iox32.kicad_pcb
26. *ai-pcb-layout-boards/buck/boards/cathode-pro_cathode/buck.kicad_pcb at main · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/main/buck/boards/cathode-pro_cathode/buck.kicad_pcb
27. *GPT-6 Astra PCB Test Results: KiCad, EasyEDA | Quilter*. https://www.quilter.ai/blog/gpt-6-astra-pcb-test-results
28. *GitHub - Koppar-AI/autorouter-bench: Measuring Koppar PCB autorouter against other solutions - benchmark on real open-hardware boards, scored by KiCad · GitHub*. https://github.com/Koppar-AI/autorouter-bench
29. *How does an AI agent place the parts on a KiCad board?*. https://nearfieldnotes.com/notes/ai-places-a-board/
30. *AI PCB Design Benchmarks, Checked in KiCad | ProtoFlow*. https://www.protoflow.ai/benchmarks
31. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards
32. *Iox32.Kicad Pcb*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/raw/refs/heads/main/iox32/boards/cathode-pro_cathode/iox32.kicad_pcb
33. *Contact: Cathode*. https://cathode.ai/demo
34. *3 engineers battle to design a PCB in 2 hours - YouTube*. https://www.youtube.com/watch?v=t9357se5FH4
35. *Terms of Use: Cathode*. https://cathode.ai/terms
36. *Privacy Policy: Cathode*. https://cathode.ai/privacy
37. *Company | Cathode Labs*. https://cathodelabs.com/about
38. *Table of Contents*. https://docs.kicad.org/master/en/cli/cli.html
39. *Buck.Kicad Pcb*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/raw/refs/heads/main/buck/boards/cathode-pro_cathode/buck.kicad_pcb
40. *Macro Definition Documentation*. https://docs.kicad.org/doxygen/pcb__io__kicad__sexpr_8h.html
41. *Cathode Labs (@cathodeai) / X*. https://x.com/cathodeai
42. *Cathode Labs on X: "Test it out at https://t.co/u96wvU9n7L 🎉" / X*. https://x.com/cathodeai/status/2131677448584753546
43. *Michael W. on X: "Time and cost on that board, a 115-part I/O expander: Cathode: 12 min, $3.75 Backplane: 75 min, $17.16 Plain KiCad: 123 min, $13.26 Sprocket: 313 min, $14.09 Cathode runs its own model, and its cost is from its $99 a month plan. The other three ran Claude Opus 5.5." / X*. https://x.com/Michaelskywal/status/2131164282494873602
44. *After the OAI demo, like many others, I tried to use KiCAD through computer-use.... | Hacker News*. https://news.ycombinator.com/item?id=50117733
45. *I don't think people have realized it yet, but AI can do hardware too. That's wh... | Hacker News*. https://news.ycombinator.com/item?id=48800564
46. *AI-assisted PCB design for KiCad 10 | Hacker News*. https://news.ycombinator.com/item?id=50085553
47. *Equivalent Circuit Models for Three-Dimensional Multiconductor Systems for IEEE T-MTT - IBM Research*. https://research.ibm.com/publications/equivalent-circuit-models-for-three-dimensional-multiconductor-systems
