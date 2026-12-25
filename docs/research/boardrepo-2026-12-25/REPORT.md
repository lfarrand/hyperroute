# BoardRepo Technical Research and Local Engineering Opportunities

*Assessment date: 25 December 2026.* Unless a publication or review date is given, the linked source was checked as of that date. Statements about BoardRepo functionality, security and pricing are **vendor documentation or claims**, not independent measurements. Public pages are not a substitute for an authenticated, end-to-end product test. Recommendations are the assessment’s proposals, not claims that BoardRepo implements them.

## Executive Summary

- **Company and maturity**: Flintt, Inc. operates BoardRepo; cofounders identify themselves as Kai Yang and Aleksandrs Tihenko. BoardRepo announced participation in **YC Winter 2027** on 20 December 2026. An independent YC roster confirmation and the original product-launch date were not established. [1] [2] [3]
- **Commercial boundary**: The hosted workspace is proprietary; the separately published assistant connector has an **MIT license**. Team pricing is **$39 per seat/month or $390/year**, with a free individual tier and custom Enterprise. Do not treat the connector as source code for the whole service. [6] [7] [1]
- **Useful, but not local-first**: BoardRepo combines hosted project history, browser inspection and collaboration. Its standalone Gerber viewer is a documented browser-local exception; it does not establish that the workspace, processing pipeline or AI service works offline. [24] [13]
- **Formats have unequal coverage**: KiCad 6 and later receive the fullest documented processing; Altium is converted for viewing, while other files can be retained without equivalent views or checks. Individual processing stages can be unavailable. [12] [33]
- **Branches are a real documentation conflict**: The FAQ and About describe linear saved versions and no general Git-style branch/CAD merge, while the 23 December plugin and current KiCad instructions document isolated **Changes** and branch-oriented work. Treat this as an evolving, surface-specific workflow, not proof of a general semantic CAD merge. [12] [14] [15] [17]
- **Checks are scoped, not sign-off**: BoardRepo documents KiCad DRC/ERC and selected fabrication profiles, but says board–schematic parity is not checked; its ordinary board-rule run does not refill zones. A pass cannot establish fabrication readiness by itself. [20]
- **Integrations expose controlled snapshots**: Authenticated remote MCP and a separately registered integration API support design reads and whole-project push/pull; documented writes use user consent and concurrency safeguards. They do not establish a native, deterministic geometry-editing or routing API. [24] [25] [16] [23]
- **Best local opportunity**: Extend the existing toolkit with **stable review-anchor migration, explicit processing coverage, and a deterministic change-impact graph**, rather than rebuilding its existing viewer, checks, diffs or release hashes. These are proposals to test, not unique claims about BoardRepo. [16] [19] [20]

## Company, access, and public ecosystem

**BoardRepo is positioned as a workspace around existing PCB design tools, not as a replacement schematic editor.** Its terms identify Flintt, Inc., a Delaware corporation, as operator; Flintt’s description describes BoardRepo as its first step toward a place for hardware work. Kai Yang’s founder profile and cofounder announcement identify Yang and Aleksandrs Tihenko; the company’s 20 December 2026 announcement claims the Winter 2027 Y Combinator batch. That is a company/founder claim; an official YC roster entry was not independently established. [1] [36] [2] [3]

The initial product or company launch date is **undisclosed in the evidence**. BoardRepo’s 29 September 2026 version-control announcement is a dated feature announcement, not proof of the original launch. Its public plugin repository is another dated public footprint, not proof of the product’s first release. The company’s news index also dates its MCP, review and revision-link write-ups to September 2026; these are company-controlled accounts, not independent usage studies. [4] [5] [37]

Pricing, checked 25 December, lists Free at **$0**, Team at **$39 per billed seat per month** or **$390 per seat per year**, and Enterprise by arrangement, including a private or self-hosted option. The page distinguishes paid editing/admin seats from free view members; check the actual agreement for current role and deployment terms. Enterprise availability does not establish that an individual can run the full product offline or that its server is open source. [6]

