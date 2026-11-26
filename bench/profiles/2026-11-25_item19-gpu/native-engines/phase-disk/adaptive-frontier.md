# Which video searches a device frontier has to support

A complete M4 Pro video route recorded the active search rules and the heuristic at each accepted fine pop. Every one of the 22,410 window identities, counts and full ordered key digests matched the earlier independent video trace. Scalar copper and every non-time phase and work field matched. A fresh KiCad 10.0.8 import reproduced 1,347 routed connections and zero new violations. [Full route, mode records, pins and totals](m4-window-modes.zip) · [KiCad import](m4-window-modes-kicad.json) · [Trace instrumentation](window_modes.py) · [Window reconciliation](mode_coverage.py)

| Video fine-search work | Negotiation | Second chance |
|---|---:|---:|
| All accepted pops | 498,241,676 | 62,970,539 |
| In windows over the live prototype's 524,288 layer-cell limit | 311,265,996 (62.47%) | 56,741,032 (90.11%) |
| In soft, single-cell, four-layer windows with a fixed heuristic and no neck-down | 496,834,200 (99.72%) | 0 |
| In that last group, inside the four live size bands and predicted long before entry | 137,580,262 (27.61%) | 0 |
| With only the goal-box heuristic active | 498,241,676 | 4,436,351 |
| With the first adaptive field active alone | 0 | 27,985,959 |
| With both adaptive fields active | 0 | 30,548,229 |

The entry prediction uses only the last completed search for the same net, phase family and bounds. Its row counts all qualifying windows before the prototype's one-per-size-band sampling cap. The fixed-heuristic search covers most negotiation work if it can handle larger windows, but it cannot start any second-chance window under its present rules. All 58,534,188 second-chance pops after the first 8,192 in each window occurred with an adaptive field active. Roughly half of that suffix used both fields. These are expansion counts. The queued StudyPC window clocks measure the elapsed seconds covered by each opportunity.

## Using Metal to rebuild a live second-chance frontier

The next diagnostic selected the first successful, nonempty large-window rebuild in each combination of hard or penalised routing and first or second heuristic activation. The host retained the queue, dropped expanded entries and sorted unique node IDs in its usual order. It passed Metal the pending nodes' costs and goal-box estimates, raw corner distances and generation tags, and the fine-field samples when active. The shader evaluated the coarse and fine bounds and the replacement priorities. The CPU compared each returned binary32 value to the original lookup, then used the device result to reinsert each finite entry. [Router integration](live_rekey_fields.py) · [Metal kernel](rekey_fields.metal) · [Buffer layout](rekey_fields.hpp) · [Metal submission](rekey_fields.mm)

| Routing mode and activation | Video window | Net | Layer-cells | Pending priorities recomputed and reinserted |
|---|---:|---:|---:|---:|
| Penalised, first field | 19,903 | 331 | 16,274,180 | 5,848 |
| Penalised, second field | 19,903 | 331 | 16,274,180 | 81,592 |
| Hard, first field | 19,932 | 340 | 661,716 | 416 |
| Hard, second field | 20,231 | 246 | 1,347,632 | 7,949 |

All 95,805 returned estimates and priorities matched bit for bit. Each selected frontier contained only finite results. An independent binary32 reader reopened every raw query and reply. After consuming the device priorities, the complete video route reproduced all 22,410 ordered streams, the scalar session and all non-time work. Its fresh KiCad import matched scalar. [Actual Metal inputs and outputs, metallib, full route and pins](m4-live-rekey-fields.zip) · [Independent field check](rekey_field_check.py) · [Fresh KiCad import](m4-live-rekey-fields-kicad.json)

The GPU handled only the priority rebuild. The host still gathered one 64-byte record per pending node, computed the octile term, built the heuristic fields and ran fine expansions. The largest dispatch required 5,221,888 input bytes for a window containing over 16 million layer-cells. A resident frontier could consume the same field semantics after activation and reuse shared corners. Its StudyPC measurement must charge for maintaining the fields, moving state, dispatch and completion.
