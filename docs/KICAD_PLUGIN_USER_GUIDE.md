# HyperRoute KiCad Plug-in User Guide

[Printable PDF](KICAD_PLUGIN_USER_GUIDE.pdf) · [Desktop GUI guide](GUI_USER_GUIDE.md) · [Full feature reference](USER_GUIDE.md) · [First tutorial](TUTORIAL.md)

Use the KiCad 10 PCB Editor to route open connections, check the proposed copper and decide what to keep. For a first run, use a copy of a board and choose **Discard** after you inspect the preview. Sections 2 to 5 take you through installation and that first run.

> **Before starting KiCad**, set `HYPERROUTE_PREVIEW=1` if you require a review before any route is applied. Without a working window, ordinary routing actions can otherwise change the open board directly. With this setting, a headless run logs the preview and discards it.

## Contents

1. [Choose the IPC or SWIG plug-in](#1-choose-the-ipc-or-swig-plug-in)
2. [Install the KiCad 10 IPC plug-in](#2-install-the-kicad-10-ipc-plug-in)
3. [Enable the KiCad API and toolbar buttons](#3-enable-the-kicad-api-and-toolbar-buttons)
4. [The seven PCB Editor actions](#4-the-seven-pcb-editor-actions)
5. [Review a route, check DRC and use Undo](#5-review-a-route-check-drc-and-use-undo)
6. [Routing settings and reproducible plans](#6-routing-settings-and-reproducible-plans)
7. [Route selected nets and re-route moved parts](#7-route-selected-nets-and-re-route-moved-parts)
8. [Guide a net along a drawing](#8-guide-a-net-along-a-drawing)
9. [Explain unrouted connections and locate blockers](#9-explain-unrouted-connections-and-locate-blockers)
10. [Inspect a differential pair and tune skew](#10-inspect-a-differential-pair-and-tune-skew)
11. [Identify copper after a board reload](#11-identify-copper-after-a-board-reload)
12. [Prompt Studio and Local AI Copilot status](#12-prompt-studio-and-local-ai-copilot-status)
13. [Environment variables, worker and Python API](#13-environment-variables-worker-and-python-api)
14. [Legacy SWIG ActionPlugin fallback](#14-legacy-swig-actionplugin-fallback)
15. [Troubleshooting and GitHub image hosting](#15-troubleshooting-and-github-image-hosting)

---

## 1. Choose the IPC or SWIG plug-in

**Use the IPC plug-in for KiCad 10.** It runs outside KiCad and talks to the PCB Editor through the `kipy` Python API. KiCad saves a private copy with your unsaved edits. The plug-in can then route locally without saving over the board file. You decide when to save changes in KiCad.

The manual IPC plug-in also supports KiCad 9. The Plugin and Content Manager (PCM) package targets **10.0**. Use the legacy SWIG plug-in only if you need the older in-process interface. It saves the board before routing and imports the result directly. Section 14 covers that workflow.

![Interactive IPC and legacy SWIG routing workflows](images/kicad-plugin-guide/ill-01-ipc-vs-swig-architecture.svg)

*Figure 1. The interactive IPC workflow stops for review. The SWIG workflow imports the session directly.*

### What to look for on your first run

1. Open a saved board with at least one open connection. Keep the project and custom rule files beside it.
2. Choose **HyperRoute: Route unrouted**. Leave the board and rules alone while the router works.
3. In **Route Preview**, compare the open connections before and after. Look for any split pad groups, removed copper or new design rule check (DRC) errors.
4. Choose **Discard**. When ready, run the action again and review the new proposal before you choose **Apply**. Refill pours with `B` and run KiCad DRC before saving.

The six screenshots show native wxPython dialogs with example inputs. The repository also runs `tools/ipc_headless_check.py` against a KiCad editor in CI to check routing, Undo, moved parts and explanations. That headless check does not exercise the dialogs.

---

## 2. Install the KiCad 10 IPC plug-in

Choose the archive for `windows-x86_64`, `macos-arm64` or `linux-x86_64`. Use GitHub Releases or the artifacts of a release workflow dry run. Follow [Check a release archive](USER_GUIDE.md#check-a-release-archive) to verify the signature status and SHA-256 digest before installation. Replace `<tag>` with the release tag, including its initial `v`.

On Windows, install the **Microsoft Visual C++ Redistributable (x64)** if the runtime is missing. Choose **one** of the installation methods below.

### Install from a PCM ZIP

1. Open **Plugin and Content Manager** in the KiCad project manager.
2. Choose **Install from File** and select the intact `hyperroute-kicad-pcm-<tag>-<platform>.zip`.
3. Apply the changes. The local package includes the IPC plug-in and router. Skip the manual copy.

### Install from a manual ZIP

Extract `hyperroute-kicad-plugin-<tag>-<platform>.zip`. Copy the `hyperroute_ipc` folder into the IPC plug-in directory. Check that `plugin.json` sits directly inside the destination below.

| Platform | Usual destination |
|---|---|
| Windows | `Documents\KiCad\10.0\plugins\hyperroute_ipc` |
| macOS | `~/Documents/KiCad/10.0/plugins/hyperroute_ipc` |
| Linux | `~/.local/share/kicad/10.0/plugins/hyperroute_ipc` |

![KiCad 10 installation paths and seven IPC actions](images/kicad-plugin-guide/ill-02-install-and-toolbar.svg)

*Figure 2. Install one copy, enable the API and choose the actions to show on the toolbar.*

### Install from source

Copy `kicad_plugin/hyperroute_ipc/` to the same destination. Add seven files from `tools/` to that folder beside `plugin.json`. They are `board_fact_verify.py`, `connectivity_diff.py`, `connectivity_score.py`, `drc_physical_compare.py`, `kicad_noswig.py`, `kicad_roundtrip.py` and `session_copper.py`. Put the router in the plug-in’s `bin/` folder, add it to `PATH` or set `HYPERROUTE` to the executable. Section 12 covers the extra tools for Prompt Studio.

---

## 3. Enable the KiCad API and toolbar buttons

1. In **Preferences → Preferences...**, open **Plugins** and tick **Enable KiCad API**. Check for **Found Python ...** and **Listening at ...**.
2. Restart KiCad and open the PCB Editor. On first use, KiCad creates a Python environment for `com.github.lfarrand.hyperroute`. Allow internet access to install `kicad-python` and, on Windows and macOS, `wxPython`. Linux uses a system wxPython installation.
3. Look for the green **Route unrouted** and orange **Re-route selected parts** buttons at the right of the top toolbar.
4. Open **Preferences → PCB Editor → Plugins**. Tick **Show Button** for each additional action you need. In KiCad 10, IPC actions start from these buttons. **Tools → External Plugins** is for the older plug-in.

> **Check the window first.** Enable and open **Routing settings**. If the dialog does not appear, see section 15 before you run a route. Once the dependencies are installed, routing needs neither a cloud service nor a model pack.

---

## 4. The seven PCB Editor actions

The manifest `kicad_plugin/hyperroute_ipc/plugin.json` registers these actions for the PCB Editor. The middle column shows which buttons appear by default.

| Action | Shown | When to use it |
|---|---|---|
| **HyperRoute: Route unrouted** | Yes | Try the open connections. Keep existing tracks and leave nets with pours to their pours. |
| **HyperRoute: Re-route selected parts** | Yes | Remove dangling tracks and reconnect the nets of parts you moved. |
| **HyperRoute: Route selected nets** | No | Limit routing to the nets of selected board items. |
| **HyperRoute: Routing settings** | No | Configure a preview, run a plan, compare routes, inspect a pair or launch Prompt Studio. |
| **HyperRoute: Explain unrouted** | No | Try a route on a copy and locate the connections that would remain open. |
| **HyperRoute: Route guided net** | No | Preview a corridor and route one net along a drawing on a user layer. |
| **HyperRoute: Open Copilot** | No | Inspect the selected board objects and Watch findings locally. Chat requires a qualified model. |

### Which selection do I need?

For a first whole-board route or explanation, leave the selection empty. For a single net, select one pad on that net. For moved parts, select the footprints. For a guided route, select the drawing and one net together. For pair inspection, select the two legs before opening **Routing settings**.

---

## 5. Review a route, check DRC and use Undo

### What the interactive preview checks

1. **Capture the board.** KiCad saves a private copy of the live board. The plug-in brings along available project settings (`.kicad_pro`) and custom rules (`.kicad_dru`).
2. **Route the copy.** A background thread runs the DSN export bridge. It can use KiCad’s `pcbnew` or the SWIG-free exporter. The router reads the DSN and writes a Specctra session (SES). The plug-in compares the two to find tracks and vias to add or remove. It also checks for zone changes when the router produces native board output.
3. **Compare two boards.** The bridge prepares before and after copies. On each, `kicad-cli pcb drc` refills the zones and checks error-level violations. The preview matches findings by signature and count. The signature uses the violation type and item UUIDs, with item descriptions as a fallback. A different error can block Apply even when the total stays the same.
4. **Recheck before Apply.** The plug-in checks the live board, rule and input fingerprints and the reviewed copper. Zone outlines and settings count as edits. A change to the fill alone does not. If a check fails, discard the result and start again.

![Preview checks, commit and five copper identification results](images/kicad-plugin-guide/ill-03-preview-apply-safety-loop.svg)

*Figure 3. The preview compares two private boards. Only Apply changes the editor. The bottom row describes the read-only checks in section 11.*

### When Apply is blocked

A new error in the DRC violation list blocks **Apply**. So do missing verification results, stale inputs, an empty change set or a router refusal. A zone change also needs refilled comparison copies and a host that can commit zones in the same Undo step. The plug-in must be able to create the proposed items and identify removals unambiguously. Copper without a net is protected.

> **Check connectivity separately.** The preview lists open connections and pad groups separately from DRC violations. Zero new errors can still leave opens, warnings or existing errors. Inspect the result and run the full KiCad checks before fabrication.

### Read the Route Preview window

![Route Preview showing new tracks on a two-layer bus](images/kicad-plugin-guide/02-route-preview-dialog.png)

*Figure 4. The two-layer bus example goes from 10 opens to 0. It adds 44 tracks and eight vias. DRC Findings shows zero new and zero existing errors.*

- **Overlay net** isolates a net. Drag to pan, use **Zoom +** and **Zoom -**, or choose **Reset View**. Green shows additions, orange shows moves and red shows removals. Cyan marks selected pads. A red X marks a new DRC error.
- **Joined & Split Pad Groups** shows connectivity changes. **Net Copper Diff** shows the changes by net. **DRC Findings** separates new errors from existing ones. Select a pad group or finding and use **Focus in KiCad**. Pan and zoom depend on the IPC host.
- **Discard** closes the preview without adding copper. **Apply** commits the reviewed tracks, vias and supported zones in one Undo step. If KiCad cannot confirm a rollback after an error, inspect the board and Undo history before continuing.

### Cancel, Undo and refill

During DSN export, **Cancel** stops the job before routing. During ordinary routing, it can leave a partial result for review. Cancel during preview preparation to abandon the request. Use **Discard** once the preview opens.

To reverse the routing commit, use KiCad **Undo** (`Ctrl+Z` or `Cmd+Z`). If you keep it, press `B` to refill pours and run KiCad DRC. Refilling is separate, so check the Undo history if you have refilled or made other edits since applying.

---

## 6. Routing settings and reproducible plans

Open **HyperRoute: Routing settings**. Start with **Preview Route** and change one setting at a time. For a repeatable run, keep the same board, rules, router build and plan. Record the input files with the result.

![The Route tab and the two button rows in Routing Settings](images/kicad-plugin-guide/01-routing-settings-tabs.png)

*Figure 5. The Route tab shows wide-batch routing, eight worker threads and a limit of 20 iterations in this example. Scroll the tab to see the remaining fields.*

![Eight tabs, settings and plan tools](images/kicad-plugin-guide/ill-04-eight-tab-workbench-map.svg)

*Figure 6. The eight tabs and the settings, plan and replay facilities available in the plug-in code.*

### What each tab controls

| Tab | Fields to look for |
|---|---|
| **Auto** | Whole-board preset, single verdict, improvement gate and rollback on regression. The preset names are `standard`, `fast_wide_batch`, `power_plane` and `high_completeness_portfolio`. |
| **Route** | Wide-batch and parallel search, bus corridors, guide layers, portfolio size, threads, iterations, checkpoint, watchdog, live viewer and incremental scope. Placement fields are for the separate `--place` command. The copper preview leaves footprints in place. |
| **Rules/Advanced** | Strict sizes (on by default), neckdown, clearance margin, keep-away rules, layer costs, protected nets, obstacle zones and fabrication tier. |
| **Differential** | Joint or lead-and-follow mode, impedance, skew limits and ground return vias. Use **Inspect Selected Pair** to check an existing pair. |
| **Fanout** | Escape planner, lanes, via spans, BGA modes such as `dogbone`, `channel` and `via_in_pad`, and QFN modes such as `straight`, `fan45` and `under_pad`. |
| **Planes** | Automatic or explicit planes (`NET:LAYER`), via sharing, solid connections, current (`NET=AMPS`), temperature rise, stitching and refill checks. |
| **Matching/Audit** | Length and delay groups, impedance and return paths, hygiene checks, teardrops, drill limit and HTML report path. |
| **Log/Plan** | Input and output plan paths, JSON report path, verbosity, log capacity, stage order and enablement overrides. |

### Run or compare a proposal

- **Preview Route** uses the current settings. **Run Autoroute (--autoroute)** requests the automatic sequence and clears the input plan for that run.
- **Run Plan (--plan)** uses **Input routing plan JSON**. Leave it blank to generate a temporary plan from the tabs. Use a different file for **Save routing plan JSON**. The loader rejects unknown keys.
- **Compare Default and Autoroute** runs both strategies on one snapshot with the same scope. Open **Compare Candidates** and switch **Candidate** to compare new errors, opens, vias and length. Apply at most one proposal.
- **Inspect Selected Pair** opens the tuner in section 10. **Describe Your Board** starts the separate tool in section 12.

### What persists

The dialog reads `.hyperroute-settings.json` beside the board if present. **Close** cancels the dialog. It does not automatically save field edits. Choosing a preset name alone does not populate the other fields. Review those fields before running.

List fields accept commas or newlines. Maps use `key=value`, for example `fanout=true`. The six plan stages are `rules`, `planes`, `fanout`, `differential`, `route` and `matching_audit`. Some fields have no supported direct CLI equivalent. If validation names one, reset it or use the appropriate standalone operation.

The `plugin_tabs.py` API can save settings, compute a SHA-256 digest of a schema 1 plan and format command lines for `posix`, `cmd` or `powershell`. These are developer helpers. The dialog has no **Copy command** button.

---

## 7. Route selected nets and re-route moved parts

### Route only the nets you select

Select a pad, track, arc, via or zone and choose **HyperRoute: Route selected nets**. Selecting a footprint includes the nets of all its pads. If you only want one net on a connector, select the pad instead of the connector. A selection with no named net stops the action.

The plug-in passes `--only-nets @nets.txt` to the router. The file contains one name per line, so a comma in a net name is safe. Inspect **Net Copper Diff** before applying. A net can extend well beyond the item you selected.

### Reconnect parts after a move

1. Move or rotate a footprint in the PCB Editor. Keep the moved footprint selected. A selected pad can also identify its parent footprint.
2. Choose the orange **HyperRoute: Re-route selected parts** button. The router receives `--only-parts @parts.txt` and `--drop-dangling`. It can remove stubs left at old pad positions and reconnect the affected nets.
3. In **Route Preview**, check the red removals near the old position. Inspect the green additions and any orange moves at the new position. Check pad groups and DRC before applying.
4. Use **Undo** immediately after **Apply** to reverse only the routing. The earlier footprint move is a separate edit.

### Try it on the two-layer bus

Copy the whole `examples/tutorial/02_two_layer_bus/` directory from the repository, including `two_layer_bus.kicad_pro` and `two_layer_bus.kicad_dru`. Open the copy of `two_layer_bus.kicad_pcb`. The two strips have ten nets between them.

1. Select **pad 2 on U1** and check that KiCad shows `D0`. Choose **Route selected nets**. Look for a connection to pad 4 on U2. If the preview proposes changes on all ten nets, discard it and check whether you selected the whole footprint.
2. Choose **Discard** and repeat with **pad 1 on U1**. This time the target is `CLK` on pad 5 of U2. The custom rules specify at least 0.30 mm track width and 0.35 mm clearance for that net.
3. Discard again. Select the whole U1 footprint and repeat. Compare the nets in the preview with the single-pad cases. To practise the move workflow, apply a reviewed route on this copy, then move U1 and follow the steps above.

> **Selection by area.** The separate `route_selected_region.py` helper uses a rectangle to select whole nets. Their routes may extend outside it. This helper has no toolbar action in the manifest.

---

## 8. Guide a net along a drawing

1. Draw a connected chain of graphic lines, arcs or an open polyline on one layer. Use `User.Drawings`, `User.Comments`, `User.Eco1`, `User.Eco2` or `User.1` through `User.9`. The plug-in rejects copper graphics and mixed layers.
2. Select the drawing and a pad or track on **exactly one named net**. A multi-net footprint makes the selection ambiguous.
3. Choose **HyperRoute: Route guided net**. Check the net and guide layer in **Guide Corridor Preview**. The dashed blue line shows the path. Cyan marks the corridor, 0.500 mm on either side. Soft mode allows departures. For hard mode, set `HYPERROUTE_ARGS` to `--guide-mode hard` before starting KiCad. A dashed amber line shows the 1.000 mm limit on each side.

![Hard corridor preview for CLK on User.Drawings](images/kicad-plugin-guide/04-guide-corridor-preview.png)

*Figure 7. A three-segment guide for CLK in hard mode. The example includes pad and track context. The toolbar action can show the corridor alone.*

Choose **Cancel** to stop or **Start Route** to route. The plug-in supplies `--only-nets`, `--pcb-in`, `--guide-layer` and `--guide-mode`. The graphic stays on its user layer.

Inspect **Route Preview** and choose **Apply** or **Discard**. After applying, read the result message for maximum deviation and up to ten departures. To retain the report, set `HYPERROUTE_KEEP=1` before the run.

Look for `guide_corridor_reports` in the `.route.json` file. A departure can show a location in millimetres, a deviation and a cause such as `board_edge`, `keepout`, `obstacle_clearance` or `via_transition`. If the report lacks that data, the plug-in can estimate departures from added tracks and report `corridor_width_exceeded`.

---

## 9. Explain unrouted connections and locate blockers

Choose **HyperRoute: Explain unrouted**. The router tries a route on a private copy with `--explain-unrouted`. If it leaves connections open, select a row to locate the pads and matching blockers in KiCad. The diagram can also show candidate tracks and grid cells that exist only in the report. Nothing is added to the board.

![Open connections, proof scopes and blocker diagram](images/kicad-plugin-guide/03-explain-unrouted-locator.png)

*Figure 8. Two open connections on the array escape example. Blue marks pads, red marks blockers and amber marks a diagnostic point.*

| Scope or mark | What it means |
|---|---|
| `window` | The tested candidates failed in the displayed rectangle. A path outside it may still work. |
| `bare_board` | The search found no path even with other nets’ routed copper removed. |
| `unknown` | The report does not confirm a proof scope. |
| `(tree)` | The pad represents the connected part of a multi-pad net. |
| `?` | The locator could not identify that endpoint. |

### Ask about one pad

With **Route Preview** open, select one open pad in KiCad and click **Why is this open?** Then choose **Save Finding** to write a `.finding.json` file with a board fingerprint. Check its contents before sharing it.

### Preview one conflict

Set `HYPERROUTE_ARGS` to `--preview-conflicts DATA` before opening KiCad. Replace `DATA` with the exact net name. Run **Route unrouted**. Match the numbered marks on the dashed path to the objects, layers and coordinates in the table. This limited search has no **Apply**, even with zero conflicts. **Close** leaves the board untouched. Clear the option and restart KiCad before routing again.

---

## 10. Inspect a differential pair and tune skew

Select pads or tracks on the two legs of a declared pair, for example `USB_D+` and `USB_D-`. Open **HyperRoute: Routing settings** and choose **Inspect Selected Pair**. The plug-in infers the pair name from the suffixes and runs `--inspect-diff-pair` and `--tune-diff-pair` on a copy.

![Pair inspector with a skew warning for USB_D](images/kicad-plugin-guide/05-diff-pair-tuner-dialog.png)

*Figure 9. The example shows an estimated 18.60 ps of skew against a 5.00 ps budget. The shorter leg is USB_D+. Values and candidate names depend on the report.*

### Read the findings

**Pair Inspector Findings** shows each reported check, its status and the available coordinates. Inspect the skew, impedance, return vias and spacing. Look for local mismatch and uncoupled runs where reported. Select a finding to see its detail. If the finding has coordinates and the host supports it, the editor can pan and zoom there.

### Review the proposed correction

**Skew Tuner Candidates** shows legality, the selected proposal, residual delay skew in picoseconds and excursion area in square millimetres. Check the selected row. The router can report `no_change`, `local_sparse`, `broad_trombone`, `dense_meander` or `remote_meander`. The list is for inspection. Clicking a different row does not replace the selected proposal.

A tuner failure, new DRC errors or a stale board blocks **Apply**. A proposal with no copper changes creates no Undo step. Otherwise **Apply** commits the reviewed change in one step. **Discard** leaves the pair alone. Refill and run KiCad DRC after accepting a change.

---

## 11. Identify copper after a board reload

A track that looks identical to one you routed might be a replacement. To check its origin, the preview controller records the KiCad item IDs returned by `create_items()` when available. It puts the record for added tracks and vias in the Apply result. Zone changes are excluded from this count.

### What an integration needs to retain

The read-only checks in `route_preview.py` need a retained job record. An integration can save it with `save_job_provenance_record` and then call `identify_previous_job_copper_on_file` or `identify_previous_job_copper_on_live`. The toolbar does not offer a history browser or automatically save this record beside the board.

KiCad 10.0.9 does not persist a stable board UUID across reloads. The check compares a digest of persisted footprint, pad and `Edge.Cuts` UUIDs. Missing anchors or a mismatch prevent a reliable match. The comparison uses integer nanometres for geometry.

| Result | How to interpret it |
|---|---|
| `unchanged` | The board identity and item UUID match. The unlocked item has the same net, geometry, layers and dimensions. |
| `changed` | The unlocked item has the same UUID but a property such as width, endpoint, layer, net or drill has changed. |
| `locked` | The item with that UUID is now locked. This takes precedence even if it also changed. |
| `absent` | The recorded UUID is gone and no matching replacement was found. This can happen after Undo. |
| `uncertain` | The record or identity is unreliable. Examples include missing or duplicate IDs and overlapping replacement copper with a different UUID. |

### Example after a move

Suppose a job adds a track on `D0` and the integration keeps its ID. After reopening the board, the same unlocked track with a different width is `changed`. If you also lock it, the result is `locked`. Deleting the track and drawing one in the same place gives it a new ID, so the check can only report `uncertain`.

> **Before re-routing**, inspect locked or edited copper in KiCad. A missing job record does not mean the existing tracks are disposable. The check treats their origin as unknown.

### After a session import

A Specctra `.ses` import can replace unlocked tracks and vias with new UUIDs. A shape match alone cannot establish the origin of those items. When a session import is flagged, the check treats the affected copper as `uncertain`. It protects all results other than `unchanged`. The check itself never edits the board.

---

## 12. Prompt Studio and Local AI Copilot status

### Describe Your Board

In **Routing settings**, choose **Describe Your Board** to launch Prompt Studio in a browser. This separate local tool can generate and refine a low-voltage project, place and route it, run KiCad DRC and perform supported ngspice checks. It does not route the board open in the editor.

The launcher needs `tools/prompt_studio_ui.py`. Set `HYPERROUTE_SOURCE` to the absolute path of a checkout before starting KiCad, or install the helpers under `hyperroute_ipc/tools/` as described in the README. A bundle under `bin/tools/` alone does not satisfy the launcher. Put `kicad-cli` and `ngspice_con` or `ngspice` on `PATH`. The launcher honours `KR_ROUTER` before `HYPERROUTE` or the bundled router.

### Local AI Copilot

**HyperRoute: Open Copilot** is registered in `plugin.json` with its toolbar button hidden by default. Enable **Show Button** in **Preferences → PCB Editor → Plugins** to open offline selection facts and Watch findings without a model. Chat requires a host-supplied qualified pack and a sandboxed worker whose loaded model answers a known question and refuses a missing fact. Installed worker packaging (item 1021) and real-tier qualification (item 813) remain open; as of 31 December 2026, none of the four Round 5 exports qualified. Routing, explanations, guided routes and pair inspection work without a model.

![Local AI Copilot dialog showing an example advisory](images/kicad-plugin-guide/06-local-ai-copilot-dialog.png)

*Figure 10. Native Copilot dialog with example data. The sandbox and evidence badges shown here do not demonstrate a working installed model.*

- Select a footprint, or select graphics on one copper layer. Select **Visual Lasso**. Without a qualified worker, the dialog shows up to 16 geometry records. A host can supply an image crop and a local vision projector.
- Select **Red-Team My Board** to check a private copy with KiCad DRC. Select a numbered link to locate the object. KiCad 10 can fit the selection. A location without an object needs a viewport command or one exact pad center. The dialog does not give a pass for a risk without measurements.
- In a single route preview, select **Review Auto-Fix**. Select **Preview Auto-Fix** and check the DRC counts and the copper changes. A new DRC error or a broken connection blocks Apply. Select **Apply** only for the approved change. Use KiCad Undo to reverse the group.
- Select **Verify BOM** and select a local JSON index. Supply `board_sha256`, `entries` and `index`. Each entry gives `ref`, `mpn` and the operating values in volts, amperes or degrees Celsius. Use `voltage`, `current` and `thermal` as the field names. Each part number in `index` gives the PDF `sha256`, the number of `pages` and a record for each limit. Each record gives `max`, a one-based `page` and a normalized `bbox` of four coordinates. Keep `<mpn>.pdf` beside the index. Check the cited page and box before you use the limit. A missing or changed PDF gives an unassessed result.

The `ai_copilot.py` module includes Watch advisories, Ghost Diff previews and **Export Design Review Pack**. The default review folder is `HyperRoute/Reviews/` under your home directory. Each pack includes `SHA256SUMS`. The locality badge reports worker state. Evidence labels distinguish solver results, citations, estimates and unknowns.

---

## 13. Environment variables, worker and Python API

Set variables in the environment that starts KiCad. Fully exit and reopen KiCad after changing them. For a first route, use `HYPERROUTE_PREVIEW=1` and leave extra options unset.

| Variable | Effect |
|---|---|
| `HYPERROUTE` | First location checked for the router executable, ahead of the plug-in’s `bin/` folder and `PATH`. |
| `HYPERROUTE_ARGS` | Extra router arguments. Ordinary actions add `--time-limit-s 300` unless you supply `--time-limit-s`. |
| `HYPERROUTE_PLAN` | Path to an input plan for ordinary actions. Takes precedence over `HYPERROUTE_AUTOROUTE`. |
| `HYPERROUTE_AUTOROUTE` | Set to `1` to request `--autoroute`. The settings dialog uses its own plan and autoroute choices. |
| `HYPERROUTE_KICAD_PYTHON` | First Python interpreter tried for DSN export. Use KiCad’s Python if you need `pcbnew`. |
| `KR_NO_SWIG` | Set to `1` for the SWIG-free exporter or `0` to require `pcbnew`. Unset allows automatic selection. |
| `HYPERROUTE_WORKER` | Set to `1` to use a private HyperRoute worker. Reuse is limited to the same plug-in process. Separate action launches can start separate workers. |
| `HYPERROUTE_PREVIEW` | Set to `1` to force preview or `0` to bypass it for ordinary routes. Interactive preview is on by default. A bypass skips the preview DRC comparison. |
| `HYPERROUTE_UI` | Set to `none` for log-only operation. Without forced preview, ordinary routes can apply directly. With forced preview the log UI discards the result. |
| `HYPERROUTE_KEEP` | Set to `1` to retain the temporary job folder, including the private board copy. Treat it as project data. |
| `HYPERROUTE_WORKDIR` | Choose a dedicated folder to use and keep. Use a different folder from the project. Working files can be overwritten. |

The separate `mcp_onboarding_bridge.py` helper exports client configuration text and checks the local server. It does not edit client settings or add a toolbar action.

### Check the plug-in Python environment

After the environment exists, run this from the repository root. Supply the plug-in interpreter (`Scripts\python.exe` on Windows or `bin/python` on Linux and macOS).

```text
python tools/check_kipy.py --python "<path to plug-in Python>"
```

- **Exit 0** means the installed API matches the calls checked.
- **Exit 1** means the JSON lists problems by action, such as `missing`, `unknown_signature`, `incompatible_signature` or `member_kind_mismatch`.
- **Exit 2** means the check could not run or verify the package version.

The checker imports `kipy` in a separate process. It reports `live_editor` as `not_checked`. It never opens a project or connects to the editor.

---

## 14. Legacy SWIG ActionPlugin fallback

Use this whole-board workflow only with a KiCad installation that provides the older `pcbnew` scripting interface. Keep a separate copy of the project before you begin.

1. In the PCB Editor, choose **Tools → External Plugins → Open Plugin Directory**.
2. Copy the `hyperroute` folder from the manual plug-in ZIP into that scripting directory. From source, copy `kicad_plugin/hyperroute/` and add `tools/kicad_roundtrip.py` and `tools/drc_physical_compare.py` beside `action.py`. Put the router in `bin/`, on `PATH` or set `HYPERROUTE`.
3. Choose **Tools → External Plugins → Refresh Plugins** or restart KiCad.
4. Open a saved board and choose **Tools → External Plugins → HyperRoute**. Confirm only when you are ready for the plug-in to save the board.

The action sets `--time-limit-s 300`. **Cancel** can still return a partial route. The plug-in imports the session, refills pours and reports remaining opens. There is no preview or single-step Undo. The file on disk retains the pre-route state until you save again. Check the board before saving.

---

## 15. Troubleshooting and GitHub image hosting

### If something goes wrong

- **No window.** Check `hyperroute-ipc.log` in the system temporary directory. Inspect the board before retrying because a headless route may already have applied. Set `HYPERROUTE_PREVIEW=1`. Check system wxPython on Linux. In **Preferences → PCB Editor → Plugins**, right-click HyperRoute and choose **Recreate Plugin Environment** if needed.
- **Router missing.** Check for `bin/hyperroute` or `bin/hyperroute.exe` in the installed plug-in, or set `HYPERROUTE` to its full path.
- **Apply refused.** Inspect **DRC Findings**. Discard the proposal and correct the board or rules. Start a fresh preview after any edit.
- **Open outline.** KiCad 10.0.9 joins endpoints up to 0.01 mm apart. Larger gaps can cause the DSN export to use a bounding rectangle. Repair the outline before routing.
- **KiCad 11 candidate.** The readers refuse board format `20261031`. Keep the original and use the candidate’s `kicad-cli pcb downgrade --target 10.0` on a separate copy. Inspect the conversion report and board.

### How GitHub displays the images

The six PNG screenshots and four SVG illustrations live in `docs/images/kicad-plugin-guide/`. The guide uses image paths relative to its own folder, for example `images/kicad-plugin-guide/02-route-preview-dialog.png`. Commit the images and Markdown together. GitHub renders them inline from the same branch or tag. No external hosting or separate image upload is needed. A local clone also contains the images.

### Rebuild the print edition

From the repository root, run `python tools/build_kicad_plugin_guide_pdf.py`. It reads the Markdown and the version in `CMakeLists.txt` and writes `docs/KICAD_PLUGIN_USER_GUIDE.pdf`. Install Playwright and a local Chromium, Chrome or Edge browser first. Set `KR_CHROME` to the executable if needed. To build a standalone page with Python alone, add `--html-only guide.html`. Both formats build offline.
