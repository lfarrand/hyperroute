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

The [primary run](https://github.com/lfarrand/hyperroute/actions/runs/45264939280) used KiCad 10.0.8. Workflow driver `b18a368` compared main `07d9e03` and candidate `5e86ae6`, with classifier `3383e1f` on the separate explained run. [The primary results](step18-primary.json) contain the full pins, artifact IDs, byte lengths and SHA-256 digests, eight native comparisons, 11 previous clear endpoints and the four replayed regression results. The three ZIPs in [the evidence directory](step18-primary/) are the original downloads, verified against the Actions artifact digests. Extract each separately. The plain arms' `full.txt` and `regression.txt` retain the actual gate output.

The original archives cover the counts and failures above. The [strict supplement](https://github.com/lfarrand/hyperroute/actions/runs/45271718707) reuses those arms, binds the synthetic sessions to the scores, and checks actual one/eight-worker determinism on both large boards. Its separately persisted verdict uses `check_reserve.py --require-pass` at `b4fa519`. The primary record makes no claim about the supplemental worker results. This screen contains no PC timings or 21-board KRT qualification.
