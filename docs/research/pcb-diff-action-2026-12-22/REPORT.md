# Reviewing Autorouter Copper Without Copying Diff Blind Spots

## Executive Summary

- **Copy The Review Contract**: PR 1 shows one changed board, before/after drawings, a detail crop, and **+38/-20 tracks**. Make every changed golden route reviewable, but do not treat this demonstration as evidence that reviewers find mistakes. [15]
- **Separate Identity From Shape**: Tracks use geometry-derived IDs; vias additionally use **0.001 mm** and **5 mm** matching thresholds. These are presentation heuristics, not electrical equivalence tests. Keep exact geometry, connectivity, and explanatory matching separate. [10][11]
- **Do Not Confuse Outlines With Copper**: The parser prefers a zone's `polygon` over `filled_polygon`; via IDs omit span and type. Add explicit per-layer copper and via-stack review before using such a report as an acceptance gate. [10]
- **Respect Version Boundaries**: KiCad 9/10 Git integration, development-branch Compare Files, and development CLI source are different evidence. Do not advertise a stable-version PCB diff command merely because it exists in development source. [1][2][17][4]
- **Treat Publication As Privileged**: The example workflow requests `contents: write` and `pull-requests: write`, while ordinary fork PR tokens cannot publish its assets/comments. Keep untrusted analysis independent of privileged publication. [21][14]
- **Preserve The Local Core**: The pure report builder, shared drawing frame, JSON artifacts, and tests are useful patterns. An autorouter need not adopt GitHub, a cloud service, or the persistent image branch. [9][7][14]
- **Reuse Lawfully, Not Superficially**: The standalone action is Apache-2.0, as is the parent repository's root license. Independent implementation is possible; copying code still entails license and notice obligations. More importantly, do not copy the lossy model as your definition of routing correctness. [19][26]

## 1. What The December 16 Demonstration Establishes

**Scope:** This report targets the requested v1.0.0 source at `c1ab68751e61e4f124a24d04578c5f2fe28aa157`, whose commit metadata is dated **16 December 2026**. Repository status was observed through **22 December 2026**; mutable documentation and parent `main` are not silently treated as that pinned source. [12][60]

**Source evidence** means behavior visible in the implementation or assertions in tests. **Author claim** means README/product documentation or the demonstration's description. **Inference** means a consequence of the model, not a reproduced failure. **Proposal** means a recommendation or experiment for the independent autorouter. I did not execute the action or reproduce its numerical output.

### PR 1: A useful artifact, not an independent validation

PR 1, "Demo: reroute the USB link connector," was opened on **16 December 2026**. Its description explicitly calls it a test of the action, not a change intended for merging. The base is the audited commit; the head is `6b5f72182760bcc1f8609d7110823d6a0d094620`. [16]

The bot comment at **09:27:29Z** reports `examples/usb-link.kicad_pcb`, one changed part, tracks **+38/-20**, vias **+2/-1/~1**, and **81.55 x 19.8 mm**. Its four image links point to an immutable assets commit, `115f0da77a5ef25e1cd27715a18d319fedbd2fe2`. This establishes that the publication format exists; the author's "rotated connector" description and the bot's counts are not independent evidence of electrical correctness or reviewer effectiveness. [16][15]

### Parent package and what "must not copy" means

The standalone commit identifies its engine as `packages/board-diff` from `fabPlane/fabdesk`. The parent package is named `@fabdesk/board-diff`, version **0.1.0**, with `private: true`; that package flag is not, by itself, a prohibition on reading or reimplementing its algorithms. Its package metadata does not declare a license, while the repository root supplies Apache-2.0. Parent history includes a **21 December 2026** merge, so parent `main` is not assumed byte-identical to the December 16 action. [12][33][26][39]

The parent source exhibits the same important family of choices: tolerant component comparison, greedy via matching, outline-derived zones, merge-base selection, and Git-backed image publication. That is a behavioral comparison, not a claim of file-for-file identity. [43][41][38]

**Decision:** Copy the idea of a reviewable revision pair. Do not copy branding or assume Apache-2.0 removes attribution, license, modification-notice, or applicable NOTICE obligations. The license also does not generally grant trademark rights. [26]

## 2. One Run: PR Event To Updated Comment

