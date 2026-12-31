# Local AI in the installed product

The 31 December 2026 Codex Astra xhigh review, *Make the first board answer
worth trusting* (`README.md`) and *First-class local AI for HyperRoute*
(`action_plan.json`), examined items 1–980 at
`42e19c1289a8b89e789c64ddaf40f9186fc13993`. We checked the inventory,
manifest, build lists and Round 5 record again at `a1dfdd77c`, after the
plan grew to 1,020 items. This was a source review. It supplied no new
runtime, timing, installed-host or participant results.

## What a user can reach

The audit assigned each of the 76 tracked `src/ai_*.cpp` and
`src/gui_ai_*.cpp` files to one primary path.

| Path | Files |
|---|---:|
| Desktop, including partially connected features | 17 |
| Native worker stack | 5 |
| Separate CLI or framed helper | 7 |
| Build-listed standalone modules with no primary user path found | 44 |
| Missing from the inspected build lists | 3 |

A listing alone cannot prove compilation or reachability. Item 1025 must
register and exercise these three pairs in the supported builds.

| Source in `src/` | Test in `tests/` | Check before enabling |
|---|---|---|
| `ai_glassbox_feedback.cpp` | `test_phase_cr_command_glassbox.cpp` | SQLite and correction storage |
| `ai_hrvault_memory.cpp` | `test_phase_cp_hrvault.cpp` | OpenSSL and vault access |
| `ai_pdf_citation_thumbs.cpp` | `test_phase_dd_review_bringup_pdf.cpp` | Linux-specific file access, Poppler and PNG portability |

## Five defects in the live paths

1. The native worker uses fixture output for grounding and refusal probes.
   Isolation and protocol checks cannot establish whether a model can answer.
2. Engineering inputs can default to the first matching part, net or segment.
   A selected-object label can hide a different measurement or board-wide cleanup.
3. The hygiene callback marks empty DRC, ERC and SI results complete while
   running only the DFM audit. Close or replacement can also leave stale evidence.
4. The KiCad 10 IPC manifest lists six actions. None launches Copilot, and
   the setup copy does not supply the sibling worker the dialog expects.
5. The panel has a repair-specific Undo. Preview, document history, crash
   recovery and live KiCad rollback still lack one proven transaction.

## Round 5 qualified 0/4

The [retired M5 Max record](../../../bench/sweeps/2026-12-30_v8-optionb-r5-m5max/sealed_qualification.json)
scores single-token structured choices. Each candidate faced 300 known and
38 missing facts. This does not measure free-form conversation.

| Tier | Parent /338 | Candidate /338 | Known /300 | Missing handled /38 | Veto |
|---|---:|---:|---:|---:|---|
| Lite | 230 | 247 | 209 | 38 | 3 lost answers, no net known gain, owner sign test above 0.05 |
| Fast | 286 | 322 | 284 | 38 | 1 lost answer |
| Pro | 267 | 305 | 268 | 37 | Missing-fact guess and failed Auto-Fix |
| MoE | 242 | 297 | 259 | 38 | 3 lost answers |

Keep the retired panel out of training, retrieval and further evaluation.
Freeze production framing, tool schema and fresh owner splits before opening
Round 6. Separate related revisions, synthetic descendants and indexes.
Compare direct, retrieval and model results independently. Require zero lost
answers, zero missing-fact guesses, safety and owner checks, physical device
qualification and separate offline approval. Never update an active pack in place.

## Action map

The [plan](../../PLAN.md#4-the-items) uses Wave 67 for installed workflows
and Wave 68 for new capabilities. M1 and M2 stay with the existing model
items. An integration can expose board facts without an approved model.

| Audit action | Plan item | Evidence required |
|---|---:|---|
| Q1 | 1021 | Real readiness probes and explicit action scope |
| Q2 | 1021 | Reject stale evidence and incomplete verification |
| Q3 | 1022 | Sourced selection facts with zero inference |
| Q4 | 1021 | Installed GUI and KiCad menu launch, with build gaps tracked in 1025 |
| R1 | 1023 | One installation and worker owner, Privacy Lock and resource release |
| R2 | 1022 | One interruptible question pipeline with trusted framing and cited tools |
| R3 | 1024 | One verified transaction and one Undo |
| R4 | 1024 | Quiet Canvas, accessible selection and focus across hosts |
| R5 | 1025 | Complete DD workflows after the shared paths in 1022–1024 |
| R6 | 1025 | Timed first-minute study and release checks on actual archives |
| M1 | 813 | Freeze Round 6 and prove client parity before scoring |
| M2 | 968 | Offline verifier-guided training with ablations and item 813 vetoes |
| N1 | 1026 | Reproduce the input change that altered a verified answer |
| N2 | 1027 | Audit a RAM-only consultation after close and restart |
| N3 | 1028 | Reproduce a failure on independently checked synthetic inputs |
