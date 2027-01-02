# HyperRoute CLI User Guide

[Printable PDF](CLI_USER_GUIDE.pdf) · [Desktop GUI guide](GUI_USER_GUIDE.md) · [Full reference](USER_GUIDE.md) · [Tutorial](TUTORIAL.md)

Start with the two-layer bus in section 4. You will route ten connections, inspect the copper and check what the router preserved. For a production board, finish with a zone refill and KiCad design rule check (DRC) using the original project rules.

## Contents

1. [Install and check your environment](#1-install-and-check-your-environment)
2. [How the deterministic engine works](#2-how-the-deterministic-engine-works)
3. [Choose your KiCad 10 workflow](#3-choose-your-kicad-10-workflow)
4. [Route your first board](#4-route-your-first-board)
5. [Command anatomy, JSON reports and exit codes](#5-command-anatomy-json-reports-and-exit-codes)
6. [Control routing quality, clearances and planes](#6-control-routing-quality-clearances-and-planes)
7. [Differential pairs, length matching and pin swaps](#7-differential-pairs-length-matching-and-pin-swaps)
8. [Floorplanning and legal component placement](#8-floorplanning-and-legal-component-placement)
9. [Whole-board audits, visual reports and EMC screening](#9-whole-board-audits-visual-reports-and-emc-screening)
10. [Thermal, DC current inference and SPICE triage](#10-thermal-dc-current-inference-and-spice-triage)
11. [IPC-7351 footprints, 3D packages and Gerber checks](#11-ipc-7351-footprints-3d-packages-and-gerber-checks)
12. [Schematic editing, synchronization and Prompt to PCB](#12-schematic-editing-synchronization-and-prompt-to-pcb)
13. [Automation, job files, persistent sessions and Git diffs](#13-automation-job-files-persistent-sessions-and-git-diffs)
14. [Cross-editor formats and companion tools](#14-cross-editor-formats-and-companion-tools)
15. [Troubleshooting and publishing](#15-troubleshooting-and-publishing)

---

## 1. Install and check your environment

Download the CLI ZIP for your platform from GitHub Releases or a release workflow run. Extract `hyperroute-<tag>-<platform>.zip`. Include the leading `v` in the tag.

| Platform suffix | Executable | What to check |
| --- | --- | --- |
| `windows-x86_64` | `hyperroute.exe` | Install the x64 Microsoft Visual C++ Redistributable. In PowerShell, use `.\hyperroute.exe` from the extracted directory. |
| `macos-arm64` | `./hyperroute` | Use the Apple Silicon build. |
| `linux-x86_64` | `./hyperroute` | Check that the binary has execute permission. |

Put `hyperroute` on `PATH`. In POSIX shells, a trailing `\` continues a command. In PowerShell or Command Prompt, remove each trailing backslash and join the lines with spaces.

```bash
hyperroute --version
hyperroute --help
hyperroute --doctor
hyperroute --doctor=json
```

The doctor checks CPU features and KiCad detection. Confirm KiCad 10 with `kicad-cli version` for board viewing and DRC. A DSN route needs neither KiCad nor a model pack.

---

## 2. How the deterministic engine works

The CPU router breaks equal-cost ties by node index and counts search work in A* expansions. Given the same build, inputs, settings and filenames, changing the worker count should preserve the session bytes. Compare `.ses` bytes. The JSON report includes variable timings. A wall-clock limit or cancellation can stop the run at a different point.

![Five stages from design files to a verified route and reports](images/cli-guide/ill-01-cli-architecture.svg)

*Figure 1. The routing path and related commands. Preflight, placement and audit can run as separate jobs.*

> The internal verifier checks copper clearance. Import the session into a copy of the source board or open the routed copy. Refill zones and check connectivity and project rules in KiCad.

---

## 3. Choose your KiCad 10 workflow

Use Specctra when you plan to import a session in the PCB Editor. Use native files when you need a board copy or want to inspect the stackup, rules and zones. Keep the matching `.kicad_pro` and `.kicad_dru` beside the original `.kicad_pcb` with the same base name.

![Specctra export, route and import compared with direct KiCad board routing](images/cli-guide/ill-02-kicad-roundtrip.svg)

*Figure 2. Both paths finish in KiCad with the original project settings.*

### Exchange a session

In the PCB Editor, select **File > Export > Specctra DSN**. Keep the board unchanged until you import the session. In the copy, select **File > Import > Specctra Session** and choose `b.ses`.

```bash
hyperroute --input b.dsn --output b.ses
```

### Write a native board

The first command routes directly from the board. The second uses a DSN from that same revision and supplies native context. Choose one. Give every output a new name.

```bash
hyperroute --pcb-in b.kicad_pcb --pcb-out routed.kicad_pcb --report route.json
hyperroute --input b.dsn --output b.ses --pcb-in b.kicad_pcb \
  --pcb-out routed.kicad_pcb --report route.json
```

### Check the rules before export

```bash
hyperroute --input two_layer_bus.kicad_pcb --preflight --report preflight.json
```

For this read-only operation use `--input` with the native board. Adding `--pcb-in` or supplying a DSN with it gives exit 64. Omit `--report` to read JSON on standard output. Inspect `ok` and `faults` first. Exit 1 indicates a fault or an error.

On the tutorial board, `rule_coverage.board_net_count` is 10, `rule_coverage.diagnostics` is empty and `rule_coverage.unmatched_dru_selector_count` is 0. Both clock selectors match `CLK`. Looking up these fields at the top level misses them. Figure 10 shows the PowerShell selection.

---

## 4. Route your first board

Copy the four `two_layer_bus` files from `examples/tutorial/02_two_layer_bus/` to a working directory and run these commands there. Use the supplied DSN for this example. The example joins two ten-pad strips with a clock, a ground net and eight data lines.

```bash
hyperroute --doctor
hyperroute --board-facts two_layer_bus.kicad_pcb
hyperroute --input two_layer_bus.dsn --output two_layer_bus.ses \
  --pcb-in two_layer_bus.kicad_pcb --pcb-out two_layer_bus_routed.kicad_pcb \
  --progress --report two_layer_bus.json
```

![PowerShell showing hardware checks, board facts and ten completed bus connections](images/cli-guide/01-cli-doctor-and-route.png)

*Figure 3. Selected terminal output. The summary gives 10/10 connections and 10/10 complete nets. Progress goes to standard error alongside diagnostic messages.*

### Read the result before opening the board

The route summary is on standard output. With `--progress`, look for JSON messages where `progress` is `negotiate`. The `pass` number and `nets_in_conflict` tell you whether negotiation is resolving conflicts. Other standard error lines can be plain text.

| Report fields | Result on this example |
| --- | --- |
| `connections_routed` and `connections` | Both are 10. |
| `nets_complete` and `nets_to_route` | Both are 10. |
| `connections_off_board` and `nets_not_selected` | Both are 0. |
| `pins_not_found` and `verifier_violations` | Both lists are empty. |

### Inspect the copper

Open the routed board in KiCad. For a local WebGL viewer, run `hyperroute --live-board two_layer_bus_routed.kicad_pcb` with KiCad 10 on `PATH`. Stop the viewer with Ctrl+C. To compare both boards, run the Python tool from the repository root, using paths to your copies.

```bash
python tools/visual_report.py --pcb two_layer_bus_routed.kicad_pcb \
  --before two_layer_bus.kicad_pcb --out visual_route.html
```

![Visual report of the routed bus with front and back copper layers](images/cli-guide/05-visual-route-report.png)

*Figure 4. The report shows front and back copper separately. Follow a data line from one strip to the other, checking the layer at each via.*

### Compare the two boards

In the tutorial report, `GND` is blue and the other nets are grey. Use `--highlight-nets CLK,D0` to highlight other signals. The `--before` board supplies the original layout. To add routing findings, pass `--route-json two_layer_bus.json`. Supply a KiCad DRC export with `--drc-json` or run the check with `--run-drc`. Choose one DRC source. With neither, an empty findings list tells you nothing about KiCad DRC.

### Close the loop in KiCad

1. Open a copy of the original project and import `two_layer_bus.ses`. Alternatively, open the routed board with the matching project rules. Avoid importing the session a second time.
2. Refill the zones. Run **Inspect > Design Rules Checker** and inspect both violations and unconnected items.
3. Compare with the original DRC report. Investigate every new violation and open connection. Section 11 shows how to check for unexpected changes to pad geometry and net assignments.

> In this tutorial run, KiCad 10.0.9 reported ten unconnected items before routing and none after. Both reports had the same two footprint library warnings because the local library table lacked the `Tutorial` library. Check your own baseline.

---

## 5. Command anatomy, JSON reports and exit codes

A routing command names the design, chooses its outputs and adds any routing controls. Keep the session, board and report at separate paths. A read-only check often has a different input convention. See `hyperroute --help` for the form of each command.

![Routing command grouped by input, board context, output policy and report, with six exit codes](images/cli-guide/ill-03-command-anatomy.svg)

*Figure 5. The coloured groups form one routing command. The six codes come from `include/kr/cli.hpp`.*

### Exit code reference

| Code | Constant | Interpretation |
| ---: | --- | --- |
| 0 | `kExitOk` | The operation succeeded. For routing, check the scope and counts. For tuning, check the requested targets. |
| 1 | `kExitError` | Input, preflight, file or runtime failure. Inspect standard error and any `completed_outputs` in the error report. |
| 2 | `kExitPartial` | Open connections, an incomplete check or a refused change. A prompt safety refusal also returns 2. |
| 3 | `kExitDrcFailed` | A verification, audit or hard rule failed. Read the verdict and findings. |
| 4 | `kExitSimulationFailed` | A DC case input or simulation solver failed. |
| 64 | `kExitUsage` | Unknown flag, missing argument, incompatible mode or invalid path combination. |

### Decide whether to use the result

On a route, compare `connections_routed` with `connections` and `nets_complete` with `nets_to_route`. Check `pins_not_found`, `connections_off_board`, `nets_not_selected` and `verifier_violations`. A pad outside the outline can fall outside the connection count.

Use `--require-complete` on a DSN or native route to withhold new route files on failure. Old outputs can still exist. Save the process status before running another command. Do not combine this gate with checkpoints, resume, swaps or disabled input verification.

---

## 6. Control routing quality, clearances and planes

Start with the default CPU route. Save the session and JSON report before changing one setting. Compare open connections, DRC findings, vias and expansions on the same input. A smaller search grid can cost more work without removing the blockage.

### Set the routing rules

| Control | Default and effect |
| --- | --- |
| `--threads N` | All hardware threads, subject to memory, batch and net limits. Use 1 to check repeatability. |
| `--grid-um N` | Automatic pitch when omitted or 0. Distances with the `-um` suffix are in micrometres. |
| `--edge-clearance-um N` | Board edge clearance defaults to 500 µm. `--min-clearance-um N` sets a board-wide floor, initially 0. |
| `--clamp-net-class-min` | Off. Raise class values below the board minimums. Check project rules before using this option. |
| `--neckdown-um N` | Within 1000 µm of a pad, a wide net can narrow to the thinnest class width for access. Set 0 to disable. |
| `--via-cost N` | Automatic cost in grid steps. Use `--via-span FROM:TO:KIND[:DIAMETER_UM:DRILL_UM]` for each permitted layer pair. Kinds are `through`, `blind`, `buried` and `micro`. |

### Keep existing copper

Incremental routing starts automatically when the DSN contains wiring. Use `--only-nets CLK,D0` to limit work or `--protect-nets CLK,GND` to preserve those nets. The latter also accepts patterns or `@FILE`. With `--pcb-in`, `--normalize-existing` aligns wire ends and splits T-junctions. Protection also normalizes the other wires when native context is present.

### Decide how to connect planes

`--auto-planes` is opt-in. It can detect inner power or ground regions on boards with four or more layers and eligible `B.Cu` ground pours on two-layer boards. Use `--plane GND:In1.Cu` on a board with that layer to set or override the assignment. By default, the router protects inner layers of type `power` from automatic tracks and arcs, reports outer `power` layers in `notes`, and accepts `--protect-outer-power-layers` (or `"protect_outer_power_layers": true` and `"power_layer_allowlist"` in a routing plan) to protect outer power layers as well. Check the filled islands and pad connections in KiCad.

`--plane-share` takes a radius in micrometres. Zero keeps dedicated vias. `--plane-solid-nets` takes a comma-separated list for solid pad connections. Check solderability before replacing thermal reliefs.

### Bound the search

Wide-batch negotiation and fine-pitch escape planning default to on. `--max-iterations` defaults to 20 passes, or 40 with `--no-wide-batch`. `--stall-iterations` defaults to 6 without progress. Zero disables that stop. `--no-escape-planner` removes the reserved escape step.

For a failed connection, add `--explain-unrouted` and a `--report` file. Add `--diagnose-opens` to test counterfactual copper removal and report verified repair-depth upper bounds on disposable copies without changing the session. Add `--topological-cdt` to try planar Constrained Delaunay routes with checked curved tracks on two-pad nets (`--pcb-out` writes native arcs; `.ses` writes chords). Use `--preview-conflicts NET` with a report to inspect one open connection without writing a session or board.

### Run a staged plan

`--autoroute` selects the built-in sequence. To inspect or change the stages, save the active plan with `--save-plan plan.json` and use `--plan plan.json` on the next route. Add `--plan-report stages.json` to record stage results.

---

## 7. Differential pairs, length matching and pin swaps

Work on a copy. Decide whether you need to inspect a routed pair, add length to selected traces or exchange logical assignments on an unrouted board. These operations have different preconditions.

### Find a declared pair

```bash
hyperroute --list-diff-pairs board.kicad_pcb
hyperroute --input board.kicad_pcb --inspect-diff-pair USB_D --report pair.json
hyperroute --input board.kicad_pcb --inspect-channel spec.json --report chan.json
```

Use the list command alone. It returns JSON with nets and pairs. Replace `USB_D` with the name of a declared pair. Check leg lengths, local mismatch, uncoupled runs, reference gaps and return vias. A small difference at the endpoints can hide a larger mismatch along the route.

The channel example reads a JSON specification. With `--plan plan.json`, pass a channel name or `all` to `--inspect-channel` instead. Neither inspection changes the board.

### Guard non-pair IC escapes during pre-routed differential pairs

```bash
hyperroute --input board.dsn --output board.ses --pcb-in board.kicad_pcb \
  --pcb-out routed.kicad_pcb --plan plan.json --diff-escape-guard \
  --report report.json --plan-report plan_report.json
```

`--diff-escape-guard` is opt-in (off by default so default pair routes stay byte-identical). When a `diff_pairs` stage traps adjacent unrouted non-pair pads, it re-routes only the affected pairs outside deterministic guard halos (up to 3 outer passes) while preserving atomic coupling, polarity, clearance and skew invariants, verifies `< 1 um` pad-center plus via-barrel length invariance across `.kicad_pcb` write-back and reload, and writes `diff_escape_guard` counts (`trapped_pads_before`, `trapped_pads_after`, `guard_passes_run`, `max_reload_length_delta_um`) to the JSON reports.

### Correct skew or match delay

```bash
hyperroute --input board.kicad_pcb --tune-diff-pair USB_D \
  --output tuned.kicad_pcb --report tune.json
hyperroute --match-lengths board.kicad_pcb --time-matching \
  --length-group "data:DDR_D*;tol=5ps" --output matched.kicad_pcb \
  --length-report length.json
```

The second command selects nets by pattern. Quote the group so the shell preserves the wildcard and semicolon. For physical length, omit `--time-matching` and specify a tolerance such as `tol=0.1mm`. For delay, check the stackup, layer transitions and pad delays used in the estimate.

> Read `all_matched` and `modified` in the length report even after exit 0. A successful calculation can leave the target unmet. Inspect each group before accepting the result.

Check the group membership as well as the result. A pattern that selects no nets can leave the board unchanged even when the calculation reports success.

### Try a permitted bus swap

```bash
hyperroute --input board.kicad_pcb --swap-contract contract.json \
  --swap-bus-pins DATA --swap-change-record change.json \
  --output swapped.kicad_pcb --report swap.json
hyperroute --input swapped.kicad_pcb --revert-swap-record change.json \
  --output reverted.kicad_pcb
```

This opt-in search needs an unrouted board and a contract group of 2 to 512 single pins. It keeps a change only if it routes more connections without losing any. Run the inverse only on the matching changed board. Keep the record and reconcile the schematic, firmware pin map and board before release.

---

## 8. Floorplanning and legal component placement

On a copy of the KiCad `coldfire` demo, draw the input positions and save the inferred regions. The second command checks the rules without writing a board.

```bash
hyperroute --pcb-in coldfire.kicad_pcb --floorplan-svg floorplan.svg \
  --floorplan-out floorplan.json --report regions.json
hyperroute --pcb-in coldfire.kicad_pcb --check-floorplan floorplan.json \
  --report check.json
```

![ColdFire placement regions and net bundles in the generated SVG](images/cli-guide/04-floorplan-svg-output.png)

*Figure 6. Read the region boundaries and bundle counts before adjusting the floorplan. The drawing shows input positions.*

### Review the constraints

Edit the blocks, adjacency and keep-away rules on a copy. Distinguish `not_checked` from `met` and `not_met`. A broken hard rule gives exit 3. Use `--place-heights heights.json` for height limits.

### Place only the parts that need it

```bash
hyperroute --pcb-in board.kicad_pcb --place missing --place-only \
  --pcb-out placed.kicad_pcb --report place.json
```

`--place missing` selects unlocked parts outside the outline. `--place all` considers all unlocked parts. Add `--floorplan floorplan.json` for the same board. `--place-decoupling on` enables capacitor placement near supply pins. It defaults to off.

`--place-only` skips routing and the thermal solve. The full loop allows four correction rounds by default. Use `--roles-from reference.kicad_pcb --pcb-in candidate.kicad_pcb` to compare two legal placements with exact dual-LP HPWL bounds and KiCad 10.0.9 checks without modifying either board. Add opt-in `--place-closure` (with optional `--closure-prior FILE`, `--decap-hold-mm MM`, and `--decap-standoff-mm MM`) to run bounded UCB1 placement moves that close open connections with one routing round and KiCad 10.0.9 DRC verification. Check connector alignment and enclosure clearances.

---

## 9. Whole-board audits, visual reports and EMC screening

![Examples of board checks, current analysis, placement, fabrication and automation options](images/cli-guide/ill-04-audit-signoff-matrix.svg)

*Figure 7. These options belong to separate operations.*

### Trace a finding on a read-only audit

```bash
hyperroute --pcb-in two_layer_bus_routed.kicad_pcb --audit-board \
  --audit-json audit.json --report-html audit.html
hyperroute --pcb-in two_layer_bus_routed.kicad_pcb --finding-page 1=finding1.svg
```

Read `verdict.exit_code`. Request an existing finding only on a standalone audit.

![Audit of the routed bus with a clean verdict and advisory findings](images/cli-guide/02-audit-html-report.png)

*Figure 8. The bus passes the route checks. Advisory findings still need review.*

A clean verdict can coexist with signal integrity or hygiene findings. Check which tests ran. On this board, 20 pins have no type, so the open-input check could not run.

### Screen for EMC risks

```bash
hyperroute --pcb-in two_layer_bus_routed.kicad_pcb --emc-profile fcc_part15_b \
  --emc-json emc.json --emc-html emc.html
```

Profiles include `fcc_part15_b` (default), `fcc_part15_a`, `cispr32_b`, `cispr32_a` and `cispr25`. EMC output implies an audit. Use `--emc-config FILE` for frequencies, rise times and I/O data in JSON.

![EMC summary for the routed bus showing eight medium risks and one unassessed item](images/cli-guide/03-emc-precompliance-html.png)

*Figure 9. The report states “Chamber compliance claim: false”. Review the uncertainty bounds.*

### Follow a risk to the layout

The routed bus has eight medium findings and one unassessed item. Read the first finding in PowerShell. Keep the full JSON file so you can review the evidence and suggested action.

```powershell
(Get-Content -Raw emc.json | ConvertFrom-Json).findings[0] |
  Select-Object net,layer,pos_mm,severity,rule_id,threshold_value,units
```

The signal on `D0` changes from `F.Cu` to `B.Cu` at (108.8, 109.5) mm. The screen found no reference return via within 2.5 mm. Inspect the return path on both layers before deciding where to place a via.

EMC risk alone does not change the audit verdict or exit code. The JSON field `chamber_compliance_claim` is false. Use the lab test plan to prepare measurements.

### Check fabrication limits and test access

- Set stub limits with `--via-stub-net-um CLK=300` or `--via-stub-class-um Fast=400`. Set symmetric depth tolerance with `--backdrill-tolerance-um 25`.
- Match `--max-drill-aspect 8` and `--min-inside-radius-mm 0.25` to the fabricator's limits. The values shown are the assumed defaults.
- With `--pcb-in`, use `--test-access fixture.json` for probe access or `--dft-coverage plan.json` for assembly test evidence. Missing test evidence needs review.

### Keep repairs separate

```bash
hyperroute --pcb-in two_layer_bus_routed.kicad_pcb --repair-hygiene --add-teardrops \
  --pcb-out cleaned.kicad_pcb --audit-json cleaned.json
```

Both board paths are required. Review stub and via removals and teardrop additions. Refill and rerun DRC.

---

## 10. Thermal, DC current inference and SPICE triage

Separate the questions you can answer from the layout from those that need operating data. A board can identify a rail without telling you its worst-case load. Keep the load assumptions and source limits with the report.

### Review what the board can establish

```bash
hyperroute --input board.kicad_pcb --infer-currents --report currents.json
```

Start with `has_inferred_data`. Compare `known_branch_count` and `unknown_branch_count` and inspect `warnings`. Treat unknown currents as missing data. A zero load is a separate engineering assumption.

### Size copper for a known load

```bash
hyperroute --input board.dsn --output power.ses --pcb-in board.kicad_pcb \
  --net-current +5V:3.0A --current-plane In1.Cu --report power.json
```

This example assumes an actual `+5V` net and a continuous adjacent `In1.Cu` plane. Omit the plane option if you cannot verify continuity. Supply the real stackup, copper weights and current demand. Inspect `current_sizing` for the resulting IPC-2152 estimates.

The default allowed rise is 10 °C. Set `--temp-rise-c N` from 1 to 100 or specify a per-net rise such as `+5V:3.0A@20C`. The model assumes still air. Validate hot spots and operating margins on hardware.

### Check DC cases

```bash
hyperroute --pcb-in board.kicad_pcb --dc-cases cases.json \
  --report loads.json --report-html loads.html
```

Define the sources and loads in the case file. Inspect pin voltages and via currents for each case. Optional `current_limits` let you compare demand with regulator and fuse limits. Use `--supply-order` with a supply profile to check reachable power states separately. See the [full guide](USER_GUIDE.md) for the input schemas.

### Choose and run a simulation

```bash
hyperroute --pcb-in board.kicad_pcb --sim-triage request.json html > triage.html
hyperroute --pcb-in board.kicad_pcb --extract-pex board.spice --report pex.json
hyperroute --spice filter.cir --report filter.json --report-html filter.html
```

Triage recommends a method and estimates sweep work. The format is `text` by default, or `json` or `html` on standard output. Extraction writes a parasitic subcircuit and a manifest. The third example runs an independent deck. Use `--spice-pex board.spice` to include the extracted model in a suitable deck.

The native solver accepts one analysis per deck. External `--spice-engine ngspice` and `--spice-engine xyce` selections need their respective programs on `PATH`.

---

## 11. IPC-7351 footprints, 3D packages and Gerber checks

### Create a footprint and inspect the package

```bash
hyperroute --gen-footprint QFN-24 --package-3d --ipc-density nominal \
  --output QFN-24.kicad_mod --report QFN-24.json
```

Choose a preset or JSON specification. Density is `least`, `nominal` (default) or `most`. The package option writes STEP and GLB beside the footprint. Check dimensions and pad numbering against the component drawing.

### Compare the routed copy with its original

```bash
hyperroute --pcb-in two_layer_bus_routed.kicad_pcb \
  --verify-against-input two_layer_bus.kicad_pcb
hyperroute --input two_layer_bus.kicad_pcb --preflight --report preflight.json
```

![PowerShell returning two components, twenty checked pads and rule coverage for ten board nets](images/cli-guide/06-footprint-preflight-terminal.png)

*Figure 10. PowerShell selects fields from the board comparison, then reads the nested `rule_coverage` object from the preflight report.*

The comparison checks pad geometry, drills, outline, net partitions and zones. On the bus it checks two components and 20 copper pads. Run KiCad DRC separately.

### Inspect plotted output

```bash
hyperroute --inspect-gerber plots/ --report islands.json
hyperroute --inspect-gerber plots/ --inspect-gerber-html layers.html
hyperroute --certify-gerber-netlist manifest.json
```

The first command reports surviving copper, drill contacts and registration issues. Write the HTML outside the plot folder. To include an **existing** result from `tools/fab_output_check.py`, add `--gerber-audit audit.json` to the HTML command. A partial page has a red banner and returns 1.

Certification needs a manifest that relates plots to schematic pins.

---

## 12. Schematic editing, synchronization and Prompt to PCB

### Check one sheet and compare the netlist

```bash
hyperroute --lint-schematic root.kicad_sch
hyperroute --input board.kicad_pcb --compare-schematic-netlist board.net \
  --report diff.json
```

The linter reports objects and locations on one sheet. For the comparison, export a KiCad S-expression netlist with `kicad-cli sch export netlist --format kicadsexpr`. Check renamed nets and missing pins before accepting a change.

### Edit a copy

```bash
hyperroute --sch-in root.kicad_sch --sch-edit edit.json \
  --sch-out edited.kicad_sch --report edits.json
```

This example edits a single sheet from a version 1 JSON specification. For a hierarchy, use an output directory. To create sheets from a specification, use `--sch-create spec.json --sch-out new_sheets`. Review the resulting schematic in KiCad and rerun electrical rule checks.

### Choose the direction of synchronization

```bash
hyperroute --sch-in root.kicad_sch --pcb-in board.kicad_pcb \
  --sch-sync forward --pcb-out synced.kicad_pcb --report sync.json
hyperroute --sch-in root.kicad_sch --pcb-in board.kicad_pcb \
  --sch-sync backward --sch-out back_dir --report back.json
```

Forward sync updates board references, values and pad nets while preserving existing placement and copper coordinates. Backward sync applies board changes to the sheets. These are alternative directions. **Always give backward sync a separate output directory** if you want to keep the input sheets unchanged.

Inspect `added_nets`, `removed_nets`, `renamed_nets` and `copper_nets_updated`. Compare the new netlist again before routing. A preserved trace can still carry a renamed signal.

### Generate a project from a description

Use Python 3 and the KiCad 10 CLI. Keep the matching `tools` directory with the executable if you move it out of the checkout. Start with an empty destination.

```bash
hyperroute --prompt "40x30 mm board with a 5 V status LED" --prompt-out indicator
hyperroute --prompt "make board 5 mm narrower" --prompt-edit indicator
```

Review `pipeline_report.json`, the schematic, board and bill of materials. The edit keeps the prior project under `history/`. If the compiler refuses a request for safety, check the reason before revising it. Verify assumptions and component ratings independently.

---

## 13. Automation, job files, persistent sessions and Git diffs

### Submit one job

Save this UTF-8 JSON as `request.json`. Use one string per argument, omit the executable and keep the request within 1 MiB. The optional terminal result needs a new filename.

```json
{
  "schema": "kr.job.v1", "v": 1,
  "args": ["--input", "two_layer_bus.dsn", "--pcb-in", "two_layer_bus.kicad_pcb",
           "--output", "bus.ses", "--report", "route.json", "--require-complete"],
  "result_path": "result.json"
}
```

```bash
hyperroute --job-file request.json
```

Use the job option alone. Keep `--pcb-in` here so the strict check can verify the tutorial rules. `route.json` describes the route. Read `exit_code` in the `kr.job-result.v1` file before consuming `bus.ses`.

### Keep an editor session open

```bash
hyperroute session 30000
```

The optional idle timeout is in milliseconds and defaults to 300000. Keep both pipes open. Send one UTF-8 JSON object per line with `cmd` set to `route` and the full DSN text in `dsn`. Wait for each reply. With `ok` true, compare the connection counts in `report` before using `ses`. Send `{"cmd":"shutdown"}` to close the process.

### Query the tutorial board without routing

```bash
hyperroute --input two_layer_bus.dsn --query-point CLK@120000,-116000,F.Cu
hyperroute --input two_layer_bus.dsn --query-via-sites GND@120000,-116000,100 \
  --grid-um 100
```

Coordinates, radius and pitch are in DSN micrometres. Notice the negative Y coordinate. Check the returned JSON status. A blocked point can still be a successful query.

### Choose a recovery method

`--checkpoint` takes no filename. On a DSN route it updates the best session at `--output`. To start another run with that wiring, use `--initial-session saved.ses` and a different output. Session wiring replaces net-owned DSN wiring. Omitted copper can be lost.

With `--plan` or `--autoroute` and native input and output, a stage checkpoint also writes `<pcb-out>.checkpoint.json`. Use `--resume FILE` with the matching plan inputs. Keep checkpoint runs separate from `--require-complete`.

### Review changes in Git

Use `hyperroute --board-facts board.kicad_pcb` alone to print stable text with pad maps and copper hashes. A Git text conversion driver can use `hyperroute --board-facts` as its command. Git appends the filename.

---

## 14. Cross-editor formats and companion tools

### Identify what the input can prove

Use the [format matrix](CROSS_FORMAT.md) to check supported revisions, geometry and rules. Inspect the result of `--cross-format-report` before handing a session to another editor.

```bash
hyperroute --input board.dsn --cross-format-report format.json --output out.ses
hyperroute --input out.ses --check-ses-target altium --report target.json
```

The target check accepts `altium` or `allegro`. It checks the session against documented import features. Exit 3 flags a feature the editor may alter, reject or drop. Live import into those licensed editors remains unverified.

- Supported Altium Designer and Cadence Allegro boards can supply routing data. A supplement can provide missing design information.
- EAGLE XML and EasyEDA Standard PCB JSON require sufficient rules and geometry. Raw Gerber data is for inspection. Routing from plots requires a declared design supplement.
- For native storage, use `--pcb-in board.kicad_pcb --save-hr board.hr`. Inspect with `hyperroute --inspect-hr board.hr`. Convert back with `--pcb-in board.hr --export-kicad copy.kicad_pcb`. Convert offline tscircuit Circuit JSON boards with `--circuit-json-in board.json --pcb-out board.kicad_pcb` or `--pcb-in board.kicad_pcb --circuit-json-out copy.json` (inspect the loss report on standard output or `--report loss.json`). Export a checked HyperLynx board for signal analysis with `--pcb-in board.kicad_pcb --export-hyp board.hyp`. Check footprint pads against reviewed manufacturer drawings with `--pcb-in board.kicad_pcb --audit-land-patterns drawings --trusted-brands brands.json` (add `--strict-land-patterns` to stop before routing on any unverified footprint). Run a read-only planar cut-capacity check with `--pcb-in board.kicad_pcb --audit-cuts` (adjust the gap limit with `--cut-max-gap-mm`). Check Day-1 and Year-N capacitor aging on rails with `--pcb-in board.kicad_pcb --pdn-target NET=V:R:I --aging-years N`. Reserve clear thermal spokes before routing with `--pcb-in board.kicad_pcb --protect-thermal-spokes`. Try relaxed-clearance rescue with full-clearance verification using `--relax-rescue` (set conflict span bends with `--legalize-subdivide-um N`). Allow a joint `diff_pairs` plan stage to cross a mirrored pair with staggered vias using `--diff-staggered-crossover`.

- Render offline filmic board stills with `--studio-render board.kicad_pcb --output photo.png` (or `.exr`). Control framing, finishes, lighting, tabletops, and AOV denoising with `--camera`, `--width`, `--height`, `--spp`, `--tone-map`, `--stage`, `--denoise`, `--png-bits`, `--mask-color`, `--finish`, `--lighting`, `--emblem`, `--studio-device`, `--focal-mm`, `--f-stop`, `--orbit-yaw`, `--orbit-pitch`, `--studio-zoom`, `--pan-x`, `--pan-y`, `--focus-x`, `--focus-y`, and `--focus-mm`.
- Compare two local directories or local Git commits offline without modifying inputs using `hyperroute ci-card --card-base old --card-head new --card-out review-dir` (add `--card-repo .` for local Git revisions). Exit `0` indicates clean, `1` indicates regressed, and `2` indicates incomplete inputs or local tools.

### Use the Python tools from a checkout

Run the tools from the repository root. Substitute the actual executable path and use a fresh output directory. The round-trip harness strips copper in a working copy, exports DSN, routes, imports the session and scores KiCad DRC. Keep the original board and the baseline DRC report.

```bash
python tools/kicad_roundtrip.py run board.kicad_pcb out_dir ./hyperroute
python tools/visual_report.py --pcb routed.kicad_pcb --out view.html --run-drc
python tools/single_side.py board.kicad_pcb plan.json single_project \
  --router ./hyperroute
python tools/model_check.py board.kicad_pcb U1 part.obj --sections cuts.html
```

The single-side tool needs the matching schematic and a new project directory. It checks original pin connectivity through insulated jumpers. The model check compares selected OBJ faces with a footprint. It writes cross-sections to a new HTML file. For interleaved comparisons, `tools/ab_bench.py` accepts repeated `--variant NAME=PATH` and `--require-identical`. See the [benchmark protocol](BENCHMARKS.md) before comparing times.

### Optional routing and hardware features

Run `hyperroute --ai-npus` alone for JSON device discovery. It loads no model and establishes neither driver readiness nor acceleration. `--ai-guide` optionally changes first-pass ordering using local fanout demand. It uses no neural model. GPU methods are experimental and depend on the build and device. Use the CPU result as your reference.

For example, `--placer-gpu` tries eight grid starts in one round. Use it with enabled placement and without pours, automatic planes, a time limit, layout reuse, templates or `--place-only`. Check the chosen placement on the target hardware.

---

## 15. Troubleshooting and publishing

### When a command fails

| Symptom | What to inspect |
| --- | --- |
| Exit 64 | Compare the whole invocation with the usage line for that mode. Check aliases between inputs, outputs and reports. Run standalone commands such as `--doctor` separately. |
| Exit 1 | Read the error and the object named in `faults`. Check file access and the matching board, rules and project. A missing report can mean the file could not be written. |
| Exit 2 or opens | Inspect `unrouted_nets`, `unrouted_details` and any off-board pads. Use `--profile-searches 5` to identify the largest searches. Check the scope before changing rules. |
| Exit 3 | Check the failed rule or audit finding. Preserve the original and compare the copy in KiCad. |
| Exit 4 | Check case inputs, solver diagnostics and the requested analysis before changing the layout. |

For example, run the following on the tutorial board. Put `--explain-rule` first. The JSON identifies `clock_clearance` as the winning rule and gives `effective_um` of 350.

```bash
hyperroute --explain-rule two_layer_bus.kicad_pcb clearance F.Cu net:CLK net:D0
```

See [No route](troubleshooting/no-route.md), [Open connection](troubleshooting/open-connection.md), [Blocked pad entry](troubleshooting/blocked-pad-entry.md) and [More DRC errors](troubleshooting/more-drc-errors.md).

### Check optional strategies before using them in CI

`--variant-portfolio` runs the normal route and compares five variants. Inspect `variant_portfolio` in the report. All attempts share any time limit. Use a direct route. Do not combine it with a multi-run `--portfolio`, either pass rollback switch, pruning, parallel A*, global routing, bus lane ordering, plan execution, saving a plan, resume or wave replay.

The parser and help for this edition list **467 option names** (465 long names plus `-h` and `-v`). Use `hyperroute --help` and the command-line reference in `README.md` for the complete option table. Record `--version` with reports. Review board data before sharing them.

### How images work on GitHub

GitHub renders the six PNG screenshots and four SVG illustrations inline on github.com. Relative links resolve from this Markdown file into the [image folder](images/cli-guide/). Keep `docs/images/cli-guide/` with the guide on branches, tags and forks. An offline clone works in a Markdown viewer with local PNG and SVG support. No external hosting or CDN is needed.

### Rebuild the print edition

```bash
python tools/build_cli_guide_pdf.py --check
python tools/build_cli_guide_pdf.py --html-only --output guide.html
python tools/build_cli_guide_pdf.py
```

The first two commands need only Python 3.10 or newer. PDF output needs Playwright and local Chromium, Chrome or Edge. Set `KR_CHROME` to select a browser executable. The builder reads the version from `CMakeLists.txt` and writes `docs/CLI_USER_GUIDE.pdf`.