| Stage | Pinned implementation and consequence |
|---|---|
| Trigger and credentials | `.github/workflows/pcb-diff.yml` uses `pull_request` and manual dispatch, `actions/checkout@v5`, `persist-credentials: false`, the local action `./`, a **10-minute** job timeout, and cancel-in-progress concurrency per PR/ref. It requests contents and PR write permissions. No explicit fork guard is established by this workflow. [21] |
| Runtime | `action.yml` sets up Bun **1.4.0** through `oven-sh/setup-bun@v2`; on Linux it attempts to install `librsvg2-bin` if PNG conversion is needed. Inputs are passed as environment variables before running `src/action/main.ts`. [5] |
| Revision selection | `resolveRange()` chooses explicit head, PR head, push `after`, `GITHUB_SHA`, then `HEAD`. For a PR it tries the merge base, falling back to the PR base tip. Outside PRs it can use a nonzero push `before`; with no usable range it reports nothing to compare. Explicit revisions override defaults. [18] |
| Revision resolution | `resolveCommit()` rejects refs beginning with `-` or containing whitespace/NUL, verifies commits locally and attempts shallow fetching. A merge-base failure therefore does not prove there were no changes; the fallback can change the comparison's meaning. [18] |
| File selection | `changedBoards()` invokes `git diff --name-status -z --find-renames --no-ext-diff`, using comma/newline path globs and exclusions. It filters for `.kicad_pcb` and reads the selected revisions from Git rather than relying on whatever board is in the working tree. [18] |
| Parse | `assertKicadPcbText()` requires one complete top-level `kicad_pcb` document. `snapshotFromKicadPcb()` recognizes footprints, segments, arcs, vias, zones, nets, and selected Edge.Cuts graphics. This is a small parser, not KiCad's complete board model. [10] |
| Compare | `compareBoardPair()` normalizes each board to its outline corner, runs `diffBoards()`, adds native-identity rename matching, removes schematic-only reasons, and summarizes changes. [7] |
| Classify | `buildBoardReport()` handles added, removed, modified, and unreadable boards. A caught parse failure becomes "Could not read this board" with `hasDesignChange: true`, rather than a clean no-change result. A size-only change can become "Outline changed." [9] |
| Draw | `boardPairDrawings()` uses one frame for old/new boards. `boardDrawingSvg()` draws pads as well as copper; do not confuse it with the simpler component-box rendering in `src/svg.ts`. Removed/added copper is emphasized on the corresponding side; renamed parts use a changed role. [7][13] |
| Crop | `boardChangeRegion()` bounds positioned changes. `detailBox()` pads by the larger of **2 mm** or **20%** of the region's largest side, enforces an **8 mm** minimum side and limits aspect ratio. It omits detail crops exceeding **30%** of the shared frame area. [7][9] |
| Rasterize | `writeImages()` writes SVG; PNG conversion uses `rsvg-convert --width 1200 --keep-aspect-ratio`. Missing conversion support falls back to SVG. **1200 is a width setting, not a total-pixel or height limit.** [18] |
| Store | `publishImages()` writes to the configurable assets branch, default `pcb-diff-assets`, beneath `pr-<number>` or `commit-<12-character-head>`. It replaces that folder's current tree entries, reuses an identical tree, and retries rejected pushes up to **4** times. [5][18] |
| Publish/update | `renderMarkdown()` builds the report. `upsertComment()` searches up to **20 pages of 100 comments** for `COMMENT_MARKER`, then patches a match or creates a comment when allowed. The shown lookup does not establish an author check. [9][18] |

The benefit is a coherent, persistent review surface rather than a series of disconnected screenshots. The risk is that a coherent presentation can conceal a deliberately incomplete comparison model.

**Other limits:** Reports show at most **30 part rows** and images for **8 boards** by default. `renderWithinLimit()` progressively reduces detail and ultimately truncates at **60,000 characters**, below GitHub's **65,536-character** comment limit. Git subprocess output permits **512 MiB**; that is not an input-size or memory-safety guarantee. Artifacts are configured for **14 days** of retention. [9][18][5]

**Decision:** Always link the full machine-readable result and local drawings. A shortened comment must say what it omitted, not silently become the acceptance record.

## 3. The Diff Model: What It Sees And What It Can Misreport

### Geometry-derived tracks versus reference-derived parts

`diffBoards()` initially indexes components by reference, nets by name, and tracks by ID. Component changes include movement, rotation, layer, value, footprint, and selected pad dimensions. Defaults are **0.05 mm** movement and **0.5 degrees** rotation; angles are compared modulo a turn. `compareBoardPair()` recognizes a reference rename only when removed/added parts share native identity, with schematic path taking precedence over footprint UUID in its tests. [11][7][31]

Tracks instead use canonical forward/reverse point sequences plus **layer, net and width**, formatted through `roundMm()`. Thus changing the net is visible as remove/add, but retaining a KiCad track UUID does not establish continuity of the track in this model. `flattenArc()` uses **16 segments** by default; it is an approximation, not an exact arc-equivalence predicate. [10]

Consider one straight segment replaced by two collinear segments with identical width, layer and net. **Inference from the IDs:** the physical copper can be unchanged while the report counts one removed and two added tracks. Conversely, endpoint reversal is intentionally normalized. This makes the tool useful for locating edits, but unsuitable for treating raw add/remove counts as routing quality or semantic churn. [10][11]

| Change or hazard | Source evidence and likely result |
|---|---|
| Via position, size, drill, net | Exact ID matches first; remaining vias are greedily paired at approximately the same position, then by same net within **5 mm**. Movement/resize comparisons use **0.001 mm**. Nearby remove/add operations can consequently be described as a moved via. This is inferred ambiguity, not a reproduced bug. [11] |
| Via span or type | `parseVia()` retains position, diameter, drill and net, but not layer span or through/blind/buried type. A type/span-only edit can be invisible. [10] |
| Zone refill | `parseZone()` prefers the outline `polygon`; `filled_polygon` is only a fallback. A refill-only change can be missed when the outline exists. Multiple physical fill islands and actual clearances are not represented by the preferred outline. [10] |
| Zone identity | IDs contain net, sorted layers and outline points; unmatched zones fall back to a net/layer slot and are called reshaped. Native zone identity is not the principal matching model. Similar-zone pairing is therefore explanatory, not proof of continuity. [10][11] |
| Duplicate references | Reference-keyed Maps collapse duplicate component keys. Report counts and net-node identity can therefore be misleading on an invalid board containing duplicate references. [11] |
| Pad movement inside a footprint | Pad comparison preserves multiplicity, but tests pin/shape/width/height/drill, with **0.001 mm** dimensional tolerance. Local pad x/y/angle are parsed yet are not among those comparison fields. An otherwise unchanged footprint can therefore hide a pad-position-only edit. [11][10] |
| Stackup, rules and net classes | These are absent from the retained comparison fields. Changes confined to project/rule files also fall outside a `.kicad_pcb`-only selection. This report is not a design-rule or stackup diff. [10][18] |
| Solder mask, keepouts and locks | The shown track/via/zone/part snapshots do not retain the relevant mask, keepout-rule or lock semantics. A keepout's polygon must not be interpreted as proof that its restrictions, or poured copper, are unchanged. [10] |
| Silkscreen and per-layer copper | The README explicitly excludes silkscreen and says copper layers are drawn together. Layer changes may affect object IDs, but the merged drawing is not a layer-isolated inspection of shorts, overlaps or return paths. [14][10] |
| Outline edits | Physical size comes from the Edge.Cuts bounding box. The report's explicit outline-only path is dimension-based; an outline reshaped inside an unchanged bounding box is not established as detected. Origin normalization can also suppress whole-board translation intentionally. [7][9] |
| Connectivity | Net comparison tests named membership of node keys, not whether the routed copper actually joins those nodes. A clean net-membership summary is not proof of completion, absence of shorts, or acceptable return-current geometry. [11] |