The assistant plugin’s license is MIT. The service terms reserve rights in the service; the backend and the full parser/viewer stack were not located as public source. The plugin is a connector to a hosted server, not evidence of a local implementation. No official npm or PyPI package was established in the targeted search. [7] [1] [38]

The security page, last reviewed **9 November 2026**, describes the vendor’s security controls; these are claims, not an independently verified certification or penetration test. The privacy policy, updated **18 December 2026**, describes processors, AI-related handling, project/account deletion and backups retained for roughly **five weeks**. The terms say users retain rights in their content while granting service licenses and describe public sharing and cloning. Review provider access, AI permissions, deletion and contractual retention before uploading controlled designs; keep an independent copy. [8] [9] [1]

The public directory groups projects by categories, chip family, maker and tags; an ESP32 family page presents a **1,037**-board snapshot. The directory’s **1,000+** wording, homepage’s **9k+** claim and other historical counts are not comparable verified inventory counts; they change and may count different scopes. The Glider page identifies an upstream mirror and presents board metadata, illustrating visible provenance rather than proving a universal attribution rule. Component-family indexing does not itself prove the exact part or license: inspect the source BOM, upstream repository and applicable license. Automatic parsing, classification and index-refresh algorithms are not disclosed. [10] [34] [33] [11]

## Viewers, parsers, and public project data

**The supported user experience is broader than the disclosed implementation.** BoardRepo’s FAQ describes schematic, PCB, 3D, BOM and, where processing succeeds, Gerber/drill outputs; it identifies KiCad 6+ as the fullest-supported route and Altium conversion for viewing. Other or older design formats may be stored, versioned and downloaded without guaranteeing every rendered view or check. Check a specific project’s processing status, not merely its upload success. The browser-viewing guide and comparison guide describe inspection of available views, visual comparison and navigation between related design information. [12] [33] [39] [19]

The separate Gerber viewer help says it opens supported Gerber layers and Excellon drill data in the browser, without signing in or uploading the design; it also documents ZIP and file limits. This local handling applies to that tool, not automatically to uploaded workspace designs. It does not natively open KiCad, Altium or ODB++ projects, and the documentation limits nested ZIP handling. Verify the published limits before using it with a large or sensitive archive. [13]

The sources do **not** identify BoardRepo’s main 3D rendering engine, graphics framework, model importers, parsing libraries, internal intermediate representation, or how schematic/PCB data are indexed. A browser rendering or a project’s 3D view is not evidence of WebGL, a particular open-source dependency, exact model fidelity, or a particular file-to-object mapping. The publicly visible project pages and component-family page support user-facing fields and facets, not an inference about internal architecture. [11] [34]

| Product or project | Documented focus | Practical distinction for a local toolkit |
|---|---|---|
| BoardRepo | Hosted project context, version views and review | Integrated workspace; full offline operation is not established. [14] |
| KiCad | Local open-source schematic and PCB suite, including Gerber viewer | Authoritative local editing and inspection, not by itself proof of BoardRepo-style hosted collaboration. [40] |
| KiCanvas | Interactive browser-based KiCad schematic and board viewer | Useful comparison for embedded inspection; do not infer BoardRepo uses its implementation. [30] |
| pcb-diff-action | GitHub pull-request board summaries and before/after drawings | Existing prior art for part/net/copper summaries and visual diffs; its documented execution is a GitHub Action, not automatically an offline workflow. [31] [31] |
| CADLAB | Git-based visual version-control comparison | BoardRepo’s comparison is vendor-authored; verify current CADLAB features and commercial terms independently before procurement. [32] |

This comparison concerns documented positioning, not a benchmark. The existing toolkit already includes a local 3D viewer, text/SVG differences and deterministic HTML/JSON review; neither a generic viewer nor a generic diff is a novel recommendation here.

## Version control and design review

**A saved revision is not the same thing as a Git commit or an automatic electrical merge.** The version-control guide describes a linear history of published project versions with associated files and available views. The revision-link announcement, published 22 September and updated 19 December 2026, distinguishes a stable board address from links to an exact numbered version. The handbook describes naming a Main push as a fabrication release; the cited version remains in history. A release label pins a snapshot, but is not evidence that the board is electrically or manufacturing-safe. [41] [28] [29]

