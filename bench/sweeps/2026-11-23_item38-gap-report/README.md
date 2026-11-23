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