The tests provide useful regression examples: equivalent rotations, shared-identity renames, unrelated remove/add parts, repeated pads, arcs and outline ordering, bad input, escaped Markdown, crop suppression, and text-only edits. They do not establish coverage of every omission above or adversarial robustness. [28][31][22]

**Decision:** For an exact-integer autorouter, retain exact shapes and layer semantics as ground truth. Use tolerances, identity matching and arc tessellation only in an explicitly secondary explanation/display layer.

## 4. Alternatives: Similar Pictures, Different Guarantees

The maintenance dates below are observed GitHub `pushed_at` dates, **not** claims that the latest push was a release, that the tool is bug-free, or that every KiCad version works. "Not established" means a specific evidence gap, not abandonment.

### KiCad 9, 10 and development are not interchangeable

| Version | Method and available workflow | License and maintenance evidence | False/missed-difference boundary |
|---|---|---|---|
| KiCad 9 | Project Manager supports local/remote Git, commit, push/pull and branch switching. The board manual documents **Compare Footprint With Library**, which is not two-board revision comparison. [1][45] | Maintained versioned documentation; exact software-license terms were not separately established in the retrieved comparison excerpts. | A Git status indicator is not a design diff; library-footprint comparison does not review routed board changes. Native two-board compare was not established from the v9 pages read. |
| KiCad 10 | Versioned Project Manager documentation likewise establishes Git integration. The board comparison section examined is again footprint-versus-library. [2][40] | Versioned documentation exists; a release-specific comparison license/implementation audit remains a gap. | Do not infer development features from the `10.0` URL alone, or equate footprint comparison with revision review. A stable `kicad-cli pcb diff` command was not established from the v10 CLI manual read. |
| Development / 10.99 | Project Manager documents **Show Diff** opening Compare Files for boards/schematics. Development `PCB_DIFFER` source uses UUID lookup, named-field fallback, and item-specific descriptors. CLI source describes comparing two boards with **JSON, text, PNG or SVG** output. [17][46][4] | Development source, not a promise about installed stable packages; exact license and feature-introduction commit were not resolved here. | Native object comparison is broader than pixels but still filters metadata and skips auto-generated items in added/removed processing. The development CLI manual separately documents Gerber/Excellon diff with tolerance and optional alignment; do not conflate that with native-board diff. [46][44] |

The key contrast is **Git transport, native object comparison, and manufacturing-output comparison**. An autorouter should record which one produced each artifact rather than call them all "KiCad diff."

### Open-source tools explicitly requested

| Tool | Comparison method | License | Maintenance observed | Known limitation or unverified boundary |
|---|---|---|---|---|
| **KiRI** (`leoheck/kiri`) | Rendered schematic/layout SVG comparison; no native-object matching established. [27] | MIT. [27] | Not archived; pushed **2026-06-22**. [68] | Its README describes GUI-automated KiCad 6 schematic export as not recommended. Renderer/version variation is a potential source of noise, not a measured false-positive rate here. [27] |
| **KiDiff / kidiff** (`INTI-CMNB/KiDiff`) | Plot to PDF, rasterize, compare images, assemble a PDF. [34] | GPL-2.0. [34] | Not archived; pushed **2026-09-21**. [67] | High resolution may exhaust resources. Schematic page-add/remove support has converter/Git-plugin restrictions; statistics use color tolerance. Those page restrictions concern schematics, not PCB identity. [34] |
| **KiBot diff output** | Rendered/pixel comparison with DPI, color/fuzz and difference thresholds. [48] | AGPL-3.0 for KiBot. [66] | Not archived; pushed **2026-12-22**. [66] | Large images; cache invalidation after DPI/zone-setting changes; missing files may become empty inputs unless configured otherwise; forced checkout can lose modifications. [48] |
| **kicad-diff** (`Gasman2014/KiCad-Diff`) | Export board layers to SVG, compare rendered pairs in a synchronized gallery. [24] | MIT. [24] | Not archived; pushed **2026-12-01**. [64] | No object-equivalence or documented false/missed-difference catalog was established. It must not be confused with KiDiff or the separately named `sksat/kicadiff`. |
| **plotkicadsch / plotgitsch** | Structured schematic-SVG export; **not a PCB revision comparator**. [36] | Not resolved: `LICENSE.md` and `COPYING` are present, but their grants were not read. [36] | Not archived; pushed **2026-07-28**. [65] | Author explicitly says output need not match KiCad one-to-one. Its v5 schematic scope is the main relevance boundary here. [36] |
| **InteractiveHtmlBom** | BOM/board cross-probing and optional net highlighting; an actual two-revision diff function was **not established**. [50] | MIT. [50] | Not archived; pushed **2026-12-20**. [61] | Two separately opened BOMs are not automated change detection. No supported missed-difference catalog for a revision-diff function was established. |