The current sources need to be read together. The FAQ and About page contrast BoardRepo’s saved versions with Git branches and do not claim a general CAD merge. Yet the plugin changelog for **1.3.0, 23 December 2026**, its Change reference, and current KiCad push/pull instructions describe isolated Changes or branch-oriented review, with a person reviewing and merging into Main. The reasonable interpretation is a newer or differently scoped change workflow alongside older linear-history messaging—not proof that arbitrary KiCad objects can be three-way merged. Exact entitlement, rollout and UI behavior remain untested. [12] [14] [15] [16] [17]

The comparison guide describes selecting two versions and inspecting schematic/layout changes. The Change reference describes comparisons, review comments and human review/merge; preserve the exact revision pair and treat an unavailable or not-run analysis separately from a clean comparison. It does not establish that arbitrary comments automatically follow an object through renames, deletion, sheet moves or subsequent versions. [19] [16]

Git integration has **two different directions with different semantics**. The About page describes importing public repositories or private ones through the GitHub App and updating from the default branch when enabled; the FAQ says a BoardRepo save does not commit back into the source GitHub repository. Separately, GitHub Backup describes a private backup repository updated from published BoardRepo versions. A backup mirror is not a bidirectional merge or a commit back to the imported source. Public cloning and related rights depend on the terms and the upstream design’s own license. [14] [12] [18] [1]

## Checks, BOM, and manufacturing release

**BoardRepo’s documented checks supply evidence, not complete engineering approval.** Its checks guide says the normal run uses the design’s KiCad Board Setup DRC plus schematic ERC. It expressly excludes board-to-schematic parity and says the board’s own-rules lane does not refill zones. A fabrication-profile lane has different processing behavior; the guide lists profiles for JLCPCB, PCBWay and OSH Park with specified layer/stackup assumptions. A passing result is meaningful only for the source version, selected profile, enabled rules and processing actually run. [20]

The first-party checks and review reference describes KiCad CLI-backed checking and distinguishes checks from a design-review detector. That is an integration-documentation claim, not an independent measurement of the deployed worker. The guide’s explicit parity exclusion controls over broader third-party descriptions. Missing, failed and not-run stages should not be conflated with a pass; ignored design rules remain a material qualification. [21] [20]

The reading reference describes extracted BOM information and warns against substituting a schematic inference for actual PCB data. Its saving reference documents BOM-sheet edits for fields such as manufacturer, MPN, supplier identifiers, links, alternates, notes and custom cells, while core design-derived fields are not simply replaced through the sheet. Tool availability and permissions depend on the connection. The current BOM read is **not evidence of live supplier price or stock**. [22] [23]

The terms discuss third-party parts pricing/availability and manufacturing requests, and make clear that a request is not a binding quote or purchase. Supported processing can generate fabrication outputs, but the exact complete contents, fidelity and retention of every manufacturing package were not established. Download and inspect the actual package, source version, drill, layer mapping and fab requirements; do not substitute a release label for this validation. [1] [33] [29]

## Agent integration and change safeguards

**There are two related but distinct interfaces.** The developer documentation describes an authenticated, stateless JSON-RPC 2.0 MCP endpoint at **`https://boardrepo.com/mcp`**, using Streamable HTTP. Reading is the default permission; saving requires separately granted user consent. Public board pages also have a machine-readable Markdown surface. The integration guide instead describes an HTTP integration pilot requiring a BoardRepo-registered client ID and user authorization for a design tool to pull original files and push complete versions. Do not assume the MCP OAuth experience and partner-registration requirements are interchangeable. [24] [25] [26]

The published OpenAPI description includes OAuth authorization/token/revocation; account and project access; version manifests and file downloads; upload preparation, version commit and operation recovery; change-review workflow and comments; and design-read operations for schematic, PCB, checks, design queries, board search and version listing. The source describes API operations, not a guarantee that every operation is enabled for every client or tenant. Its documented inventory should not be confused with a third-party MCP registry snapshot. [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35] [35]

