# HyperRoute user guide

HyperRoute (`hyperroute`) routes KiCad boards through the Specctra round trip: KiCad exports a DSN, the
router writes a session (SES), KiCad imports it. Everything it adds is checked against your
design rules with exact geometry before it is written.

## Install

**From a release** (when one is published): download the zip for your platform from the
GitHub releases page.
- `hyperroute-<version>-<os>.zip` holds the command-line router.
- `hyperroute-kicad-plugin-<version>-<os>.zip` holds the KiCad plugin with the router inside.

**From source** (CMake 3.20+ and a C++20 compiler):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build        # optional: the test suite
```

The binary is `build/hyperroute` (`build/Release/hyperroute.exe` with Visual Studio).

## Route from inside KiCad (plugin)

1. Unzip the plugin zip, or copy `kicad_plugin/hyperroute` plus `tools/kicad_roundtrip.py`,
   into KiCad's plugins folder. **Tools > External Plugins > Open Plugin Directory** in the
   PCB editor shows where that is.
2. With a source build, put `hyperroute` in the plugin's `bin/` folder, put it on the PATH,
   or set the environment variable `HYPERROUTE` to its full path.
3. Restart KiCad or use **Tools > External Plugins > Refresh Plugins**.
4. Open your board and choose **Tools > External Plugins > HyperRoute**.

The plugin saves the board, routes it with a progress dialog (Cancel keeps what has been routed
so far), adds the result to the open board, refills the copper pours, and shows what is left
unrouted and why. Existing tracks are kept, and the connections they already make are not routed
again (see [Re-route after a change](#re-route-after-a-change)). Nets with a copper pour are left to the pour, and
pads that aren't on the pour layer get a short stub and a via into it. The saved file keeps the
unrouted version until you save again, so you can always go back to it.

## Route by hand (command line)

1. In the PCB editor: **File > Export > Specctra DSN...** → `board.dsn`.
2. `hyperroute --input board.dsn --output board.ses --report board.json`
3. **File > Import > Specctra Session...** → `board.ses`, then run DRC.

The router takes the board-wide rules that the DSN doesn't carry from options. The plugin and
`tools/kicad_roundtrip.py` read them from the project for you; by hand, pass them yourself:
- `--edge-clearance-um`: copper to board edge.
- `--min-clearance-um`: the board's minimum clearance.
- `--hole-clearance-um`: via drill to other copper.
- `--hole-to-hole-um`: drill to drill.

Custom rules (`.kicad_dru`) are not in the DSN either; see [Custom design rules](#custom-design-rules).

Run `hyperroute --help` for every option. The README has the full table.

Exit codes:
- `0`: everything was routed.
- `2`: a session was written, but some connections are unrouted.
- `1`: error; nothing was written.
- `64`: bad command line.

## Re-route after a change

When the board already has tracks (the DSN's wiring), the router keeps them and routes only
what is missing: pads that existing copper already joins count as connected
(`connections_existing` in the report), and a new connection may end anywhere on an existing
track of its net. Existing copper is never moved. So after moving a part:

1. Export the DSN as usual: its tracks go with it.
2. `hyperroute --input board.dsn --output board.ses --only-parts R7 --drop-dangling`
   (`--only-parts` with the parts you moved: only their nets are routed; `--drop-dangling`
   removes the tracks left pointing at where the pads used to be).
3. Import the session and run DRC.

On coldfire (534 connections), moving one part and re-routing takes about a second instead of
minutes. Other ways to choose what is routed:
- `--only-nets A,B` (or `@nets.txt`, one name per line): only these nets.
- `--reroute-nets A,B`: remove these nets' tracks and route them afresh.
- Without `--only-nets` or `--only-parts`, every net is routed: complete nets cost nothing, and
  incomplete ones get another try.
- `--no-incremental`: the old behaviour; every connection is routed again, with existing tracks
  only as obstacles.

Existing copper that breaks a clearance rule (a part moved onto another net's track, say) is
kept and listed in the report's `existing_violations`: move the track or the part, or use
`--reroute-nets` on that net. The tracks `--drop-dangling` removed are in `removed_copper`.

KiCad's DSN export rounds coordinates to about six significant digits, so tracks more than
100 mm from the origin come back from any DSN round trip moved by up to 0.5 µm.

## When something stays unrouted

`-v` prints, and the `--report` JSON lists under `unrouted_details`, why each net is
incomplete, pad by pad. The reasons and what to try:

| Reason | What it means | What to try |
|---|---|---|
| outside the board outline | The pad is off the board. | Move the part. |
| no legal grid terminal | No grid point inside the pad clears the neighbouring copper. | A finer `--grid-um`. |
| boxed in | No path exists even ignoring all other routing: obstacles, keepouts or a too-wide class seal the pad in. | Check keepouts and the net's class width; allow neck-down (`--neckdown-um`). |
| no legal via site in the pour | A pour net's pad found no via site inside the pour within reach. | A larger `--plane-fanout-um`, or room in the pour near the pad. |
| no room left by other nets' routing | The space was taken by other nets after negotiation. | More layers, a longer `--time-limit-s`, or rerouting by hand. |
| connection dropped / net removed in the endgame | Its conflicts couldn't be settled. | As above; `--partial-negotiation` sometimes helps on 2-layer boards. |
| time limit reached | Routing stopped at `--time-limit-s`. | A longer limit. |
| removed by the exact clearance verifier | A router bug was caught before it reached your board. | Please report it, with the DSN. |

### Which nets are in the way: `--explain-unrouted`

For each pad left unrouted, `--explain-unrouted` searches its connection once more with other
nets' copper allowed but priced above any detour, so the path found crosses as little copper
as the board allows. It prints (and adds under `explain` in each `unrouted_details` entry of
the `--report` JSON):

- **kind**: `blocked by other nets` (a path exists once other copper may be crossed),
  `static` (no path even then: pads, keepouts, the edge or the rules seal the pad in),
  `no terminal`, `plane fan-out`, `verifier`, or `not checked (time limit)` (past
  `--time-limit-s` or cancelled, the search is skipped so the output isn't held up).
- **blockers**: the nets whose copper that path crosses, each with the number of path
  vertices it covers, most first. A wide or high-clearance net counts copper anywhere inside
  its own clearance zone, not just under its centre line. Each also has the number of its own
  vertices the path would put in conflict (`reverse_cells`; in the text, "N of its own"). A
  net with those alone, and no path vertices, is clear of the path's copper but its own
  conflict zone reaches the path: a wider or higher-clearance class, or one of its vias. These are the nets to move, by hand or with a keepout.
- **congestion**: conflicting vertices on that path, its length and vias, the highest
  negotiation history cost along it (how contested that area was), and how many vertices of
  other nets it would put in conflict.
- **where**: the first conflicting point (else the pad), in mm, Y as in the DSN.
- **lost**: the reason line above the pad falls under.

```text
/PC-A4 BUS1-58 at (101.600, -128.588) mm: blocked by other nets (14 conflicting vertices on a
24.581 mm path, 1 vias, history up to 0.5; it would put 15 vertices of other nets in conflict);
blockers: /PC-A6 (9; 9 of its own) /PC-A5 (5; 5 of its own) /PC-A0 (0; 1 of its own); lost: no
room left by other nets' routing
```

Here /PC-A0's copper is clear of the path, but one of its vertices would be in conflict: only
the reverse check finds it.

The diagnostics never change the routing (tested). A pad reported `blocked by other nets` with
0 conflicting vertices and no blocker had a legal path the router missed: please report it with
the DSN. With 0 conflicting vertices and a blocker named with its own cells, the path is clear
of that net's copper but inside its conflict zone.

## Where the time goes: `-v` and `--profile-searches`

`-v` ends with a table of the run's phases: wall time, A* expansions and searches each, and for
every negotiation pass how many batches it ran and what share of its work ran in batches of
several nets (the part extra threads can speed up). `--profile-searches N` lists the N searches
that expanded the most nodes, with their net and phase. Both are in the `--report` JSON too
(`phases`, `work`, `top_searches`). A long run is usually a few nets: the list names them.

## Custom design rules

KiCad's Specctra export carries each net class's width and clearance, but none of the custom
rules in the project's `.kicad_dru`, which is where a high-voltage clearance usually lives. The
plugin and `tools/kicad_roundtrip.py` read that file and pass the router what it can enforce, as
floors that only ever tighten the routing:

| Rule (minimum) | Condition | Passed as |
|---|---|---|
| `clearance` | names a net class or net in every `\|\|` alternative (`A.NetClass == 'HV'`, `A.hasNetclass('HV')`, `B.NetName == '/HV+'`) | `--class-clearance-um` / `--net-clearance-um` on those classes or nets |
| `track_width` | the same | `--class-width-um` / `--net-width-um` |
| `clearance`, `hole_clearance`, `edge_clearance`, `hole_to_hole` | none (the whole board) | `--min-clearance-um`, `--hole-clearance-um`, `--edge-clearance-um`, `--hole-to-hole-um` (the strictest wins) |

A class clearance floor applies against every other net, so `A.NetClass == 'HV' && B.NetClass
!= 'HV'` keeps HV copper that far from everything, its own class included: stricter, never
looser. A rule on the `Default` class reaches the nets KiCad's DSN export puts in
`kicad_default`. A rule limited to some layers is applied on all of them. Anything else (rules on pad
or via types, area conditions, diff pairs, via sizes, creepage, a `track_width` for the whole
board) is listed by the plugin and left to KiCad's DRC, which still checks every rule after
routing. Constraints that don't shape copper (courtyard, silkscreen, mask, paste, text,
assertions) are left to the DRC without a note. For example:

```text
(rule "HV" (condition "A.NetClass == 'HV' && B.NetClass != 'HV'") (constraint clearance (min 2.5mm)))
(rule "Power" (condition "A.NetClass == 'POWER'") (constraint track_width (min 0.8mm)))
```

becomes `--class-clearance-um HV=2500 --class-width-um POWER=800`. A net with a width floor is
never necked down below it, so it may not reach a pad that is narrower than the floor: keep
such a rule to the nets that need it.

## Tips

- **Big or dense boards:** set `--time-limit-s`. Negotiation gets 70% of it, settling the
  remaining conflicts gets the rest, and the result is always DRC-clean.
- **Wide power nets and fine-pitch parts:** wider classes narrow to the default width near pads
  they can't otherwise reach (`--neckdown-um`, 1 mm by default; 0 turns it off).
- **Pours:** keep them in KiCad and either let the plugin handle them, or by hand pass
  `--skip-net NET` for each pour net (with the pour exported, pads get vias into it).
- **Fine-pitch QFPs on 4-layer boards:** try `--escape-planner`. It gives each pin of a
  fine-pitch part an escape via before routing, so the pins nearest the body aren't boxed in
  by the routing around them. Unused escapes are dropped. On a board where most pins can't get
  one (a small QFN, say), the part is left alone.
- **Rip-up repair:** after the endgame, each incomplete net may push the nets in its way
  aside (`--repair-rounds`, 3 by default, 0 = off); a repair is kept only if the board then
  routes more connections and stays conflict-free. It has a work budget, so on big boards
  it stops early (a note says so) rather than doubling the routing time.
- **Speed:** results are the same for any `--threads`. Very large grids (over 250k cells per
  layer) use coarse corridors automatically.
- **Results differ from Freerouting?** [OTHER_ROUTERS.md](OTHER_ROUTERS.md) shows how to compare
  both on your own boards, scored by KiCad's DRC.

## Checking a result yourself

```bash
python3 tools/kicad_roundtrip.py run my_board.kicad_pcb out/ build/hyperroute
```

This strips a copy of the board, routes it, imports the result and runs `kicad-cli pcb drc`. It
prints a JSON summary with the number of new DRC violations, which should always be 0. Your
board file is never modified.
