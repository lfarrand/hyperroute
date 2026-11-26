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

The entry prediction uses only the last completed search for the same net, phase family and bounds. Its row counts all qualifying windows before the prototype's one-per-size-band sampling cap. The fixed-heuristic search covers most negotiation work if it can handle larger windows, but it cannot start any second-chance window under its present rules. All 58,534,188 second-chance pops after the first 8,192 in each window occurred with an adaptive field active. Roughly half of that suffix used both fields. These are expansion counts. Six complete StudyPC routes measure the elapsed time in both modes. [Window clocks](studypc-window-clocks.md)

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

## Forecasting soft-via occupancy in a later search

Four large video searches used a live Metal forecast. For each phase and net parity, the audit took the first eligible pair with the same net and clipped bounds, a prior search above 8,192 accepted pops, and more than 524,288 layer-cells. The first search recorded the sites where the router actually needed a soft-via disk maximum. At entry to the later search the host gathered the **current** occupancy of those 8×8 tiles with a five-cell halo. Metal recomputed the 89-cell maximum for every predicted site in one dispatch per search. The ordinary geometry and cache gates still controlled whether the router asked for an answer. At each hit the router checked the scalar value and used the device value. [Selection and integration](demand_disk.py) · [Packing and consumption](demand_disk.hpp) · [Metal dispatch](demand_disk.mm)

| Later video search | Prior sites predicted | Actual requests | Device answers used | Used answers changed since prior search | Extra requests covered by the same tile inputs in offline replay | Buffer bytes |
|---|---:|---:|---:|---:|---:|---:|
| Negotiation pass 3, net 83 | 6,259 | 5,310 | 5,288 (99.6%) | 1,728 | 21 | 149,374 |
| Negotiation pass 3, net 340 | 14,087 | 47,439 | 13,882 (29.3%) | 11,503 | 2,676 | 277,990 |
| Second chance, net 340 | 39,497 | 40,628 | 39,475 (97.2%) | 0 | 965 | 736,954 |
| Second chance, net 331 | 148,148 | 927,582 | 147,345 (15.9%) | 0 | 7,436 | 2,706,244 |

Buffer bytes count the inputs, eight bytes of dispatch parameters and the output. The M4 used shared memory. The large net 331 search reached 4,794,823 fine pops. Even computing every centre in the tiles already supplied would have answered only 154,781 of its 927,582 requests (16.7%). Reusing a prior maximum without checking current state would also have produced 13,231 wrong answers in the two negotiation searches.

The independent reader reconstructed the disk offsets and tile addresses, checked all 207,991 device maxima and every forecast hit, and evaluated each additional covered request from the original tile words. The complete route matched the scalar session, every non-time work and phase field, and all 22,410 ordered window digests. The fresh KiCad 10.0.8 import matched scalar with 1,347 routed connections and zero new violations. [Raw dispatches, route, source and image pins](m4-demand-disk.zip) · [Binary verifier](demand_disk_check.py) · [KiCad results](m4-demand-disk-kicad.json)

This is a correctness diagnostic on four windows. The original StudyPC profile attributed 6.2% of negotiation and 7.2% of second-chance active samples to the disk-maximum line. Even perfect coverage of that loop is too narrow to explain a 50% phase reduction. A device frontier needs to serve newly reached sites from current pricing and legality data, keep the ordered queue with the neighbour expansion, and handle the adaptive heuristic in second chance. The StudyPC clocks give a separate time allowance for integration after subtracting nested coarse work. [Elapsed budgets](studypc-window-clocks.md)

## How often an entire fine search repeats

Reopening the 22,410 original video window digests gives a bound on replaying an entire earlier stream of accepted priorities and node IDs. For each search, look back only within its phase family for the same net and clipped bounds. An exact match requires the same pop count and SHA-256 digest of the complete ordered 64-bit keys. Empty windows contribute zero pops. The last column allows an oracle to choose *any* earlier matching stream, even when intervening searches differed.

| Video phase | Fine pops | Pops with previously seen net and bounds | Pops identical to most recent stream | Pops identical to any prior stream |
|---|---:|---:|---:|---:|
| Negotiation | 498,241,676 | 441,522,051 | 3,788,386 (0.76%) | 4,257,832 (0.85%) |
| Second chance | 62,970,539 | 30,850,383 | 1,713,300 (2.72%) | 1,714,009 (2.72%) |

In negotiation, 5,111 of 19,225 nonempty windows repeated some earlier stream. They accounted for less than 1% of fine expansions. In second chance, 84 of 1,143 nonempty windows repeated. A real router would also need an entry-time proof that conditions still yield the same path, work and side effects. The figures leave open partial reuse within a search. Accelerating fresh expansions addresses a much larger population in both phases. [Counts for each of the 15 passes and second chance](video-repeat-windows.json) · [Reader](repeat_windows.py) · [Original full trace](../indexed-search/m4-video-batches.zip)
