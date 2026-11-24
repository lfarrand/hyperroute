# Item 38, saved-input checks, 2026-11-23

[saved-inputs.json](saved-inputs.json) gives the counts and hashes of each route report,
routed DRC, routed PCB and DSN read on Lee's PC. No router ran to make this file.
Each group comes from a separate capture.

- `demos` and `boards` came from `D:/hr-krt-9557422-2026-11-23/{demos,boards}`,
  executable source `9557422`. All 8 demos and all 21 KRT boards were inspected. The reports
  have per-net deficits and omit pad explanations. Of 172 demo edges, 40 touch off-board
  multichannel pads and KiCad excludes 40. The other 132 have indeterminate causes.
  On KRT the 1,772 edges all have indeterminate causes. Glasgow's DRC identifies 499
  of KiCad's 767 open connections. The other 268 rows have no endpoint identity.
- `item24` came from the six saved board folders under `D:/hr-item24/study_out/hyperroute`.
  Of 176 explained pads, 44 are off-board pads on multichannel. The 132 remaining explanations
  matched 132 DRC edges. Multichannel accounts for another 40 DRC edges, each with an
  off-board endpoint. This capture already includes the coldfire reader fix.
- The original evidence is in the [2026-11-22 sweep](../2026-11-22_completeness-gaps/README.md).
  The regression reads the raw default explanations, the saved per-pad geometry, the
  off-board inventory and the KiCad scores. The old archive retains coldfire's extra DRC
  endpoints and the written diagnosis from the isolated reader check. Its route JSON omits
  that warning. The test checks the recorded extra edge; an old JSON report by itself
  cannot establish that the reader lost a pin.

Run `python3 tools/gap_report.py FOLDER --json gaps.json` with KiCad's Python on any of the
saved board directories, or run the historical replay with
`python3 tests/python/test_gap_report.py HistoricalSweep` from the repository root.

## Fresh eight-demo PC record

[PC record 0007](../../history/pc/0007_2026-11-23_item-38-explained-demo-gaps_9557422.json)
was made on Lee's Ryzen 9 9950X3D2, Windows 11 Pro, KiCad 10.0.8 and Clang 23.1.6.
The benchmark and scorer were at `3383e1f`. The executable was built from `9557422`
(SHA-256 `914ff115f9f834ce68a8869dfa32e9cb18bc250fdac64b4211a26a4cad3d8fbb`).
Only documentation and evidence changed between that source and item 37's merged `5e8046b`.
The command used KiCad's Python in the item 38 checkout:

```text
python tools/bench.py --demos --router hyperroute=D:/hr-krt-9557422-2026-11-23/build/hyperroute.exe --explain-unrouted --route-timeout 1200 --out D:/hr-item38-2026-11-23/capture --json D:/hr-item38-2026-11-23/run.json --md D:/hr-item38-2026-11-23/run.md -- --large-pages --threads 32
```

The [capture archive](explained-pc.zip) contains the original benchmark JSON and all eight
sessions, router reports, DRC endpoint lists and classified reports. `inputs.json` identifies
the installed board, project rules and DSN body used for each run. `verified.json` gives each
board's session hash, KiCad score, classification and additional export-phase expansions.

All eight DSN bodies (excluding the output path header) and sessions match the preceding
plain PC capture at `9557422`. The routed counts, KiCad scores and expansions in each phase
other than export match. No board added a DRC violation. Post-route explanation searches
contribute expansions during export, so this explained record has its own settings and the
plain-run expansion baselines still apply to the gate.

| board | on-board open | excluded | classification |
|---|---:|---:|---|
| ecc83-pp | 0 | 0 | complete |
| interf_u | 2 | 0 | two congestion, with two and three blocking nets |
| pic_programmer | 0 | 0 | complete |
| StickHub | 2 | 0 | one fine pitch, one congestion with one blocking net |
| multichannel_mixer-unrouted | 0 | 40 | all 40 raw DRC edges have an off-board endpoint |
| complex_hierarchy | 0 | 0 | complete |
| kit-dev-coldfire-xilinx_5213 | 17 | 0 | ten fine pitch, six reverse only, one clear path |
| video | 111 | 0 | 71 fine pitch, 29 reverse only, ten clear paths, one congestion with one blocking net |

Every one of the 132 on-board edges has a unique router explanation. Of these, 11 are clear
paths, 35 reverse only, 82 fine pitch and four congestion. Off-board pad explanations from
the old item 24 capture above are counted separately from this post-item-36 run.