The plugin changelog reports a default tool set of **42**, but also says the available list varies with connection and permissions. Current guidance includes review, Change and BOM workflows, while older external registries can lag or include tools that are not listed for a particular connection. Use live `tools/list` for a specific authorized session; do not present a static registry as a complete current inventory. [15]

The saving and Change references describe explicit permission, complete uploaded snapshots, version/head checks, operation recovery and idempotency. The Change remains isolated until human review and merge. The skill instructions describe user-directed saving. These are useful safeguards, but neither a proposed change nor an assistant’s narrative is independent evidence of correctness. Signed upload URLs and version fences protect a transaction; they do not prove electrical safety. [23] [16] [27]

Promotional examples of AI helping with hardware must not be inflated into a documented deterministic CAD-editing, autorouting, copper-pour or silkscreen-edit primitive. The evidence establishes reading, checks/review, permitted BOM-sheet operations and saving/pushing complete project files. An assistant may use other tools to edit a local project, but the BoardRepo documentation alone does not establish how those edits are made or validated. [27] [22] [23]

## Synthesis

**Recommendation:** borrow workflow ideas, not the hosted dependency. The relevant comparison has three dimensions: **control** favors local deterministic execution over a remote service; **collaboration** favors BoardRepo’s integrated project and change context; and **assurance** favors explicit evidence and coverage over a release badge or unqualified check pass. BoardRepo’s processing details and current branch behavior remain partly opaque, so validate any purchasing decision against real projects and current contracts. [9] [16] [20]

The ranked proposals below deliberately avoid capabilities already present in the stated C++20/Python KiCad toolkit: placement/routing, clearance and audits, text/SVG diffs, deterministic JSON/HTML review and human approval, rule diffs, fabrication release/hash/connectivity/BOM/PNP checks, the KiCad IPC/out-of-process adapter, and local 3D viewing. All proposals run locally; none requires cloud services, vendor lock-in or a nondeterministic model inside placement, routing, pouring or verification loops. Costs are relative implementation estimates, not measured quotes.

