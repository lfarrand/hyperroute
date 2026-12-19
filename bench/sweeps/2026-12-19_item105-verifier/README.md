# Item 105. Verify the Copperhead microboards

19 December 2026. Base `345e854065459c87177bf5655d20284677697cb6`.
Windows, MinGW GCC 16.2.0, Release. Both `kicad-cli` and `pcbnew` reported 10.0.9.
The PC was in use. This check used the three [saved sessions](../2026-12-17_item105-copperhead/README.md).
It did not run the router or measure speed.

## Repeat the check

Build `kr_tests`. Set `KR_TESTS` to its absolute path and `KR_REQUIRE_LIVE` to `1`.
Run this command from the repository root with KiCad's Python interpreter.

```text
python tests/python/test_copperhead.py -v Provenance Verification Intent Routes.test_native_session_replay
```

The [Python tests](../../../tests/python/test_copperhead.py) read the independent expectations.
The [C++ probe](../../../tests/test_copperhead.cpp) gets a board and a rule.
It has no access to the expected results. The manifest covers 83 source files.
The Apache 2.0 license, notice, fixtures and KRT suite did not change.

## Repeat the clearance check

The test exports a DSN, imports the saved session into a copy and runs KiCad DRC.
It checks the same copper against the native pads and the DSN pads.
The two reports must agree on all fields, including connectivity.

| Board | Open before import | Open after import | DRC errors before / after | Extra reports with square corners | Extra reports with native corners |
| --- | ---: | ---: | ---: | ---: | ---: |
| completion | 14 | 0 | 0 / 0 | 0 | 0 |
| four-layer | 14 | 0 | 0 / 0 | 4 | 0 |
| six-layer | 21 | 0 | 0 / 0 | 2 | 0 |

The old adapter enclosed each rounded pad in a rectangle.
The [independent gap measurements](../2026-12-17_item105-copperhead/corners.txt)
show the six tracks that pass the 210 µm limit at the corners.
A control sets the radii to zero. The same six net pairs must fail again.

The verification adapter uses one outline per pad and layer.
A trial with two bars and four disks gave six reports for one short.
The new outline uses 64 tangent intervals per quarter circle.
At a radius of 500 µm, the maximum excess is less than 0.038 µm.
This approximation can flag a gap within that distance of the limit.
The routing adapter keeps its original rectangular envelope.

## Check the fixture rules

- **Attachment.** Measure from both capacitor pads to all specified target pads.
  The LDO input gap is 0.725 mm. It passes at 0.725 mm and fails at 0.724 mm.
  The two output pads have the same number. The nearest gap is approximately 13.316 mm.
  Only C2 fails the 3 mm limit. The separate supply audit still measures pad centers.
- **Separation.** The nearest courtyard boxes belong to U1 and U2. The gap is 1.1 mm.
  The intent report names this pair. The placement check still lists all four pairs below 10 mm.
- **Spread.** Use the 8 mm limit in the crystal intent file. The fault description says 4 mm.
  C2 is 12.53 mm from U1. The controls pass at 8 mm and fail at 8.001 mm.
- **Congestion.** Count the net boxes in each 2 mm cell. At a pitch of 0.45 mm,
  peak demand is 18. The two-layer case has capacity 8 and 110 cells above capacity.
  The six-layer case has capacity 24 and no cells above capacity.

The [upstream metric](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/verify/metrics.ts)
counts cells. To identify a component, the test adapter selects the part with the most distinct
nets in those cells. This selects J2. A copy with the reference J9 must report J9.
This rule applies to these fixtures only. It does not establish the cause of congestion on another board.

## Local checks

All 14 tests in the command above passed with no skips.
The adapter and net audit passed 11 C++ cases with 798 assertions.
The 46 brief checks and 22 KRT checks passed.
Of the 49 tool checks, 48 passed. One needs a shell script as an executable and skipped on Windows.
The fresh routing test remains in the KiCad CI job.
