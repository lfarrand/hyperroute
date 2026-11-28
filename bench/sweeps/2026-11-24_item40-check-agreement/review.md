## Independent review, 2026-11-24

Candidate 3b1595f plus main 0b69221 and evidence branch ae96ffc. The review restored the reverted change and its tests on that base.

**High, fixed.** A long segment appeared in its starting block only. Both point and segment queries missed a crossing in its middle. All four test variants failed before the fix. Long segments now receive a separate key and each query covers its full span. Ordinary A* paths use adjacent nodes. The regression covers sparse steps, which the stamp API also accepts.

**Open, routing quality.** The base left /DONE U9-L11 and /MA10 U9-C9 open on interf_u. Head closes both but leaves /MA15 U9-F1 and two /PC-A3 connections open. The three diagnostic paths hit 41, 16 and 33 forward conflict cells. /MA13, /MA3, /MD1 and /MD2 obstruct /MA15. VCC and /PC-A10 obstruct U9-K2. Six repair rounds returned the same 197 routes and 27,360,430 expansions as three. Recovery needs a different legal path or a move of blocking copper. The search does not prove that the board is unroutable.

**Open, video.** The saved profiles give 15 passes on base and 38 on head. The extra passes keep improving the negotiated result. With explanations enabled, the default gains 77 KiCad connections for 424,652,886 more expansions. A diagnostic 15-pass cap gains 68 for 55,807,606 fewer expansions. The last nine connections cost 480,460,492 expansions in this comparison. With explanations disabled the default estimate is +61.6% (715,031,871 to 1,155,191,243). The +5% limit fails on either comparison.

**Index life.** The routing thread removes a net's index when it removes its stamp and rebuilds it when it stamps the accepted connections. It unmarks batch members before the pool starts and stamps the results after workers return. The stamped flag short-circuits reads of the active nets. Speculative replicas own their own stamps. Pull-tight changes exported geometry after search and the final verifier checks the exported result. Pad, existing copper and board-edge tests stay on the static obstacle path.

### Reproduction

Four independent default runs per thread comparison used the saved DSNs with the KiCad project floors, at 1, 2 and 8 threads (12 routes total). An initial run without project floors was discarded. All three sessions were byte-identical within each board. They matched the original session after its filename line. Fresh KiCad 10.0.8 imports and DRC of those matching sessions gave the counts below. Video used the saved session for DRC and its saved profile for expansions.

| Board | KiCad base → head | New DRC | Default expansions | Threads checked |
|---|---:|---:|---:|---|
| pic_programmer | 125 → 125 / 125 | 0 | 5,496,594 | 1, 2, 8 |
| StickHub | 224 → 224 / 226 | 0 | 3,178,894 | 1, 2, 8 |
| interf_u | 198 → 197 / 200 | 0 | 27,360,430 | 1, 2, 8 |
| coldfire | 517 → 532 / 534 | 0 | 107,913,465 | 1, 2, 8 |
| video | 1347 → 1424 / 1458 | 0 | 1,155,191,243 (derived) | saved session |

### Gate rows to confirm with the PC records

The earlier table includes searches performed by --explain-unrouted during export. Gate runs omit them. These rows subtract the export-phase expansions from the saved totals. The four direct default runs above confirmed the calculation. Keep each existing cloud seconds value.

| Set | Board | Router floor | KiCad floor | Expansions |
|---|---|---:|---:|---:|
| default + full | ecc83-pp | 20 | 20 | 51,955 |
| default + full | complex_hierarchy | 112 | 112 | 1,012,942 |
| default + full | pic_programmer | 125 | 125 | 5,496,594 |
| default + full | StickHub | 231 | 224 | 3,178,894 |
| default + full | interf_u | 197 | 197 | 27,360,430 |
| full | multichannel_mixer-unrouted | 160 | 160 | 3,076,371 |
| full | kit-dev-coldfire-xilinx_5213 | 541 | 532 | 107,913,465 |
| full | video | 1437 | 1424 | 1,155,191,243 |
| default | pic_programmer-rules | 125 | 125 | 5,135,426 |
| default | complex_hierarchy-rules | 112 | 112 | 1,066,164 |
| default | StickHub-rules | 223 | 216 | 11,190,295 |
| escape-planner | kit-dev-coldfire-xilinx_5213 | 543 | 534 | 222,967,442 |

Release CTest passed all 307 tests. The option check found all 61 options and the brief checks passed. No benchmark records or gate constants changed. Timing is to be measured on the PC.