Rendered comparison answers "did this plotted view change?" It cannot, by itself, expose a net assignment or rule change that leaves the plotted view identical. Object comparison answers a different question; neither replaces connectivity checking.

### Hosted products: useful review patterns, not required dependencies

| Product | Documented method | License/access | Maintenance evidence | Limits and relevance |
|---|---|---|---|---|
| **CADLAB.io** | Visual PCB/schematic and metadata diff; pixel-versus-object internals are undisclosed in the sources read. [49] | Service terms; no reusable open-source engine license established. | Product documentation and a release note describing KiCad 7/Altium 23 support and diff UI fixes; latest release date not established. [55] | No primary-source false/missed-difference catalog established. Borrow review interaction ideas, not an undocumented correctness model. |
| **AllSpice** | Design diff with filtering of positional shifts and non-functional parameter attributes; exact matching engine undisclosed. [51] | Service terms; engine license not established. | Product update dated **2025-03-12**. [51] | **50 MB** file limit; some graphics cannot be filtered; multipage documents must load fully. Filtering is a reviewer choice, not proof that suppressed changes are harmless. [51] |
| **Altium 365 compare** | Graphical layer-by-layer Gerber comparison; PCB graphical/parametric object differences grouped by components/nets. [58] | Product/access-level dependent, not an established open-source license. [58] | Documentation updated **2025-03-17**. [58] | PCB "secondary differences" are off by default, including non-net free objects and routed-length-only changes. Schematic exclusion of purely graphical changes is a separate limitation. [58] |

Altium's secondary-difference switch is an important caution for autorouter review: a length-only edit may be secondary to a generic design comparison yet central to routing evaluation. Make filtering visible and reversible.

### New 2026 tools and additional approaches

| Tool | Method | License | Maintenance/date evidence | Known boundary |
|---|---|---|---|---|
| **etchy** | Author describes visual/geometric comparison of fabrication outputs, in absolute coordinates without auto-alignment; mismatched boards produce an error. [52] | Site says MIT OR Apache-2.0; GitHub metadata detects Apache-2.0. Check actual dual-license files before reuse. [52][63] | v0.3.0 dated **2026-11-23**; pushed **2026-12-06**. [52][63] | Fab-output scope is not native net/rule identity. Zone/segmentation algorithm details were not established here. |
| **kdif** | `git archive`, fixed-coordinate `kicad-cli` SVG export, browser alpha-channel comparison and additive blending. [53] | MIT. [53] | Created **2026-07-11**; pushed **2026-07-26**. [59] | `--check-zones` can refill zones before export, changing what is compared. UUID matching is not its documented method. [53] |
| **KiVi** | Author documents semantic board, net and design-rule diffs. Exact matching algorithm not established here. [54] | GPL-3.0-or-later in its license wording. [54] | Created **2026-10-19**; pushed **2026-12-05**. [62] | Refilled zones are deliberately "not a change." Its separate schematic net tracing has bus/global-label limitations. [54] |
| **pcbjs diff** | uid/rev identity first, nearest matching for remaining same-identity objects, geometry fallback to **1 micrometer**; schematic pixels separately. [56] | Not established. | Documentation accessible; release date/maintenance status not established. | Pours compare outline/priority, **never fill**; both revisions compile with the current compiler, hiding compiler changes; route renumbering can look like moves/adds/removals. [56] |
| **PCBAtlas Board Diff** | Documented separate import, layer pairing, geometric matching and risk analysis; no pixel/bounding-box/text fallback for exact geometric diff. [57] | Not established. | Handbook version **v2026.12.16.1**. [57] | Same-format inputs only; whole-board translation/rotation remain changes. Exact zone/UUID handling was not established. [57] |

**Decision:** Prototype against a native-object comparator and an independent rendered/fabrication view. Their disagreements are useful evidence, not a reason to force them into one notion of equality.

## 5. What Is Actually Known About Review Effectiveness

### The strongest action-specific evidence is regression testing

The PR 1 case shows a practical review packet: revision identifiers, a small summary, unchanged geometry in gray, before/after views, and a localized detail pair. The unit tests verify that such artifacts are generated for selected moves and copper edits, that text-only edits do not generate design changes, and that a crop is omitted for board-spanning changes. This is **functional evidence**, not a study of engineers' detection rates. [15][22]

The rename tests are especially instructive. A changed reference with shared native identity is a rename; without shared identity it stays remove/add. That protects a reviewer from an unjustified story about continuity. Conversely, the 5 mm via heuristic makes exactly that kind of story for vias. The inconsistency suggests an autorouter should label confidence in its explanatory matches rather than presenting all matches as facts. [31][11]

### Practitioner and vendor evidence must retain its label

KiBot's documented cache, missing-file and high-DPI hazards are maintainer evidence about operational failure modes. plotkicadsch's stated rendering limitations likewise show why a plausible picture is not necessarily a faithful native-board view. Neither provides a controlled comparison of reviewer success with alternative interfaces. [48][36]

AllSpice's filtering and Altium's default suppression of secondary differences document actual product decisions about reducing review noise. They do not demonstrate that the filtered changes are safe for an autorouter benchmark. KiVi's decision to ignore zone refills and pcbjs's outline-only pours expose the same tension: reducing churn can remove evidence about physical copper. [51][58][54][56]

**Evidence gap:** I did not establish a controlled study measuring PCB-layout reviewers' error detection, nor independently verified success/failure results for engineers reviewing this action's output. Relevant practitioner/maintainer discussions were located during discovery, but their detailed outcomes were not verified; no numerical claims from them are used here. There is consequently no basis here for saying that this interface makes reviews faster or safer by a particular amount.

