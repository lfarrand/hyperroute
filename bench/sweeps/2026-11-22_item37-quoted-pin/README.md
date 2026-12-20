# Plan item 37: the DSN reader lost a pin whose part reference is quoted (2026-11-22)

What was run to find the cause and to check the fix (PR #78). The 2-core cloud VM shared with
other sessions, KiCad 10.0.8, GCC, `-DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON`. `main` is
`9ecbdb9`; "item37" is the branch `item-37-quoted-pin`. **No time in these files is a
measurement of speed**: the machine was shared and speed is measured on Lee's PC.

The [2026-11-23 closeout](closeout/README.md) supplies the full-file session comparison on
all eight demos, including video, and all eight open counts from PR #78’s full gate.

## What KiCad writes

`quoted-board/make_board.py` renames five parts of KiCad's ecc83 demo and some of their pads
(TA-101, "R 7", Q"1, -X, P1; pads A-1, "B 2", -2) and `quoted-board/quoted.dsn` is KiCad's own
export of the result. Its network section holds every form:

```
(pins "TA-101"-1 P1-"A-1" U1-6)
(pins "TA-101"-2 R2-2 R4-2 -X--2 P1-"B 2" R3-2 Q"1-1)
(pins "R 7"-"A-1" -X-1 R3-1)
(pins R4-1 U1-2 Q"1-2)
```

KiCad quotes each id of a pin reference on its own, when it holds a space, a parenthesis, or a
hyphen after its first character. A leading hyphen and a quote character do not make it quote.

| quoted board | router's count | exit | KiCad's count after import | new DRC | nets open by KiCad's count, not in the report |
|---|---|---|---|---|---|
| `main` | 14/14 | 0 | 14/20 | 0 | GND, Net-(P2-P1), Net-(P3-P1), Net-(U1A-K) |
| item37 | 20/20 | 0 | 20/20 | 0 | none |

(`quoted-board/*.run.json`, from `tools/kicad_roundtrip.py run`. The same board is made and
routed by `tests/python/test_plugin.py`, in CI's KiCad job.)

## coldfire

`coldfire/*.run.json` are `tools/kicad_roundtrip.py run` on the demo at default settings,
`*.report.json` the router's reports, `item37.escape-planner.bench.json` the planner gate's own
command (`tools/bench.py ... -- --escape-planner`).

| coldfire | router's count | KiCad's count | new DRC | expansions |
|---|---|---|---|---|
| default, `main` | 525/542 | 516/534 | 0 | 192,474,031 |
| default, item37 | 526/543 | 517/534 | 0 | 192,475,837 |
| `--escape-planner`, item37 | 542/543 | 533/534 | 0 | 287,855,248 |

`coldfire/session.diff` is the whole difference between the two default sessions: three lines
added, the net `Net-(BDM_PORT101-P22-Pad26)` and its one wire. `main` run with `--only-nets` on
that net alone printed "pin TA-101 not found", "pin -1 not found" and "routed 0/0 connections";
the branch routes 1/1 in 2,569 expansions.

## The other demos

`other-demos/sessions.txt`: sha256 of each session written by the two builds from the same DSN
(line 1, which holds the session's own file name, made the same), and the expansions. All six
are equal. `other-demos/item37.bench.json` is `tools/bench.py` on the six with the branch: the
expansions are the gate's baselines exactly. video was not routed (memory).

`joined_tokens.txt`: for each of the 8 demos' DSNs, how many tokens the new rules read
differently from the old ones. coldfire has one, `"TA-101"-1`; the other seven, video
included, have none.

`open_counts.json`: for each board routed with the branch, the connections the router leaves
open (with those it could not attempt) beside KiCad's, and `open_not_reported`. They are equal
on all seven, and no net is open by KiCad's count and missing from a report.
