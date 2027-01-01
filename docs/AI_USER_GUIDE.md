# HyperRoute Local AI User Guide

[Printable PDF](AI_USER_GUIDE.pdf) · [Desktop GUI guide](GUI_USER_GUIDE.md) · [Full feature reference](USER_GUIDE.md) · [Architecture](ARCHITECTURE.md) · [Plan](PLAN.md)

**31 December 2026.** Start with a question you can check. Section 2 shows how to count the pads on a real net without installing a model. Sections 6 to 8 cover the desktop, the KiCad dialog and Prompt Studio. For an offline installation, go to section 13.

**No Round 5 model qualified.** Routing works with AI off. A pictured control can belong to a development host. Check section 11 before relying on a self-test, a repair or a release claim.

## Contents

1. [Local AI or a frontier cloud model?](#1-local-ai-or-a-frontier-cloud-model)
2. [Check a board fact before asking a model](#2-check-a-board-fact-before-asking-a-model)
3. [Choose a model and check the hardware](#3-choose-a-model-and-check-the-hardware)
4. [Separate worker isolation from pack approval](#4-separate-worker-isolation-from-pack-approval)
5. [Read the evidence and preserve a review](#5-read-the-evidence-and-preserve-a-review)
6. [Use the desktop panel](#6-use-the-desktop-panel)
7. [Review the KiCad IPC Copilot](#7-review-the-kicad-ipc-copilot)
8. [Generate a small board in Prompt Studio](#8-generate-a-small-board-in-prompt-studio)
9. [Reuse an approved circuit safely](#9-reuse-an-approved-circuit-safely)
10. [Reproduce a route with optional guidance](#10-reproduce-a-route-with-optional-guidance)
11. [What was verified by 31 December 2026?](#11-what-was-verified-by-31-december-2026)
12. [How a candidate earns approval](#12-how-a-candidate-earns-approval)
13. [Transfer signed packs to an offline team](#13-transfer-signed-packs-to-an-offline-team)
14. [Troubleshooting and offline copies](#14-troubleshooting-and-offline-copies)

---

## 1. Local AI or a frontier cloud model?

A question like “What are the trade-offs between a buck converter and an LDO?” needs broad knowledge. “Can this trace pass between these pads?” needs your footprints, net classes, rule overrides and actual geometry. Choose what information the answer needs before choosing a model.

![What stays on the workstation and what a hosted model needs](images/ai-guide/ill-01-local-vs-frontier-ai.svg)

*Figure 1. Keep the design local. Removing network delays makes repeated local checks more predictable. Model loading, memory pressure and queueing still affect response time.*

| Decision | HyperRoute Local AI | Hosted frontier model |
|---|---|---|
| **IP and access** | Local inference can run in an air-gapped lab. Control access to schematics, BOMs, logs and review exports. | A hosted request transfers its contents to a provider. Check permitted regions, retention, training terms and access controls. |
| **Hallucination control** | Check a pin against the board and datasheet. Run clearance checks on the exact geometry. Reject unsupported claims. | Strong reasoning can help plan a test. A service needs an approved way to read the same evidence to verify the result. |
| **Latency and cost** | Repeated schematic, datasheet and Watch reviews have no per-token API fee. Hardware and power still cost money. | A large context window and on-demand compute can suit occasional work. Allow for network delay, queues, quotas and usage fees. |
| **Reproducibility** | Archive the signed `.hrpack`, digests, runtime, prompts, rules and results with the revision. Replay the checks after a change. | Record the model snapshot and responses where permitted. A provider can retire a snapshot or change an alias. |
| **Knowledge breadth** | A small model can focus on the selected net and local references. Context and memory constrain what it sees. | Often stronger for public literature, unfamiliar topics and early concept comparisons across disciplines. Verify its sources. |

Local execution cannot establish NDA compliance or permission under ITAR or EAR. Follow your organisation’s rules for people, devices, media and backups. Even a net name can identify a customer. If in doubt, keep the question local.

---

## 2. Check a board fact before asking a model

A model can propose a test. The saved board supplies the evidence. Try this read-only example from the repository root with Python 3. Use `python` in place of `python3` if that is your Python 3 command. The examples with a trailing backslash use a POSIX shell. In PowerShell, remove each trailing backslash and join the lines with spaces.

### Inspect the tutorial board

```sh
python3 tools/design_query_mcp.py board_summary_md \
  --project examples/tutorial/02_two_layer_bus
python3 tools/design_query_mcp.py read_pcb \
  --project examples/tutorial/02_two_layer_bus
```

The summary reports two copper layers and two footprints. The PCB query lists `U1`, `U2` and ten nets, including `CLK`. Check `input_manifest_sha256` and the file hashes. Save any live changes before comparing these results with an editor selection.

### Test a specific claim

Save the following single line as `claims.json` in your working directory. The PCB query uses the field `pin_count` to check the number of pads on the net.

```json
[{"type":"net","source":"pcb","net":"CLK","pin_count":2}]
```

```sh
python3 tools/design_query_mcp.py verify_claims --strict \
  --project examples/tutorial/02_two_layer_bus --claims claims.json
```

1. Look for `confirmed`, `pad_count` of 2 and `resolution` of `exact`. The command exits with code 0.
2. Change the count to 3 and repeat. The claim is refuted. Strict mode exits with code 2 for a refuted or unknown claim. Inspect the reason before acting.
3. Check the limits of the result. Two pads on the same named net can still be unrouted. Check connectivity and run KiCad design rule checks (DRC) on the saved result. For a package pinout, also check the manufacturer’s drawing for the exact variant.

> **What to trust.** Item 409 checks structured claims. It cannot interpret arbitrary prose. A correct pad count says nothing about impedance, current capacity or a connector’s mating orientation.

The same tool offers `read_schematic`, `query_design` and `get_checks`. A live schematic netlist export uses a temporary copy so KiCad can write its own working files there. Use a project with a schematic for that operation.

### How a selection stays tied to a question

The item 623 library interface binds a turn to the selection, project manifest, PCB, rules and read grant. The model can refer to approved rows for that turn or refuse. It cannot issue an edit through this reply. The host checks the references independently. If permission ends or a revision changes, start again with fresh evidence.

---

## 3. Choose a model and check the hardware

These are planning targets for four language models. Leave memory for the editor, board and key/value (KV) cache. Check the actual pack and runtime before allocating hardware. The separate Tier 2 ONNX scoring models have a different purpose from the Fast language tier.

![Four GGUF language model targets and the separate scoring path](images/ai-guide/ill-02-four-tier-hardware-matrix.svg)

*Figure 2. Suggested starting points for capacity planning. None of the four Round 5 exports passed qualification.*

| Language tier | Starting hardware | First workload to try |
|---|---|---|
| **Lite 1.7B** | CPU and 6–8 GB system RAM | Ask about a small selection on a laptop. |
| **Fast 4B** | GPU with 8–16 GB VRAM or Apple Silicon with 16 GB unified memory | Review a board interactively. |
| **Pro 8B** | GPU with 16–24 GB VRAM or Apple Silicon with 32 GB or more unified memory | Compare longer excerpts from several sheets. |
| **Sparse MoE** | GPU with 12–16 GB VRAM and 32–128 GB RAM | For the 30B-A3B mixture of experts, keep some expert layers in RAM on a compatible backend. |

### What the device check can tell you

Run `hyperroute --ai-npus` on its own. Windows enumerates ComputeAccelerator devices. Linux checks accelerator devices and access. Other platforms return an empty list. This loads no provider or weights. A driver can be ready while the runtime remains unavailable.

- **Model and device checks (items 621 and 622).** Test the exact runtime and device. The selector checks outputs against CPU, discards warm-up and alternates order for at least three rounds. Overlap with the CPU latency range favours CPU. If CPU verification fails, show evidence only.
- **NPU eligibility (item 641).** GGUF skips NPUs. Eligible ONNX scoring tasks require output agreement, including a cosine threshold of 0.999 for nonzero vectors. On supported AMD XDNA2 systems, check for a qualified INT8 QDQ model and `VitisAIExecutionProvider`.
- **Memory pressure.** Try a shorter context. Keep the default FP16 cache or select `Q8_0` in **Advanced**. The production worker refuses `Q4_0`. `--n-cpu-moe` belongs to compatible inference backends. Use the backend’s settings to configure it.

---

## 4. Separate worker isolation from pack approval

![Four separate trust decisions for the worker, pack, evidence and board](images/ai-guide/ill-03-zero-network-trust-stack.svg)

*Figure 3. Check each boundary independently. A signed archive cannot tell you whether an answer is correct.*

### Check the native worker

The host starts `hyperroute-ai-worker` as a separate process. It exchanges UTF-8 JSON over private standard input and output, with protocol version 1 and a 1 MiB line limit. Check that system isolation is active before loading a model. Stop if the worker is missing, unconfined or fixture-only.

- **Windows** uses an AppContainer without capabilities and a single-process Job Object with a 16 GiB memory limit.
- **macOS** uses Seatbelt. **Linux** sets no-new-privileges, limits file descriptors and filters network calls and io_uring with seccomp. The release dossier separately requires evidence of Linux network namespace isolation.

Isolation applies to the worker. Protect the editor, project copies, local indexes, browser and exported files too. Treat imported text as data. A directive in a BOM or board note has no authority to change clearances or approve an edit.

### Check the publisher and the release

The registry in item 759 verifies signed `HRPK0001` manifests and a signed catalog. Obtain the Ed25519 public keys and current revocations independently. The CLI trust file, `trust.json`, holds public keys in `keys` and revoked public-key digests in `revoked_ids`.

1. **Inspect** checks an individual archive. **Verify** checks it against the signed catalog. Check the expected publisher, pack ID, version and SHA-256 before installation.
2. Check the publisher’s release and qualification flags. The default policy requires both. A valid signature identifies the signer and protects the signed bytes. A test publisher can sign a fixture.
3. Match the release to the separate approval evidence in section 12. The archive hash and the hash of the extracted model are different. Follow section 13 for a local transfer.

---

## 5. Read the evidence and preserve a review

A badge applies to one claim on one revision. Check the selected object, digest and scope of the check. If the board has changed, obtain fresh evidence. The labels below describe evidence types. Wording varies by interface.

| Evidence | What to inspect before acting |
|---|---|
| **Solver verified** | Open the finding, input revision and applicable rule. A clearance result covers neither signal integrity nor thermal performance. |
| **Datasheet cited** | Open the named local file at the cited page. Check part suffix, package, units and test conditions against the quoted text. |
| **Board read** | Locate the exact reference, pad and full net name. Compare the board and project rule digests with the current files. |
| **Unverified estimate** | Record assumptions and run a suitable calculation, simulation or measurement. |
| **Unknown** | Supply missing facts or leave the question open. Never turn an unresolved value into a design limit. |

![Example HTML Design Review Pack with board digest, selection and sample findings](images/ai-guide/04-design-review-pack-html.png)

*Figure 4. Example IPC export. The selected finding and advisories are review inputs. The HTML file alone cannot establish that the checks ran.*

### Keep the checksums separately

The IPC snapshot contains `review.html`, `review.md`, `review.json` and `SHA256SUMS`. Save the displayed SHA-256 of `SHA256SUMS` in a separate trusted record. Compare that digest first, then check each file against the manifest. Anyone who can replace all four files could otherwise replace the checksums too.

Item 775 also provides a C++ exporter with a hash-chained ledger and optional signature verification. Keep the event count and final digest independently. The IPC snapshot writer does not automatically supply that ledger or signature.

---

## 6. Use the desktop panel

![Desktop Quick Start workspace with two_layer_bus in 2D and 3D](images/ai-guide/06-desktop-gui-workspace.png)

*Figure 5. The desktop workspace provides board views and a Local AI entry point. The board preview works with AI off.*

### Start with board tools

Open the tutorial PCB from section 2 in `hyperroute-gui`. Toggle **Copilot** with `Ctrl+K` or `Cmd+K`. Check whether the panel says **Board tools only** or **Local model**. Select a part and use **Ask**. Try “Which pads belong to CLK?” Compare the answer with the saved board. Use **Stop** or `Esc` to cancel.

### Enable inference only with an approved pack

1. Open **Local AI: Setup**. Check that system isolation is active. Leave inference disabled if the worker is missing, unconfirmed or fixture-only.
2. Open **Advanced**. Select **Trust public key...** and open the administrator’s `.pub` file. Leave **Allow experimental packs** off. Use **Import .hrpack...** for a local file or **Install and activate** for an approved catalog entry. If none is available, continue with board tools.
3. Wait for the automatic checks. To repeat them, select **Run model probes** in **Advanced**. Stop on any failed Health, Grounding or Refusal check. Chat requires a qualified pack and a sandboxed worker whose loaded model answers a known question and refuses a missing fact.
4. Choose **Open copilot**. Recheck the selection, citations and board revision. Use **Export Review Pack...** and select a private destination.

### Before applying a repair

**Fix with Local AI** can propose a board-wide cleanup even when one object is selected. Incomplete DRC, ERC or SI checks keep the proposal preview-only and block publication. Inspect every removal and use **Discard** if the scope differs from your intent. Save a recoverable copy before applying any verified repair and rerun KiCad DRC.

---

## 7. Review the KiCad IPC Copilot

> **Availability on 31 December 2026.** The KiCad 10 IPC manifest registers **HyperRoute: Open Copilot** with its toolbar button hidden by default. Enable it in **Preferences → PCB Editor → Plugins** to inspect selection facts and Watch offline. Chat requires a host-supplied qualified pack and a sandboxed worker; installed worker bundling stays open under item 1021.

![Development capture of the wxPython Copilot dialog with selection, Watch and placement controls](images/ai-guide/01-kicad-ipc-copilot.png)

*Figure 6. The dialog in `ai_copilot.py` shown in a development host. The banner and example finding do not demonstrate installed integration or model readiness.*

### In a host that supplies the dialog and worker

1. Confirm the selected references and nets. Use **Explain Violation** to review the finding. Match its board digest and rule to the saved design before acting.
2. Inspect **Watch**. The dialog filters supplied solver findings by board, rule, object and confidence. The minimum confidence is 0.90. **Snooze 10 min** and **Dismiss** affect visibility. They cannot fix a violation.
3. Choose **Ghost Placement** to inspect the proposed group. Check the parts and displacement. If the board changes, request a fresh preview. The host must approve the exact preview, commit the whole group or roll it back, and implement **Undo Placement**.
4. Use **Export Design Review Pack**. By default the dialog creates a folder under `HyperRoute/Reviews` in your home directory. Record the manifest digest as described in section 5.

Item 775’s C++ Watch controller waits for a pause in edits, cancels outdated passes and marks earlier results stale. The wider **Ghost Diff** comparison and shared undo workflow remain integration work under item 1024. Do not infer continuous live checks from a badge alone.

---

## 8. Generate a small board in Prompt Studio

From a checkout, put `hyperroute` on the executable search path or set `KR_ROUTER` to the executable. Install KiCad CLI for checks and ngspice for supported analogue simulations. Start the loopback server with a free port.

```sh
python3 tools/prompt_studio_ui.py --port 0 --browser
```

![Prompt Studio with starter prompts, a board description and review panels](images/ai-guide/02-prompt-studio-offline-ui.png)

*Figure 7. The local browser session uses the printed address on 127.0.0.1. The proof panel reports the checks available for the design.*

1. Leave **Local AI translator (offline)** off for a first run. Choose **Dual LED Indicator & Terminal** and select **Generate PCB**. The indicator starter supports one or two LEDs on a shared supply.
2. Review **Assumptions & Spec**, the bill of materials, the preview and **DRC & SPICE Proof**. The schematic catalog caps supplies at 17 V. Individual parts can have lower limits. A check marked inapplicable supplies no simulation result.
3. Use **Follow-Up Refinement** and **Refine** for a change. Compare the new revision. **Undo Previous Revision** returns to the preceding project. Select **Stop studio** when finished. Files remain under `HyperRoute/Boards` in your home directory unless you set `--output`.

### How translation and generation differ

For the optional native translator, set `HYPERROUTE_AI_PACK_PATH` to a verified GGUF, `HYPERROUTE_AI_PACK_SHA256` to its digest and `KR_AI_WORKER` to the matching worker. **Local AI (offline)** identifies a grammar-constrained translation (item 772). **Deterministic Fallback** means the rule parser handled it. Review either result.

Item 645 also exposes `hyperroute --prompt` with a quoted description and optional `--prompt-out` or `--prompt-edit` directory. A safety refusal returns code 2 and records details in `pipeline_report.json`. Inspect the report for incomplete routing, missing checks and parts that require review.

---

## 9. Reuse an approved circuit safely

Suppose a previous design used a voltage divider to protect an ADC input. A similar divider appears on a new board. First find the old decision, then check whether the input range, rail tolerance, fitted values and ADC limit still match. The following interfaces are for integrators. They do not automatically index projects opened in the GUI.

### Give the smallest necessary access

`tools/circuit_memory.py` (item 586) stores approved examples in a private SQLite library outside the project. Local paths and circuit data are in clear text. Restrict the directory and its backups.

1. Give the source project explicit `allow_write` and `allow_read` collection lists. Both default to empty. `exclude_projects` overrides both grants.
2. Use `preview` to inspect the facts, evidence and revision. Save only after reviewing the correction. Give the receiving project read access to that collection.
3. Query the selection. Structural keys ignore local reference designators and net names but retain physical pin numbers. Compare the source and revision digests. Withdraw invalid approvals and repeat the query after any revision change.

### Understand the search score

`tools/ai_hybrid_retrieval.py` (item 624) checks permitted sources before scoring. The weights describe the algorithm. They cannot establish electrical correctness.

| Contribution | Comparison |
|---|---|
| **90% combined similarity** | Graph, vector and text scores have weights 5, 3 and 2. They compare connectivity, a vector with 64 coordinates and shared ASCII words. |
| **10% rank** | Mean reciprocal rank rewards examples near the top of the individual searches. Tied scores share a rank. |

For a datasheet, check the document digest and the complete quoted line on the specified page. Replay the search before use. A tie for first place or an electrical mismatch can yield `unknown`. Retrieval runs no solver and grants no edit permission.

### Review a repair across boards

The item 699 API in `src/ai_remediation_loop.cpp` accepts up to 256 exact edits from the host. It replaces project metadata with tagged digests and can stop on embedded directives. The model selects edit indices. The host supplies electrical, layout, manufacturing, signal integrity, EMC and mating checks for the assembly.

Reject an incomplete check, a new or worse finding, a lost connection or a relaxed rule. The host must approve the verified change and recheck revisions before publishing. Replaying the JSON ledger on a copy cannot approve a live edit.

---

## 10. Reproduce a route with optional guidance

Opening Copilot leaves the routing policy unchanged. The standalone CLI exposes `--ai-guide`. It can change the order in which nets are considered even with no model installed. It never gives a model permission to relax a clearance, ignore custom rules or use a blocked cell.

### Compare three runs

Use a fresh output directory with a copy of the tutorial’s `two_layer_bus.dsn`. Keep the executable, project rules and other options identical. Choose new output names to preserve existing sessions.

```sh
hyperroute --input two_layer_bus.dsn --output base.ses --report base.json
hyperroute --input two_layer_bus.dsn --output zero.ses --report zero.json \
  --ai-guide --ai-guide-alpha 0
hyperroute --input two_layer_bus.dsn --output guided.ses \
  --report guided.json --ai-guide
```

| Run | Expected behaviour |
|---|---|
| **Baseline** | Guidance is off. Save the session digest, connection counts and expansion count. |
| **Zero** | Zero bypasses the override and its report entry. The session should match the baseline byte for byte. |
| **Guided** | The default blend is 0.35. Inspect `ai_guidance` in the report for the weight, fallback use, changed positions and proposed board indices. |

The weight must be finite and between 0 and 1 inclusive. Passing `--ai-guide-alpha` alone produces a warning and has no effect. Equal or similar net spans and fanout can leave the order unchanged. A different order can produce a different legal session. Check connectivity and new DRC violations on every result.

### What the CLI actually computes

Item 774 ranks nets with at least two pads by the half-perimeter of the pad bounding box. Ties keep board order. The CLI estimates demand from the number of pads beyond two. It supplies no neural prediction. The override feeds first-pass priorities and the CPU router retains its legality checks.

Library callers can supply fixed Tier 2 predictions. Preserve the exact scores, order, model digest and weight with the input and rules. For details see [Routing guidance and ghost moves](ARCHITECTURE.md#routing-guidance-and-ghost-moves).

---

## 11. What was verified by 31 December 2026?

The [31 December source audit](research/hyperroute-local-ai-ux-audit-2026-12-31/NOTES.md) classified 76 C++ implementation files matching `src/ai_*.cpp` and `src/gui_ai_*.cpp`. It measured neither performance nor installed behaviour.

| Primary path | Files | What the audit found |
|---|---:|---|
| Desktop | 17 | Includes partial connections to the desktop. |
| Native worker | 5 | Worker and protocol stack. |
| CLI or framed helper | 7 | Separate entry points outside the desktop. |
| Standalone | 44 | Listed for build, with no primary user path found. |
| Missing from build lists | 3 | Glassbox feedback, vault memory and PDF thumbnails. |

**Audit gaps.** The 31 December audit found five gaps: fixture-only grounding/refusal, board-wide repair scope, empty DRC/ERC/SI passes, missing IPC Copilot launch and worker packaging, and split repair Undo. The hosts now verify live grounding/refusal before chat, block incomplete copper edits, and register **HyperRoute: Open Copilot**. Installed worker bundling (1021) and unified repair Undo (1024) remain open.

### Option B Round 5 qualified 0 of 4

The [30 December evaluation](../bench/sweeps/2026-12-30_v8-optionb-r5-m5max/README.md) on Apple M5 Max compared each export with its matched BF16 parent. Each answered 338 single-token choices across 20 owners, comprising 300 known facts and 38 missing facts. The panel is retired.

![Round 5 totals and individual vetoes for Lite, Fast, Pro and MoE](images/ai-guide/05-round5-sealed-scorecard.png)

*Figure 8. [Sealed results](../bench/sweeps/2026-12-30_v8-optionb-r5-m5max/sealed_qualification.json) for item 813. Citation, Auto-Fix and safety fixtures were separate from the 338 choices.*

- **Lite** scored 247/338. Three losses, no known-fact gain and a failed sign test ruled it out.
- **Fast** rose from 84.6% to 95.3% with 37 gains and 38/38 abstentions. One traversal answer regressed.
- **Pro** had zero losses but guessed a missing fact and failed Auto-Fix. Undo and rollback went untested.
- **MoE** improved for 16 owners and tied for four. It lost two first calls and one traversal answer.

**No Round 5 pack was signed, installed or activated.**

---

## 12. How a candidate earns approval

![Qualification, independent release approval and future training work](images/ai-guide/ill-04-sealed-qualification-self-improvement.svg)

*Figure 9. Qualification, release approval and installation are separate decisions. The lower panel describes planned work.*

### Three decisions to check

1. **Local qualification (item 634).** The owner supplies `grants.json`, licensed sources, lineage, a frozen evaluation and an independent checker. The gate runs no model. It requires abstention on unknowns, no unsupported claims, verifier failures or new DRC violations, and no loss against a control. Compare gains by sealed family with a one-sided sign test at p ≤ 0.05, excluding ties.
2. **Round qualification (item 813).** Round 5 used owners as the independent units for known answers. Positive net gain and the sign test were necessary. Every individual parent-correct choice also had to survive, including on an owner whose total improved.
3. **Release dossier (item 776).** The verifier checks 22 indexed files. Five tiers including GNN each supply a pack and qualification record. Vulkan, ROCm, Metal and CPU each supply a runtime archive, six-gate QA and benchmark evidence. Review memory, first-token latency and throughput against the trusted policy. A separate offline Ed25519 signature from Lee Farrand must bind the candidate dossier digest.

### What remains planned

- **Item 813** owns the Round 6 evaluation freeze. A fresh panel must stay separate from training and development. Do not reuse Round 5 to qualify a tuned model.
- **Item 968** proposes offline cross-tier distillation and reinforcement learning with verifiable rewards. Deterministic connectivity, DRC, simulation, citation and abstention checks would score candidates. The experiment cannot authorise its own promotion.
- **Phase DS, wave 67** covers readiness and recovery (1021), model-free inspection and interruptible answers (1022), shared setup and privacy inspection (1023), preview and undo (1024) and an installed walkthrough (1025).
- **Wave 68** proposes evidence replay across revisions (1026), a one-use confidential consultation (1027) and a private regression example from a wrong answer (1028). See the [plan](PLAN.md) before assuming any of these controls exists.

---

## 13. Transfer signed packs to an offline team

Use a local `releases` directory with a signed `catalog.json` and its archives. Obtain `trust.json` independently. The registry also supports remote sources for some commands. Use local directories throughout an air-gapped procedure.

### Stage and verify

Run the first command on the staging machine. Transfer the entire `team-packs` directory by approved media. Run the other two on the destination. Replace `my-pack` with the signed catalog ID and choose a private store.

```sh
python3 tools/hrpack_registry.py mirror --source releases \
  --dest team-packs --trust trust.json
python3 tools/hrpack_registry.py verify --source team-packs --trust trust.json
python3 tools/hrpack_registry.py install --source team-packs \
  --pack-id my-pack --store models --trust trust.json
```

![CLI example with NPU inventory, signed test archive and tutorial board summary](images/ai-guide/03-hrpack-ed25519-and-npu-cli.png)

*Figure 10. The synthetic offline fixture `demo-gnn-1.0.0.hrpack` demonstrates Ed25519 signature verification in `hrpack_registry.py`. Both `release_approved: true` and `item634_qualified: true` are test metadata for the demo ONNX payload. This is not a qualified Round 5 language model pack.*

### Check release evidence before distribution

For release reviewers with a separate evidence directory, trusted policy and owner sign-off, run the verifier before and after signing. Exit 0 means `GO_CANDIDATE`. Also require `release_approved` to be true. Exit 1 means hold. Exit 2 means failure or a write error. The verifier installs nothing.

```sh
python3 tools/ai_release_dossier.py evidence --policy trusted.json --out review
python3 tools/ai_release_dossier.py evidence --policy trusted.json \
  --signoff owner.json --out decision
```

---

## 14. Troubleshooting and offline copies

### Stop at the first missing check

| Symptom | Action |
|---|---|
| **Unconfirmed sandbox** | Leave inference off. Check the worker build and access to the selected files. Do not disable sandboxing to make a load succeed. |
| **No approved pack** | Use board tools or the CPU router. Check the publisher and revocations separately. Keep experimental packs disabled. |
| **Empty NPU list** | Check driver and device access on supported platforms. An inventory result grants no model permission. GGUF does not need an NPU. |
| **Stale evidence** | Save the current board. Repeat the query and compare input digests. Rerun checks on the full affected scope. |
| **Unexpected repair** | Discard the preview. If already applied, verify the revision before Undo and compare against a known good copy. |

### Review or reverse a local approval

Only use these commands for an existing item 634 qualification directory. Replace `private-dir` with that directory. Read the history first. The second command changes the approved generation. It does not undo a PCB edit or uninstall a registry archive.

```sh
python3 tools/ai_model_qualify.py private-dir history
python3 tools/ai_model_qualify.py private-dir rollback
```

The gate keeps an append-only SQLite log and atomically replaces `active_model_pointer.json`. Read through the gate so it can recheck grants and managed copies. Never select weights from the pointer alone.

### Read on GitHub or rebuild the PDF

The six PNG captures and four SVG illustrations live under `docs/images/ai-guide/`. Markdown paths start at the guide’s folder. GitHub renders the images from the same revision, so keep that folder with the Markdown file in an offline copy. No image hosting account is needed.

From a checkout with Python 3, Playwright and a local Chromium browser, run the following command. Set `KR_CHROME` to a Chrome, Edge or Chromium executable if automatic discovery fails.

```sh
python3 tools/build_ai_guide_pdf.py
```

The builder reads the version from `CMakeLists.txt` and writes `docs/AI_USER_GUIDE.pdf`. Use `--html-only guide.html` for a standalone HTML copy without launching a browser. PDF links to repository references need network access. The illustrations and section navigation work offline.