**Proposal:** Evaluate review aids with seeded bad changes, not preference surveys alone. Useful candidates are per-net connection changes, unrouted connections, new shorts/DRC failures, via spans, length/via-count deltas, per-layer added/removed copper, and synchronized local context. A small blinded crossover test can compare detection rate, false alarms and review time with and without each aid. These are proposed measurements, not reported study findings.

**Decision:** Treat attractive summaries as hypotheses about usability. The acceptance evidence should still include exact semantic/geometry changes and electrical checks.

## 6. Security: Untrusted Board Analysis Is Not Trusted Publication

### The fork-PR boundary is an architectural choice

The README correctly treats ordinary fork tokens as read-only and warns against switching to `pull_request_target` merely to enable comments. The example workflow itself requests write permissions and executes a local action from the checkout. Its PR workflow is therefore not a template for running arbitrary fork-controlled code with privileged credentials. [14][21]

GitHub Security Lab's "Preventing pwn requests" guidance applies to the dangerous combination of privileged PR handling and execution of untrusted changes. The appropriate independent-project architecture is an unprivileged, disposable analysis job followed, if desired, by a separately trusted publisher that validates bounded data artifacts. The publisher must not execute scripts or accept arbitrary HTML/SVG merely because they came from a successful workflow. [29]

### Concrete sinks and limits in the pinned action

| Surface | What source establishes | Recommendation / remaining risk |
|---|---|---|
| Markdown and HTML | `code()` replaces backticks, pipes and whitespace, truncates, and wraps values in inline code. Tests check board-text escaping. Image HTML is generated from report URLs. [9][22] | Preserve context-specific escaping; do not call the entire report safe because one helper exists. Test refs, values, filenames and errors containing markup separately. |
| SVG | `src/svg.ts` XML-escapes ampersands, angle brackets and double quotes for text/attributes. [13] | Validate every renderer and sink independently, including `boardDrawingSvg()`. This is not a demonstrated SVG exploit, nor a complete sanitizer audit. Prefer bounded raster previews for privileged publication. |
| Shell/process execution | Git is called with an argument array, not interpolated board text; revision inputs reject option-like/whitespace/NUL forms. `action.yml` passes inputs via environment variables. [18][5] | Do not invent a shell-injection finding from arbitrary board text. Preserve the no-shell boundary and test filenames/options and any future commands. |
| Malformed or huge boards | One-document validation exists; subprocess output allows **512 MiB**, and shown subprocess options contain no timeout. The workflow timeout is **10 minutes**. [10][18][21] | Add input-byte, object/point, nesting, memory, CPU, image-height/area and output-byte budgets. A large `maxBuffer` is not protection against hostile input. |
| Comment selection | Lookup is by marker; no author check is established. [18] | Check bot/app identity and intended PR. Marker spoofing or an attempted update of an unintended comment is a test case, not a demonstrated exploit here. |
| Dependencies/actions | Setup Bun `@v2`, checkout `@v5` and artifact upload `@v6` are mutable major refs. Bun and direct development dependencies are exact versions; CI uses a frozen lockfile. [5][19][23] | Pin third-party actions to reviewed full SHAs, preserve lockfiles, and pin the actual renderer/toolchain. Do not inaccurately describe all packages as floating. |
| Asset branch | Each publication stores image blobs in Git history, even when a later tree replaces a PR folder. [18] | Infer continuing history growth; do not confuse 14-day artifact expiry with Git-object expiry. Use bounded local artifacts by default, or an explicit retention/rewriting policy. [5] |

### A published supply-chain incident, not a finding against this repository

CISA's **18 March 2025** alert covers the compromise of `tj-actions/changed-files` (**CVE-2025-30066**) and `reviewdog/action-setup@v1` (**CVE-2025-30154**). It is relevant evidence that a benign action's third-party execution chain is a real attack surface; it is not evidence that `fabPlane/pcb-diff-action` was compromised. [37]

**Decision:** Keep the review engine local and credential-free. Make GitHub publication a small, optional adapter with less authority than the analysis job's input can influence.

## 7. A Prioritized, Falsifiable Autorouter Review Roadmap

All rows below are **proposals for an independent implementation**, not features proved to exist in the audited action. Exact integer geometry is the ground truth; display simplification must never decide whether a golden output changed.

