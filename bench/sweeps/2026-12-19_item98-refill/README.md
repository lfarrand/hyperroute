# Item 98. Open connections after a zone refill

I used KiCad 10.0.9 on Windows and the four saved sessions from the
[18 December tests](../2026-12-18_item98-pour-layer-cost/README.md).
All four sessions and all four original DRC reports matched the recorded SHA-256 values.
I imported each session into a copy of its board and refilled the zones.
The CLI and the Python module gave the same open counts. I did not run the router.

| Board | Automatic cost | Open before the local repair | DRC errors other than opens |
| --- | --- | ---: | ---: |
| ColdFire | Off | 25 | 0 |
| ColdFire | On | 9 | 0 |
| Video | Off | 141 | 0 |
| Video | On | 18 | 0 |

The saved video board with the option on gave 11 opens before a fresh refill.
It gave 18 after refill. Do not use the old fill to check a new session.

## The signal on video

The control connected RR5-4, U11-109 and U24-11 on `/X_IRQ`.
With the option on, U24-11 had no track. The other two pads were connected.
The router reported the missing connection before KiCad filled the zones.
Its message about space does not prove that the pad has no legal exit.

The old top track crossed the centre of the new GND via at (135.4364, 111.1250) mm.
At this Y position, the next track to the right is `/PTWR` at X = 136.6157 mm.
Both tracks are 0.200 mm wide. The via diameter is 0.889 mm.
Use 0.200 mm clearance and the 0.001 mm margin for new copper.

- The left limit for the signal centre is 135.4364 + 0.4445 + 0.100 + 0.201 = 136.1819 mm.
- The right limit is 136.6157 − 0.100 − 0.100 − 0.201 = 136.2147 mm.
- The available interval is 32.8 µm wide. The grid pitch is 90.7143 µm.
  The two adjacent columns are approximately 136.1621 and 136.2528 mm.
  Neither column is in this interval.

This explains why a vertical track on that grid cannot use this gap.
It does not exclude other paths or identify the first change in negotiation.

I added one path with seven segments on the top layer to a copy of the session.
It passes the via at X = 136.2000 mm. Its copper gaps here are 0.2191 and 0.2157 mm.
No other wire or via changed. After import and refill, all three signal pads connected.
KiCad found **17 opens and zero other DRC errors**. All 17 opens were on power nets.
The GND and +5V pad groups, via counts and zone contacts did not change.

This is a repair for one saved session. The router does not make this change.
The next test is a local track adjustment for a missed gap. Check clearance and
connectivity before accepting a change. Keep the option off by default.

## Power connections

A group contains pads that KiCad can reach from each other through copper.
A group can touch a filled zone without reaching another group on the same net.
Two pieces of copper can have the same zone ID. Do not join groups by that ID.

| Board | Cost | Net | Groups with zone contact | Groups without zone contact | KiCad opens | Router misses | Difference |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| ColdFire | Off | GND | 9 | 1 | 9 | 0 | 9 |
| ColdFire | Off | +3.3V | 17 | 0 | 16 | 0 | 16 |
| ColdFire | On | GND | 6 | 0 | 5 | 0 | 5 |
| ColdFire | On | +3.3V | 5 | 0 | 4 | 0 | 4 |
| Video | Off | GND | 67 | 1 | 67 | 0 | 67 |
| Video | Off | +5V | 53 | 11 | 63 | 5 | 58 |
| Video | On | GND | 10 | 1 | 10 | 0 | 10 |
| Video | On | +5V | 4 | 4 | 7 | 4 | 3 |

For these nets, the number of opens equals the number of groups minus one.
The router counts paths to via sites inside the outline. It does not check that
all the sites reach the same copper after refill. With the option on, this accounts
for all nine ColdFire opens. All 11 groups on the two nets touch zone copper.

On video with the option on, nine connections would join the ten GND groups that
touch the zone. U9-4 needs one more. This plated through-hole pad has no contact
with filled GND copper. For an input pour, `GridRouter::plan_fanout` skips a pad
that has copper on the plane layer. The layer alone cannot prove contact.

On +5V, L2-1, U22-12, U22-89 and U24-60 have no zone contact or via.
The router reported all four. The remaining four groups touch separate pieces of
zone copper and need three more connections. This accounts for the difference of
13 on video. With the option off, the identities need not match. For example,
the router reported C24-1, but KiCad grouped it with C27-1, U11-111 and U11-131.

## Repeat the checks

Run these commands in this folder. Use KiCad 10.0.9 Python for the replay and put
its `kicad-cli` on the path. Supply the two saved output folders from the tests
with pours. Each folder must contain both boards, their projects and the sessions.
The script uses temporary copies. It refuses sessions with different hashes.

```sh
python test_replay.py
python replay.py BEFORE_FOLDER AFTER_FOLDER
```

[The replay](replay.py) checks every net count against the saved report and checks
the modified session separately. [The unit tests](test_replay.py) use the saved
[pad groups](groups.json) and do not need KiCad. The suffix after `@` is the pad
UUID where a component has more than one pad with the same number on a net.
No benchmark or speed comparison is part of this check.
