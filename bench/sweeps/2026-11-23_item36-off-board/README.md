# Item 36: pads off the board are not routed and not counted (2026-11-23)

Lee's rule (plan decision 30): a pad not wholly inside the board outline is off the board (one
that straddles the outline could not be manufactured); nothing is routed to it, its connections
are not counted, and a board with every pad on the board joined is complete.

**This folder: the 8 demos through KiCad 10.0.8 on the 2-core cloud machine, 08:46 to 08:55 UTC**
(`python3 tools/bench.py --router build/hyperroute --demos --route-timeout 2400`; `demos.md`,
`demos.json`). The branch with `main` `94b14aa` merged in. No time here is a measurement of
speed.

| board | routed (KiCad) | off the board, not counted | new DRC | expansions | against `main` |
|---|---|---|---|---|---|
| ecc83-pp | 20/20 | 0 | 0 | 51,968 | the same |
| interf_u | 198/200 | 0 | 0 | 57,178,706 | the same |
| pic_programmer | 125/125 | 0 | 0 | 5,311,093 | the same |
| StickHub | 224/226 | 0 | 0 | 6,632,984 | the same |
| multichannel_mixer-unrouted | **160/160** | **40** (44 pads) | 0 | 4,414,300 | 5,026,043: see below |
| complex_hierarchy | 112/112 | 0 | 0 | 1,020,459 | the same |
| kit-dev-coldfire-xilinx_5213 | 517/534 | 0 | 0 | 192,475,837 | the same |
| video | 1347/1458 | 0 | 0 | 715,031,871 | the same |
| all 8 | **2703/2835**, 40 off-board not counted | | 0 | | |

- **multichannel_mixer reads 160/160 with "40 off-board not counted"** in the router's summary
  and report (`connections` 160, `connections_off_board` 40, 44 `off_board_pads` each with its
  net and why), and in the benchmark's table and totals. The router exits 0 on it.
- **The router and KiCad leave out the same pads** (`off_board.router_agrees` is true on all 8
  boards: the router's test is on the DSN's shapes, the benchmark's on KiCad's polygons from the
  board file; `only_kicad` and `only_router` are empty). The gate fails a run where they differ.
- **multichannel_mixer's session is `main`'s, byte for byte** (the same DSN, 2 threads, both
  builds, 2026-11-23), and negotiation and clean-up cost the same expansions pass for pass.
  **Its total is lower, 4,414,300 against 5,026,043,** because the board is now complete: the
  second chance (409,515) and the second chance after clean-up (202,228), which `main` runs for
  the nets it calls incomplete and which found nothing there, do not run. So the plan's "its
  expansions equal" holds for seven demos and not for this one, by 611,743 expansions of work
  that could not succeed. The gate's ceiling on expansions is not moved (the figure fell).
- **No other demo has a pad off the board,** and their counts, sessions' expansions and DRC are
  `main`'s.
- Nothing KiCad counts open is missing from a report (`open_not_reported` is empty on all 8):
  a pad the report names off the board accounts for its net's open connection.