| Priority and idea | Source of the idea | Failure it should expose | Small test that can disprove its value | Reason to reject or defer |
|---|---|---|---|---|
| **P0: Content-addressed golden manifest and explicit approval** | Action's explicit revision pair and machine-readable artifacts. [18][14] | Silent replacement of goldens, wrong input/revision/toolchain comparison. | Swap one input or tool version while retaining a golden filename; require a visibly different manifest and review decision. Repeat across machines. | Reject mutable CI state or machine-specific serialization as the authority. |
| **P0: Fail closed on unreadable or unsupported inputs** | Unreadable-board report is marked as a change. [9] | Parser failure or new KiCad syntax reported as no change. | Introduce a truncated board and an unsupported geometry/property; require an explicit error/unsupported result, not green equality. | Reject a partial parser that cannot enumerate unsupported semantics. |
| **P0: Exact copper equivalence, separate from edit identity** | Track geometry IDs and outline-first zones reveal the gap. [10] | Split/merged segments create false churn; changed filled copper is hidden. | Compare one segment with two collinear segments, then introduce a tiny real copper notch. Require equivalence only for the former. | Defer generalized polygon Boolean operations if unvalidated; never replace them with a permissive epsilon. |
| **P0: Connectivity/DRC delta with pinned rules** | Named-net membership is not routed connectivity; PCB-only selection misses rule files. [11][18] | A visually small gap, wrong-net join, changed clearance or missing layer transition. | Seed an open, short and invalid via span without moving components; require distinct failures. | Reject a headline "DRC clean" when checks/settings are unrecorded or stale. |
| **P0: Deterministic rerun and metamorphic tests** | Endpoint reversal and origin normalization show useful invariances. [10][7][31] | Output depends on iteration order, floating behavior or environment. | Repeat on two machines; reorder inputs and reverse segment endpoints; demand byte-stable canonical output and stable semantic results. | Reject normalization that erases real layer, origin-sensitive or rule changes. |
| **P1: Shared-frame, per-layer before/after and copper XOR views** | PR 1 and `boardPairDrawings()` provide the review pattern; merged layers provide the warning. [15][7][14] | Wrong-layer route, obscured intersection, local detour. | Seed a layer-only edit and a tiny short; compare reviewers using merged versus isolated layers. | Reject if the view improves aesthetics but not error detection; keep drill/span information alongside it. |
| **P1: Changed-region navigation with complete context** | `detailBox()` suppresses excessive crops. [9] | A small critical edit lost in a whole-board image. | Seed distant changes and a long return-path disruption; verify navigation reaches every change without hiding surrounding geometry. | Reject one giant crop or one arbitrary crop when several regions are needed. |
| **P1: Per-net and per-board benchmark history** | Action reports copper counts, while Altium can suppress length-only changes. [15][58] | Average score improves while one board/net becomes much worse. | Construct a deliberately mixed regression: better total length but an extra via or failed route on one net. Require visible regression. | Reject a single weighted score that can compensate for shorts, opens or rule violations. |
| **P1: Immutable review packet, local first** | Sticky comment, bounded summary, full JSON/artifact split. [18][14] | Reviewer approves a summary that no longer corresponds to the golden artifact. | Change an artifact after approval; require a different content identity and renewed approval. | Reject permanent Git image history if it dominates repository size; cloud comments must stay optional. |
| **P2: Confidence-labelled object stories** | Native-identity rename tests contrast with greedy via matching. [31][11] | Two nearby remove/add vias are misreported as one moved object. | Swap indistinguishable nearby vias and vary input order; uncertain cases must remain ambiguous, not gain false certainty. | Reject if the story adds no review value beyond exact added/removed geometry. |

The first deliverable should be a **review packet tied to an exact comparison**, not a dashboard. Record input and output identities, router revision, configuration, rules, toolchain, declared determinism settings, and the explicit reviewer decision. Keep benchmark history descriptive: completion and violations first, then per-board/per-net length, vias by span/type, layer usage and other project-specific objectives.

### Turn PR 1's presentation into a falsifiable review experiment

Use a small golden-board collection containing the same kinds of edits illustrated by PR 1: connector rotation, track replacement and via changes. Add deliberately bad counterparts: a wrong via span, net reassignment with unchanged appearance, a missing zone-fill island, and a rule-only edit. The source demonstrates the presentation pattern, but the deliberately seeded failures are a proposed test suite, not observations about that PR. [16][15]

Have reviewers inspect exact artifacts with and without the summary/crop packet, without telling them which change is bad. If the packet does not improve detection or creates confident false approvals, simplify or reject it. The gate remains: **output changes require review**, including changes that improve an aggregate benchmark score.

## Synthesis

Three different mechanisms should remain visible rather than collapse into a single "no difference" label:

| Mechanism | Best question | Main trade-off | Role for the autorouter |
|---|---|---|---|
| **Identity/property comparison**: action parts, development KiCad, documented semantic tools | Which intended objects and properties changed? | Stable IDs aid explanations, but matching policies and omitted properties can hide important edits. [7][46][54] | Human-readable explanation and rule/configuration review. |
| **Exact geometry/topology**: proposed independent core; fabrication-oriented comparators offer adjacent examples | Is physical copper/connectivity equivalent on each layer? | Requires careful canonicalization and complete semantics; does not explain design intent by itself. | Golden acceptance evidence and electrical invariants. |
| **Rendered views**: KiRI, KiDiff, KiBot, kdif and the action's drawings | Can a reviewer locate and understand the changed region? | Readable and familiar, but scale, filtering, layer merging and rendering can conceal or invent visual change. [27][34][48][53][14] | Local navigable evidence, never the sole equality oracle. |

The non-obvious tension is that **less noisy** can mean **less complete**. Ignoring zone refills, normalizing board origin, pairing nearby vias and hiding length-only changes each removes some review burden, but each also changes the question being answered. For an autorouter, those policies must be named and testable, not silently inherited. [54][7][11][58]

The recommended division is therefore: deterministic golden artifacts for provenance; exact integer semantic/geometry checks for correctness; and synchronized drawings plus concise, confidence-labelled explanations for humans. Keep publication optional and separate from computation. **Learn from the action's review workflow; do not adopt its reduced snapshot as the definition of a correct board.**

## References And Source Links

All dates below are source dates or the audit cutoff, **22 December 2026**.