| Rank and proposal | What to build; failure addressed | Cost, risk and cheapest falsification |
|---|---|---|
| **1. Stable semantic review anchors** | Store local review comments against versioned KiCad UUID/path plus object type, reference, sheet and a deterministic geometric/context fingerprint. On a new revision, match exact identifiers first, then conservative deterministic candidates; mark ambiguous or deleted targets **orphaned**, never silently relocate. Unlike ordinary review HTML, this preserves the relationship between a finding and a changing object. BoardRepo’s Change reference motivates the review context, not a claim it lacks anchor migration. [16] | **Medium**. Risk: UUID reuse, copied sheets and false matches; source-license risk is low if independently implemented from KiCad formats. **Test:** annotate ten objects, rename/move/delete/copy them, and require zero silent wrong reattachments. |
| **2. Processing-coverage manifest** | Add a machine-readable matrix for every revision: required source files, view/check/artifact, producer and version, inputs, status **pass/fail/not-run/unavailable/stale**, and explicit loss or warnings. Gate promotion on a policy over this matrix. This is coverage and freshness accounting, distinct from the existing hashes or a generic human-approval report. BoardRepo’s checks guide shows why pass and not-run must differ. [20] | **Small–medium**. Risk: a manifest can falsely imply coverage if its producer self-reports incorrectly; use explicit unknowns and pinned tool versions. **Test:** remove a schematic or make a producer fail and confirm the gate fails closed, with an intelligible reason. |
| **3. Deterministic cross-domain impact graph** | Link a changed object or net to related schematic symbols/pins, PCB footprints/pads/tracks, BOM rows, existing findings and output layers, preserving edge provenance. Present reachable affected items, not an assertion of root cause or a new DRC. This adds traceability to existing textual and SVG diffs; BoardRepo’s comparison guide illustrates the review problem. [19] | **Medium–large**. Risk: net renames, hierarchy and missing linkage create false confidence; label unresolved edges. **Test:** change one component and one net in a small fixture, compare reported impact with a hand-labeled graph, and measure missed links. |
| **4. Local provenance and license ledger** | Index imported reference boards with original URL, retrieved snapshot, declared license, author, local file identity and explicit derived-from edges. Separate unknown license from permissive license; require a human to resolve conflicts before reuse. Inspired by BoardRepo’s public catalog, Glider mirror and content terms, not a claim that all listed designs are freely reusable. [10] [11] [1] | **Small–medium**. Risk: licensing is file-specific and metadata can be wrong; this is not legal advice. **Test:** ingest three boards with clear, missing and conflicting license files and verify the last two remain unresolved. |
| **5. Format capability and loss contract** | Define a local per-import manifest stating source format/version, parser used, fields and views actually supported, conversion warnings and unsupported items. Render that contract beside the existing viewer and coverage matrix. It prevents a stored or converted file from being mistaken for a fully understood design; compare BoardRepo’s format qualifications. [12] | **Small** for an initial KiCad-only matrix; larger for each additional importer. Risk: stale declarations; derive status from actual parser outcomes and keep unknown as unknown. **Test:** feed one supported, one future-version and one deliberately truncated file; the latter two must not claim full coverage. |
| **6. Review-context drift detector** | Bind existing local approval records to the exact compared revisions, relevant object anchors, ruleset and displayed coverage. When any dependency changes, mark the old decision **stale** and show why; preserve the historical decision without treating it as current. This augments, rather than duplicates, existing human approval and release hashes. BoardRepo’s exact-revision links and Change workflow motivate the distinction. [28] [16] | **Small–medium**. Risk: over-invalidation creates review fatigue; start with conservative policies and explain dependencies. **Test:** change a viewed object, unrelated documentation and a ruleset separately, then check that only policy-relevant approvals become stale. |
| **7. Reproducible fabrication-profile capsules** | Package versioned, locally supplied fab limits, units, applicability and provenance in a deterministic profile capsule, and bind evaluation coverage to the existing rule-diff/release machinery. Report unsupported constraints rather than silently dropping them. This is distribution and traceability of profiles, not another DRC engine. BoardRepo’s named profile lanes provide the prompt. [20] | **Medium**. Risk: fab capabilities change and published tables may be copyrighted or contract-specific; obtain permission where needed and mark effective date. **Test:** encode two publicly usable limits, change one version, and show a reproducible coverage and applicability delta without asserting fab acceptance. |

**Order of work:** prototype 1 and 2 first on existing fixtures; proceed to 3 only if anchor identity and source coverage prove reliable. Add 4 when importing third-party designs becomes a real workflow. Items 5–7 are conditional on cross-format use, review volume and repeatable fab-profile demand. Reject a prototype that cannot explain uncertainty or that silently turns missing evidence into a pass.

**Searched for but not established:** the initial BoardRepo launch date; an independent YC roster confirmation; full backend source or an official npm/PyPI distribution; a documented local-only full workspace; the main renderer, parser and indexer implementations; comprehensive format/model fidelity; definitive present-day availability of generalized branching or semantic CAD merge; independent security certification or measured reliability; complete manufacturing-package contents and retention; live BOM price/stock from the documented BOM read; and a first-party native deterministic geometry-editing/autorouting primitive. These are evidence gaps, not proof that the features or records do not exist.

## References

