# Item 394. Pad layers and curved copper in the reader without SWIG

The baseline is `c1cbf41b`. The tests ran on synthetic boards in Ubuntu with KiCad 10.0.9. The PC was in use. There is no timing comparison.

## Pad groups

[The test cases](../../../tests/python/test_no_swig_harness.py) put two pads on net N with no other isolated copper. One open connection in KiCad means two groups. The live test compares the count from `pcbnew` with the expected count. The Python check compares both the open count and the number of pad groups with that expectation.

All 92 results agree now, including an independent run of `kicad-cli pcb drc` on each case. Before the change 40 counts were wrong and 16 cases stopped at a missing curve outline. [The measurements](contacts.json) give each result. Each of the 23 cases runs on both faces in both file formats, with B.Cu numbered 31 and 2.

- A plated pad reaches the inner track even when the pad lists only F.Cu or F&B.Cu. Without a plated barrel the first layer in the physical stack is the only contact. Copper on another layer stays in the board geometry. A netted DSN pin uses only the contact layer and the other copper becomes an obstacle.
- A 0.2 mm track arc from (15, 0) through (17, 2) to (19, 0) passes a square 1 mm pad at x = 17 mm. KiCad uses the first side within reach, starting at the top. Its nearest points must coincide. At 0.30 mm penetration the pad connects. At 0.10 mm the first side has a partial overlap and the pad stays open. At 0.05 mm it connects again. Contact by the stroke alone and a 0.05 mm clear gap both stay open. This rule applies only to connectivity.
- A custom pad has a stroked arc from (0, 0) through (2, -2) to (4, 0). The tests check the end, the stroke and a gap. A second arc on a pad turned by 30 degrees checks the bend, zero width (KiCad uses 0.1 mm) and a pad on the chord. The DSN check measures the end of the turned stroke.
- A cubic copper drawing connects at its bend, not across its chord. The tests check the width, a gap, the keepout and a footprint curve turned by 90 degrees. Curves use the reader's bounded polygon approximations. A drawing with three control points still stops the count.

At the same point on the turned custom arc, a track connects and a square pad stays open. The first side of that square overlaps the stroke. The check now uses the arc for contact and the stroked chords for the DSN and bounding box. These cases do not establish exact agreement for every marginal contact or every custom pad.

A separate `pcbnew` check repeated all five arc depths with the square turned 90 degrees. It also turned the four Bézier cases by 90 degrees, from (x, y) to (y, −x), and put the track of the nonplated pad on F.Cu. The 40 additional cases on both faces and both numberings agreed on the open count and pad groups. The last two arrays in the measurements give these results.

## Public board exports

[The export comparison](exports.json) uses the 134 public file names of item 389. For each file, both readers stripped the board and exported a DSN using the project's hole clearance. The two SHA-256 columns give the shared hashes where both readers succeeded. All 126 pairs of stripped boards and DSNs were byte-identical. The same eight fuzz inputs failed in both readers with the recorded errors.

The comparison used `c1cbf41b` and `9d6483a0`. The latter contains all the export changes. The later change to custom arc contact affects only the parts used to group copper. It leaves the exported paths and polygons intact.

All eight demos and 21 KRT boards have identical default routing inputs. This item changes no router code or project rules. No changed default input needed a route comparison. This is evidence of input identity. It does not measure the sessions or DRC of a fresh 29-board run.