1. **Pinned standalone commit, 16 December 2026:** https://github.com/fabPlane/pcb-diff-action/commit/c1ab68751e61e4f124a24d04578c5f2fe28aa157 . Actual files read at that revision: `src/diff.ts`, `src/kicad-pcb.ts`, `src/board-pair.ts`, `src/svg.ts`, `src/action/main.ts`, `src/action/report.ts`, `README.md`, `action.yml`, `package.json`, `LICENSE`, all three test files, and both workflows. Raw source links use `https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/` followed by the stated path. [11][10][7][13][18][9][8]
2. **PR 1 and bot comment, 16 December 2026:** https://github.com/fabPlane/pcb-diff-action/pull/1 ; https://github.com/fabPlane/pcb-diff-action/pull/1#issuecomment-7765693575 . Head commit: https://github.com/fabPlane/pcb-diff-action/commit/6b5f72182760bcc1f8609d7110823d6a0d094620 . GitHub API PR/comment endpoints supplied the metadata and comment body. [16][15]
3. **Parent package:** https://github.com/fabPlane/fabdesk/tree/main/packages/board-diff ; parent history merge dated 21 December 2026: https://github.com/fabPlane/fabdesk/commit/398424464af754891c4e76b672f6ce8b466e1a44 . Parent README, package metadata, root LICENSE, and `src/diff.ts`, `src/kicad-pcb.ts`, `src/action/main.ts`, `src/action/report.ts` were read. Parent `board-pair.ts`, `svg.ts` and tests were not separately audited. [32][33][26][43][41][38][42][39]
4. **KiCad primary documentation/source:** https://docs.kicad.org/9.0/en/kicad/kicad.html ; https://docs.kicad.org/10.0/en/kicad/kicad.html ; https://docs.kicad.org/master/en/kicad/kicad.html ; corresponding versioned `pcbnew/pcbnew.html` and `cli/cli.html` manuals; https://docs.kicad.org/doxygen/pcb__differ_8cpp_source.html ; https://docs.kicad.org/doxygen/command__pcb__diff_8cpp_source.html . Exact feature-introduction commits, stable-command availability and the KiCad software license remain unresolved in this audit. [1][2][17][4][45][44][46]
5. **Requested OSS primary sources:** https://github.com/leoheck/kiri ; https://github.com/INTI-CMNB/KiDiff ; https://github.com/INTI-CMNB/KiBot ; https://kibot.readthedocs.io/en/latest/configuration/outputs/DiffOptions.html ; https://github.com/Gasman2014/KiCad-Diff ; https://github.com/jnavila/plotkicadsch ; https://github.com/openscopeproject/InteractiveHtmlBom . Maintenance observations use each repository's GitHub API metadata. [27][34][48][24][36][50][61][68][67][66][64][65]
6. **Hosted-product primary sources:** https://cadlab.io/features ; https://cadlab.io/blog/new-release-improved-altium-23-and-kicad-7-support-diff-and-annotation-fixes ; https://allspice.io/product-updates/diff-filtering-and-improved-performance (12 March 2025); https://www.altium365.com/documentation/design-data-comparison (updated 17 March 2025). Internal algorithms and licenses were not inferred where undisclosed. [49][55][51][58]
7. **Additional tools:** https://cimos.github.io/etchy ; https://github.com/0x12net/kdif ; https://github.com/XyleMora/KiVi ; https://pcbjs.dev/docs/diff ; https://www.astroformsoftware.com/docs/guides/board-diff . [52][53][54][56][57]
8. **Security guidance and incident:** GitHub Security Lab, "Keeping your GitHub Actions and workflows secure Part 1: Preventing pwn requests," 3 August 2021, https://securitylab.github.com/research/github-actions-preventing-pwn-requests/ ; GitHub, https://docs.github.com/en/actions/reference/security/securely-using-pull_request_target ; CISA alert, 18 March 2025, https://www.cisa.gov/news-events/alerts/2025/03/18/supply-chain-compromise-third-party-github-action-cve-2025-30066 . [29] [37]

**Access and completeness:** The requested standalone source, tests, workflows, PR metadata/comment and the parent files identified above were accessible through raw GitHub/API endpoints. The gaps are depth-of-audit gaps, not claimed 403 failures: some exact licenses, native release boundaries, comparator internals, parent-file equivalence, published issue outcomes and controlled reviewer studies were not established. No unsupported independent benchmark or reviewer-success numbers are presented.

## References

