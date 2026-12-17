# HyperRoute plan review, 17 December 2026

The reference is the [plan merged in #260](https://github.com/lfarrand/hyperroute/blob/d9895e060829a1481be46ae3a8d89a67087a26ce/docs/PLAN.md)
at Git blob `d4e4b2fd4ba4287d01a4b215c5b76ea2aedf9083`. The earlier branch head `62ff85b8`
has the same tree. Line numbers below refer to that revision.

**Method.** A sequential pass grouped all 9,275 lines into 3,154 text blocks and separators.
Each block was checked against its original text after whitespace normalization. All 7,774
nonblank lines were covered. I reviewed condensed passages in order and checked the exact
contracts directly where the new work changes them. The Sculta review independently indexed
the same plan in 4,371 contiguous blocks. This is a full-document programmatic review with
targeted close reading. It does not mean every historical experiment was repeated or every
line was manually audited.

| Lines | Scope | Consequence for the new work |
|---|---|---|
| 1–875 | Revisions and reassessment | Distinguish measurements from proposals. Supersede the old exclusion of foreign readers. Keep the previous research as a dated record. |
| 876–968 | Implementer rules and decisions 1–42 | Keep hard floors and locks. Extend 38 with optional declared loss. Separate numerical verification from published measurements in 39. Direct readers coexist with the latest stable KiCad in 42. |
| 969–1491 | Item table, order, graph and lanes | Keep existing IDs. Put the fabrication check after both its IPC-D-356 and Gerber inputs. Separate the three native reader tasks so their implementations need not serialize. |
| 1492–1746 | A, 1–5 | Preserve existing gates, counters and diagnostics. Do not wait for private boards to start the reader fixtures or substitute synthetic examples for real-board evidence. |
| 1747–1987 | B, 6–7 | Imported fixed copper and incremental work need stable identities. A preview test with mocks leaves the live editor gate open. |
| 1988–2913 | C, 8–13 | No changes to path selection, concurrency or expansion budgets follow from faster mesh operations in another program. Keep fixed commit order. |
| 2914–3309 | D, 14–17 | Keep candidate edits reversible and isolated from protected copper. Dissipated watts cannot supply a branch current or certify a pour. |
| 3310–3448 | E, 18–20 | Avoid SWIG or an external editor as an import prerequisite. No new GPU backend, release requirement or signing task. |
| 3449–4047 | F, 21–26 | Bound malformed readers and require mandatory seeds. Preserve named synthetic inputs, original rule sets and existing full-gate baselines. |
| 4048–4347 | G, 27–29 | Results must survive a different worker schedule. A late completion must not replace an approved or discarded preview. |
| 4348–4532 | H, 30–31 | Reject overflows during unit conversion. A thermal mesh result gives no basis to change routing costs or add a routing grid level. |
| 4533–4801 | I, 32–34 | Keep compiler and page settings separate from input semantics. No imported speed figure justifies changing build defaults. |
| 4802–4915 | J, 35 | Keep PC timing interleaved, exclusive and measured against matching outputs. Recounts of Sculta files do not meet this bar. |
| 4916–5342 | K, 36–41 | Preserve off-board accounting, quoted and duplicate pin identities and unmatched terminals. Distinguish missing import facts from router failures. |
| 5343–5998 | L, 42–49 | Use the placement fields, cached data and inference boundary once. Carry explicit zero through placement and routed heat. Carry item 45's missing independent comparison into 150. |
| 5999–6296 | M, 50–64 | Compare physical pad groups and deltas, including losses at equal totals. Keep stack data and locked pairs. Extend preview review with a state model. FieldCraft in 59 is a separate electrical question. |
| 6297–6839 | N, 65–72 | Reuse existing board, drill span, constraint, zone, audit and orchestration contracts. Native KiCad byte preservation stays separate from foreign read support. |
| 6840–7113 | O, 73–78 | Preserve thread-independent reductions, CPU fallback and winner rules. Small-grid thermal scheduling requires its own measurements. |
| 7114–7369 | P, 79–84 | Retain CPU-authoritative verification. A source benchmark gives no authority to promote RND, parallel endgame, a GPU path or an unverified candidate. |
| 7370–7480 | Q, 85–87 | Live airlines reveal a diagnostic ordering risk. Include cancellation, checkpoints and rollback in the state tests. |
| 7481–7913 | R, 88–97 | Build on deterministic fuzz budgets, keep CLI and IPC responsibilities distinct, test cold versus warm thermal results and retain the independent geometry checks. |
| 7914–8186 | S, 98–115 | Share refusal names, canonical facts, pad oracle and evidence hashes. Separate incomplete or missing results from agreement in harness self-tests. Keep assembly and clearance intent explicit. |
| 8187–8363 | T, 116–126 | Named cases inherit part power. Keep an optional-part routing experiment separate from fitted-state device heat. Preserve copper around an unpopulated part. |
| 8364–8729 | U, 127–149 | Add a shove counterexample, per-board variant losses, diagnostic order checks and fuzz denominators. Use 167 for geometry and 107 for the independent oracle in 147. |
| 8730–8948 | V, 150–161 and decision 42's item 162 | Preserve plate and disc as 151's decision cases. Keep fitted data out of validation. Add explicit cooling contacts and link drill and corner findings to their source objects. |
| 8949–8992 | Deferred scope | No additional geometry kernel, blind retuning, separate desktop application, MCP server or unrelated repository work. |
| 8993–9275 | Evidence notes and omissions | Keep earlier scope limits visible. Distinguish source inspection, published data, local probes, full verification and hardware validation. |

**Dependency check.** The tracker reads the updated table and graph as 171 distinct numbered
items, 93 unfinished, with 43 directed prerequisites between unfinished items. Items 163, 164
and 171 have no unfinished prerequisite. The separate execution queue also happens to contain
93 steps, including completed work. It is not a count of outstanding tasks.
