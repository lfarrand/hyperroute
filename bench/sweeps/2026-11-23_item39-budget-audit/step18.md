# Step 18 · bounded repair and final-pass budgets

**Reject the 20M repair / 16M final-pass reserve as a default.** On video it recovered five KiCad connections, five short of the target, left seven clear misses and tripped the existing full gate. Coldfire met its target. All eight demos had zero new DRC violations. These are hosted counts from the primary plain runs. Item 39's completion target remains open.

| Demo | KiCad routed, control → reserve | Connections | Control expansions | Reserve expansions | Extra expansions per additional KiCad connection |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 20 → 20 | 20 | 51,968 | 51,968 | — |
| interf_u | 198 → 198 | 200 | 57,178,706 | 57,178,706 | — |
| pic_programmer | 125 → 125 | 125 | 5,311,093 | 5,311,093 | — |
| StickHub | 224 → 224 | 226 | 6,632,984 | 6,632,984 | — |
| multichannel_mixer-unrouted | 160 → 160 | 160 | 4,414,300 | 4,414,300 | — |
| complex_hierarchy | 112 → 112 | 112 | 1,020,459 | 1,020,459 | — |
| coldfire | 517 → 518 | 534 | 192,475,837 | 199,372,279 | 6,896,442 |
| video | 1347 → 1352 | 1458 | 715,031,871 | 752,550,139 | 7,503,654 |

Both big boards met the step's +10% work ceiling. Video added 37,518,268 expansions (+5.2471%), exceeding the full gate's 5% ceiling. Coldfire added 6,896,442 (+3.5830%). The six other boards reproduced their control session bodies. The explained reserve reproduced its plain counterpart's session bodies, native scores and routing phase work on all eight. Both standard regressions and the control full gate passed. The candidate's standard five-demo/three-rule determinism job passed. The only failed step of the original run was the candidate full gate.

## What the additional work bought

Video's first repair request, for `/RDEMPTY`, consumed 20,059,602 charged expansions, hit an inner denial and left 84 nets unvisited. The final pass granted 31 of 91 requests, spending 16,829,489. Of the ten original clear endpoints, seven remained clear on the same pads. Both `Net-(U10-CLEVEL)` endpoints (C7-1 and R27-2) disappeared from the open set and that net's deficit fell from two to zero. The remaining original endpoint, +5V U10-57, was classified as fine-pitch and +5V still had five open connections. Three fewer clear explanations therefore do not establish three recovered connections on those pads.

On coldfire, repair charged the same 32,078,749 expansions as before. The final pass started with 16,000,000 available, admitted all 21 requests and used 14,815,462. GND's deficit fell from one to zero and C115-2 disappeared from the open set. No clear endpoints remained. Each ledger unit is net-level. The comparison measures the effect of the reserve policy on the board and the endpoint observations at the final state. It does not identify the individual search or denial that determined a given pad.

## Inputs for roadmap step 24 (plan item 14)

Use the original control DSN and SES for each fixture. On both boards, reserve and control session bodies and native scores agree. The reserve-explained archive's `gaps.json` contains the four endpoint matches, positions, UUIDs, inferred classes and forward/reverse conflict counts. Its corresponding routed board and DRC JSON retain the copper context. The [item 24 differential study](../2026-11-23_item24-differential-study/README.md) supplies the independent net/layer comparisons and prior repair attempts.

| Board and native open edge | Evidence for bounding the first region |
|---|---|
| interf_u, /DONE U8-20 ↔ U9-L11 | Five forward cells on /SEL_LPT and two on /PC-A2. /D1 is reverse-only. The earlier three-net replay reached 199/200 with zero new violations. |
| interf_u, /MA10 U5-23 ↔ U9-C9 | /OE-, GND and /MA0 account for 42, 26 and 13 forward cells. /MA13 is reverse-only. The comparison places /OE- and /MA0 on the other layer. Prior single-order repair left /MA10 or /CS1- open. |
| StickHub, +1V8 U1-25 ↔ U1-28 | The U1-28 explanation identifies six forward and six reverse cells on +3.3V. The differential study found a route between these pads with legal widths. |
| StickHub, +1V8 U1-28 ↔ C13-1 | The C13-1 explanation also identifies six forward and six reverse cells on +3.3V. The previous single-order corner experiment lost one connection. |

For a bounded regional trial, compare all net deficits and the native DRC against the control after each accepted change. Restore the original copper after a losing attempt. The earlier comparisons establish individual routes under specific copper configurations. Routing every connection on either board still requires a new experiment. The targets are 200/200 on interf_u and 226/226 on StickHub.

## Provenance and verification