1. *Table of Contents*. https://docs.kicad.org/9.0/en/kicad/kicad.html
2. *Table of Contents*. https://docs.kicad.org/10.0/en/kicad/kicad.html
3. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/LICENSE
4. *Command Pcb Diff 8Cpp Source*. https://docs.kicad.org/doxygen/command__pcb__diff_8cpp_source.html
5. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/action.yml
6. *Board Diff*. https://api.github.com/repos/fabPlane/fabdesk/contents/packages/board-diff
7. *Board Pair*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/src/board-pair.ts
8. *Pcb Diff Action*. https://api.github.com/repos/fabPlane/pcb-diff-action/git/trees/c1ab68751e61e4f124a24d04578c5f2fe28aa157?recursive=1
9. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/src/action/report.ts
10. *Kicad Pcb*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/src/kicad-pcb.ts
11. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/src/diff.ts
12. *Pcb Diff Action*. https://api.github.com/repos/fabPlane/pcb-diff-action/commits/c1ab68751e61e4f124a24d04578c5f2fe28aa157
13. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/src/svg.ts
14. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/README.md
15. *Pcb Diff Action*. https://api.github.com/repos/fabPlane/pcb-diff-action/issues/1/comments
16. *Pcb Diff Action*. https://api.github.com/repos/fabPlane/pcb-diff-action/pulls/1
17. *Table of Contents*. https://docs.kicad.org/master/en/kicad/kicad.html
18. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/src/action/main.ts
19. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/package.json
20. *GitHub - INTI-CMNB/KiBot: KiCad automation utility · GitHub*. https://github.com/INTI-CMNB/KiBot
21. *Pcb Diff*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/.github/workflows/pcb-diff.yml
22. *Action Report.Test*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/test/action-report.test.ts
23. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/.github/workflows/ci.yml
24. *GitHub - Gasman2014/KiCad-Diff: Scripts for performing image diffs between pcbnew layout revisions · GitHub*. https://github.com/Gasman2014/KiCad-Diff
25. *api.github.com*. https://api.github.com/repos/fabPlane/fabdesk
26. *raw.githubusercontent.com*. https://raw.githubusercontent.com/fabPlane/fabdesk/main/LICENSE
27. *GitHub - leoheck/kiri: Kiri is a visual tool designed for reviewing schematics and layouts of KiCad projects that are version-controlled with Git. · GitHub*. https://github.com/leoheck/kiri
28. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/test/diff.test.ts
29. *Keeping your GitHub Actions and workflows secure Part 1: Preventing pwn requests | GitHub Security Lab*. https://securitylab.github.com/research/github-actions-preventing-pwn-requests/
30. *Securely using pull_request_target*. https://docs.github.com/en/actions/reference/security/securely-using-pull_request_target
31. *Board Pair.Test*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/test/board-pair.test.ts
32. *Board Diff*. https://raw.githubusercontent.com/fabPlane/fabdesk/main/packages/board-diff/README.md
33. *Board Diff*. https://raw.githubusercontent.com/fabPlane/fabdesk/main/packages/board-diff/package.json
34. *GitHub - INTI-CMNB/KiDiff: Tool to generate a PDF file showing the changes between two KiCad PCB/SCH files. Also a git plug-in. · GitHub*. https://github.com/INTI-CMNB/KiDiff
35. *api.github.com*. https://api.github.com/repos/fabPlane/fabdesk/commits?path=packages/board-diff&per_page=5
36. *GitHub - jnavila/plotkicadsch: This project aims at being able to export Kicad v5 Sch files to structured picture files · GitHub*. https://github.com/jnavila/plotkicadsch
37. *Supply Chain Compromise of Third-Party tj-actions/changed-files (CVE-2025-30066) and reviewdog/action-setup@v1 (CVE-2025-30154) | CISA*. https://www.cisa.gov/news-events/alerts/2025/03/18/supply-chain-compromise-third-party-github-action-cve-2025-30066
38. *Board Diff*. https://raw.githubusercontent.com/fabPlane/fabdesk/main/packages/board-diff/src/action/main.ts
39. *api.github.com*. https://api.github.com/repos/fabPlane/fabdesk/commits?path=packages/board-diff&per_page=1
40. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
41. *Kicad Pcb*. https://raw.githubusercontent.com/fabPlane/fabdesk/main/packages/board-diff/src/kicad-pcb.ts
42. *Board Diff*. https://raw.githubusercontent.com/fabPlane/fabdesk/main/packages/board-diff/src/action/report.ts
43. *Board Diff*. https://raw.githubusercontent.com/fabPlane/fabdesk/main/packages/board-diff/src/diff.ts
44. *Table of Contents*. https://docs.kicad.org/master/en/cli/cli.html
45. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
46. *Pcb Differ 8Cpp Source*. https://docs.kicad.org/doxygen/pcb__differ_8cpp_source.html
47. *PCB Editor | master | English | Documentation | KiCad*. https://docs.kicad.org/master/en/pcbnew/pcbnew.html
48. *DiffOptions parameters *. https://kibot.readthedocs.io/en/latest/configuration/outputs/DiffOptions.html
49. *CADLAB | Features*. https://cadlab.io/features
50. *GitHub - openscopeproject/InteractiveHtmlBom: Interactive HTML BOM generation plugin for KiCad, EasyEDA, Eagle, Fusion360 and Allegro PCB designer · GitHub*. https://github.com/openscopeproject/InteractiveHtmlBom
51. *Diff Filtering, Expanded ECAD Support and Faster Performance | AllSpice*. https://allspice.io/product-updates/diff-filtering-and-improved-performance
52. *etchy — PCB visual & geometric diff*. https://cimos.github.io/etchy
53. *GitHub - 0x12net/kdif: interactive HTML diff of a KiCad board and schematic · GitHub*. https://github.com/0x12net/kdif
54. *GitHub - XyleMora/KiVi: KiVi: view, compare and review KiCad projects · GitHub*. https://github.com/XyleMora/KiVi
55. *New release: Improved Altium 23 and KiCad 7 support, Diff and Annotation fixes. | CADLAB.io*. https://cadlab.io/blog/new-release-improved-altium-23-and-kicad-7-support-diff-and-annotation-fixes
56. *Diff | pcbjs*. https://pcbjs.dev/docs/diff
57. *Compare board revisions / Board Diff - PCBAtlas User Handbook*. https://www.astroformsoftware.com/docs/guides/board-diff
58. *Design Data Comparisons | Altium 365 Technical Documentation*. https://www.altium365.com/documentation/design-data-comparison
59. *api.github.com*. https://api.github.com/repos/0x12net/kdif
60. *Pcb Diff Action*. https://api.github.com/repos/fabPlane/pcb-diff-action
61. *api.github.com*. https://api.github.com/repos/openscopeproject/InteractiveHtmlBom
62. *api.github.com*. https://api.github.com/repos/XyleMora/KiVi
63. *api.github.com*. https://api.github.com/repos/Cimos/etchy
64. *Kicad Diff*. https://api.github.com/repos/Gasman2014/KiCad-Diff
65. *api.github.com*. https://api.github.com/repos/jnavila/plotkicadsch
66. *Inti Cmnb*. https://api.github.com/repos/INTI-CMNB/KiBot
67. *Inti Cmnb*. https://api.github.com/repos/INTI-CMNB/KiDiff
68. *api.github.com*. https://api.github.com/repos/leoheck/kiri
