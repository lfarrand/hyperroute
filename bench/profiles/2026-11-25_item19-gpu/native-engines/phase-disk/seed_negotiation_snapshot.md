# Earlier occupancy snapshots on video negotiation

Applying the current batch’s rip-ups privately leaves 1,867 of 6,276 selected negotiation windows with an untouched occupancy footprint one batch ahead. These windows account for 11.296–12.072 s of exclusive suffix work on the six original StudyPC clock traces. At eight batches ahead, 416 windows qualify, accounting for 0.825–0.884 s. Each time is the sum of qualifying suffixes within one trial. Savings would also depend on producing and consuming the result before its deadline. [Per-window counts and original clocks](seed_negotiation_snapshot_windows.csv) · [Totals by mode, pass and trial](seed_negotiation_snapshot_horizons.csv)

| Batches earlier | Selected windows without a source | Untouched using raw snapshot | Untouched with private rip-ups | All negotiation windows untouched after private rip-ups | Selected suffix time after private rip-ups, six-trial range |
|---:|---:|---:|---:|---:|---:|
| 0 | 0 | 342 | 6,276 | 19,225 | 53.695–57.656 s |
| 1 | 0 | 93 | 1,867 | 7,525 | 11.296–12.072 s |
| 2 | 0 | 74 | 1,271 | 5,608 | 6.780–7.220 s |
| 4 | 1 | 36 | 781 | 4,029 | 2.699–2.867 s |
| 8 | 5 | 20 | 416 | 2,865 | 0.825–0.884 s |

The source state is immediately before batch B−H rips up its old routes. Demand is the actual search in batch B. The private case assumes the consumer can reproduce every rip-up of B locally and exactly. It still counts all intervening older batches and any current-batch commits visible before demand. A missing earlier batch has blank counts. The horizon follows the global batch order across passes. Every selected window with an untouched footprint at H≥1 had a source in its own pass. H=0 is a consistency check. [Counts for all 19,225 negotiation windows](seed_negotiation_snapshot_windows.csv)

## What a tile intersection measures

Every nonempty stamp operation recorded its unique 8×8 layer tiles from the exact and margin stamp cells. Each search recorded its rectangular bounds grown by the router’s six-cell read reach and clipped to the grid. For each horizon, the analysis counts distinct stamped tiles in that box on all four layers. A tile touched repeatedly contributes once. The private case removes only the current batch's initial rip-ups from the version history. An earlier write to the same tile still counts. The capture covered 9,120 stamps, 4,254,111 stamp-to-tile entries and 2,619 negotiation batches in 15 passes. [Instrumented source generator](seed_negotiation_snapshot_patch.py) · [Ledger totals](seed_negotiation_snapshot_counts.json)

An intersection identifies a tile a version check would invalidate. A write can land outside the cells a search actually reads within that tile, and later writes can restore an earlier value. Measuring changed values would require comparing the values read at both epochs. Zero intersections certifies an unchanged stamp footprint under the stated private-rip-up assumption. Reusing a search would also require matching its history costs, search inputs and other mutable state. [Analysis](seed_negotiation_snapshot.py)

## StudyPC qualification

One hidden-console run used the pinned video export, one router worker, large pages, a Ryzen 9 9950X3D2 and the Radeon RX 9070 XT (gfx1201). The native price worker submitted 7,164 batches and consumed 32,466,317 results. Those asynchronous counts can vary between runs. All 22,410 ordered fine search windows and their pop digests matched, as did the complete logical report including 37,011 searches and 715,034,267 expansions. The session matched the prior StudyPC HIP session byte for byte and the original scalar session after excluding the two filename header lines. Fresh KiCad 10.0.8 import on StudyPC found 1,347/1,458 routed, 111 open, zero DRC violations, 5,371 tracks and 707 vias. [Archive with process, output, input and import records](studypc-negotiation-snapshot.zip)

The guards waited for independent KiCad work before routing. The route and import guards were clear, and the route samples contained one owned router. The owner had exited at the 13:27:38 UTC census on 28 November 2026. The instrumented process took 172.214 s, including 110.245 s in negotiation and 29.245 s in second chance. This single video diagnostic establishes the footprint counts. The six suffix-time columns come from the earlier StudyPC clocks. [Original timing analysis](seed_deep_transfer.md)

## Reproduce

Run these from this directory in the checkout with Python 3 and NumPy. The verifier reopens the original source and scalar fixtures, reapplies the instrumentation, checks archived file hashes, validates the captures, and regenerates both CSVs for byte comparison.

```sh
python3 -B seed_negotiation_snapshot_test.py
python3 -B seed_negotiation_snapshot_verify.py
```

The ZIP’s SHA-256 is `02e0044a71ff3ca8c965e3c185204b8ae986e603d7a640b60b364cbe5adda6fc`. It holds the original Windows ledger, report, SES, ordered search log, 24 sets of sampled native captures, imported board, source payload and build pins. Its download manifest also records the three shared runtime DLL hashes. The full instrumented source and same-export board, project and DSN are inside `candidate.tar.gz`. [Archive verifier](seed_negotiation_snapshot_verify.py) · [Regression tests](seed_negotiation_snapshot_test.py)