The [primary run](https://github.com/lfarrand/hyperroute/actions/runs/45264939280) used KiCad 10.0.8. Workflow driver `b18a368` compared main `07d9e03` and candidate `5e86ae6`, with classifier `3383e1f` on the separate explained run. [The primary results](step18-primary.json) contain the full pins, artifact IDs, byte lengths and SHA-256 digests, eight native comparisons, 11 previous clear endpoints and the four replayed regression results. The three ZIPs in [the primary evidence directory](step18-primary/) are the original downloads, verified against the Actions artifact digests. Extract each separately. The plain arms' `full.txt` and `regression.txt` retain the actual gate output.

## Supplemental adjudication and 1 vs 8-worker verification

The [supplemental workflow](https://github.com/lfarrand/hyperroute/actions/runs/45271718707) (driver `a10b241`, scorer `b4fa519`, KiCad 10.0.8 on `ubuntu-24.04`) completed with conclusion `failure`. All four producer jobs succeeded (`recovery (control)`, `recovery (reserve)`, `target (kit-dev-coldfire-xilinx_5213)`, and `target (video)`), and `adjudicate` completed assembly and uploaded `step18-adjudication`. Every artifact was downloaded and verified against its GitHub Actions SHA-256 digest.

- **Failure classification: strict scorer rejection only; zero instrumentation or evidence defects.** `adjudicate` failed exclusively because `check_reserve.py ... --require-pass` returned exit code 1 for the rejected 20M/16M reserve candidate. Its three blocking failures are all `video` policy rejections: `reserve_full` expansion ceiling (`752,550,139` vs `715,031,871`, `+5.2471% > 5%`), `KiCad routed floor` (`1352/1458 < 1357`), and `clear pads remain` (7 clear pads). `control_regression`, `control_full`, `reserve_regression`, `determinism`, and `target_determinism` all passed with zero failures. No defect blocked captured data, so no replay or rerouting of the rejected policy was run.
- **Recovered synthetic rule-board receipts.** Both `recovery` jobs rebuilt their pinned commits (`07d9e03` and `5e86ae6`), matched every field of the primary `rules.json` on `StickHub-rules` (`197/226`, `10,401,143` exp), `complex_hierarchy-rules` (`112/112`, `1,443,483` exp), and `pic_programmer-rules` (`125/125`, `5,057,603` exp) with zero new DRC violations, matched control and reserve DSN/SES bodies across all three boards, and bound the primary `determinism.json` (all 8 small + rule boards `ok: true`, `failures: []`) to the actual recovered `.ses` files.
- **Actual 1 vs 8-worker sessions on coldfire and video.** Both target jobs ran one pinned Linux Release executable of `5e86ae6` (`reserve-executable`, binary SHA-256 `53a6bbb3df742c9f750f1284105af2f0423972e417fff93a6a8eafbaba725535`), the exact same `.dsn` bytes as the primary capture, and matched project rule options (`--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`, `pour_nets = []`) under `--max-scratch-mb 8192`.

| Board | Primary capture (`45264939280`, default 2048 MiB scratch) | Supplemental runs (`45271718707`, `--max-scratch-mb 8192`) | Full `.ses` SHA-256 (all 5 runs identical) |
|---|---|---|---|
| `kit-dev-coldfire-xilinx_5213` | `workers = 2`, KiCad `518/534`, 0 new DRC, `527` routed, `199,372,279` exp, `17,392` searches | `scored` (`8w`, KiCad `518/534`, 0 new DRC), `1t` (`1w`), `8t-a` (`8w`), `8t-b` (`8w`); all `exit = 2`, `stopped_early = false` | `4e8eb8d3eceaeb493b1ba4b2f5e78595ed84b0d6d1ca793dfcad338c47409f95` |
| `video` | `workers = 2`, KiCad `1352/1458`, 0 new DRC, `1365` routed, `752,550,139` exp, `39,200` searches | `scored` (`8w`, KiCad `1352/1458`, 0 new DRC), `1t` (`1w`), `8t-a` (`8w`), `8t-b` (`8w`); all `exit = 2`, `stopped_early = false` | `bb19d60885f82e6226e615a024be72f399ca4abefc711f64b864cde278b5de17` |

- **Measurement boundaries (what was and was not proved).**
  - **Scratch cap boundary:** Default `max_scratch_mb` is `2048` MiB (which caps `video` below 8 workers) and the primary `ubuntu-24.04` runner defaulted to `workers = 2` on all eight demos. Actual 8-worker execution is proved only under `--max-scratch-mb 8192`, with byte-for-byte `.dsn`, `.ses`, phase-work, note, and KiCad-score equivalence back to the primary default-scratch 2-worker capture.
  - **Original vs supplemental boundary:** Primary `45264939280` produced the plain 8-demo control/reserve runs, the explained reserve run, `rules.json`, gate transcripts, and default 1-vs-2-thread small/rule determinism. Supplement `45271718707` rebuilt `07d9e03` and `5e86ae6` on Linux to recover the three rule-board `.dsn`/`.ses` pairs and run the 1-vs-8-worker target checks on the reserve arm only. It did not re-run 8 workers on control (`07d9e03`) or on the six smaller demos.
  - **Platform, speed, and corpus boundary:** All primary and supplemental runs are hosted Linux (`ubuntu-24.04`) functional checks where 8 worker threads oversubscribe hosted runner vCPUs. They do not prove Windows/PC cross-platform determinism for the rejected candidate, do not measure PC timings or parallel speedup, and do not include the 21-board KRT suite.
- **Filed receipts and offline replay.** [step18-result.json](step18-result.json) is the exact `result.json` emitted by `adjudicate` (22,670 bytes, SHA-256 `a06fe81bf2b8490c829c38edfaeeae3cc8b95ea8570ff3ae16cd9c7c2f8a9a05`). [step18-supplement.json](step18-supplement.json) records all six artifact IDs, byte lengths, GitHub SHA-256 digests, job conclusions, failure classification, and binary SHA-256. The four unique non-binary supplemental archives are stored in [the supplemental evidence directory](step18-supplement/) (`reserve-executable` and the duplicated `step18-adjudication` bundle are retained by Actions receipt rather than checked into Git). `test_reserve.py` verifies all seven filed ZIP digests and replays `check_reserve.py` offline against the assembled archives to reproduce `step18-result.json` byte-for-byte.
