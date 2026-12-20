# HyperRoute user guide

HyperRoute (`hyperroute`) routes KiCad boards through the Specctra round trip: KiCad exports a DSN, the
router writes a session (SES), KiCad imports it. HyperRoute checks the copper with its internal
geometry verifier. KiCad checks the result against the original project rules after import.

## Check a fabrication tier

The default route uses strict sizes. A fabrication tier can decrease the width or clearance
on an incomplete net. The original project rules stay in effect.

1. Keep the original board, project and custom rules together.
2. Use a separate output directory for each tier.
3. Run the [benchmark](BENCHMARKS.md#fabrication-tiers) for the selected tier.
4. Check the `fab_check` result before you use the session.

Exit 3 indicates a failure. Exit 2 indicates an incomplete route or check.
The CLI alone cannot give a native KiCad verdict for a tier.

## Install

**From a release** (when one is published): download the zip for your platform from the
GitHub releases page.
- `hyperroute-<version>-<os>.zip` holds the command-line router.
- `hyperroute-kicad-plugin-<version>-<os>.zip` holds both KiCad plugins, each with the router inside.

**From source** (CMake 3.20+ and a C++20 compiler):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --parallel 8   # optional: the test suite
```

The binary is `build/hyperroute` (`build/Release/hyperroute.exe` with Visual Studio).

## Route from inside KiCad (plugins)

There are two plugins, because KiCad is changing how plugins talk to it. Use the first on
KiCad 9 and 10; the second is the older one and stays until KiCad 10 support ends.

### The IPC plugin: route, route a selection, re-route moved parts, explain

**Status (2026-11-19): not yet used in KiCad's window by a person.** Its whole flow has been
run against a real KiCad 10.0.8 PCB editor on Linux with no screen, through KiCad's API
(`tools/ipc_headless_check.py`, also run by CI): routing, one undo step, re-routing a moved
part, the explanation. KiCad 10.0.8 was also seen, on a virtual screen, to find the plugin,
build its environment, list its actions and show its buttons. Its own windows (progress,
messages, the table) and everything on Windows and macOS have not been run. Please report
what you see.

Install:
1. Unzip the plugin zip and copy its `hyperroute_ipc` folder into KiCad's IPC plugin folder,
   `<KiCad documents folder>/<version>/plugins`: on Windows usually
   `Documents\KiCad\10.0\plugins`, on macOS `~/Documents/KiCad/10.0/plugins`, on Linux
   `~/.local/share/kicad/10.0/plugins` (lower case). (This is not the "scripting/plugins" folder the older
   plugin uses.) From a source checkout: copy `kicad_plugin/hyperroute_ipc`, and put
   `tools/kicad_roundtrip.py`, `tools/kicad_noswig.py`, `tools/session_copper.py`,
   `tools/connectivity_score.py`, `tools/connectivity_diff.py` and `tools/board_fact_verify.py` into the copy.
   The release archive contains all six files.
2. With a source build, put `hyperroute` in the plugin's `bin/` folder, put it on the PATH, or
   set the environment variable `HYPERROUTE` to its full path.
3. In KiCad: **Preferences > Preferences...**, the **Plugins** page: tick **Enable KiCad API**.
   Under the interpreter path it should say "Found Python ..." and, once on, "Listening at
   ...". Restart KiCad.
4. Open the PCB editor. The first time, KiCad builds a Python environment for the plugin and
   installs `kicad-python` (and, on Windows and macOS, wxPython) into it from the internet.
   Two buttons then appear at the right end of the top toolbar: green for **Route unrouted**,
   orange for **Re-route selected parts**. **Preferences > PCB Editor > Plugins** lists all
   four actions with a **Show Button** box each (tick it for the other two), and offers
   **Recreate Plugin Environment** on a right click if the environment went wrong. KiCad 10
   starts these actions from their buttons only: they are not in **Tools > External Plugins**.

The actions:

| Action | What it does | Router options |
|---|---|---|
| **Route unrouted** | Routes every connection the board lacks. Existing tracks are kept. | |
| **Route selected nets** | Routes only the nets of the selected pads, tracks, vias and zones, and of every pad of a selected part. | `--only-nets` |
| **Re-route selected parts** | After you move parts: select them, and it removes the tracks left pointing at where their pads were and routes their nets again. | `--only-parts`, `--drop-dangling` |
| **Explain unrouted** | Changes nothing. Tries the route and lists, pad by pad, what would stay unrouted, which nets are in the way, and where. Choosing a row selects that pad in the editor. | `--explain-unrouted` |

What to expect:
- **Your file is not saved.** The plugin asks KiCad for a copy of the board as it stands in the
  editor, unsaved changes included, and routes the copy.
- **One undo step.** The new tracks and vias, and the removal of dangling ones, arrive as one
  commit: one **Undo** takes all of it back.
- **Do not edit the board while it routes.** The progress window does not stop you, but the
  plugin compares the board before routing and before adding the result (footprints, tracks,
  vias, zone outlines, graphics; a pour's fill is not compared). If anything changed, the
  result is not added and the board stays as you left it: run the action again.
- **Cancel keeps what is routed.** The progress window shows the phase and, during negotiation,
  the pass and the number of nets still in conflict.
- **Pours are not refilled.** Nets with a copper pour are left to the pour, as with the older
  plugin, but a refill through KiCad's API is an undo step of its own, so it is left to you:
  press **B**.
- Only what the router names is ever removed. If a track or via it removed cannot be found on
  the board again, or several different ones match, nothing is added or removed: the router
  planned its new copper with that one gone. Copper with no net is never removed.
- All of the result or none of it. If a track or via the router added cannot be made on the
  board (its net or layer is not there, or the session does not give a via's size), nothing is
  added or removed, and the message names what could not be made.
- The progress window does not repaint, and Cancel is not read, while the board is being
  exported (the first step).
- The project's design rules and custom rules go with the board, as described under
  [Custom design rules](#custom-design-rules).

Settings are environment variables, read when an action starts: `HYPERROUTE` (the router),
`HYPERROUTE_ARGS` (extra router options, e.g. `--escape-planner --time-limit-s 600`; the
default limit is 300 s), `HYPERROUTE_KICAD_PYTHON` (see below), `HYPERROUTE_UI=none` (no
windows: messages go to `hyperroute-ipc.log` in the temporary folder), `HYPERROUTE_KEEP=1`
(keep the working folder), `HYPERROUTE_WORKDIR` (use this folder for the working files).

If no window appears at all, wxPython could not be loaded in the plugin's environment: the
action still runs, and what it would have said is in `hyperroute-ipc.log` in your temporary
folder.

#### How the board reaches the router on KiCad 10

KiCad's IPC API cannot export files in KiCad 9 and 10. KiCad's developer documentation ("For
Add-on Developers", read 2026-11-19) says plotting and exporting arrive with KiCad 11, as does
running without the editor, and that until then a plugin can call `kicad-cli`; `kicad-cli` in
KiCad 10 has no Specctra export. The plan named three ways round this, in order. What was
found:

1. **KiCad's `pcbnew` Python module exports the board: chosen.** Whether the plugin's own
   interpreter can import it depends on how its virtual environment was made. In the
   environment KiCad 10.0.8 builds on Linux it can: KiCad makes it with
   `--system-site-packages`, so it sees what the interpreter it was made from sees (tried:
   `import pcbnew` works there). In a plain virtual environment it cannot (tried: `No module
   named 'pcbnew'`), and the interpreter the environment was made from can. The plugin
   depends on neither case: the export is one small script, `hr_bridge.py`, run as a process
   of its own with the first interpreter that has the module, looked for in this order:
   `HYPERROUTE_KICAD_PYTHON`; the interpreter the environment was made from; the plugin's
   own; the Python beside KiCad's programs; the usual install places. Everything else, reading
   the session included, needs no `pcbnew`.
   **On Windows and macOS this is untested.** KiCad's documentation says KiCad uses its own
   bundled Python there, which is the one that has `pcbnew`, so the second or third candidate
   should be right. If none works, the plugin says which interpreters it tried: set
   `HYPERROUTE_KICAD_PYTHON` to KiCad's `python.exe` (in KiCad's `bin` folder).
2. **Building the DSN from the objects the API returns: not built.** It would mean writing
   KiCad's Specctra exporter again from pads, outlines, zones and rules, and proving it equal
   to KiCad's on every board. Not needed while 1 works. One thing learned for whoever does it:
   `kicad-python` 0.8.0 cannot read footprints from KiCad 10.0.8 through its own classes (it
   fails on an item type it does not know, `ReferencePoint`); the plugin reads them as raw
   messages.
3. **A `.kicad_pcb` reader of our own: not built**, for the same reason.

This lasts as long as KiCad ships `pcbnew`. The documentation's page on the old bindings
(read 2026-11-19) says they are deprecated since KiCad 9 and that the plan is to remove them
in KiCad 11, and a KiCad forum thread of September 2026 reports that the 10.99 nightly builds
for Windows no longer carry them or a bundled Python. On KiCad 11 the export has to come from
the API itself (plan item 18).

The result does not come back through `pcbnew` at all. `tools/session_copper.py` reads the
session and the DSN as text: the router repeats the DSN's wiring number for number, so the
difference between the two is exactly what to add and what to remove.

### The older plugin (SWIG): route the whole board

1. Unzip the plugin zip and copy its `hyperroute` folder, or copy `kicad_plugin/hyperroute`
   plus `tools/kicad_roundtrip.py`, into KiCad's scripting plugins folder. **Tools > External
   Plugins > Open Plugin Directory** in the PCB editor shows where that is.
2. With a source build, put `hyperroute` in the plugin's `bin/` folder, put it on the PATH,
   or set the environment variable `HYPERROUTE` to its full path.
3. Restart KiCad or use **Tools > External Plugins > Refresh Plugins**.
4. Open your board and choose **Tools > External Plugins > HyperRoute**.

The plugin saves the board, routes it with a progress dialog (Cancel keeps what has been routed
so far), adds the result to the open board, refills the copper pours, and shows what is left
unrouted and why. Existing tracks are kept, and the connections they already make are not routed
again (see [Re-route after a change](#re-route-after-a-change)). Nets with a copper pour are left to the pour, and
pads that aren't on the pour layer get a short stub and a via into it. The saved file keeps the
unrouted version until you save again, so you can always go back to it. It has no incremental
actions, its result is not one undo step, and it stops working when KiCad removes the old
bindings.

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

These exit codes apply to strict routing. For a tier, see [Check a fabrication tier](#check-a-fabrication-tier).

- `0` indicates a complete route or a successful audit.
- `0` also when the only connections left are to pads off the board: a pad not wholly inside
  the board outline (outside it, across it, or in a cut-out) is not routed and not counted. The
  summary says how many (`40 off the board, not counted: 44 pads not wholly inside the
  outline`) and the report lists them (`connections_off_board`, `off_board_pads`).
- `2`: outputs were written, but some connections are unrouted, the DSN names a pin that no
  placed part has, or the unified board audit reported `incomplete`. The missing-pin case is
  printed after the summary on every run (`1 more connection not attempted: 1 pin in the DSN not
  found`, then the net and the pin on stderr) and is in the report as `connections_not_attempted`
  and `pins_not_found`: the router never saw that pad, so its own counts of routed connections do
  not include the connection.
- `3`: outputs were written, but the unified board audit reported `drc-failed` (clearance/short,
  custom `.kicad_dru` disallow/keepout, or DRC failure).
- `1` indicates an input or run-time error. If you specified `--report`, check `code`, `message` and
  `completed_outputs` before you use any file. Layout reuse can still write a delta report.
- `64`: bad command line.

### Check the inputs

Run `hyperroute --preflight --input board.kicad_pcb` before you export a DSN.
The command prints all input faults as JSON. Use `--report check.json` to save the result.
Check each [refusal code](../README.md#check-the-board-before-routing) and object.
The command returns 1 for a fault and 0 for a clean board. It does not route or change the board.

### Check or change a native board

Use one operation per command. With no `--report`, HyperRoute writes JSON to stdout.
Only the pair tuner and the pin swap operation accept `--output`. Omit it for a preview.
Specify each of `--input`, `--output` and `--report` at most once. Use `./` before a filename
that starts with `--`. On Windows, avoid report names that end in a space or a period.
Give each output a separate name. HyperRoute checks for aliases of the board, its project,
its rules, the cache and other outputs. It writes each file through a temporary file in
the same directory. If the operation refuses a change, it returns 2 and writes the reason
in the report. It keeps the old output board.

```text
hyperroute --input bank.kicad_pcb --tune-diff-pair DP --output tuned.kicad_pcb --report skew.json
hyperroute --input bank.kicad_pcb --pin-swap U1:3,4 --output swapped.kicad_pcb --report pins.json
hyperroute --input bank.kicad_pcb --infer-currents --report estimates.json
hyperroute --input bank.kicad_pcb --part-data parts.json --report lookup.json
```

- `--tune-diff-pair NAME` uses the pair declaration or a pair found by name.
  The tuner keeps a pair that meets the limits. The default length limit is 50 µm.
- `--pin-swap REF:PAD,PAD` permits swaps only within the specified group.
  Repeat the option for separate groups. Use each pad only once. The router refuses
  power pins and pads with routed copper. Use the report to update the schematic.
  Run the design rule check in KiCad 10.0.9 before you use the changed board.
- `--infer-currents` reports current bounds, power estimates and unknown values.
  Check the assumptions before you use the estimates to select track widths.
- `--part-data CACHE` reads a local version 1 part cache. The JSON result has a query
  for each distinct part and a copy of each matching record. A missing key differs
  from a stored negative result (`not_found`). The operation makes no network requests.

### Select routing options

```text
hyperroute --input board.dsn --output board.ses --pcb-in board.kicad_pcb --protect-nets "USB_*,GND" --edge-pad-windows --report route.json
hyperroute --input board.dsn --output trial.ses --via-span F.Cu:In1.Cu:micro:250:100 --self-check --no-wide-batch --yield-stop-exp 40000000
```

- `--protect-nets LIST` keeps existing copper and prevents new routes and planes on
  those nets. Protection takes priority over `--reroute-nets` and `--drop-dangling`.
  Use comma-separated patterns or `@FILE` with one pattern on each line. The match
  ignores case. Use `*` for any sequence, `?` for one character or `re:` for a regular
  expression. Do not combine protection with session replacement, teardrops or hygiene repair.
  This restriction also applies to `protect_nets` in an enabled route stage.
  Wire normalization keeps the vertices of nets that these stages protect.
- `--normalize-existing` requires `--pcb-in`. It aligns nearby wire ends on the same
  net and adds vertices at T-junctions before routing. With `--pcb-in`, `--protect-nets`
  also starts this step for unprotected wires. A standard run keeps the input vertices.
- `--edge-pad-windows` permits a short track to enter an edge finger or a castellated
  pad on its own net and layer. The exception stops at the local pad window.
  The same clearance rules continue to apply to vias, other nets and cutouts.
- `--via-span FROM:TO:KIND[:DIAMETER_UM:DRILL_UM]` uses the DSN layer names.
  Use `through` for the full stack, `blind` for an outer layer to an inner layer,
  `buried` between inner layers or `micro` between adjacent layers.
  Give the copper diameter and drill diameter in micrometres. For a partial span,
  omit both sizes only if the DSN has one via with known dimensions.
  A through rule sets minimum sizes for the assigned via. Each partial span adds
  a via and enables `--allow-partial-vias`. Repeat the option for different spans.
  Check the permitted drill pairs with the fabricator before you select them.
- `--self-check` compares the routing data with a separate calculation.
  It writes the check and failure counts to stderr and to `--report`.
  A failure stops the final session write.
- `--yield-stop-exp N` sets the expansion limit for sequential negotiation
  (`--no-wide-batch`). From pass 10, the router checks four passes at a time.
  The default is 40000000 expansions per conflict removed. Use 0 to disable this stop.

### Set plane and decoupling limits in a plan

In a version 1 plan, set `allow_split_planes` to `false` in the `auto_planes`
stage for one net per plane layer. Give each layer only one explicit net.
The planner and the router use the same setting. The default is `true`.

Use the following example for a `verify` stage. The values are distances in millimetres.

```json
{
  "id": "check",
  "stage": "verify",
  "params": {"decoupling_mm_by_class": {"Core": 1.25, "PLL": 2, "Bulk": 20}}
}
```

Use `--plan plan.json --pcb-in board.kicad_pcb --audit-json audit.json` for the audit.
Add `--input board.dsn --output board.ses` to audit after routing. HyperRoute reads
the net classes from the companion `.kicad_pro` file. The shortest matching limit from
the enabled stages applies to both straight distances and routed paths. A supply net
without a matching class keeps the global limits. The audit reports the limit for each finding.

### Track cost on inner layers with pours

Use `--pour-layer-cost` to increase the track cost on inner layers with at least 80% pour cover.
The multiplier is 3. The layer stays available. A manual `--layer-cost` takes priority in either argument order.
For example, `--layer-cost In1.Cu:1` cancels the increase on `In1.Cu` only.

Check the open connections on each net after you refill the pours.
The option can increase the via count. A net can lose a connection even if the board has fewer open connections.

The router measures the DSN plane outlines before it adds new planes.
If the DSN has no planes, `--pcb-in` supplies the copper zones.
The calculation excludes board cutouts and the windows of each pour.
It counts an overlap once. It does not measure the copper after a refill.

With `--report`, the `pour_layer_cost.layers` array gives the layer name, `cover`, `cost`, `share_before` and `share_after`.
Cover and share are fractions. The share is the new track length on the layer divided by the total new track length.
The lengths exclude fixed copper and vias. The router measures the lengths before it rounds coordinates for the session.
`inner_share_before` and `inner_share_after` give the totals for all inner layers.

If the cost changes, the report needs a second route without the automatic cost.
Both routes use the same manual costs. Only the requested route writes the session.
If the costs stay the same, the report uses one route for both shares.
The `reference` field identifies the source.

The report gives `null` for the cover if the board has no measurable area.
It gives `null` for a share if the route has no new track length.
If a time limit or a checkpoint prevents a second route, the report gives `null` for the reference shares.
If a route stops early, the reference shares are also `null`.

### Set the operating power of a footprint

Set `PowerDissipation` on each fitted footprint. Use a non-negative decimal number and
`W`, `mW`, `µW` or `uW`. Use a decimal point. Field names and units are case-sensitive.
For example, set R1 to `500 mW` and R2 to `0 W` even if both have the same part number.
The alias `FYTA_POWER` also accepts a number without a unit. The report identifies these
values as watts. Repeated fields must specify the same power. A missing unit on
`PowerDissipation`, an invalid number or a conflict stops the calculation.

The report for `--infer-currents` shows the field text, units and operating watts.
The placement report also shows the source of the selected power. A caller override takes
priority over the field. The resolver gives a named case (`--dc-cases`) priority over the caller. Zero is a specified load. If no
load is specified, the placement loop uses the larger positive value from the cached
rating and the inferred maximum, if available. It does not add these values. A generic `Power` field and the part value do not
specify operating power. A part marked DNP adds no device heat. Its copper can still
produce Joule heat. Temperatures are simulation results. They have no measurement validation.

## Use a layout from an earlier revision

Use an unrouted target board. Lock the connectors and other parts that must stay in position.
Use a separate output file. For example, this command saves the new layout and the revision delta.

```bash
hyperroute --pcb-in new.kicad_pcb --reuse-layout old.kicad_pcb \
  --reuse-variant keep --pcb-out placed.kicad_pcb --place-report delta.json
```

Omit `--pcb-out` to inspect the delta without a new board file.
Omit `--place-report` to see the JSON on stdout.
Use `--floorplan FILE` for target constraints.
Do not combine this command with `--place` or routing options.
Specify each file option once. Use different paths for the board and the report.
If a name starts with a hyphen, give its directory. For example, use `./-old.kicad_pcb`.
On Windows, do not end an output name with a period or a space.
The command returns exit code 64 for these argument errors before it writes either output.

The command uses the first unique match on both boards in this order.

1. Schematic symbol path
2. Reference designator and footprint ID
3. Reference designator
4. Footprint ID and the sorted pairs of pad numbers and net names
5. Footprint ID and value
6. Package family and value

The package family is the part of the footprint name before the first underscore or hyphen, without the library name.
Each tier uses only unmatched parts. A repeated key can resolve at a later tier.
The report lists unresolved target references in `ambiguous`. The placer treats these parts as new parts.

With two or more matched fixed parts, the command selects the quarter turn and translation with the least squared position error.
The smallest angle wins a tie. With fewer anchors, it aligns the outline box centers without rotation.
The transform uses KiCad coordinates in micrometers, with positive Y down. It never scales or mirrors the layout.

| Variant | Effect |
|---|---|
| `keep` (default) | Keep legal poses on the target side. Resolve conflicts by tier, then by target reference. Place the remaining parts around them. |
| `pull` | Move each matched movable part halfway from its global position toward its reference position. Then find legal poses for all movable parts. |
| `ignore` | Use the old board only for the delta. Place the target with the reference-free placer. |

The delta gives the match tier, old and new footprint IDs, added and removed parts, changed footprints and changed nets.
A net changes if its name or pad membership changes. A part rename alone leaves the net unchanged.
The `kept` list excludes locked parts. If the legalizer cannot fit a part, `unplaced` gives its reference.
A placement failure returns exit code 1 and leaves the output board unchanged.

The command changes only the target poses. Tracks and vias stay in position.
Check the board in KiCad before routing. Run the KiCad design rule check after routing.

## Re-route after a change

When the board already has tracks (the DSN's wiring), the router keeps them and routes only
what is missing: pads that existing copper already joins count as connected
(`connections_existing` in the report), and a new connection may end anywhere on an existing
track of its net. Existing copper is never moved. So after moving a part:

In KiCad, the IPC plugin's **Re-route selected parts** does all of this. By hand:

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

## Native stages in a saved plan

Use `hyperroute --save-plan plan.json` to write the default sequence. Pair routing and
length matching are off. Enable only the stages that you need. To save a canonical copy
without routing, use `hyperroute --plan plan.json --save-plan copy.json`.
Specify `--plan` only once. Run pair inspection, standalone length matching and
placement in separate commands.

For pairs, length matching or teardrops, export the DSN from the same board before you add tracks.
Use the same copper layer order, pad references, pad numbers and nets. Keep the project
and custom rule files beside the PCB. Specify separate output paths.

```text
hyperroute --input board.dsn --output routed.ses --pcb-in board.kicad_pcb --pcb-out routed.kicad_pcb --plan plan.json --plan-report stages.json
```

For example, this plan routes the pairs that the board identifies, checks their skew,
routes the other nets and adds teardrops. Change the example limit to the design limit.

```json
{
  "schema_version": 1,
  "fail_fast": true,
  "stages": [
    {"stage": "diff_pairs", "params": {"skew_budget_mm": 0.25}},
    {"stage": "route"},
    {"stage": "cleanup_hygiene", "params": {"teardrops": true}},
    {"stage": "verify"}
  ]
}
```

- Put one `diff_pairs` stage before routing. Select `joint` or `lead_and_follow` with
  `mode`. To limit the selection, set `pair_rules` to an array of objects with a pair
  `name` and optional `width_um` and `gap_um` preferences. A zero uses the board preference.
  The tuner checks `skew_budget_mm` and `skew_budget_ps` when specified. A pair value
  overrides the stage value for that unit. The board limit still applies.
- Put `length_match` after routing and before cleanup. Each entry in `groups` needs
  `name` and `net_patterns`. Use `target_mm` and `tolerance_mm` for length.
  For delay, set `time_matching` to true and use `target_ps` and `tolerance_ps`.
  Omit the target to match the longest or slowest member. Omit groups to use the
  project profiles and automatic DDR groups. An empty group or an unmet limit
  rejects the stage. The matcher cannot change a protected pair.
- Set `via_reduce` in `cleanup_hygiene` to require the via reduction pass of the
  preceding route. Keep route cleanup on. The report rejects the request if the
  router skipped the pass. Only verification can follow teardrops.
- The CLI has no zone refill backend. It rejects `refill_zones` before execution.
  Refill zones and check DRC in KiCad. Use the PCB output for teardrop zones,
  locks and tuning properties. The SES file carries the tracks and vias.

Use inputs without tracks, arcs or vias. Do not combine native board stages with
generated planes, CLI net filters, current sizing, a starting session, checkpoints,
normalization, fab escalation or separate board repairs. Use route stage patterns
to select nets. Do not combine explicit net protection with teardrops.

The native board and session change together at each accepted stage. Native plans
always roll back a failed or regressive stage, even if `rollback_on_regression`
is false. A rollback makes the result incomplete. Set `fail_fast` to true to skip
the remaining stages after a rollback. Inspect the stage notes, errors and kept
metrics in the report. Check the imported copper before use.

## Pin order and delay

Use `--plan` with a version 1 pipeline plan. Use `--plan-report` to save the results.
This example connects four loads in sequence. The delay limit applies only to the path from U2 to U4.

```json
{
  "schema_version": 1,
  "pin_constraints": [{
    "net": "CLK",
    "topology": "chain",
    "order": ["U1-1", "U2-1", "U3-1", "U4-1", "U5-1"],
    "max_stub_mm": 0.5,
    "delays": [{"from": "U2-1", "to": "U4-1", "min_ps": 30, "max_ps": 60}]
  }],
  "stages": [{"stage": "route", "id": "route"}]
}
```

Select a single `net` or a single `class` by its exact name. Each net can have only one constraint.
Use the DSN pin name (`REF-PIN`). For a bus, a reference alone can identify one pin on each net.
The reference must select exactly one pin per net. Use the same names in the order and the delay windows.

- For `chain`, start with the source and include each load once. The router targets the preceding pin.
  Each intermediate load must join the path to the last load after the previous tap.
  The stub runs from the tap to the load.
- For `star`, replace `order` with `"hub": "U1-1"`. Each load must have a separate arm to the hub.
  The stub limit applies to each complete arm.
- For `tee`, give the source and two loads in `order`. The router connects the first load to the source.
  The second load must join that track between pins. Measure each stub from the junction to the load.

The stub limit and the delay windows are optional. Both limits of a window are inclusive.
The router checks these limits after the last stage. It does not tune the delay.
A violation, a missing path or a loop prevents a clean verdict. Read `pin_audits` in the plan report.

The audit uses track centrelines and via spans, including retained copper. It treats each pad as one node.
A plane or a connection through track edges alone cannot establish a path in this model.
The DSN has no stackup. The audit uses the length matcher's FR4 estimates and a 1.6 mm board
with equal layer spacing. It excludes package delay. Check the actual stackup before you accept the design.
The plugin plan format cannot store these constraints. Omit `pin_constraints` to keep the usual pin order.

## Kelvin sense-tap and quiet-zone contracts

Add `sense_taps` and `decoupling_loops` to a version 1 pipeline plan (`--plan`) when a feedback or
sense trace must join a regulated power rail at a specific capacitor pad instead of an inductor pad
or noisy load copper.

```json
{
  "schema_version": 1,
  "sense_taps": [{
    "name": "vout_fb_tap",
    "net": "/VOUT",
    "sense_pin": "U1:FB",
    "allowed_tap_pads": ["C6:1"],
    "forbidden_shared_load_pads": ["L1:2"],
    "tap_radius_um": 750,
    "quiet_sense_nets": ["/FB"],
    "quiet_keep_away": [{
      "net": "/SW",
      "min_clearance_um": 600,
      "adjacent_layer_guard": true,
      "hard": true
    }]
  }],
  "decoupling_loops": [{
    "name": "u1_driver_vcc_c7",
    "role": "driver_vcc",
    "ic_supply_pin": "U1:VCC",
    "cap_supply_pad": "C7:1",
    "cap_return_pad": "C7:2",
    "ic_return_pin": "U1:GND",
    "max_loop_mm": 6.0,
    "max_detour_ratio": 2.5
  }],
  "stages": [{"stage": "route", "id": "route"}]
}
```

- During routing, HyperRoute restricts the `sense_pin` connection to `allowed_tap_pads`, bars
  `forbidden_shared_load_pads` and main load copper outside `allowed_tap_pads`, and keeps sense
  copper out of `quiet_keep_away` envelopes on the same layer and adjacent layers.
- During verification and board audit, HyperRoute builds the copper graph over tracks, routed arcs,
  vias, pads, and refilled zone polygons. It emits `SenseTapViolation` when the first physical
  junction with main load copper lies outside `tap_radius_um` of `allowed_tap_pads` or touches a
  forbidden pad, and `QuietZoneViolation` when sense copper enters a switching keep-away envelope.
- Each `decoupling_loops` row measures the shortest routed copper and via-barrel loop length
  (`IC_supply_pin -> cap_supply_pad | cap_return_pad -> IC_return_pin`) in millimetres and compares
  it against the Euclidean pad distance to detect slotted-pour detours.
- Leave `sense_taps` and `decoupling_loops` empty to keep default routing byte-identical with zero
  overhead.

## Copper clearance

To try a larger gap first, use a plan such as this one with `--plan`.

```json
{
  "schema_version": 1,
  "stages": [
    {"stage": "route", "id": "wide", "params": {"clearance_scale": 1.5}},
    {"stage": "route", "id": "finish"},
    {"stage": "verify"}
  ]
}
```

The first stage multiplies the larger of the net clearance and the board minimum by 1.5.
The target stops at 500 µm unless the original rule exceeds 500 µm.
A 400 µm rule thus becomes 500 µm. A 600 µm rule stays at 600 µm.
The router keeps the pad and custom rule floors and adds the usual safety margins.
The second stage keeps the accepted copper and tries the remaining connections at the original clearance.

The scale must be a finite number of 1 or more. A value of 1 gives the same route as an absent key.
The plan parser rejects an unknown key. In a plugin plan, the key belongs in the `options` of the `route` stage.

The routing report from `--report` gives two ratios without units.
The report uses the final route in memory before the writer rounds the session coordinates.
Near the 1.10 limit, the rounded coordinates can give a different result.

- `clearance_min_ratio` is the minimum of the gap divided by the applicable clearance for each pair.
  A gap of 210 µm with a 200 µm rule gives 1.05.
- `tight_segment_share` counts the segments with at least one ratio of 1.10 or less.
  It divides this count by the number of applicable segments. Each segment counts once, regardless of length.

Each pair contains a new track segment and foreign copper on the same layer.
The copper can be a pad, a via, a track or a fixed copper area.
With `--obstacle-zones`, the report includes the fixed zones that have a net.
It measures the gap to the zone boundary or a window. It excludes zone outlines without a fixed obstacle.

The gap is the distance between copper edges. The rule includes board, net, pad, hard keep-away and custom clearance floors.
It excludes the temporary scale and the safety margins.

The report excludes zero-length segments, holes, board edges, mask openings and nonconductive keepouts.
It skips pairs without a positive clearance rule.
If no pair qualifies, both values are `null`. These ratios do not replace the KiCad DRC check.

## When something stays unrouted

`-v` prints, and the `--report` JSON lists under `unrouted_details`, why each net is
incomplete, pad by pad. The reasons and what to try:

| Reason | What it means | What to try |
|---|---|---|
| outside the board outline, across the board outline, in a cut-out of the board | The pad is off the board: its copper is not wholly inside the outline. Its connections are not counted. | Move the part, or the outline. |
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
several nets (the part extra threads can speed up). A line under the table counts the searches
that found no path, those that repeated a search already made, and the fallback searches the
router skipped because they could only fail (each phase's `repeats` in the report).
`--profile-searches N` lists the N searches
that expanded the most nodes, with their net and phase. Both are in the `--report` JSON too
(`phases`, `work`, `top_searches`). A long run is usually a few nets: the list names them.

`--count-cost-first` is a measurement for the router's developers. It counts the legality tests
the search runs on each neighbouring cell, by kind, and how many of them would be skipped if the
search first asked whether the neighbour was already reached at no greater cost. It changes no
route. The counts are in `-v` and under `work.legality` in the report.

`--count-target-failures` and `--pin-order` are developer measurements from plan item 33.
`--count-target-failures` floods backwards from each failed search's target inside the same window
to count how many failures end within 1k, 10k and 100k cells (`work.target_failures` in `-v` and
the report), without changing any route. `--pin-order` selects the pad chaining order within a net
(`prim`, `farthest`, or `dsn`; default `prim`).

## Custom design rules

The plugin and `tools/kicad_roundtrip.py` carry positive local pad clearances into their DSN
exports. Each floor follows that physical pad on its copper layers and around its drill, including
unnumbered mounting slots. KiCad’s ordinary File → Export → Specctra DSN omits this information.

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
- **Joint repair.** The optional `--conflict-repair` pass tries routes for 5 to 20 nearby nets together.
  It runs after ordinary repair and cleanup. The default is off.
  The `conflict_repair` section of `--report` shows how many groups the solver tried (`zones`)
  and how many connections it added (`gained`). In a plan, these counters include each route stage that the plan keeps.
  A repeated repair counts again. A failure to find a route applies only to the candidates in that group.
- **Speed:** results are the same for any `--threads`. Very large grids (over 250k cells per
  layer) use coarse corridors automatically, and long post-negotiation searches automatically
  activate an admissible obstacle- and congestion-aware backward heuristic (passing
  `--astar-weight` above 1 keeps the plain octile heuristic). On large multi-layer boards,
  `--global-route` (opt-in, plan item 11) plans congestion-aware coarse corridors before
  negotiation, trading a few connections for much fewer expansions (`video`: -41% expansions,
  5 fewer routed; off by default because it drops connections on dense 2-layer boards such as
  `interf_u`).
- **Many cores on a large board: `--max-scratch-mb`.** Every worker thread keeps its own search
  state over the whole grid, and the router starts only as many workers as fit in 2048 MiB: on
  KiCad's video demo that is 4, whatever `--threads` says. On a machine with memory to spare
  give it more (`--max-scratch-mb 16384` lets video have 32 workers). The report's `workers`
  says how many a run had. The routes are the same for any value.
- **`--first-pass-at-once`** (off by default) routes all the nets of the first negotiation pass
  across the workers at once. The routes are the same; on a 16-core PC it gave no
  measurable gain on any of the 8 KiCad demos (2026-11-22). With it the batch size does not cap the workers.
- **Experiments on how negotiation converges: `--converge LIST`** (plan item 28; off by
  default, and each one changes the routes). The list names one or more of `order`,
  `handoff=N`, `tail-partial=N`, `big-partial=N`, `two-phase`, `spread`, `decay` and `soft-margin`; README.md's
  option table says what each does. They exist to be measured, not as a recommendation: what
  each did on the 8 KiCad demos is in [PERFORMANCE.md](PERFORMANCE.md).
- **Large boards on Windows: `--large-pages`.** The router's big arrays are then asked for in
  large pages, which measured 5 to 10% faster on the three demos where a difference could be
  seen (the two largest among them) and changes no route. Windows grants them only to an
  account with the "Lock pages in memory" right (Local Security Policy, Local Policies, User
  Rights Assignment; sign out and in again after granting it). Without the right, or when
  Windows refuses, the run goes on as without the option, and a note on standard error and the
  report's `large_pages` say how much was obtained. Memory in large pages cannot be paged out
  while the router runs. On Linux the option asks for transparent huge pages.
- **Results differ from Freerouting?** [OTHER_ROUTERS.md](OTHER_ROUTERS.md) shows how to compare
  both on your own boards, scored by KiCad's DRC.

## Simulate DC loads

Use a board with routed copper and saved zone fills. This command does not route or refill the board.

```text
hyperroute --pcb-in board.kicad_pcb --dc-cases cases.json --report loads.json --report-html loads.html
```

Use this format for `cases.json`. Replace the net, reference designators and pins with those on your board.

```json
{
  "schema_version": 1,
  "grid_pitch_um": 250,
  "thresholds_a_mm": [3.7, 7],
  "cases": [
    {
      "name": "Transmit",
      "net": "VCC",
      "reference": {"ref": "J1", "pin": "1"},
      "terminals": [
        {"ref": "U1", "pin": "2", "current_a": -0.25},
        {"ref": "U2", "pin": "3", "current_a": -0.1}
      ],
      "power_w": {"U1": 0.05, "U2": 0}
    }
  ]
}
```

Give each case a unique name. Use one net and one reference pad per case.
Use strings for the pin numbers. Positive current enters the copper. Negative current leaves it.
The reference pad is at 0 V and supplies the balance. Omit it from the terminal list.
Each pad must occur once and have a path to the reference on the solver grid.
This includes pads with zero current. A grid can hide a small gap or miss a thin track.
Check connectivity in KiCad and repeat with a finer grid.

The example shows the defaults for the two optional settings `grid_pitch_um` and `thresholds_a_mm`.
Use a positive pitch. The solver rounds the cell counts and reports the actual X and Y pitch.
It refuses grids above 250,000 cells per layer. Use two increasing, non-negative thresholds.
The area for each threshold includes the copper fraction of each cell above that limit, on all layers.
The solver multiplies the lateral current density in A/mm² by the local layer thickness in mm.
This map excludes vertical barrel current. The JSON gives each layer's thickness and its source.

Use the optional `power_w` object for operating dissipation in watts. Zero cancels a load.
An omitted reference keeps its input heat source. Each case starts from the original board.
A part marked DNP is not fitted. A case cannot add heat from this part. Its pads still conduct
current and contribute to copper loss. In the JSON, `source` is `dnp`, `case`, `caller`, `footprint` or `board`, and `operating_power` records the resolved inputs.
The `case_w` and `board_w` values show the two inputs. A missing input is `null`.
The `power_w` value shows the watts used for the part. It is zero for a DNP part.
For a new source, the solver uses the box around that part's copper pads on the first pad's layer.
The CLI reads `PowerDissipation` and `FYTA_POWER` footprint fields when loading the board.
The thermal model uses the rectangular copper domain and the solver's default cooling assumptions.

Omit `--report` to send JSON to standard output. The HTML shows both outer faces in board coordinates.
The peaks and areas include inner layers. The maps show simulations without measurement validation.
Exit code 4 indicates a board, case or solver error. No report is written for a failed simulation.
Exit code 64 indicates a command error. Exit code 1 indicates a report write error.

### Power-rail V_min sign-off and sense-branch separation

Add optional fields to `--dc-cases` to check supplied pin voltages against minimum operating limits.
You can also pass `--part-data CACHE` with `--dc-cases` so parts without an explicit `v_min` use
cached `v_in_min_v` values when present.

- `via_wall_um` (top-level or per-case): plated via barrel wall thickness in micrometers (default `25`).
- `ambient_c` (top-level or per-case): reference temperature in degrees Celsius (default `25`).
- `v_source_nom` and `v_source_min`: nominal and worst-case minimum source voltages in volts.
- `return_net`, `include_return_drop`, `return_reference`, `return_terminals`, and terminal `return_pin`:
  solve the return network and include return voltage rise in `V_pin = V_source_min - dV_supply - dV_return`.
- `v_min` (per-terminal number, per-case number, or per-case object keyed by reference or `REF-PIN`) and `device_v_min`:
  minimum required supply voltage at participating load pins.
- `sense_pins` (array of `{"ref", "pin", "current_a", "max_sense_mohm", "kelvin_reference"}`), terminal `sense`,
  `max_sense_mohm`, and `sense_current_threshold_a` (default `0.001` A): separate high-impedance sense, feedback,
  and bias branches from power-delivery tracks and parallel stitching-via clusters so sense traces are not charged
  with full rail current. Parallel stitching vias within `via_cluster_pitch_um` (default `2500` um) or bridging the
  same pour pair share cluster current.

When a case uses these fields, the JSON report includes a `vmin_signoff` object and the HTML report adds a
`V_min sign-off` section. Both carry the Decision 39 simulation disclaimer, copper layer thicknesses and sources,
via wall thickness, temperature, and solver grid pitch. Finding codes:

- `vmin.pin_undervoltage`: a power load pin voltage falls below `v_min`.
- `vmin.series_pour_neck`: a thin series track bridges split pours or a pour constriction falls below required width.
- `vmin.power_track_ampacity`: a power-delivery track exceeds its IPC-2152 current limit.
- `vmin.via_cluster_ampacity`: a parallel via cluster or its peak via exceeds its IPC-2152 barrel current limit.
- `vmin.kelvin_sense_resistance`: a declared Kelvin-sense leg exceeds `max_sense_mohm`.

## Checking a result yourself

```bash
python3 tools/kicad_roundtrip.py run my_board.kicad_pcb out/ build/hyperroute
```

This strips a copy of the board, routes it, imports the result and runs `kicad-cli pcb drc`. It
prints a JSON summary with the number of new DRC violations, which should always be 0. Your
board file is never modified.

### Check the return path at a signal via

Use a native board with a copper stackup and saved zone fills. For example, run
`hyperroute --pcb-in board.kicad_pcb --return-via-mm 1 --audit-json audit.json --report-html audit.html`.
This command reads the existing copper. It does not route the board or fill zones.

Read `signal_integrity.reference_transitions` in the JSON report or **Reference transitions**
in the HTML report. The audit checks consecutive signal layers in stack order at each connected
group of vias or plated pins. It omits a change that uses the same continuous reference island.
The two reference fields give the layer and net on each side.

- `pass` means the nearest connected return is at or below the limit (default 2.5 mm).
- `fail` means the return is too far away or the audit found no connected return.
  A missing distance is `null`. It does not mean zero.
- `unknown` means the stackup is incomplete, a probe found no reference fill on
  one side, or the probes found more than one possible reference. Read the reason.
  Check the layer order and saved fills. If there are several possible planes or
  islands, examine each return path.

The advisory checks the barrel group centre and the tracks at the transition.
It starts at the nearest point on a straight segment or arc. It follows the track
in both directions to the end or the probe limit, whichever comes first.
The limit is the barrel diameter plus 0.25 mm, with a minimum of 0.5 mm.
On an arc, the distance follows the curve. A nearby fill beside the track does
not establish the reference.

For one reference net, the distance is to the nearest via or plated pin that connects
both islands. For different nets, it is to the midpoint of the two pads of a capacitor.
The audit checks two-pad parts with a C reference followed by digits. It excludes parts
marked DNP. Each pad must reach its reference island directly or through copper on the
pad layer and a connected group of barrels. Check the part value, assembly and return
impedance separately.

These results are advisory. The existing via-only check uses its own limit and can still
flag a change between different nets when a capacitor connects them. The advisory does
not change the routing score, board verdict or exit code.

### Check limits for a net

Supply a UTF-8 JSON file with `--net-bounds`. Use `--pcb-in` for the native board.
For a check after routing, add the same options to the DSN command.

```bash
hyperroute --pcb-in stage.kicad_pcb --net-bounds limits.json --audit-json audit.json --report-html audit.html
```

This example uses synthetic limits for two nets of a power stage.
Use the limits from your design.

```json
{
  "schema_version": 1,
  "nets": {
    "SW":  {"max_area_mm2": 2, "max_length_mm": 6, "min_width_mm": 0.5},
    "VIN": {"min_width_mm": 1}
  }
}
```

Use exactly these two top-level keys. Specify one or more nets.
Use the exact net name, with the same case as on the board.
Each net needs at least one of the three limits.

Each limit must be a finite positive number. A value at the limit passes.
The reader rejects duplicate or unknown keys, empty names, control characters and extra text.

The audit does not round the limits or add a tolerance.
For coordinates on the KiCad grid, it subtracts the endpoints in nanometers.
It keeps fractional coordinates between grid points and does not round diagonal lengths to whole nanometers.
For an unchanged track, it reads the width in millimeters from the board file.

| Limit | Measurement |
| --- | --- |
| `max_area_mm2` | The audit adds the area of routed tracks and via lands on each copper layer. It counts overlaps once per layer. It excludes the pad outlines of this net and the via holes. It rounds the result to the nearest 0.000000001 mm². |
| `max_length_mm` | The audit adds the full centerline length of each track, in mm. This includes branches, duplicate tracks and the parts under pads. It excludes vertical travel through vias. |
| `min_width_mm` | The audit finds the largest track width that permits a path between all pads. Each track on the path must have at least this width. A narrow stub or an alternative narrow path does not reduce the result. |

The reference `pad_gap_tree_mm` gives the shortest tree length between pad outlines.
Each edge uses the shortest gap in the board plane, independent of the layer.
The length limit applies to the full track length. The reference helps you select that limit.

Tracks must touch on the same layer. Plated holes connect their copper layers.
Pads and vias do not set a track width. Zones, teardrops and graphics do not contribute to these measurements.
The check does not assess current capacity.

The audit fails the net if its pads are disconnected. In this case, the path width is zero.
If only pads and vias connect the pads, the audit cannot give a track width.
An unknown net, fewer than two pads, invalid geometry or a routed arc prevents a measurement.
The audit accepts rectangular, circular, oval and roundrect pads, round drills and vias with a uniform pad stack.
It refuses custom pad stacks, chamfered pads, backdrills and vias that omit unused lands.

Read `net_bounds` in the audit JSON or **Net bounds** in the HTML report.
Each net has a result and a reason if the audit cannot verify the path or geometry.
Each limit has a measured value, a permitted value and a result.
An unavailable value appears as `null` in JSON and fails that check.
Check the result for the **net** even when all its upper limits pass.

The console gives the number of nets that passed. The checks do not change copper, the board verdict or its exit code.
An invalid file gives exit code 64. A file that the program cannot open gives exit code 1.
Without `--net-bounds`, the reports omit this section.
