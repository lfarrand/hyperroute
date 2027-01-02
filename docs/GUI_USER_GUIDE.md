# HyperRoute Desktop GUI User Guide

[Printable PDF](GUI_USER_GUIDE.pdf) · [CLI and KiCad plugin guide](USER_GUIDE.md) · [First tutorial](TUTORIAL.md)

Use `hyperroute-gui` to route a board, inspect the copper and check the result in KiCad.
For a first run, choose **Start a design** in setup, then follow [Quick Start](#4-route-a-board-in-quick-start).
Routing runs locally and needs no model or cloud service.

## Contents

1. [Install the desktop app](#1-install-the-desktop-app)
2. [Set up a project](#2-set-up-a-project)
3. [Find your way around](#3-find-your-way-around)
4. [Route a board in Quick Start](#4-route-a-board-in-quick-start)
5. [Trace a net in X-Ray](#5-trace-a-net-in-x-ray)
6. [Compare copper layers](#6-compare-copper-layers)
7. [Set options and use presets](#7-set-options-and-use-presets)
8. [Run a job and read the log](#8-run-a-job-and-read-the-log)
9. [Edit a local board or start from a prompt](#9-edit-a-local-board-or-start-from-a-prompt)
10. [Edit and cross-probe a schematic](#10-edit-and-cross-probe-a-schematic)
11. [Check files, assemblies and placement](#11-check-files-assemblies-and-placement)
12. [Use Local AI and Copilot](#12-use-local-ai-and-copilot)
13. [Adjust appearance and zoom](#13-adjust-appearance-and-zoom)
14. [Keyboard and mouse reference](#14-keyboard-and-mouse-reference)
15. [Launch options and screenshots](#15-launch-options-and-screenshots)
16. [Troubleshooting and publishing](#16-troubleshooting-and-publishing)

---

## 1. Install the desktop app

Find the **release** workflow run for your version on GitHub Actions. Download the desktop artifact for your platform. The combined `release-files` artifact also has a `gui/` directory. The CLI and plugin ZIPs are separate.

| Platform | Desktop artifact | After extraction |
| --- | --- | --- |
| Windows x86-64 | `gui-windows-x86_64` | Run `hyperroute-gui.exe`. |
| Apple Silicon | `gui-macos-arm64` | Open `hyperroute-gui.app`. |
| Linux x86-64 | `gui-linux-x86_64` | Run `./hyperroute-gui`. |

Extract the whole desktop ZIP. Keep the GUI, `hyperroute` router, `hyperroute-ai-worker` and `setup/` resources together. On macOS they are inside the app bundle. See [Build the desktop GUI](USER_GUIDE.md#build-the-desktop-gui) for source builds.

### Choose the right file

| File | Where to open it |
| --- | --- |
| `.kicad_pcb` or `.hr` | **Quick Start** for routing and inspection, **Local Board** for edits. |
| Specctra `.dsn` | **Quick Start** routes it to a `.ses` session. Keep the original board for import. |
| `.kicad_pro` | In setup, **Open existing** looks for the same base name with a `.kicad_pcb` extension. |
| `.kicad_sch` or `.kicad_sym` | In **Schematic Editor**, use **Open** for the sheet or **Load .kicad_sym** for a symbol library. |

## 2. Set up a project

On first launch, **HyperRoute setup** has three steps. Select **Next** to advance or **Back** to review a choice.

1. **Tools & Local AI** checks for KiCad 10 through `kicad-cli`, optional `ngspice`, local hardware and an installed model pack. **Run local self-test** needs an active pack. You can continue without one.
2. **Your Project** offers **Open existing**, **Recent projects**, **Start a design**, and two state-verified resumable lessons (**Build Your First Board** in nine milestones and **Offline SPICE Quick-Start** on a bundled RC filter). Each lesson checks real local board, schematic, DRC, export, or `ngspice` evidence before advancing and resumes across restarts without network access. **Start a design** makes a working copy of the starter board. For EasyEDA, choose **Import project** and check `conversion_report.json` for missing parts or rules.
3. **Agents & Editor Link** is optional. **Register plugin** sets up the KiCad IPC plugin. Enable the API in KiCad under **Preferences > Plugins**. Check the project folder. Select **Verify and copy configuration**. The wizard starts the local MCP server with Python 3.10 or later. It checks the compact tool list and calls a read-only tool. Only a successful check puts the JSON on the clipboard. Paste it into the local client. The wizard does not change the client files.

Select **Finish** or **Open workspace**. **Skip** or `Esc` dismisses setup and the app remembers that choice. For one launch only, pass `--no-onboarding`. Reopen setup with **Setup Wizard...** in **All Options**.

---

## 3. Find your way around

**Quick Start** and **All Options** are the two main views. **Schematic Editor** opens over them. In a narrow window, look under **View** for Local AI and **Tools** for run controls.

![Map of the views, sidebar, editor, Copilot and execution dock](images/gui-guide/ill-01-workspace-anatomy.svg)

*Figure 1. Use the sidebar in All Options to reach Local Board, presets and the five tool buttons.*

### From input to checked output

![Six steps from opening a board to checking the fabrication files](images/gui-guide/ill-02-routing-workflow.svg)

*Figure 2. For an existing layout you can go straight to routing. Keep a copy of the original for comparison.*

---

## 4. Route a board in Quick Start

Choose **Open Board (.hr, .kicad_pcb, .dsn)...** or select a recent board. Use **Open Another...** to change the input. Check the filename, dimensions, layer count and part count before routing.

![ColdFire board in the dark split view with 2D layout and 3D preview](images/gui-guide/01-quickstart-2d3d-dark.png)

*Figure 3. The four-layer ColdFire board in Quick Start. The 2D and 3D panes have separate cameras.*

### Run the router

1. Finish any preview in **Local Board** and save your edits. **Route Board** runs against the file on disk. Use **Stop Routing** to interrupt the job.
2. Select **View Full Log** to read the result. If the job published an output, select **View Routed Board** to open it. For DSN input this previews the session on the loaded design.
3. Check the result in KiCad. For a session, import it into a copy of the board that produced the DSN. Refill zones, run DRC and compare violations and unconnected items with the original.

| Input | Default output for a board named `demo` |
| --- | --- |
| `demo.kicad_pcb` | `demo.routed.kicad_pcb` |
| `demo.hr` | `demo.routed.hr` |
| `demo.dsn` | `demo.ses` |

Quick Start rejects the input as its own output and adds a suffix such as `-2` if the destination exists. It uses the board paths, incremental scope and protection settings, and AI guidance options. To run the complete form, choose **Customize Options...** and then **Run HyperRoute**.

### Inspect the layout and preview

Use **2D + 3D** to see the layout beside the model. **2D Only** and **3D Only** give one view the full width. Choose **X-Ray** to trace a net or **Layers** to compare individual copper layers.

![PIC programmer board with two copper layers in the light split view](images/gui-guide/02-quickstart-2d3d-light.png)

*Figure 4. The PIC programmer in the Light theme. The component bodies show placement and orientation.*

### Control what you see

- **2D Layout** shows the copper layers by name and colour. Toggle a layer such as **F.Cu** or **B.Cu**. Use **Pads**, **Vias**, **Parts** and **Refs** to reduce clutter. **Pours** appears when the scene has pours.
- If you see **Refs (hidden)**, enable **Parts** and zoom in. Drag with the left or middle button to pan. Turn the wheel to zoom around the pointer. Double-click to fit the board.
- In **3D Preview**, drag with the left button to orbit. Drag with the right or middle button, or hold Shift and drag with the left button, to pan. Turn the wheel to zoom. Choose **Top**, **Bottom** or **Iso**. **Fit** and a double-click restore the isometric view.
- **Open WebGL 3D** starts the local browser viewer for a native board. **Open Live URL** opens an existing viewer. This control is unavailable for DSN input.

The preview helps you find misplaced parts and inspect copper. Use the board rules and the mechanical drawings to check clearances and component heights.

---

## 5. Trace a net in X-Ray

Choose **X-Ray** in Quick Start. It reads the saved board. To inspect routed DSN copper here, import the session into a copy of the original board, save it and open that copy. To follow a supply rail, select **Trace a net...**, type part of its name in **Find net or pair** and select the net. You can also click copper in the view.

![ColdFire X-Ray view with the +3.3V rail selected](images/gui-guide/03-xray-view.png)

*Figure 5. The +3.3V rail with Dark X-Ray and 28% context opacity. Click a layer chip to hide or show it in both panes.*

### Isolate a signal

- For paired names ending in `_P` and `_N` or `+` and `-`, choose the **Pair** entry when both names exist. Matching names alone do not establish electrical coupling.
- Choose **Light Table** or **Dark X-Ray** for the background. Adjust **Context Opacity** from 10% to 85% to dim nearby copper. **Show All** clears the selection and has a separate opacity setting.
- Left-drag to pan, turn the wheel to zoom at the pointer and double-click to fit the board.

### Compare two boards

1. Select **Compare**. HyperRoute uses the chosen comparison file or the configured board output if available. Use **Choose Board...** to select another `.kicad_pcb` or `.hr` file.
2. Zoom over either pane. The two views share a camera and a net selection. Check the same trace, pad or via on both sides. Use **Single** to return to one board.
3. Select **Export PNG...** to save the visible frame. Include the input names and revisions when you share the image.

---

## 6. Compare copper layers

Select **Layers** in Quick Start to open the **Multi-Layer Copper Preview Grid**. Each tile shows a layer of the same board. Use the grid to follow a via between layers or check where a trace crosses a plane split.

![Four ColdFire copper layers in a two-column grid](images/gui-guide/04-layer-grid.png)

*Figure 6. F.Cu and In1.Cu occupy the first row. Scroll down for In2.Cu and B.Cu.*

### Navigate the grid

| Control | Effect |
| --- | --- |
| **1 Col**, **2 Col**, **4 Col** | Request a column count. The grid can use fewer columns to fit the pane or the available layers. |
| Left or middle drag | Pan the tiles together. |
| Wheel over a tile | Zoom all tiles around the same board position. |
| `Shift+Scroll` | Scroll through the rows without changing magnification. |
| **Fit** or double-click | Fit the board in the tiles. |

### Inspect one layer

Click a layer title to expand that tile. Step through adjacent layers with **<** and **>**. Select **Back to Grid** to restore the tiled view.

**Export PNG...** captures the current window. Arrange the rows you want to show before exporting. For an automated capture use `--screenshot-layers` with `--demo-board`.

---

## 7. Set options and use presets

Choose **All Options** in the header or **Customize Options...** in Quick Start. The **WORKSPACE** sidebar groups 459 GUI settings into ten categories. The CLI accepts 467 option names. Six negative forms such as `--no-wide-batch` and two aliases share settings with their primary flags.

![All Options in the Dark theme showing Quick Start and Inputs](images/gui-guide/05-all-options-dark.png)

*Figure 7. The orange badges count modified settings. The sample paths illustrate the controls.*

| Category | What to look for |
| --- | --- |
| Quick Start & Inputs | Board paths, Prompt to PCB, plans, reports and diagnostics |
| Routing & Search | Pitch, clearance, vias, negotiation, escape and incremental scope |
| Diff Pairs & Length Match | Coupling, escape-trap guard (`--diff-escape-guard`), skew, delay, buses, guides and swaps |
| Power Planes & Pours | Plane assignments, outer power-layer protection, fanout, stitching and thermal relief |
| Placement & Floorplan | Placement, reference comparison (`--roles-from`), routability closure, decoupling span targets, region separation and floorplan approval |
| Audits & Sign-Off | Preflight, board audits, signal integrity and EMC |
| Thermal & DC | Current inference, temperature rise and DC analysis |
| Fabrication & Release | Fabrication limits, Gerber, footprints and assembly |
| Live 2D/3D Viewer | Local browser viewer, port and hold options |
| Advanced & Performance | Threads, memory, convergence and profiling |

### Choose a preset

Scroll down in the sidebar to **QUICK PRESETS**. A preset resets the form, keeps selected paths and opens its category. **Save** your current settings first. Review the paths and options before you run the job.

![Routing and Search with grid pitch, clearance and negotiation controls](images/gui-guide/06-all-options-light.png)

*Figure 8. Routing & Search in the Light theme. Check the unit beside each field before entering a value.*

| Preset | Category opened | Settings and paths retained |
| --- | --- | --- |
| Default Route | Quick Start & Inputs | Keeps primary input and session output. Enables progress. |
| Board Audit & Sign-Off | Audits & Sign-Off | Keeps native input. Sets the board audit, `audit.json` and `audit.html`. |
| Placement + Route | Placement & Floorplan | Keeps native paths. Places missing parts with decoupling, four rounds and `place_report.json`. Check the routing options separately. |
| Diff Pairs & Length Match | Diff Pairs & Length Match | Keeps primary paths. Sets bus corridors, time matching, automatic grouping and `lengths.json`. |
| Thermal & DC Analysis | Thermal & DC | Keeps native input. Sets current inference, a 10 °C rise and `currents.json`. |
| Live 3D Viewer | Live 2D/3D Viewer | Keeps both pairs of paths. Enables the live viewer, hold and progress. |

Select **Run HyperRoute** after you check the command.

### Find an option

In **All Options**, select an option category and press `Ctrl+F` or, on macOS, `Cmd+F`. Search across categories by label, flag, group, unit or help text. Each search term must match. For example, try `plane`, then narrow the search with a second term.

![Search results for plane with Advanced selected](images/gui-guide/07-option-search.png)

*Figure 9. This search found 44 matches. Modified (8) counts changes in the form, including settings outside these results.*

### Filter and reuse settings

- **Basic** hides unchanged advanced settings while browsing a category. **Advanced** includes them. Search includes advanced results under either setting.
- **Modified** is a separate filter that also applies to search results. If an option is missing, turn it off and select **Clear** beside the query.
- **Import CLI** opens **Import CLI Command**. Paste a router command and choose **Apply to GUI**. Correct any reported errors. A successful import replaces the form.
- **Save** writes a JSON preset. **Load** reads one. Use **Reset** beside a field to restore that setting or **Reset** in the header to reset the form.

For a native route, check **Native PCB Input** and **Native PCB Output**. For a DSN route, check **Primary Board / DSN Input** and **Session / Board Output**. Confirm the output is a different file.

---

## 8. Run a job and read the log

The execution dock sits below the form or Local Board in **All Options**. Drag its top edge to see more output. Correct validation errors and check where the job will write files.

![Completed board audit with a partial exit status and a warning in the log](images/gui-guide/08-live-run-output.png)

*Figure 10. The audit of two_layer_bus.kicad_pcb returned PARTIAL (EXIT 2). Read the warning and the audit findings before using the output.*

### Run controls

1. Choose **POSIX**, **PowerShell** or **cmd** for shell quoting. **Copy CLI** copies the command for the current form. Check the executable name and working directory on the destination machine.
2. Select **Run HyperRoute**. The GUI passes the job to the router. The log can show a `--job-file` invocation and the expanded arguments. Use **Stop HyperRoute** to interrupt a run. In compact layouts these buttons read **Run** and **Stop**.
3. **Clear Log** restores the command preview. Until you clear it, the dock can show the last job arguments even after you edit the form.
4. **Open HTML** needs an existing report at the configured path. **Live 3D** starts the viewer for the native input. **Open Live UI** opens a viewer URL the GUI has detected.

### Interpret the status

**READY** means the runner is idle. **RUNNING** shows elapsed time. **DONE (EXIT 0)** means the command succeeded. For **PARTIAL (EXIT 2)**, check the specific command's report for incomplete work or findings. **FAILED**, **STOPPED** and **LAUNCH ERROR** indicate a failed command, cancellation or failure to start.

---

## 9. Edit a local board or start from a prompt

### Local Board

In **All Options**, choose **Local Board**. Select **Browse**, choose a `.kicad_pcb` or `.hr` file and select **Open**. Save or discard pending changes before you switch files.

1. Search for parts, pins, nets or rules. Try `cat:pin layer:F.Cu net:GND` or a coordinate range such as `x:0mm..25mm`. A result with a position moves the view to that location.
2. Select a footprint. If its value is editable, enter the new value and choose **Preview value**. For a board property, enter **Board property** and **Value**, then choose **Preview**.
3. Check the preview and select **Accept** or **Cancel**. Use **Undo** and **Redo** for accepted edits. **Save board** writes the current file. For **Save As**, enter the new path in the board path field first. **Discard edits and reload** loses unsaved changes.

### Prompt to PCB

Use a build with the prompt tools, Python 3 and KiCad 10's `kicad-cli` on the search path. In **Quick Start & Inputs**, reset the form. Use only the prompt fields for this job.

- In **Describe Your Board** enter `40x30 mm board with a 5 V status LED`. Set **Project Output** to an empty folder and select **Run HyperRoute**.
- Read `pipeline_report.json` for assumptions and checks. Supported designs depend on the installed tools. Inspect the generated project in KiCad.
- For an edit, set **Previous Project** to the existing folder. Set a different **Project Output** to keep the original. An in-place edit keeps earlier revisions in `history/`.

## 10. Edit and cross-probe a schematic

Open **Schematic Editor** from the Quick Start header or All Options sidebar. Choose **New** or **Open** a `.kicad_sch` sheet. Use **Library** and **Load .kicad_sym** for local symbols.

- Choose a drawing tool, set **Grid** and place the item. **Increment suffix** and **45 degree bends** control labelling and drawing. Use **Select** and double-click a sheet symbol to enter a subsheet. Use the breadcrumbs to return.
- Select **Run ERC** and review the findings. **Preview PCB sync** lists footprint, pad and net changes for a matching board. This preview cannot apply them.
- Open a board or save the sheet so the editor can find its matching board. Choose **Split PCB Cross-Probe**. Click a pin or board object to trace a connection. Use `Ctrl+Click` to add a net, **Dim other copper**, **Next pad** or **Clear** to inspect the selection.
- Choose **Edit schematic** to resume editing. Use **Save** or **Save As** for the sheet. Saving a board is a separate operation.

---

## 11. Check files, assemblies and placement

Open these tools from the bottom of the **All Options** sidebar. Each has its own controls for applying, exporting or discarding work.

### Order File Check...

1. In **Order File Check & Approval Gate**, select **Choose Output Folder...** and inspect the file list. Use **Filter files** and **Preview** to check the files you intend to send.
2. Enter a **Note for next approvals** if needed and mark files in the **Approve** column. Check **Hash drift** for changed files. **Rescan and clear approvals** resets your selections.
3. Enter a new directory or use **Browse ZIP...**. Enable **Require complete fabrication set** when appropriate. Read any blocking message and use **Export Approved Package**. Check the package contents and signature status before sending it.

### Multi-Board Systems...

Use **Choose System Folder...** to inspect boards, connectors and power rails. Check the assembled gap in millimetres. Use **Cutaway** and the exploded view to inspect the assembly.

Under **Cross-board ECO**, select the source pin and change. Check **Preview changes** before **Confirm and apply**. **Undo last ECO** rolls back the last change. The changes apply to the workspace snapshot. Reloading discards them.

### Enclosure CAD...

Open a native board first. In **Enclosure CAD Studio**, adjust **Wall** and **Headroom** or edit the script. Select **Rebuild**. Drag to orbit, scroll to zoom and use **Wireframe** to inspect the fit.

Review interference depths even when export is enabled. An exportable solid can still overlap parts. Choose **STEP**, **3MF**, **STL** or **OBJ** and save to a new file.

### Fast Placement...

1. Open a board with footprints. Select a part in Local Board and use **Pin selected**, or use **Pin suggested**. **Unpin all** clears pins.
2. Choose **Interactive fast**, **Balanced** or **High quality**. Set **Place silk references** if available. Select **Preview**. **Cancel preview** discards the result while the solver finishes.
3. Review the placement. Use **Apply** to update the document, **Undo** to back out a preview or placement, or **Revert to original** to restore the starting placement. Check and save the board in Local Board.

### Setup Wizard...

Use this button to repeat tool detection, select another project or configure the KiCad and MCP connections described in [section 2](#2-set-up-a-project).

---

## 12. Use Local AI and Copilot

**Routing needs no model or cloud service.** No Round 5 export qualified for release. The desktop panel can use the local worker. Spatial review overlays, guided design review and the privacy inspector have separate tests and still await desktop integration.

![Local board tools, optional model setup and review before applying a repair](images/gui-guide/ill-03-local-ai-trust.svg)

*Figure 11. Board tools work without a model. Model inference requires an installed, active .hrpack and a compatible worker.*

### Check the worker and pack

1. Open **Local AI: Setup**. Under **Native worker**, check for **Sandbox verified**. If the sandbox is unavailable or the build offers only a fixture protocol check, leave model inference off.
2. Use **Trust public key...** with a key from a trusted source. Use **Import .hrpack...** for a signed local pack or **Install and activate** for an approved catalog entry. Leave **Allow experimental packs** off. It permits unapproved packs and still requires signature checks.
3. Select **Run 2-Second Self-Test**. Check **Health**, **Grounding** and **Refusal** before using the model. A hardware recommendation or a memory plan alone cannot confirm inference.

### Review a finding

- Select **Copilot** or **Open copilot**. Check **Board tools only** or **Local model** and the selection. Enter a reference, net or question and select **Ask**, or select **Check selected net** to stream live tool-progress pills and verified net citations. Use **Stop** or `Esc` to cancel decoding and sandboxed `ngspice` runs while keeping completed verified tool outputs, and **Regenerate** to repeat the question.
- For a selected IC, use **Attach Local Datasheet PDF...**. A copy and cited excerpts stay in the project. **Index Project Datasheets** scans the project root and `datasheets/`. Verify any cited pages. For a region, choose **Visual Lasso Critique** and drag a rectangle in Local Board.
- In **Pre-flight coach**, use **? Explain** to inspect a finding. Hovering **Fix** pre-computes a read-only Ghost Diff preview on a board copy and cancels automatically if the cursor moves or the board changes. Check every removal. Other rules require manual review.
- Choose **Discard** or **Apply**. **Undo patch** needs the same applied revision. Use **Export Review Pack...** for evidence. Run KiCad DRC separately before sign-off.

---

## 13. Adjust appearance and zoom

Choose **Dark**, **Light** or **Auto** in the Quick Start header or the All Options sidebar. **Auto** uses the system theme. In the sidebar, use **-** and **+** to step between 75% and 250%. Click the percentage to reset to 100%. The app saves the zoom in your preferences.

## 14. Keyboard and mouse reference

![Shortcut card for the desktop, board cameras and schematic editor](images/gui-guide/ill-04-shortcuts-card.svg)

*Figure 12. The macOS Command alternative applies to global controls. Schematic shortcuts and additive cross-probing use Ctrl.*

### Global controls

| Action | All platforms | Also on macOS |
| --- | --- | --- |
| Toggle Copilot | `Ctrl+K` | `Cmd+K` |
| Focus search in All Options | `Ctrl+F` | `Cmd+F` |
| Increase or decrease UI zoom | `Ctrl+=` or `Ctrl+-` | `Cmd+=` or `Cmd+-` |
| Step zoom with the wheel | `Ctrl+Scroll` | `Cmd+Scroll` |
| Reset UI zoom | `Ctrl+0` | `Cmd+0` |

The zoom keys also accept keypad plus, minus and zero. Without the modifier, the wheel controls the view under the pointer. Pan Local Board or the PCB side of cross-probing with right or middle drag, or hold Space and left-drag. Pan the sheet with right or middle drag.

### Schematic Editor

| Key | Action | Key | Action |
| --- | --- | --- | --- |
| `Esc` | Select | `A` or `P` | Component or Power |
| `W` or `B` | Wire or Bus | `L` | Label |
| `G` or `H` | Global or hierarchical label | `J` or `Q` | Junction or No-connect |
| `R` | Rotate | `X` or `Y` | Mirror X or Y |
| `Space` | Flip bend | `Delete` or `Backspace` | Erase |
| `Ctrl+O` or `Ctrl+S` | Open or Save | `Ctrl+Z` | Undo |
| `Ctrl+Y` or `Ctrl+Shift+Z` | Redo | `Ctrl+Click` | Add a net in split view |

Leave text fields, finish pending edits and close popups before using editor shortcuts. Drawing, Undo and Redo require edit mode.

---

## 15. Launch options and screenshots

Use `hyperroute-gui` for the desktop flags below. The router has its own options. For example, to capture a net on a board that contains it, run this command from the board directory.

```sh
hyperroute-gui --demo-board demo.kicad_pcb --screenshot-xray rail.png --xray-net GND
```

### Startup

| Flag | Effect |
| --- | --- |
| `--theme dark\|light\|system` | Start in Dark, Light or Auto mode. |
| `--zoom SCALE` | Set the initial zoom factor from 0.75 to 2.50, or 75% to 250%. The default factor is 1.0. |
| `--router PATH` | Use the specified router executable. |
| `--no-onboarding` | Suppress setup for this launch only. |
| `--width N` | Set the logical width, 800 to 3840 pixels. Default 1440. |
| `--height N` | Set the logical height, 600 to 2160 pixels. Default 920. |
| `--exit-after-frames N` | Exit after N frames, at least one, when no screenshot tasks are queued. |
| `--version` | Print the version and exit. |
| `-h` or `--help` | Print the desktop help and exit. |

### Capture

| Flag | Effect |
| --- | --- |
| `--demo-board PATH` | Supply a `.hr`, `.kicad_pcb` or `.dsn` file for a capture. |
| `--screenshot-quickstart PATH` | Save Quick Start in the split view. Supply a demo board to show its layout. |
| `--screenshot-xray PATH` | Save X-Ray. Requires `--demo-board`. |
| `--xray-net NAME` | Select a net. Requires `--screenshot-xray`. |
| `--screenshot-layers PATH` | Save the Layers view. Supply a demo board to populate it. |
| `--screenshot-dark PATH` | Capture Quick Start & Inputs in All Options with the Dark theme. |
| `--screenshot-light PATH` | Capture Routing & Search in All Options with the Light theme. |
| `--screenshot-search PATH` | Capture the search for `plane` in the Dark theme. |
| `--screenshot-run PATH` | Run an audit for a native board, route a DSN or run diagnostics without a board. Capture the output in the Light theme. |

Screenshots use physical pixels. Display scaling can change the PNG dimensions. Use a fresh directory for `--screenshot-run`. It can write `gui_demo_audit.json`, `gui_demo_audit.html` or `gui_demo_out.ses` beside the PNG.

---

## 16. Troubleshooting and publishing

### The desktop cannot start the router

In **All Options**, check the **CLI** readout. **(missing)** means the selected file could not be found. **(PATH)** means the GUI has a command name to look up. Select **Locate** to choose the executable or start the GUI with `--router PATH`. Keep the router with the extracted desktop resources.

### Setup cannot find KiCad

Check that `kicad-cli version` reports KiCad 10 in the environment you use to launch the app. Correct the search path and use **Setup Wizard...** again. For the IPC plugin, also check that the KiCad API is enabled.

### The route is partial or KiCad still shows opens

Select **View Full Log** and check the output filename. Quick Start can append a number to avoid overwriting an earlier result. Import the correct session into a copy of the source board and run DRC. See [No route](troubleshooting/no-route.md), [Open connection](troubleshooting/open-connection.md) and [More DRC errors](troubleshooting/more-drc-errors.md).

### Copilot says Board tools only

Continue with board inspection and routing. For inference, check the worker, approved pack and self-test in [section 12](#12-use-local-ai-and-copilot). **FlashAttention** and **Idle offload to RAM / NVMe** depend on worker support. A planning-only worker cannot apply inference settings.

If **Visual Lasso Critique** reports **UNKNOWN** and **No verified local vision model**, the rectangle only identifies the area. It supplies no verified visual finding.

To manage feedback, open a local board and go to **House style** in the pack manager. **Learn from my choices in this workspace** is optional. Use **Reset local learning** to clear it.

### How does GitHub display the images?

The eight PNG screenshots and four SVG illustrations live under [docs/images/gui-guide/](images/gui-guide/). GitHub renders both formats inline from relative Markdown image links. For example, the path below starts at the guide's own directory, `docs/`.

```md
![Quick Start](images/gui-guide/01-quickstart-2d3d-dark.png)
```

Commit the images alongside the guide. GitHub needs no external image host or GitHub Pages site. If you also publish to Pages, preserve the relative directory structure. A local clone includes the same assets.

### Rebuild the PDF

Use Python 3 with Playwright and a local Chromium, Chrome or Edge installation. Set `KR_CHROME` to the browser executable if necessary. From the repository root, run the following command.

```sh
python tools/build_gui_guide_pdf.py
```

The builder reads `docs/GUI_USER_GUIDE.md`, the local images and the version in `CMakeLists.txt`. It writes `docs/GUI_USER_GUIDE.pdf`. Check the links and page breaks after changes to the text, fonts or browser.