1. *Terms of Service · BoardRepo*. https://boardrepo.com/terms
2. *Aleksandrs Tihenko and I are joining Y Combinator's Winter 27 batch with BoardRepo. Five months ago, I turned down Revolut and Berkeley and flew to San Francisco with Alex to fix one thing: hardware… | Kai Yang | 74 comments | LinkedIn*. https://www.linkedin.com/posts/chihchiangyangkai_aleksandrs-tihenko-and-i-are-joining-y-combinators-activity-7541172557383794691-49Gc
3. *BoardRepo is joining YC to change how engineers build PCBs · BoardRepo*. https://boardrepo.com/news/boardrepo-joins-yc
4. *Version control for PCB design is here | BoardRepo (@boardrepo) on X*. https://x.com/boardrepo/article/2105066398125048107
5. *GitHub - flintt-dev/boardrepo-plugin: BoardRepo plugin for ChatGPT, Codex, Claude Code, and Cowork to search and review PCB projects. · GitHub*. https://github.com/flintt-dev/boardrepo-plugin
6. *BoardRepo pricing: Free, Team and Enterprise*. https://boardrepo.com/pricing
7. *boardrepo-plugin/LICENSE at main · flintt-dev/boardrepo-plugin · GitHub*. https://github.com/flintt-dev/boardrepo-plugin/blob/main/LICENSE
8. *Security · BoardRepo*. https://boardrepo.com/security
9. *Privacy Policy · BoardRepo*. https://boardrepo.com/privacy
10. *Explore · BoardRepo*. https://boardrepo.com/browse
11. *Glider*. https://boardrepo.com/modos-labs/glider
12. *BoardRepo FAQ: KiCad teams, sharing, versions and AI*. https://boardrepo.com/faq
13. *Gerber viewer help · BoardRepo*. https://boardrepo.com/tools/gerber-viewer/help
14. *About · BoardRepo*. https://boardrepo.com/about
15. *Boardrepo Plugin*. https://raw.githubusercontent.com/flintt-dev/boardrepo-plugin/main/CHANGELOG.md
16. *Boardrepo Plugin*. https://raw.githubusercontent.com/flintt-dev/boardrepo-plugin/main/skills/boardrepo/references/changes.md
17. *Push and Pull*. https://docs.boardrepo.com/kicad/push-and-pull.md
18. *GitHub Backup automation · BoardRepo*. https://boardrepo.com/docs/automations/github-backup
19. *How to compare two PCB revisions · BoardRepo*. https://boardrepo.com/guides/compare-pcb-revisions
20. *Check a board before you order it · BoardRepo*. https://boardrepo.com/guides/check-board-before-ordering
21. *Checks And Review*. https://raw.githubusercontent.com/flintt-dev/boardrepo-plugin/main/skills/boardrepo/references/checks-and-review.md
22. *Boardrepo Plugin*. https://raw.githubusercontent.com/flintt-dev/boardrepo-plugin/main/skills/boardrepo/references/reading.md
23. *Boardrepo Plugin*. https://raw.githubusercontent.com/flintt-dev/boardrepo-plugin/main/skills/boardrepo/references/saving.md
24. *Developer and agent docs · BoardRepo*. https://boardrepo.com/docs
25. *BoardRepo integration pilot: Connect, Pull and Push*. https://boardrepo.com/docs/integrations/http.md
26. *Integrate with BoardRepo · BoardRepo*. https://boardrepo.com/docs/integrations
27. *Boardrepo Plugin*. https://raw.githubusercontent.com/flintt-dev/boardrepo-plugin/main/skills/boardrepo/SKILL.md
28. *One link for every revision of a board*. https://boardrepo.com/news/one-link-for-every-board-revision
29. *Share a board for review*. https://docs.boardrepo.com
30. *GitHub - theacodes/kicanvas: The KiCAD web viewer · GitHub*. https://github.com/theacodes/kicanvas
31. *Pcb Diff Action*. https://raw.githubusercontent.com/fabPlane/pcb-diff-action/c1ab68751e61e4f124a24d04578c5f2fe28aa157/README.md
32. *BoardRepo vs CADLAB for KiCad version control · BoardRepo*. https://boardrepo.com/compare/cadlab
33. *BoardRepo: share and review KiCad projects*. https://boardrepo.com
34. *Hardware projects using ESP32 · BoardRepo*. https://boardrepo.com/component/esp32
35. *boardrepo.com*. https://boardrepo.com/docs/integrations/openapi.json
36. *Flintt | Ship hardware faster*. https://flintt.com/
37. *BoardRepo: share and review KiCad projects*. https://boardrepo.com/news
38. *flintt-dev/boardrepo-plugin architecture*. https://gitdiagram.com/flintt-dev/boardrepo-plugin
39. *Open a PCB design without installing the CAD tool · BoardRepo*. https://boardrepo.com/guides/view-pcb-without-cad
40. *Table of Contents*. https://docs.kicad.org/10.0/en/kicad/kicad.html
41. *Version control for KiCad projects · BoardRepo*. https://boardrepo.com/guides/kicad-version-control
