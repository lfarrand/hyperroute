# Local pad clearance evidence

The six named native tests passed without skips on Windows in KiCad 10.0.8 at 8eb85e77bea8d00c4eeea798486ce972e0159a0c. See native-tests.json and native-tests.log. These tests inspect real export and DRC results and do not route the production boards.

| CI run | #100 source | #98 integration | Scope and disposition |
|---|---|---|---|
| [45238606374](https://github.com/lfarrand/hyperroute/actions/runs/45238606374) | 18a7769 | c8a5a89 | ulx3s, cancelled while queued; no matched routing evidence |
| [45240311918](https://github.com/lfarrand/hyperroute/actions/runs/45240311918) | 65a7d82 | c8a5a89 | ulx3s, cancelled while queued; no matched routing evidence |
| [45241374105](https://github.com/lfarrand/hyperroute/actions/runs/45241374105) | 8eb85e7 | c8a5a89 | esp_prog and ulx3s, baseline 5e8046b, standalone candidate and original integration |
| [45242083096](https://github.com/lfarrand/hyperroute/actions/runs/45242083096) | 8eb85e7 | 5d0fa82 | esp_prog and ulx3s, updated integration only, workflow f85fe32 |

fb38548 added only a paired native DRC test. 65a7d82 subsequently raised the reader ceiling to the full signed 32-bit KiCad nanometre range. 8eb85e7 added the esp_prog and case2 acceptance tests and fixtures. The routing implementation at 8eb85e7 is identical to 65a7d82.

At #98, 5d0fa82 changed how a bare pin alias resolves when every physical copy is explicitly assigned. Its combined tree with 8eb85e7 is 7f879a11b64ad8b24e513ba0552c46d0e135d4f6. The follow-up job reuses the same baseline and standalone candidate in run 45241374105, and writes its actual checkout, merge parent, tree, workflow revision, DSN, SES, native DRC and routing counts to its artifact. A queued or cancelled run supplies no routing result.
