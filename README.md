# HyperRoute

HyperRoute is a deterministic, multi-core PCB autorouter. It runs locally on the
CPU. Route from the KiCad 10 PCB editor, open a board in the standalone desktop
app, or use the command line for repeatable jobs. The CPU verifier checks copper
clearance. Check connectivity and run design rule checks (DRC) in the target
editor before fabrication.

[Try a board](#route-a-sample-board) · [Use the plugins](#from-the-pcb-editor-two-plugins) ·
[Routing examples](#routing-examples) · [All options](#command-line-reference) ·
[Benchmarks](#benchmarks) · [Planned work](#planned-work)

## Current capabilities

- **Route and inspect.** Exchange Specctra DSN and SES files or use native
  `.hr` and KiCad projects. The IPC plugin can route selected nets and reroute
  moved parts. The desktop app offers a 2D and 3D preview, schematic editing,
  interactive option checks and a run log. The release workflow builds separate
  GUI ZIPs for Windows and Linux x86-64 and macOS arm64.
  See the illustrated desktop guide in `docs/GUI_USER_GUIDE.md` or its
  printable edition in `docs/GUI_USER_GUIDE.pdf`.
  For terminal examples, see `docs/CLI_USER_GUIDE.md` or its printable
  edition in `docs/CLI_USER_GUIDE.pdf`.
- **Work across editors.** Read supported Altium Designer and Cadence Allegro
  boards and check a session for the destination editor. Live import in those
  licensed editors remains unverified. EAGLE XML and EasyEDA Standard need
  sufficient geometry and rules. Raw Gerber without design data is for inspection.
  See `docs/CROSS_FORMAT.md` for the limits.
- **Use Local AI optionally.** The desktop setup panel and copilot connect to a
  local worker. The four model tiers are Lite, Fast, Pro and Sparse MoE Expert.
  No Round 5 export qualified for release. Routing needs no model or cloud service.
  The spatial overlays, guided design review and privacy controls have standalone
  implementations and unit tests. Live integration of those features is pending.
  Drop a local bench PNG or CSV with its calibration file on the open board.
  The copilot checks the target on the PCB and the root sheet. See "Check a bench
  capture" in `docs/USER_GUIDE.md` for the file format and Rev B review steps.
  See `docs/AI_USER_GUIDE.md` for the illustrated Local AI guide and
  `docs/AI_USER_GUIDE.pdf` for the printable edition.

## StudyPC results

On **31 December 2026**, KiCad 10.0.9 confirmed **6,729 of 7,523 connections**
and **zero new DRC violations** on the 29 development boards at `42e19c128`.
Fifteen boards had no opens. The eight demos took 156.08 s and the 21 KRT boards
took 309.63 s, for **465.71 s** in one ordinary-page run. All 29 sessions matched
the earlier PC records byte for byte. This run establishes counts and elapsed
time for one build. It cannot establish a speed improvement.

![StudyPC default route. Demos 2,805 of 2,835. KRT 3,924 of 4,688. There were 794 opens in total.](https://github.com/lfarrand/hyperroute/blob/main/docs/graphs/studypc-baseline.svg?raw=true)

### Hardware qualification

The GPU paths are experimental. On the Ryzen 9 9950X3D2, AVX-512 compacted
spatial queries **9.84×** faster than scalar code. Against the CPU, the RX 9070 XT
reached **18.00×** for Vulkan capsule clearance, **16.94×** for a HIP zero-copy
wave ring and **9.30×** for HIP rasterization. These ratios describe individual
operations. Some operations, including GPU placement on the tested inputs,
took longer. The standalone Studio hardware ray tracer rendered 2048 × 1400 at
256 samples per pixel in a median **2.884 s**. This is a rendering test, separate
from the live desktop preview.

![Selected StudyPC comparisons, including a profiling slowdown, 10.52× for prepared SPICE and 10.05× for 16-thread thermal placement.](https://github.com/lfarrand/hyperroute/blob/main/docs/graphs/studypc-workloads.svg?raw=true)

On the M1 Max, M4 Pro and M5 Max, Metal reproduced the scalar fields in the
large-grid tests. NEON finished first on each Mac. See [the field and scaling
charts](#benchmarks) for the tested grids and the Linux memory study.

## Planned work

The plan has **1,047 items across Phases A–DU**, with 802 done as of
1 January 2027. The time ranges below are planning horizons.

- **Routing and checks.** Address the via drill floor on `polarfire-som`.
  In a separate six-board test KiCad reported 199 new drill violations on that
  board. Investigate clean-up work on large boards and reduce profiling overhead.
  Keep the current routing defaults while testing recovery and portfolio options.
- **Desktop and Local AI.** Phase DS (items 1021–1028) starts with sourced
  board facts before model setup. Verify the installed GUI and KiCad action,
  interruptible answers, safe edits and one-step Undo in a first-minute study.
  Then add evidence replay, confidential sessions and private synthetic cases.
  Round 6 needs fresh evaluation, no losses on previously correct answers and
  safe handling of missing facts. Item 968 proposes offline distillation and
  reinforcement learning with verifiable rewards (RLVR).
- **HyperRoute 2030+.** Phases DE–DI (items 959–980) cover formal hardware
  checks, lab calibration, curved routing, manufacturing test and repair,
  chiplets and photonics. These are proposals. See `docs/ROADMAP.md` for context
  and `docs/PLAN.md` for order and dependencies.
- **Phase DT (items 1029–1042).** Two Parallel CLI research sweeps added
  14 proposals across the three horizons below. Waves 69–71 cover assembly
  and inspection limits, sleep current, rule evaluation, package and circuit
  checks, repeated layouts, cold optics and field solvers.
- **Short term (2 weeks to 3 months, v0.2–v0.4).** DJ–DL, items 981–996,
  cover route explanations, checks before ordering, first power and repair,
  an offline board viewer and a hardware review card.
- **Medium term (3 to 18 months).** DM–DO, items 997–1008, cover search
  bounds, signal and power integrity, production, reliability and safety evidence.
- **Longer term (18 months to 5+ years).** DP–DR, items 1009–1020, explore
  new substrates, moving circuits, automated assembly and recovery, and
  product designs that meet a stated service guarantee.

## Autorouter comparison

[![KiCad demos and KRT boards. HyperRoute is highlighted against the other scored routers. The linked table gives connections, clean boards, new design rule errors, timeouts and elapsed seconds.](https://github.com/lfarrand/hyperroute/blob/benchmark-results/summary.svg?raw=true)](https://github.com/lfarrand/hyperroute/blob/benchmark-results/README.md)

**[Read the results as a table](https://github.com/lfarrand/hyperroute/blob/benchmark-results/README.md)**
for versions, track and via counts, and the source run. Every merge to `main` queues
a [benchmark](https://github.com/lfarrand/hyperroute/actions/workflows/benchmark.yml) on KiCad 10.0.9.
The chart and table show the last published revision until the next comparison succeeds.

- **Connections** count electrical connections confirmed by KiCad. A single connection
  can use many track segments. When every board scored, subtract connected from total
  to get the number still open. Off-board pads are excluded.
- **Clean** counts boards with every connection made and no new design rule check
  (DRC) errors relative to the stripped input. Check **Scored** first. A missing,
  unsupported or failed result earns no connections and contributes no DRC count.
- **Time** sums router seconds on separate shared Ubuntu runners, including startup,
  failed attempts and timeouts, excluding KiCad export, import and DRC. A router can
  score saved copper at the 1,200-second cap. A dash means incomplete timing.
  A short run with few scored boards tells you little about speed.

The [published table for run 369](https://github.com/lfarrand/hyperroute/blob/ec9e9e96c2420deafe06baaff888d4b85dd76aa5/README.md)
compares eight routers at [`2cbd4fd4`](https://github.com/lfarrand/hyperroute/actions/runs/50852922166).
HyperRoute connected **2,805/2,835** on the demos and **3,940/4,688** on KRT
with zero new DRC errors. KiCad Routing Tools connected 4,674 on KRT and added
10,182 errors. The live chart can advance independently. The StudyPC run above
used a different revision and a separate scoring record.

See `docs/USER_GUIDE.md` for installation and project rules.
For troubleshooting, select a code in the first table of findings in the HTML report.
The report includes the advice. To start with a symptom, see Troubleshooting in `docs/USER_GUIDE.md`.
For a first run with three example projects, read `docs/TUTORIAL.md` and use the files in
`examples/tutorial/` from the source checkout.
The CLI archive includes this README and the binary. The examples that use `tools/`,
`bench/` or `examples/` need the source checkout. For development, read `AGENTS.md`, `STATUS.md`
and `docs/PLAN.md`.

## Offline operation

After installation, the CPU engine and both plugins route boards locally without network
access. The [offline job](https://github.com/lfarrand/hyperroute/actions/workflows/offline.yml)
installs the dependencies and builds the engine first. It then runs the unit tests, golden
sessions and plugin tests in a private Linux network namespace with only loopback enabled.
Only the live viewer and co-routing tests can use `127.0.0.1` on arbitrary ports.
The optional GUI co-routing session opens no sockets until you select **Host** or **Join**.
See the local network instructions in docs/USER_GUIDE.md. KiCad uses local Unix sockets
for its API, and `pcbnew` uses `127.0.0.1` ports `4242` and `4243` for local editor
communication. The job traces child processes and fails on any other IP bind, connection
or datagram, even if the program ignores the error. A child process connects to a local
test socket to verify that the trace detects it.

See the [dependency versions and licences](https://github.com/lfarrand/hyperroute/blob/main/docs/OFFLINE_DEPENDENCIES.md)
for a sample Ubuntu 24.04 run. Each job records its own list in the run summary. To update
the file in the same environment, run `python3 .github/scripts/dependencies.py > docs/OFFLINE_DEPENDENCIES.md`.

### Check supply risk offline

Build the simulator with `cmake --build build --target hyperroute-msri`.
Start `build/hyperroute-msri`. Enter the local market file path, the design
BOM file path and the assessment time on separate lines. Then enter the
maximum age in days and the board count on one line. For example, `7 100`
permits seven days of age for a build of 100 boards. The simulator rejects
missing dates, mixed dates, future dates and data above the age limit.

Use this market CSV header. Use one row for each orderable part.

```csv
date,part,pinout_sha256,supplier,fab,commodity,cost_micros,available,lead_days,nrnd,eol,region,ltb
```

- Use a UTC time such as `2027-01-01T12:30:45Z` for the snapshot and the
  assessment. A date without a time means midnight UTC. Use the same
  manufacturer ID in `supplier` for all parts from that manufacturer.
- Give the unit price in millionths of one currency. Give stock in units.
  Separate two or more lead times in days with `|`. For example, use `10|20`.
- Use calendar dates for the start of NRND (do not use for new designs),
  LTB (last time buy) and EOL (obsolete). Leave an unknown date empty.
- A JSON file contains an array of objects with the same keys. Use integers
  for price and stock and strings for all other fields. With SQLite support,
  use a complete `.sqlite` file with a table named `supply_snapshot`. Use the
  CSV column order. Keep the file on a local disk.

Use this header for the design BOM in CSV format.

```csv
primary,per_board,verified_pinout_sha256,in_use,approved
```

Use part IDs from the snapshot. Separate IDs in each list with `|`.
Put the other qualified sources in `in_use`. Put approved candidates in
`approved`. Copy the verified pin map SHA-256 from the design. Each digest
must have 64 lowercase hexadecimal digits. A missing or different design
digest stops the check. A different candidate digest blocks that candidate.

Read the Multi-Source Risk Index (MSRI) for each line and for the BOM.
A higher score means more risk. Compare the baseline shortage with the
loss of each supplier, fab, commodity or region. Select a rank to make
that part the primary source for the trial. The previous source stays
qualified. Check the new price, lead time and loss table. Select another
rank to combine changes. Enter `0` to reset or `q` to exit. The simulator
does not change the design or the snapshot.

## Build

The core needs CMake 3.20+ and a C++20 compiler (GCC 11+, Clang 14+, MSVC 2022). The tool tests use Python 3.
The C++ tests fetch Catch2 if it is missing. On Windows, MinGW-w64 GCC also works (checked with
GCC 16.2: add `-DCMAKE_EXE_LINKER_FLAGS=-static` so the program needs no MinGW DLL).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure --parallel 8
```

The binary is `build/hyperroute` (`build\Release\hyperroute.exe` with Visual Studio).

To test the Arm64 CPU changes, use a new build directory.
Pass `-DKR_APPLE_CPU_TRIAL=ON` to CMake. This trial enables NEON clearance
and raster checks by default on Arm64. Pass `-DKR_EXACT_SIMD_NEON=OFF`
to disable those checks. On Apple Silicon, the trial uses the fastest core
group for the automatic worker limit. Use `--threads N` to override it.
Standard builds leave both options off.

The default build does not download an AI SDK. The release workflow builds the
Local AI worker from the pinned lfarrand/llama.cpp source. Each release archive
includes the worker, the CPU and GPU libraries, mtmd, ONNX Runtime and two CLI tools.
The archive does not include model weights. Keep the libraries beside the worker.

To build the release worker locally, use Python 3.12, Ninja and CMake 3.22.1 or later.
Install the Vulkan SDK on Windows or Linux. Use Metal on macOS.
Select a new SDK directory. The script checks the source revision and the ONNX archive hash.

```bash
python3 tools/build_ai_runtime.py ai-sdk
cmake -S . -B release -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUNDLE_AI_RUNTIME=ON -DKR_AI_RELEASE_SDK=ai-sdk
cmake --build release --target hyperroute-ai-worker
```

Prebuilt Windows x86-64 release archives (`hyperroute.exe`, manual plugin, and KiCad PCM package)
require the Microsoft Visual C++ Redistributable for Visual Studio (x64) (`MSVCP140.dll`,
`VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`) installed on the target system.

On Windows, extract the runtime into a dedicated NTFS folder. Keep private files outside that folder.
Before the first launch, HyperRoute checks the permissions for the network-free
`HyperRoute.NativeAI` AppContainer. It grants read and execute access to the folder,
the worker and the DLLs. It gives the AppContainer only read access to staged `.hrpack` files.
If Windows blocks the repair, HyperRoute stops before launch and identifies the path.

For an administrator installation, run the repository tool after extraction.
Replace the example paths with your installation paths. Omit `--hrpack` for a model beside the worker.

```powershell
python tools/package_ai_runtime.py --provision-windows-acls C:/HyperRoute/runtime --hrpack C:/Models/Pro.hrpack
```

Only add `--all-application-packages` if all Windows app packages need the same access.
The default installation gives no new access to that group.

To build the optional native C++20 desktop GUI (`hyperroute-gui`), pass `-DKR_BUILD_GUI=ON` at configure time:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_GUI=ON
cmake --build build --config Release --target hyperroute hyperroute-gui --parallel
```

Windows builds use built-in Win32 and DirectX 11 libraries with vendored MIT Dear ImGui sources in `third_party/imgui` (no network download). Linux and macOS builds require local `glfw3` and `OpenGL` development packages. See the user guide for GUI themes, search, presets, and live runs.

On macOS the GUI build also uses Python 3 and Apple's `iconutil` to create the icon in `build/hyperroute-gui.app`. The router stays separate. To start the GUI with this router, run `open build/hyperroute-gui.app --args --router "$PWD/build/hyperroute"`.

The desktop build requires OpenSSL Crypto 1.1.1 or later. It includes a signed
72-byte graph model. Open a board and select **Copilot** and **Routing heatmap**
to see estimated congestion. This check needs no network or language model.
For local chat, open **Local AI: Setup**. Use **Import .hrpack...** with an approved
pack. If the build has libcurl and a trusted download list, you can also select
**Download or resume recommended pack**. Only that button starts a pack download.
Open **Advanced** to select a trusted public key or change the memory settings.

On first launch, setup checks local tools and offers to open, import or start a design.
Keep the generated `setup` folder beside the GUI for the starter board, IPC plugin and offline MCP server.
Use `--no-onboarding` to bypass setup for one launch. **Open workspace** finishes setup without starting a route.

Select **Schematic editor** to start a sheet or open a root `.kicad_sch` file. Press **A** to place a part, **W** to wire it and **Esc** to select it. Use **Split PCB Cross-Probe** with an open board or save the schematic to find its companion board.

Select **Local board** to open a KiCad board in the 2D view. Use **Properties** to set the tool parameters before you click.
Hold Shift and click to select more objects. The dock shows `<mixed>` if values differ.
Press Enter to change one field on all applicable objects in one step.
Quick Start and Local Board share the open board. Fast Placement changes stay in a preview until you select **Apply**.
Use **Undo** or **Redo** to review edits and **Save board** to write them to disk.

Select **Lasso** on a native 2D or 3D board or in the schematic editor. Drag a rectangle.
Click a highlighted object for its explanation. Press **Tab** to cycle through overlapping targets
and **Esc** to cancel or clear the inspection. Select **Thermal** in Local Board to check part heat.
The C++ checks also work without a local vision pack.

In Quick Start, open a KiCad board and select **X-Ray**. Click copper or search for a net or pair.
Use **Show All** to clear the selection. Drag to pan, turn the wheel to zoom and double-click to fit.
Ctrl and the wheel change the UI scale. **Compare** opens the routed output if it exists.
Use **Choose Board...** to select a different board. Both panes use the same coordinates and net names.
**Export PNG...** saves the view. At high zoom, open **Controls** for the X-Ray tools.

To capture the view from the command line, run
`hyperroute-gui --demo-board board.kicad_pcb --screenshot-xray board.png`.
Add `--xray-net NAME` to highlight one net.
For the experimental native GPU build, add `-DKR_NATIVE_GPU=ON` at configure time. It builds
the C++ router and the vendor modules available on that host. AMD GPUs use HIP through ROCm
(TheRock on Windows), Apple GPUs use Metal, NVIDIA GPUs use CUDA, and Intel GPUs use Level Zero.
Build commands, SDK selection and hardware checks are in experiments/native_gpu/README.md.
The `gpu` object of `--report` gives the device, the driver and the variant that the router used.

For offline circuit advice on Windows and Linux, `-DKR_ADVICE_VULKAN=ON` builds
`kr_advice_vulkan` and `-DKR_ADVICE_CUDA=ON` builds `kr_advice_cuda`. Both are optional.
These separate tools compare the approved word model with the portable CPU control.
See docs/ARCHITECTURE.md for the SDK requirements, Python API and checks.

## Simple Route JSON and Python

Use a separate output file. Supply the rules in the problem.
See the supported SRJ fields and limits in `docs/ARCHITECTURE.md`.

```bash
build/hyperroute --srj-in problem.json --srj-out routed.json --threads 4
```

The Python extension is off by default. Install the Python development files and pybind11
to enable it. Use the same Python interpreter for the build and the import.

```bash
cmake -S . -B build-py -DKR_BUILD_PYTHON=ON
cmake --build build-py --target kr_python --parallel
PYTHONPATH=build-py python3
```

```python
import hyperroute
board = hyperroute.read_board("problem.json")
result = hyperroute.route(board, threads=4)
if hyperroute.verify(board, result):
    text = hyperroute.export_srj(board, result)
```

## Route a sample board

From the repository root, use Python 3 with KiCad 10.0.9's `pcbnew` module and
`kicad-cli` on your path. The harness can also use its Python reader with
`--no-swig` before `run`. Use a fresh output directory.

```bash
python3 tools/kicad_roundtrip.py run bench/corpus/krt/cap_chain.kicad_pcb out build/hyperroute
python3 tools/visual_report.py --pcb out/cap_chain.routed.kicad_pcb --before out/cap_chain.kicad_pcb --drc-json out/cap_chain.routed.drc.json --out out/review.html
python3 tools/review_record.py out/cap_chain.run.json --router build/hyperroute
```

The harness removes tracks, vias and zones from a **copy**, routes it, imports
the session, then compares KiCad's checks before and after. On this sample, expect
`score.routed` and `score.connections` to be 4 and `new_violations` to be empty.
Open `out/review.html` to compare copper or open `out/cap_chain.routed.kicad_pcb`
in KiCad. Use the editor or an incremental DSN for a board whose tracks you want to keep.
The last command writes a review record as `out/cap_chain.review.json` and `out/cap_chain.review.html`:
the file hashes, options, rules, result for each net, DRC difference and audit findings, with empty fields
for the reviewer. The user guide explains each field.
If the run includes a schematic, the record also gives the result of the KiCad parity check.
Use `--review-anchors` to list targets for review notes. Use `--review-notes` with
`--baseline-review` to see which decisions need a new review.

### Save a HyperRoute board

```sh
hyperroute --pcb-in board.kicad_pcb --save-hr board.hr
hyperroute --inspect-hr board.hr
hyperroute --pcb-in board.hr --pcb-out routed.hr
hyperroute --pcb-in routed.hr --export-kicad routed.kicad_pcb
```

The conversion commands leave copper alone. Use `--pcb-out` to route. The desktop editor
opens both formats and chooses the format from the destination suffix on **Save As**.
The binary board retains comments, original number spellings and unedited records.
Project and custom rule files stay separate. Keep the same directory and stem to reuse
them. The wire layout and reader limits are in `docs/HR_FORMAT.md` in the repository.

### Teardrop properties

Use a separate output board. For example, this command adds circular fillets on the outer layers.

```sh
hyperroute --pcb-in routed.kicad_pcb --pcb-out checked.kicad_pcb --add-teardrops --teardrop-style arc --teardrop-layer-scope outer_only
```

Use `--teardrop-operation update` to replace unlocked fillets or `remove` to strip them.
The default style is `zone`. KiCad 10 keeps the checked polygons on refill when
`legacy_teardrops` is on. The zone operation sets this board option. Remove leaves it on.
Use Undo in the desktop editor to restore all original bytes, including that option.

You can also use `--teardrop-options style=track,sizing=absolute_dimension,width_mm=30mil`.
In the IPC plugin, select **Matching/Audit > Add teardrops** and enter the same list in
**Teardrop settings**. Use the names in the option table. Separate list members with
a semicolon. Use exact names and UUIDs. Coordinates in `region_bbox_um` are in micrometres.

A routing plan can use the same list or a JSON object in the cleanup stage.

```json
{"stage":"cleanup_hygiene","params":{"teardrops":true,"teardrop_options":{
  "style":"zone","curved_edges":true,"adjust_to_fit":true,"net_allowlist":["VIN","VOUT"]
}}}
```

In **Local Board**, select **Teardrop Properties**. Check the outlines before you select
**Apply**. **Cancel** discards the preview. Refill the output board and run KiCad DRC.
Keep high-speed nets out of the operation unless the signal design permits a change.
Use `impedance_classes`, `differential_nets`, `length_matched_nets` and `delay_matched_nets`
for design intent that the board and project do not specify.

### Change or test copper layer counts

```sh
hyperroute --pcb-in board.kicad_pcb --layer-profiles fab --copper-layers 4 --pcb-out copy.kicad_pcb
hyperroute --pcb-in board.kicad_pcb --layer-profiles fab --try-layers 2,4,6 --threads 4
```

Use KiCad 10.0.9. Supply one approved file per count, for example
`fab/4.stackup`. Use a KiCad `(stackup ...)` list. Include only the layers from
`F.Cu` through `B.Cu`. Alternate copper and numbered dielectric layers.
Give the thickness in mm for each layer. For each dielectric, give the type
(`core` or `prepreg`) and the material. Use one ply per gap. The total with
the original masks must agree with the board thickness to 0.00005 mm.
The editor keeps the outer layers and adds or removes the last inner layers.
Use a new output file. The editor checks the input project and rules.
It writes only the board. Keep the matching project and rules with the copy.
Use the API for approved blind spans and controlled impedance.

For trials, put extra KiCad rule expressions in `N.rules` without a version
header. Do not repeat a constraint type from the common rules. The editor
refuses profiles with extra rules because it cannot publish these rules
with the board. To compare prices, give the total order price in cents as an integer
in each `N.cents` file. Supply all prices or none. The trials use increasing
price, then increasing layer count. The report gives `cost_delta` in cents
above the lowest quote. Without prices it shows `unassessed`.
Each trial uses the same limit of 20 passes. The command writes only a report.
A count of -1 means that the check did not finish. The first complete route
that passes the copper and KiCad checks gets the label `first_passing_trial`.
This result applies only to the specified trials and work limit. If no trial
passes, the command reports `no_verified_trial` and exits with code 2.
### Check a project before a KiCad save

```bash
python3 tools/project_save_check.py original/unit.kicad_pcb --candidate copy/unit.kicad_pcb
```

KiCad 10.0.9 saves each design file in a private directory.
The JSON report lists format upgrades and changes to library links, units and pads.
Omit `--candidate` to check the original alone. Use `--approve-upgrade` to permit format upgrades only.
The tool leaves both projects intact. It requires local libraries and project tables for the parts in use.

### Freeze a project library

Use `tools/library_snapshot.py freeze snapshots unit.kicad_pcb` with a schema 1
`kr_library.json` beside the board. Run `verify snapshots` to check the offline copy.
Use `update snapshots candidate/unit.kicad_pcb` to preview a complete update.
The user guide gives the manifest, approval and rollback steps. It also shows how to
use `kr_pin_table` to make a KiCad 10 symbol from a CSV file and a footprint.

### Synchronize repeated circuit blocks

Build `kr_block_check`. Use `tools/design_block.py` to capture a local circuit,
preview each sheet instance and apply one checked update at a time. The user
guide describes the port map, library snapshot, KiCad checks and undo token.

### Check a component model

Use the OBJ mesh of a local model and a map of its terminal faces.
The user guide gives the map format and the limits of this check.

```bash
python3 tools/model_check.py board.kicad_pcb J1 part.obj --map pins.json --sections sections.html > result.json
```

The report gives the board coordinates of each error. Open the HTML file for the top and side views.
Without a terminal map, the result is `unknown`.

### Render a board with local 3D models

```bash
build/hyperroute --studio-render board.kicad_pcb --output board.png --camera Iso --spp 32
```

For a 4K still, add `--width 3840 --height 2160 --spp 256 --png-bits 16`.
For a 2K still, use `--width 2048 --height 1152`. Use 16 to 64 samples per pixel
for a preview. PNG uses the selected display curve. An `.exr` file contains
linear RGB samples with 32 bits per channel. Use `--denoise off` to keep the
original samples. The CLI also writes the PNG settings to a file with the
same name and a `.json` extension. The local filter uses the colour and surface direction at
each point. If you select `--denoise oidn`, the renderer tries the installed
Open Image Denoise 2 library. If the library is absent or fails, the renderer
uses the local filter. Check the device and filter names in the CLI output.
Use `--studio-device cpu --threads 4` to select four CPU workers.
Use `--focus-mm 0` for automatic focus at the centre of the scene.
To focus on a surface, omit `--focus-mm` and set both `--focus-x` and `--focus-y`.
Each coordinate goes from 0 to 1. The origin is the top left of the image.
The renderer uses the scene centre if the ray misses the board and its parts.

In the desktop app, open the board. Select **All Options** and then
**Studio Render**. Select the camera, lens, aperture, mask, finish, lights
and tabletop. Click a part or the board in the preview to set the focus.
Select **Reset focus** to return to the centre. A change starts a new preview
and cancels the previous job. Select **Export 2K** or **Export 4K** and
save the still as a PNG (16 bits by default) or a linear EXR. Each still uses 256 samples
per pixel. Keep the window open until the save operation is complete.

The board must have a closed outline. Keep project models in the board folder or a subfolder. Use a relative path or
`${KIPRJMOD}` in the footprint. For a separate KiCad library, set
`KICAD10_3DMODEL_DIR` to its `3dmodels` folder. Studio reads local STEP, STP and
VRML files. It does not download models.

If a model is missing or cannot be read, Studio uses the pad layout to make a
package. A footprint without sufficient geometry can be absent from the image.
Studio reports the number of loaded models, solder joints and fallback bodies.
The solder shapes are for display only. They do not change the board or its
clearance checks.

### Use a phone or tablet for a Studio render

From a checkout, run `python3 tools/studio_render_hub.py --project examples/tutorial --executable build/hyperroute --port 0`.
Open the private link on the same computer. The hub listens only on loopback.
For a phone, add `--allow-lan-interface PRIVATE_IP --cert server.pem --key server-key.pem --qr pair.svg`.
Use the private IPv4 address of the computer and a certificate that the phone trusts for that address.
Keep the link and QR code private. Stop the hub with Ctrl-C.
See the mobile Studio section of docs/USER_GUIDE.md for the security limits.

### Compare hardware interfaces

Use two saved boards for a revision check. Use one board and two variant names for an assembly check.

```bash
python3 tools/interface_diff.py old/unit.kicad_pcb new/unit.kicad_pcb --router build/hyperroute --out revisions
python3 tools/interface_diff.py unit.kicad_pcb --variants A B --router build/hyperroute --out variants
```

Each new directory contains a JSON report, a Markdown summary and a CSV form for the reviewer.
The tool reads the schematic and the PCB. A pin match does not prove firmware compatibility or electrical function.

### Prepare a board for its first power test

Use the C++ library in `include/kr/ai_bringup_test_gen.hpp`.
Give `kr::bringup::generate_project` the saved schematic, PCB, firmware,
fitted parts, rated power tree and pin database. See Item 828 in
`docs/ARCHITECTURE.md` for the input limits.
Stop if the guide has refusals. Open the saved HTML guide locally.
Select a step to see the probe position and layer. Use
`kr::bringup::audit_fixture` to check the fixture and get a board copy
with test pads that passed KiCad 10.0.9 DRC.

Save the generated Python text as `bench.py`. Check it before use.

```bash
python3 tools/check_bench_script.py bench.py
python3 bench.py --simulate
```

Check the commands and the hardware trips on a dummy load first.
Use independent hardware protection. The operator must verify the probe
connections and the bus responses.

### Check a cable between assemblies

Prepare a local JSON manifest as specified in the cable section of docs/USER_GUIDE.md.
Give each board instance a different identity, even if the instances use the same file.

```bash
python3 tools/cable_check.py harness.json --router build/hyperroute > cable.json
```

The report gives the shortest path for each conflict. Examine the `not_checked` lists for missing data.

Use the same manifest for the offline connection checklist. Give each cable a unique design name and revision.

```bash
python3 tools/cable_assembly.py harness.json --router build/hyperroute --design Harness --revision A --out harness.html
```

The command checks the cable again. Use `--steps` to specify groups of wires in assembly order.
See docs/USER_GUIDE.md for the step file and the limits of the diagram.

## Use with KiCad

### From the PCB editor: two plugins

See the illustrated KiCad plug-in guide in `docs/KICAD_PLUGIN_USER_GUIDE.md` or its
printable edition in `docs/KICAD_PLUGIN_USER_GUIDE.pdf`.

For KiCad 10, select the `hyperroute-kicad-pcm-<tag>-<os>.zip` file for your system.
Check the signature status and the SHA-256 digest as specified in `docs/USER_GUIDE.md`.
In the Plugin and Content Manager, select **Install from File**.
This package includes the IPC plugin and the router. Omit the manual copy steps below.

**The IPC plugin** supports KiCad 9 and 10. Copy `hyperroute_ipc` from the plugin
archive to the version's `plugins` directory, for example
`Documents\KiCad\10.0\plugins` on Windows.

For a source build, copy `kicad_plugin/hyperroute_ipc` to the plugins directory.
Put the `hyperroute` binary in the `bin/` folder of the copy.
Copy these seven files into the `hyperroute_ipc` folder.

- `tools/kicad_roundtrip.py`
- `tools/drc_physical_compare.py`
- `tools/kicad_noswig.py`
- `tools/session_copper.py`
- `tools/connectivity_score.py`
- `tools/connectivity_diff.py`
- `tools/board_fact_verify.py`

For **Routing settings > Describe Your Board**, also create a `tools/` subfolder
inside the copied plugin. Copy `prompt_studio_ui.py`, `prompt_to_pcb.py`,
`prompt_spec.py`, `prompt_schematic.py`, `prompt_board_build.py` and
`visual_report.py` from the checkout's `tools/` there. Alternatively set
`HYPERROUTE_SOURCE` to the absolute checkout directory before starting KiCad.
The launcher uses the plugin's `bin/` executable or `HYPERROUTE` unless `KR_ROUTER` is set.

To run Prompt Studio directly from a checkout, put `hyperroute`, `kicad-cli` and
`ngspice_con` or `ngspice` on PATH and run
`python tools/prompt_studio_ui.py --port 0 --browser`. A safety refusal from
`hyperroute --prompt` returns exit code 2 and generates no board.

Enable **Preferences > Plugins > Enable KiCad API** and restart KiCad.
The first launch installs Python dependencies. In the PCB editor, use
**Preferences > PCB Editor > Plugins > Show Button** to show the available actions.

| Action | Example |
|---|---|
| Route unrouted | Start with a partly wired board and fill the remaining gaps. |
| Route selected nets | Select a pad, track, via or zone to restrict routing to its net. |
| Route guided net | Select a net and a guide on a User.* layer. Preview the corridor and route along the guide. |
| Re-route selected parts | Move J1, select it and replace the dangling connections. |
| Explain unrouted | See the pads, cause, blockers and proof scope for each open connection. Choose a row to zoom to it without editing the board. |
| Routing settings | Edit a plan, compare two routes or inspect a differential pair. |
| Open Copilot | Inspect selected board objects and Watch findings locally (toolbar button hidden by default; chat requires a qualified model). |

The IPC plugin can export a DSN without `pcbnew`. Set `KR_NO_SWIG=1` to select the native reader.
The preview uses `kicad-cli` to refill and check both copies.
The interactive preview compares proposed copper and DRC findings. New DRC errors
and changes to the board, rules or input files block **Apply**.
Start a new preview after a change. Choose **Discard** to leave the board alone. Applied changes
form one undo step. Save the board yourself. The Windows editor still needs a
live check of the move, reroute and undo sequence.

Set `HYPERROUTE` to select a binary or `HYPERROUTE_ARGS` to pass extra options
such as `--time-limit-s 600` (plugin default 300 seconds). If no window appears,
check `hyperroute-ipc.log` in the temporary directory. Without a graphical UI,
routing normally applies directly. See the plugin setup instructions in `docs/USER_GUIDE.md`.

To compare verified sessions in the IPC preview, set
`HYPERROUTE_ARGS="--portfolio 4 --portfolio-pareto --time-limit-s 0"`.
Use a direct DSN route with preview enabled and no native board output. Choose a
candidate in **Compare Candidates** before **Apply**. Each session gets its own
copper comparison and KiCad DRC check. The automatic winner starts selected if it
is on the frontier. Otherwise the first verified row starts selected. An empty set
leaves the board alone.

**The older action plugin** (`kicad_plugin/hyperroute`) uses KiCad's SWIG bindings, which KiCad
plans to remove in version 11. It routes the whole board in one click and stays until KiCad 10
support ends.
Copy (or symlink) `kicad_plugin/hyperroute` into KiCad's scripting plugins folder, along
with `tools/kicad_roundtrip.py` and `tools/drc_physical_compare.py` next to `action.py`, and put the `hyperroute` binary in the
plugin's `bin/` folder (or on the PATH, or set `HYPERROUTE` to its path). In the PCB
editor, use **Tools > External Plugins > HyperRoute** or its toolbar button. The plugin:
1. saves the board;
2. exports a DSN from the saved copy, keeping existing tracks and the pours (pour nets are
   left to their pours and get vias into them); the connections existing tracks already make
   are not routed again;
3. runs the router with a progress dialog (Cancel keeps what is routed so far);
4. imports the session into the open board, refills the pours, and lists anything left
   unrouted, with the reasons, and any custom rule it could not pass to the router.

The project's design rules go with the board: its board-wide minimums, and its custom rules
(`.kicad_dru`) for clearance and track width by net class or net, which KiCad's DSN export
drops (see Custom design rules in `docs/USER_GUIDE.md`).

The saved file keeps the unrouted version until you save again.

### Run a job from a file

Use `hyperroute --job-file request.json` alone. Put each argument in a separate UTF-8 string.
Omit the program name. This example writes a session, a route report and a terminal result.

```json
{"schema":"kr.job.v1","v":1,"args":["--input","board.dsn","--output","board.ses","--report","route.json"],"result_path":"result.json"}
```

The optional `result_path` must name a new file. The CLI writes the `kr.job-result.v1` object
atomically. Each JSON file has a 1 MiB limit. See "Job files" in docs/USER_GUIDE.md.

### Run several jobs in one private process

Use `kr::WorkerClient` with the path to the CLI. The client starts `hyperroute worker --protocol 1`
and supplies three private pipes. Only the parent can submit jobs or cancel a request.
The worker uses the same job format and exit codes as the CLI. See "Private worker" in docs/USER_GUIDE.md.

### Keep the router open for an editor session

Start `hyperroute session [idle_timeout_ms]` with pipes for standard input and output.
The default idle timeout is 300000 ms. The editor must keep both pipes open.
Send one UTF-8 JSON object per line, up to 256 MiB. Wait for the reply before the next route.
For example, in Python, use `json.dumps({"cmd": "route", "dsn": dsn_text, "only_nets": ["GND"]}) + "\n"`.
Supply the full DSN text with each route. Omit `only_nets` to route all nets.

The optional `base_design` and `session_name` fields default to `board.dsn` and `board.ses`.
Use the same file names as the one-shot command for identical session bytes.
The optional numeric rules are `min_clearance_um`, `edge_clearance_um`, `hole_clearance_um`
and `hole_to_hole_um`. The router compares the DSN bytes and all four rules before it reuses a board.
It also checks the grid geometry and temporary copper before it reuses the static maps.

A successful reply contains `ok: true`, the session text in `ses`, and two cache indicators,
`board_hit` and `grid_hit`. The deterministic `report` contains `connections`,
`connections_routed` and `expansions`. Check both connection counts for a partial route.
An error reply contains `ok: false` and `error`.

Send `{"cmd":"cancel"}` to interrupt the current route. The router replies to the route first
and then acknowledges the command. Send `{"cmd":"shutdown"}` for an orderly exit after the
current request. The router also exits when the editor closes its pipes or the idle time expires.
The KiCad plugins still use one process per route.

### By hand

1. In the PCB editor: **File > Export > Specctra DSN...** → `board.dsn`
2. `hyperroute --input board.dsn --output board.ses`
3. **File > Import > Specctra Session...** → `board.ses`, then run DRC.

After moving J1, export the updated board with its existing wiring and run
`hyperroute --input board.dsn --output moved.ses --only-parts J1 --drop-dangling`. Existing
tracks are kept and the connections they make count as routed; see the options `--incremental`,
`--only-nets`, `--only-parts`, `--reroute-nets` and `--drop-dangling` below.

To compare two routes without a session, use
`hyperroute --input board.dsn --without-parts U3,R7 --report compare.json`.
For DNP parts, use `--without-dnp --pcb-in board.kicad_pcb`. You can combine the two lists.
The first run uses all terminals. The second keeps the excluded pads as obstacles.
The report gives the second result minus the first. A decrease in opens can include
connections that you removed. See the connection totals in both runs.

For a DSN route that writes a session, `--output` must be a `.ses` file. Neither it nor `--report` may
name the input (symlinks and other path aliases included). The session is written to a freshly
created, uniquely named temporary file and renamed into place only when complete; if that
rename fails, any existing output is left untouched. Numeric options must be finite and in range.

### Move one bend with a topology lock

The C++ function `kr::move_with_topology_lock` in `include/kr/topology_lock.hpp` accepts two segment UUIDs and a target point on a native KiCad board.
It keeps the two outer ends fixed. A refusal returns the original board bytes.
See the limits in `docs/USER_GUIDE.md` under Move one bend with a topology lock.
The router does not call this function automatically.

## Routing examples

These examples assume `hyperroute` is on your path. To follow the DSN examples
with the sample above, use `out/cap_chain.dsn` and `out/cap_chain.kicad_pcb`
for `board.dsn` and `board.kicad_pcb`. Otherwise substitute your own filenames,
net names and rules. Use separate paths for each input, output and report.
After importing a session or opening a new board, refill zones, run KiCad DRC
with the original project rules and check the remaining connections.

### Route one copper side

Use KiCad 10.0.9 and a board with surface pads on one side. Supply the schematic beside the board.
Specify the permitted insulated jumpers, sites and net changes in a JSON file.
See "Route one copper side" in docs/USER_GUIDE.md.

```bash
python3 tools/single_side.py board.kicad_pcb jumpers.json result --router build/hyperroute
```

The tool tries the route without jumpers first. It writes the board, schematic, parts list and report to a new directory.
Exit code 2 indicates open connections after a completed search. A session alone cannot add parts.

### Check a coordinate without routing

```bash
hyperroute --input board.dsn --query-point "GND@5700,5000,F.Cu"
hyperroute --input board.dsn --query-via-sites "GND@5700,5000,1000" --grid-um 50
```

Use the net and layer names from the DSN. Give X, Y and the radius in micrometres
in the DSN coordinate system. The command writes JSON to standard output.
Use one query per command. Omit `--output` and `--report`. You can set the grid,
the edge, hole and clearance rules, and the net or class width and clearance floors.

### Diagnose and resume a route

```bash
hyperroute --input board.dsn --output board.ses --report route.json --explain-unrouted
hyperroute --input board.dsn --output best.ses --checkpoint --live --progress --cancel-file stop.flag
hyperroute --input board.dsn --initial-session best.ses --output resumed.ses --report resumed.json
```

1. Compare `connections_routed` with `connections` in `route.json`. Look up a missing
   pad in `unrouted_details` to find the failing stage and blocking nets.
2. For a long run, start with no `stop.flag`. Open the loopback URL printed on
   stderr to inspect layers and highlight a net. **Stop** or create the file to
   keep the best result so far. Remove the flag before another run that uses it.
3. Resume from a checkpoint made for the same design. The session **replaces**
   the DSN's net-owned wiring. Copper absent from a partial session can disappear.
   Keep a copy of the original.

Add `--diagnose-opens` to test repairs on copies of the final board.
Compare each entry in `diagnose_opens` with the same net in `unrouted_details`.
A probe with outcome `path` found a path after copper removal.
Only a `verified` witness restores all displaced nets and closes exactly one gap.
Its depth is an upper bound on the number of nets to move.
The search tries at most two lifts, 32 searches and 20,000 expansions per open.
An `inconclusive` result gives no proof that the connection cannot be made.
The router never writes these trial paths to the session.

To see a possible path for an open connection on `DATA`, add
`--preview-conflicts DATA --report route.json` to a routing command. The
`conflict_preview` object gives the two pins, path vertices, conflict count and
markers in board micrometres (Y up). Each marker names the object, ID, layer,
net and rule. If no draft is available, the object gives the reason.
The draft always has `apply_allowed: false`, even with zero conflicts.
The KiCad IPC plugin shows the path and a numbered list of conflicts when
you set `HYPERROUTE_ARGS="--preview-conflicts DATA"`. Close the preview
and clear the option to resume normal routing.

For incremental edits, select nets with `--only-nets DPA_P,DPA_N` or components
with `--only-parts J1 --drop-dangling`. Use `--reroute-nets DPA_P` to rip up that
net first. Use `--protect-nets "DPA*"` to keep the DPA nets unchanged. The
protection pattern must match at least one net.

For direct incremental DSN to SES routing, use `--preroute hand.json` to add checked
copper or `--reroute-box DPA_P@1000,2000,9000,8000` to limit removal on one net.
The box does not limit the new route. Use neither option with whole-net removal,
pruning, normalization, session replacement, plan execution or native board output.

### Explain a rule and review a waiver

Use a read-only query to show the effective limit in micrometres. Put
`--explain-rule` first. Supply a board, `clearance` or `track_width`, a copper
layer and an object. Clearance accepts a second object. Use `net:NAME`,
`pad:UUID`, `track:UUID`, `via:UUID` or `region:UUID`. A net query has no
position. A track query uses its centre line. A region query samples the first
point of its outline. Use a track or pad to check a particular place in a region.

```bash
hyperroute --explain-rule board.kicad_pcb clearance F.Cu net:CLK net:GND
hyperroute --explain-rule board.kicad_pcb track_width F.Cu net:CLK
```

The JSON lists each base limit, local override and compiled candidate for
the requested constraint. Custom rules run in decreasing priority. At equal
priority, the last declaration wins. The trace checks lower priority rules
after the decision. Use the source file and line to distinguish rules with
the same name. Line zero means no source line is available. The effective
value includes the board minimum. A conflict stays visible.

To reuse limits, put an optional file named `board.kr_cset.json` beside the
board. All values are positive micrometres. The example applies two inherited
limits to CLK on the front layer.

```json
{
  "schema_version": 1,
  "sets": {
    "base": {"clearance_um": 180},
    "clock": {"extends": ["base"], "track_width_um": 220}
  },
  "apply": [{"set": "clock", "layer": "F.Cu", "condition": "A.NetName == 'CLK'"}]
}
```

Omit the layer or condition for an unrestricted binding. Bindings follow
the custom rules at priority zero, in list order. The reader rejects missing
parents, cycles, different values for one inherited limit and repeated
bindings of the same limit to the same scope before routing.

To record a review, put `{"schema_version":1,"waivers":[]}` in
`board.kr_waivers.json` and run the board audit. Copy one entry from
`rule_waivers.candidates` in the audit JSON into `waivers`. Set `reviewer`
and `rationale` to non-empty plain text. Keep the anchor, code, sorted object
IDs and digests unchanged. Use the stem of the board under review, including
`.routed` for a routed copy. The audit never writes either companion file.

The next audit and the review record separate `active_waived` from
`stale_waiver`. A net anchor covers that net's copper and pads. A pad or
component anchor covers the named object. Missing or ambiguous identities,
a change to the finding or copper, a changed project, rule revision, net
class or fabrication profile require a new review. Neither list changes
the findings, DRC results, verdict or exit code.

### Apply design rules and power constraints

By default, the router protects inner copper layers of type `power` from
automatic tracks and arcs. It reports each outer power layer in `notes`
and leaves it available for routing. To protect these layers too, use
`--protect-outer-power-layers` or set `"protect_outer_power_layers": true`
at the top level of the routing plan.

On a protected layer, only nets with permission can use tracks and arcs.
An input plane or an explicit `--plane NET:LAYER` assignment permits its own net.
To permit a different net, add `"power_layer_allowlist": ["DATA:In2.Cu"]` to the
top level of a pipeline plan. Use exact names, including the layer name in the DSN.
Check the `notes` array in the route report for layers the router skipped.
A grant cannot override a layer restriction or a clearance rule.

```bash
hyperroute --input board.dsn --output rules.ses --net-layers "DPA*:F.Cu,B.Cu" --net-width-um DPA_P=200 --keep-away "net:DPA_P:net:DPB_P:0.25" --report rules.json
hyperroute --input board.dsn --pcb-in board.kicad_pcb --output power.ses --pcb-out power.kicad_pcb --auto-planes --report power.json
```

The first command restricts `DPA*` to the outer layers, sets a 200 µm minimum
width on `DPA_P` and keeps it 0.25 mm from `DPB_P`. Use class floors for groups,
`--no-neckdown-classes` for tracks that must stay wide and `--edge-pad-windows`
for access to edge pads. See [what a DSN omits](#things-kicad-leaves-out-of-the-dsn).

For the second command, export the DSN from the same board revision. Open
`power.kicad_pcb` to see the new zones. A session alone cannot carry them.
For a known stackup, assign a rail with `--plane GND:In1.Cu`. For a 3 A supply
on `+5V`, pass `--net-current +5V:3.0A` and inspect `current_sizing`.
Check copper weights, thermal reliefs, stitching and connectivity after refill.
`--pour-layer-cost` discourages tracks on heavily poured inner layers and runs
post-export narrow-gap recovery for sub-grid signal corridors. Trials with pours
used more vias, closed `/X_IRQ` on `video` with zero signal opens, and added zero
KiCad DRC errors. Check open power connections after refill.

To set preferred directions, use physical copper names.
For example, use `--layer-dir F.Cu=H --layer-dir B.Cu=V`.
The router can cross the preferred axis to reach a pad or avoid an obstacle.
Use `ANY` to remove the direction penalty on one layer.

To keep these settings with the project, save a file such as `board.router.json`.

```json
{
  "via_weight": 1.25,
  "off_axis_penalty": 2,
  "avoidance": {"B.Cu": 3},
  "directions": {"F.Cu": "45", "B.Cu": "135"}
}
```

```bash
hyperroute --router-profile board.router.json --layer-dir F.Cu=H --save-plan board.plan.json
hyperroute --input board.dsn --output board.ses --plan board.plan.json
```

The first command saves the effective profile in the plan.
Use one profile source per run. See docs/USER_GUIDE.md for the limits.

For `--dc-cases`, put these optional fields in the root JSON object.

- Set `audit_pth` to true to include plated component holes in `via_currents`.
  The solver uses the largest current between adjacent layers. It charges the
  full current to the wall if a lead shares the load. The result depends on the
  terminal model. A fixed voltage on both faces can give zero barrel current.
- Set `strict_via_current` to true to include these holes and check each barrel.
  The check includes the return when the case uses the return voltage drop.
  If a current exceeds its limit or has no assessment, `strict_via_current_passed`
  and the applicable `vmin_signoff.passed` are false. The program writes all cases
  before it exits with code 4. Without this option, the exit codes stay the same.
- Set `copper_filled_vias` to an array of unique via IDs. Use the UUID or
  `via_N` for index N from zero if the via has no UUID. The model uses a solid
  copper disk of the drill diameter for conduction and current capacity.
  Do not list capped vias or resin fills as copper fills.

To check a power run against the same design, compare the two copies and inspect
the refill report for isolated pads and starved thermal reliefs. For example, after
the sample run and the power command above, use the following commands.

```bash
python3 tools/compare_routes.py out/cap_chain.routed.kicad_pcb power.kicad_pcb --vias --md routes.md
python3 tools/verify_power_refill.py power.kicad_pcb --report refill.json
```

The comparison also shows route quality by board and net class. The route
`--report` gives these measures in `quality`. Bus and pair estimates use net
names. See docs/BENCHMARKS.md for the definitions.

The sample has no plane nets. Expect an empty `nets` list in `refill.json`.
Use a board with power pours to check the effect of a plane policy.

### Plan stages and try alternative routes

```bash
hyperroute --save-plan plan.json
hyperroute --input board.dsn --output staged.ses --plan plan.json --plan-report stages.json
hyperroute --input bga.dsn --output lanes.ses --escape-lanes --bus-corridors --report lanes.json
hyperroute --input board.dsn --output repair.ses --conflict-repair --report repair.json
hyperroute --input board.dsn --output profile.ses --threads 4 --profile-searches 5 --profile-budget --report profile.json
```

Use `--autoroute` for the built-in sequence or edit the saved plan. For example,
set `clearance_scale` to `1.5` in a route stage's `params` to try more space.
Pair routing and length matching are off by default. For native pair routing, skew
tuning, length matching or teardrops, add `--pcb-in board.kicad_pcb --pcb-out routed.kicad_pcb`.
Use the same board without tracks or vias for both inputs. See the saved plan
instructions in docs/USER_GUIDE.md for stage order and limits.
Review skipped stages, rollbacks and the final verdict in `stages.json`.
For a chain, star or tee, add `pin_constraints` to the pipeline or plugin plan.
Supply `--pcb-in` for physical stackup delays. Check `pin_delay_layers` and `pin_delay_warnings` for the models and any FR4 fallback.
Check `pin_audits` in the plan report for stub lengths, estimated delays and violations.
See the pin order example in docs/USER_GUIDE.md.
An internal clean verdict can still show `original_kicad_drc` as `unchecked`.

| Goal | What to try and what to check |
|---|---|
| Escape dense parts | The fine-pitch planner is on by default. Try `--qfn-escape` for QFN pads. For BGAs, inspect `escape_lanes.regions` to see which guides can move. Confirm blind, buried and microvia spans with the fabricator before using `--via-span`. |
| Steer a bus | Use `--bus-corridors` for automatic grouping. On dense two-layer buses, use `--bus-lane-orders` to try five deterministic lane orders within the expansion limit. For drawn guides, supply the matching native board, `--guide-layer User.Drawings` and `--guide-mode soft`. Hard mode can exclude otherwise legal paths. |
| Recover connections | Compare joint repair with a default route. Inspect `conflict_repair` and the open nets. Try `--prune-unroutable` separately to isolate changes (pass rollback is on by default; use `--no-pass-rollback` to compare without it). |
| Investigate cost | Read the largest searches and expansion budget in `profile.json`. Use `--threads` and `--max-scratch-mb` for resource limits. Compare `--global-route`, `--parallel-astar` or `--portfolio 2` one at a time. Avoid time limits when checking reproducibility. |

**Experimental results.** In earlier 29-board tests, defaults connected 6,745
of 7,523. [Joint repair](https://github.com/lfarrand/hyperroute/pull/271) connected 6,747
and [escape lanes](https://github.com/lfarrand/hyperroute/pull/278) connected 6,720. None
added DRC errors. Region decomposition and the parallel endgame still lose
connections on synthetic boards. These modes remain optional. The PC was in
use, so these are quality checks only.

## Placement and signal checks

### Compare two placed boards (item 855)

```bash
hyperroute --roles-from a.kicad_pcb --pcb-in b.kicad_pcb --place-weights inferred --threads 4
```

Use two legal placements of one board. Keep the same component references,
pad identities, nets, faces, courtyards, keepouts and locked poses. Use quarter
turns. The command uses the project and rules of A for both copies. If B has
companion files, use the same contents. KiCad 10.0.9 checks both copies. Exit
code 3 indicates new DRC errors or warnings. Open connections have a separate
check during routing. The command does not write either input.

Use the same weight mode to compare different placers. The JSON gives B minus A.
`fixed_role_delta_nm` keeps the supply pin of each reference bypass capacitor.
`free_role_delta_nm` selects the nearest eligible pin again. Both sums use the
same number of pairs (`denominator`). Zero means there are no such pairs.
Divide `primal`, `dual` and `hpwl_delta` by `weight_scale` for weighted nanometres.
The fixed bound keeps the current rotations. The any bound permits quarter
turns. Each `gap` is the exact fraction `(primal - dual) / dual`, or `null` for
a zero bound. These bounds apply only to half-perimeter wire length.

### Compare placement trials (item 552)

Run `python tools/placement_eval.py trials --pcb board.kicad_pcb --candidates moves.json --router PATH --workers 4`.
The command prints a report. It does not change the board. Use a project without a custom rule file.
In the JSON file, set `alternatives` to an object such as
`{"a":[{"ref":"R1","x_mm":14}],"b":[{"ref":"C1","angle_deg":90}]}`.
Use absolute board coordinates. Each candidate starts from the input. Only unlocked parts with
two pads can move. The tool adds the candidate `input`. To check pin distances, add a
`pin_rules` list. Each entry gives `net`, `ref`, `part_pin`, `target`, `pin`, `soft_mm` and an optional `hard_mm`.

The defaults are `passes` 2, `budget` 250000 per trial, `normal_um` 100 and `coarse_um` 250.
The tool distributes candidates across workers. Each route uses one thread. The placement rank uses
half-perimeter wire length and then congestion. Each trial rank uses failed connections, contested
cells per net, then total distance above the soft limits. The candidate ID resolves ties.
The tool discards trial copper. It routes all candidates at normal pitch and checks the copper,
pin distances and connected groups. KiCad fills the zones again. Boards with zones must have no open connections.

For each rank, the tool counts all trial work plus the full routes of the first two candidates and
the input. It counts each full route once. The report also gives the cost of the complete experiment.
A trial that reaches its budget cannot authorize a change. Keep the input unless a candidate improves
the copper score, matches the best verified quality and saves expansions against all full routes.

### Start a layout or reuse a revision

```bash
hyperroute --pcb-in board.kicad_pcb --place missing --pcb-out placed.kicad_pcb --place-report placement.json
hyperroute --pcb-in new.kicad_pcb --reuse-layout old.kicad_pcb --reuse-variant keep --pcb-out reused.kicad_pcb --place-report delta.json
```

`missing` places unlocked off-board parts. Use `all` to reconsider all unlocked
parts and `--floorplan` for constraints. Check legality and the simulated
temperatures in the placement report. Verify thermal limits with a full solve.

To try GPU placement, configure with `-DKR_METAL_PLACER=ON` on macOS or
`-DKR_GPU_PLACER=ON` for Vulkan. Select only one backend. Add `--placer-gpu`
to the first command above. The CPU checks the hard rules and courtyards of
each start. It routes each legal placement once and keeps the best verified
route by connections, vias and length. Check `gpu_placement` in the report
for the device, driver, variant, start counts and score. If the device is
unavailable, the CPU runs the grid search and reports the reason. A different
device or driver can give a different placement. Without this option, the
usual CPU placer runs.

For a movable connector, the placer selects the nearest edge from the block
region and turns an asymmetric mating face out. Use the optional `connectors`
array in the floorplan to set the edge and angle or disable the rule.
Check `rounds[].connectors` in the report. See `docs/USER_GUIDE.md` for an example.
Use `--floorplan-out fp.json` to write the inferred blocks and rules as an editable JSON floorplan.
Use `--pcb-in board.kicad_pcb --check-heights heights.json` to check the height of each part.
Use `--place-heights heights.json` with `--place missing` or `--place all` to keep parts above
the limit and parts of unknown height out of the specified areas. Without this option,
the placer does not apply height limits. This example gives two limits for the same area.

```json
{
  "areas": [
    {"side": "Front", "box_mm": [10, 20, 40, 50], "max_mm": 5.08},
    {"side": "Back", "box_mm": [10, 20, 40, 50], "max_mm": 2}
  ],
  "parts_mm": {"ABC-123": 3.2},
  "model_top_mm": {"parts/socket.step": 4.1}
}
```

All keys are optional. Use `{}` for a list of heights. Give the minimum X and Y, then
the maximum X and Y in KiCad board coordinates. A limit applies if the rotated fabrication
box touches or overlaps the area. If the part has no fabrication box, the check uses its
courtyard. A height equal to the limit is permitted.

The first usable value supplies the height in mm. The check reads the footprint field
`Height` or `Height_mm` (a positive number with optional `mm`), then `parts_mm` by
manufacturer part number, then the upper Z of the model box. For `model_top_mm`, use the
exact model name from the board and the local upper Z before scale and offset.
For automatic STEP input, configure with `-DKR_STEP_HEIGHTS=ON` and Open CASCADE 7.6
and set `KICAD10_3DMODEL_DIR` to the installed library. The reader uses the matching
`.step` file for a library `.wrl` name. It applies the Z scale and offset and uses the
highest visible model. A missing visible model or a tilt about X or Y gives `unknown`.
Use mechanical CAD to check 3D collisions.

The report gives the reference, UUID, side, height, source and each applicable area
(index from zero). A missing height has source `unknown` and value `null`.
`above` counts part and area pairs. Exit code 3 indicates an excess height. Code 2
indicates an unknown height in an area if no part exceeds a limit.

Use `--check-floorplan rules.json` to measure each floorplan rule on a placed board.
Use `intent.rows` to check the signed offset and pitch error of each part in a row.
The check includes locked parts. The guides in `--floorplan-svg` show the slots and named vacancies.
These guides have no effect on placement or routing.

Reuse takes an unrouted target and a reference. `keep` preserves legal reference
poses, `pull` moves parts toward them and `ignore` gives a reference-free control.
Check `delta.json` for unmatched or unplaced parts. Route the result separately.

### Inspect pairs, match lengths and swap pins

For a board with a `DP_P` / `DP_N` pair and interchangeable, unrouted pads
3 and 4 on U1, run each example independently.

```bash
hyperroute --input bank.kicad_pcb --inspect-diff-pair DP --report pair.json
hyperroute --input bank.kicad_pcb --tune-diff-pair DP --output tuned.kicad_pcb --report skew.json
hyperroute --match-lengths bank.kicad_pcb --length-group "data:DP_P,DP_N;tol=0.1mm" --output matched.kicad_pcb --length-report lengths.json
hyperroute --input bank.kicad_pcb --pin-swap U1:3,4 --output swapped.kicad_pcb --report pins.json
```

Inspect leg lengths, local mismatch, impedance estimates and reference gaps before
tuning. For bus delays, use `--time-matching` with a tolerance in ps. Check the
report for unmatched groups. Preview tuning or swaps by omitting `--output`.
Reconcile accepted pin changes with the schematic before updating the PCB.

A contract file can permit swaps of single pins, complete channels and differential
pairs. Check a list of moves against it before you use the moves. See
`docs/USER_GUIDE.md` for the file format.

```bash
hyperroute --input bank.kicad_pcb --swap-contract contract.json --swap-permutation moves.json --report record.json
hyperroute --input bank.kicad_pcb --swap-contract contract.json --swap-channels --output swapped.kicad_pcb --report record.json
```

For native KiCad input, custom routing rules also apply in the placement loop and in
`--cross-format-report`. Keep the board, project and rule file together. A project file
that cannot be read stops the job. Check the warnings for rules that are only partly
applied, including clearance around copper without a net. See docs/USER_GUIDE.md.

### Check the board before routing

Run `hyperroute --preflight --input board.kicad_pcb --report check.json`.
Omit `--report` to print the JSON. The command reads the board and any
`.kicad_pro` and `.kicad_dru` files with the same base name. It does not start
the router or write a board or session. Exit code `0` means that the checks
found no faults. Exit code `1` means that the command failed or found faults.
Use each entry in `faults` to find the object and the reason.

| Code | Condition |
|---|---|
| `preflight.courtyard` | A footprint has no courtyard on its side of the board. |
| `preflight.annular` | A plated hole has no positive drill size or ring, or a via fails the minimum ring width. |
| `preflight.pad-count` | A footprint has no pads. |
| `preflight.unconnected-pin` | A numbered copper pad has no net. |
| `preflight.outline` | The board has open edges or no positive area inside the outline. |
| `preflight.parity` | A net number occurs twice or a pad disagrees with the numeric net table. |
| `preflight.stack` | The copper layer count, order or specified thickness is invalid. |
| `preflight.utilisation` | The sum of the courtyard areas on one side exceeds the board area less cutouts. |
| `preflight.rules` | The reader found an invalid or unsupported rule. |
| `preflight.unmatched-netclass-pattern` | A project pattern or assignment matches no board net. |
| `preflight.unmatched-dru-selector` | A custom rule selector matches no board net. |

The `rule_coverage` section in the preflight and audit JSON gives the net counts.
It also lists unused classes and patterns for which earlier patterns match all the same nets.
These two warnings do not cause preflight failure. The HTML report shows each diagnostic.
Check the full net names before you change a rule. For example, `USB_D_P` can refer to
`/USB_D_P` or `/port/USB_D_P`. HyperRoute does not change the project.

Review intentional exceptions such as a logo with no pads or a spare pin.
This check uses the board net table. It cannot compare the board with a
schematic or replace the KiCad design rule check.

For a run-time error, read `ok`, `code`, `object` and `message` in the report.
Before routing a DSN, the CLI checks the input facts. It reports the first
refusal with the affected object. It uses the same codes for the stack, outline
and rules as the native check. The codes `input.geometry`, `input.nets`,
`input.spans` and `input.locks` identify other unresolved DSN facts.

The first fault supplies the top-level code. Use `input_revision` to compare
the primary input bytes (FNV-1a, 64 bits). A null value means that the
revision was unavailable. The codes `input.read`, `input.invalid`,
`operation.failed` and `output.write` identify the failed step.
`completed_outputs` lists files written before the error. A session in this
list does not mean that all steps succeeded. If the report path is unsafe or
the write fails, read the error on standard error.

### Check power, net limits and copper

```bash
hyperroute --input bank.kicad_pcb --infer-currents --report estimates.json
hyperroute --input bank.kicad_pcb --part-data parts.json --report lookup.json
hyperroute --pcb-in unit.kicad_pcb --position-csv unit.pos --position-profile mm,all,board,normal,all,include,include --audit-json positions.json
hyperroute --pcb-in unit.kicad_pcb --assembly-variant A --tool-access tools.json --audit-json order.json --report-html order.html
hyperroute --pcb-in unit.kicad_pcb --assembly-variant A --assembly-bom parts.csv --bom-revision C --bom-variant A --audit-json parts.json --report-html parts.html
hyperroute --pcb-in bank.kicad_pcb --net-bounds limits.json --audit-json audit.json --report-html audit.html
hyperroute --pcb-in routed.kicad_pcb --repair-hygiene --add-teardrops --pcb-out cleaned.kicad_pcb --audit-json cleaned.json
```

Set `PowerDissipation` on a footprint to specify operating loss. Use a non-negative
decimal value with `W`, `mW`, `µW` or `uW`. The alias `FYTA_POWER` also accepts plain
watts. For example, `500 mW` selects 0.5 W and `0 W` overrides a positive estimate.
Use `--infer-currents` to inspect `operating_power`. The placement loop uses a caller
override first, then the footprint, then the larger positive rating or inferred maximum.
It excludes DNP device heat and keeps the copper.

Treat inferred currents as estimates. `--part-data` reads a local cache produced by
`tools/part_data_fetch.py`. The tool reads the cache offline by default. Add `--datasheet-dir DIR`
to read local PDFs with the optional pypdf package. See docs/USER_GUIDE.md.
With `--layout-cache FILE`, the tool also writes the example layouts of the IC datasheets
for `--layout-templates`. Use `--service mcp --fetch-datasheets DIR` with `--layout-cache FILE` to look up
PDFs by part number online. Approve each request separately. Omit `--offline` and `--datasheet-dir` for this option.
Review missing matches. For the third command, save this example as `limits.json`
and replace the numbers with the limits for your design.

```json
{"schema_version":1,"nets":{"DP_N":{"max_length_mm":25,"min_width_mm":0.15}}}
```

Read **Net bounds** in `audit.html` or each entry of `net_bounds` in `audit.json`.
A 20 mm track 0.2 mm wide meets both limits. The board can still be incomplete.
Net checks have their own results and leave the overall verdict and exit code
unchanged. Use `--audit-board` alone with `--pcb-in` for a read-only review.
Use `--audit-json` or `--report-html` to see foreign copper in each power pour. Supply
`--net-current` or `--currents-file` to compare minimum copper sections. See docs/USER_GUIDE.md.
Inspect the last command's proposed stub removal and teardrops on the new board.

### Export a local 3D EM cutout

```sh
hyperroute --pcb-in board.kicad_pcb --em-cutout request.json --report cutout.json --report-html cutout.html
```

Use the KiCad board coordinates (Y increases down). Give each dimension in integer nanometers.
This example selects all pads on J1 and adds a 0.5 mm margin on each side.

```json
{
  "pads": [{"ref": "J1"}],
  "margin_nm": 500000,
  "boundary_padding_nm": 2000000,
  "plating_nm": 21000,
  "ports": [{
    "name": "input",
    "signal": {"pad": {"ref": "J1", "number": "1"}, "layer": "F.Cu", "net": "SIG"},
    "return": {"pad": {"ref": "J1", "number": "2"}, "layer": "F.Cu", "net": "GND"}
  }]
}
```

For a pad group or loop, give a `number` for each pad in `pads`. For a rectangle, replace
`pads` with `"box_nm": [0, 0, 6000000, 3000000]` (minimum X and Y, then maximum X and Y).
The margin and the air padding on all six faces default to zero. Supply the barrel wall
thickness in `plating_nm` for boards with vias or plated holes. Fill the zones in KiCad first.
The board must specify copper thickness and dielectric height, Dk and Df (`em.stackup_missing`).
Each port needs a named return on a different net (`em.port_return_missing`).

Open the HTML file offline, or select **EM Cutout** in the local viewer and open the JSON file.
Use **3D stack** to see the layer heights. Select one layer to isolate its copper.
The version 1 `kr.em3d.cutout` package includes the board hash and the hash of its normalized
`request` object. You can reuse that object as the next request. Each index in `included` or
`excluded` refers to a complete shape in `geometry`. A shape that crosses `clip_nm` occurs in
both lists. The viewer clips each part at the box. Export does not start a solver or a route.

### Exchange an EM component offline

Use the C++ API in `include/kr/em3d_blackbox_comp.hpp` to write or read a
`.hremcomp` file. Supply the outer box, terminal planes, passive network
and tangential surface currents. Keep the restricted names and polygons
in a local disclosure manifest. The FDTD, Palace and SBR mounts report
that the model omits outer-boundary re-scattering and radiative feedback
to the ports. See the [format and host limits](docs/ARCHITECTURE.md#open-em-component-exchange-item-939).

## Build a panel

Use `python3 tools/panel_build.py --help` for a row of rectangular KiCad 10 boards.
The tool adds rails, fiducials, tool holes and either perforated tabs or straight score lines.
Supply the shop limits and a new output name. See "Build a panel" in `docs/USER_GUIDE.md`.

## Merge a KiCad design offline

Use KiCad CLI 10.0.9. To merge a single board, run the command below.

```sh
hyperroute merge-driver --base old.kicad_pcb --ours a.kicad_pcb --theirs b.kicad_pcb --out merged.kicad_pcb --report merge.json
```

Use all four companion paths for schematic parity and reference allocation.
The driver returns 0 for a verified result, 1 for a conflict and 2 for an incomplete check.
See "Merge KiCad revisions offline" in `docs/USER_GUIDE.md` for the local Git configuration and paired command.

## Review a hardware change offline

Use `ci-card` to compare two directories or two commits in a local Git repository.
Install KiCad CLI 10.0.9. For Git input, use Git with support for `--no-lazy-fetch`.
Put the project files and `ci-card.json` at the root of each input.
Select a new output directory outside both inputs and all Git work trees.

```sh
hyperroute ci-card --card-base ../old --card-head ../new --card-out /tmp/review-1
hyperroute ci-card --card-repo . --card-base HEAD~1 --card-head HEAD --card-out /tmp/review-2
```

In the GUI, select **Hardware Change Card** under **Audits & Sign-Off**.
Set the base, candidate and output. Set the repository only for Git input.
Read `card.md` and `findings.json`. Exit 0 (`clean`) means that the check
found no regression from the base. The base can have existing faults.
Exit 1 (`regressed`) means that a check found a regression. Exit 2
(`incomplete`) means that you must check the inputs, local tools or output path.
Do not approve an incomplete check. The command does not change either input,
write to Git or send a comment. Keep the output outside version control.

### Card input

This example uses `unit.kicad_pcb`, `unit.kicad_sch` and `unit.kicad_pro`.
Use one sheet. Include `unit.kicad_dru` on both sides if the project uses custom rules.

```json
{
  "schema_version": 1, "project": "unit", "variant": "", "allow_svg": false,
  "connectors": [["J1.2", "D1.2"]],
  "devices": [{"ref":"D1", "type":"diode", "forward_mv":600,
               "leads":[["1","A","U1.1",0], ["2","K","J1.2",100]]}],
  "firmware": [["U1.1", "D1.1", "input"]],
  "i2c": [{"pin":"U2.1", "strap":"R2", "ground":"J1.2",
           "low":80, "high":81, "expected":80}],
  "tariff": {
    "shop":"local", "issued":"2026-11-01T00:00:00Z", "as_of":"2026-11-02T00:00:00Z",
    "quantity":10, "finish":"ENIG", "area_um2":100, "limits":[50,1000,1000,50,16],
    "fees":[[1,"area",100,220]], "quote":[]
  }
}
```

- Identify each pin by reference and pad number. Give each connector pin and
  its required peer. For firmware, also give the required KiCad pad function.
  Give at least one connector, one firmware pin and one I2C target.
- For each discrete lead, give the pad number, package terminal, peer and
  off-state voltage in mV. Use A and K for a diode, B, C and E for `npn` or
  `pnp`, and G, D and S for `nmos` or `pmos`. Set the board pad function to
  the circuit terminal. Use an empty device list if there are no discrete checks.
- An empty variant selects the base assembly. Connect strap pads 1 and 2
  between the address pin and ground. The fitted strap selects the low address.
  The open strap selects the high address. Give all addresses in decimal.
- Give the maximum slot classes, finish area in square micrometres, drill hits,
  drill tools and copper layers in this order. Each fee gives the zero-based
  measure index, line ID, exclusive threshold and cents. Give the quoted
  `[line ID, cents]` pairs for all applicable fees. For example, for area 101
  the example quote must be `[["area",220]]`.
- Set `allow_svg` to true on both sides only if you can disclose a local view
  of the change. Only a change to supported geometry can produce `change.svg`.
  See [the operating limits](docs/ARCHITECTURE.md#hardware-change-card) before use.

## Compare KiCad boards with Git

Run `hyperroute --board-facts board.kicad_pcb` to print a summary. Use this
command alone. It reads the file and writes the result to standard output.

Git can use this summary for each revision. Put `hyperroute` on your PATH.
Add this line to the repository's `.gitattributes` file.

```gitattributes
*.kicad_pcb diff=hyperroute
```

Run this command once in each clone.

```sh
git config --local diff.hyperroute.textconv "hyperroute --board-facts --"
```

The `--` lets Git pass a file name that starts with a hyphen.
Use `git diff -- board.kicad_pcb` to see the changes. Git supplies the file
name. The first two lines identify the board outline (board graphics on
`Edge.Cuts`) and the copper layers. Then each footprint, net and zone has
one line. Footprint lines give the position in millimetres, the angle, the
lock state, and the sorted pad numbers with their net names (`pads=...`).
Each net has a count and a digest of its segments, arcs and vias. A via move
changes only that net's line. Zone lines include keepouts in footprints and
exclude cached fills.

This summary omits these board items:

- cached zone fills (`filled_polygon` and `fill_segments`)
- pad geometry, pad positions, drills and pad layers
- board graphics outside `Edge.Cuts`, such as copper lines and silkscreen
- graphics and `Edge.Cuts` cutouts inside footprints
- board setup, stackup dielectric thickness and solder mask clearances
- UUIDs, timestamps and external project files (`.kicad_pro`, `.kicad_dru`)

Use `git diff --no-textconv -- board.kicad_pcb` for a full diff or a patch.
Use `tools/visual_report.py --before OLD.kicad_pcb --pcb NEW.kicad_pcb` to
compare saved zone fills, arcs, zone outlines, pad nets and other board data.

## Manual assembly

Make one local checklist for each variant. Give each physical board a different copy ID.

```sh
hyperroute --pcb-in unit.kicad_pcb --assembly-variant A --audit-json parts.json
python3 tools/assembly_checklist.py --pcb unit.kicad_pcb --audit-json parts.json --design unit --copy 01 --copy 02 --out assembly.html
```

For the base assembly, replace `--assembly-variant A` with `--assembly-list`.
Open `assembly.html` offline and select the board copy.
Use **Save JSON** for a local backup. See "Manual assembly" in docs/USER_GUIDE.md.

## Choosing a portfolio session

```sh
hyperroute --input board.dsn --output board.ses --portfolio 4 --portfolio-pareto --report routes.json
```

The usual winner stays in `board.ses`. In `routes.json`, `portfolio_pareto` contains
`pareto_size` and `frontier`. Each row gives `attempt_index`, `open_connections`,
`via_count` and `total_length_nm`. A row survives if no other verified attempt is
at least as good on all three measures and better on one. Rows sort by opens,
then vias, then length. Equal triples keep the lowest attempt index. The automatic
ranking rounds length to micrometres, so the winner can fall outside this set.

Each listed attempt finished, passed the clearance verifier, and passed a copper
connectivity check on completed pad-to-pad nets. A partial route can still have
opens. To select a row without rerouting, write its `ses` string as UTF-8 bytes
without adding a newline. Check its `ses_sha256` before import. Use a different
output file to keep both sessions. The report contains board data and can be large.

## Generate a board from a description

Use a build from this checkout with Python 3 and KiCad 10's `kicad-cli` on
`PATH`. If you move the executable away from the checkout, copy the `tools`
directory beside it. Start with an empty output directory.

```sh
hyperroute --prompt "40x30 mm board with a 5 V status LED" --prompt-out indicator
hyperroute --prompt "make board 5 mm narrower" --prompt-edit indicator
```

Open the generated `.kicad_pro` in KiCad. The directory also contains the
schematic, routed board, `preview.svg`, `bom.json`, `netlist.json` and
`pipeline_report.json`. The report lists assumptions, part checks, routing
counts, KiCad DRC findings and SHA-256 hashes. Check the assumptions and part
ratings before ordering a board. A verified result covers the recorded checks
and does not certify the electrical design.

The prompt compiler, schematic catalog and board builder extend the available
designs. With those modules absent the standalone example supports one red
LED, a series resistor and a two-pin 5 V input on a rectangular two-layer
board. It checks the current analytically. The standalone editor changes
the board width. Unsupported requests stop with a diagnostic.

An edit saves the previous files under `history/rev-001`, then `rev-002`
and so on. To undo, copy the chosen revision to a fresh directory and open
its project. Supply both directory options to keep the original in place and
write the edit elsewhere. A failed in-place edit records `last_attempt.json`
and leaves the previous design intact.

The Python entry point accepts `python3 tools/prompt_to_pcb.py --prompt "5 V LED" --out-dir indicator --router build/hyperroute --json`.
Use `--edit-from DIR` to refine a project. Skipping KiCad with `--no-drc`
also skips zone refill and gives at best `needs_review`. Exit codes are 0 for
`verified` or `needs_review`, 1 for `incomplete` and 2 for a safety refusal.

## Inspect a routing attempt

Use one untimed DSN route. Use a separate file for the recording.

```sh
hyperroute --input board.dsn --output board.ses --live-record run.log --live --live-hold
hyperroute --live-replay run.log > run.jsonl
```

Open the local viewer URL. Select **Inspect** in **Rejected paths**.
Set the number of consecutive failures for a freeze. A budget stop clears the count.
The router continues while the inspector holds the rejected path.
Select **Step** for the next event. Enter an event number for **Seek**.
Select **Catch up** to follow the newest event. Select **expansions** or **history** for the heat overlay.

The recorder uses one zstd frame per line when CMake finds zstd 1.4 or later.
Otherwise it writes plain JSONL. Set `KR_LIVE_ZSTD=OFF` to force plain JSONL.
A reader without zstd needs plain JSONL. Check the replay exit code before you use the output.
A missing frame or end marker makes the replay incomplete.
For offline inspection, open the same board with `--live-board`.
Select **Open replay JSONL**. Use the CLI for logs above 4096 events or 16 MiB.

## Options and jobs in a terminal

Run `hyperroute tui`. Press Enter after each command.
Use `/--threads` to find an option. Use `j` or `k` to move the selection.
Use `tab` to change the scope. Enter `=4` to set a value.
File settings override project settings. Project settings override global settings.
Use `reset` to remove the selected override. Use `json` to show the three scopes.
Use `args` to print the effective command. Use `q` to exit. The settings last for this session.

To follow several jobs, add `--progress` to each route.
Redirect each job's standard error to a separate file.
Supply the process ID and file for each job, for example `hyperroute tui 312=a.log 409=b.log`.
The terminal reads the last complete progress line in each file.

## Command-line reference

| Option | Default | Meaning |
|---|---|---|
| `--prompt TEXT` | | Generate, place, route and verify a KiCad 10 project from a description. Use only with the two prompt directory options. |
| `--prompt-out DIR` | `prompt-project` or the edit directory | Write project files and verification evidence here. |
| `--prompt-edit DIR` | | Apply the description to a previous project and keep its prior files under `history/`. |
| `--input FILE` | | The Specctra DSN to route, or a native board for pair inspection, tuning, pin swaps, current estimates or part lookup. |
| `--srj-in FILE` | | Read a Simple Route JSON problem. Use this option with `--srj-out` and optional `--threads`. |
| `--srj-out FILE` | | Write a complete route to a separate `.json` or `.srj` file. Keep the input frame and connection IDs. |
| `--output FILE` | | For DSN routing, the required `.ses` output. For tuning, pin swaps or length matching, an optional new `.kicad_pcb` file. |
| `--grid-um N` | auto | Routing grid pitch. Auto picks about a quarter of track+clearance, aligned to inch/mm placement grids. |
| `--edge-clearance-um N` | 500 | Copper to board edge (KiCad keeps this in the project, not the DSN). |
| `--min-clearance-um N` | 0 | Board-wide minimum clearance floor. |
| `--clamp-net-class-min` | off | Increase low net class values to the project minimums for clearance, track width, via diameter and via drill. The report lists each change. |
| `--hole-clearance-um N` | 250 | Via drill to other-net copper. |
| `--hole-to-hole-um N` | 250 | Drill to drill. |
| `--hole-to-hole-other-net-um N` | 0 | Drill to drill of different nets, if larger than `--hole-to-hole-um`. |
| `--clearance-margin-um N` | 10 | Safety margin added to the clearance rules against pads, keepouts, pours, existing copper, the board edge and holes. With `--pcb-in`, a uniquely matched KiCad rule area needs this margin from the track or via copper edge. A standalone DSN keepout also needs the net clearance. KiCad's DSN export approximates arcs (rounded-rectangle pad corners, for example) with chords that sit inside the true outline, by up to its 5 µm tolerance. |
| `--routed-margin-um N` | 1 | Margin between routed tracks and vias of different nets, used there instead of `--clearance-margin-um` (and capped at it). Their shapes reach KiCad exactly, so only coordinate rounding needs absorbing. On interf_u, Freerouting's DRC-clean route has 142 gaps between 254 and 264 µm: with the full margin between tracks, those channels were closed to us. |
| `--neckdown-um N` | 1000 | A wide net that can only reach a pad at the narrowest class width is routed at that width within N µm of the pad (0 = off). |
| `--skip-net NAME` | | Skip this net. Repeat for each net. Its pads still block other nets. For a pour, supply `--pcb-in` and KiCad 10.0.9. Only copper and a verified fill count. A missing connection gives exit code 2. |
| `--class-width-um CLASS=N`, `--class-clearance-um CLASS=N` | | Every net of that net class is at least N wide / keeps at least N clearance (repeatable). For rules the DSN can't carry, such as a KiCad custom high-voltage clearance. `*` and `?` are wildcards, case is ignored and a composite class `A,B` matches either part, as in KiCad's own rule conditions, and `Default` also matches `kicad_default`, the name KiCad's DSN export gives that class. A width floor also stops neck-down below it. The plugin and `tools/kicad_roundtrip.py` derive these from the project's `.kicad_dru` for you. |
| `--net-width-um NET=N`, `--net-clearance-um NET=N` | | The same for single nets. |
| `--widen-kept NET=UM` | off | Widen kept and routed segments on `NET` up to `UM` micrometres without rerouting or moving endpoints (repeatable). Checks exact clearance against foreign copper, pads, holes, keepouts and board edges behind `ImprovementGate`, and lists remaining thin runs with their layer, coordinates and blocker in `--report`. |
| `--plane-fanout-um N` | 3000 | For a skipped net with a copper pour (a DSN `plane`), connect each pad with no copper on a pour layer to the pour with a short stub and a via within N µm, placed far enough inside the pour for the refill to reach it. 0 = off. |
| `--protect-outer-power-layers` | off | Apply the inner power layer rules to outer layers of type `power`. |
| `--auto-planes` | off | Auto-detect power and GND rails on 4+ layer boards (whole-board, inner multi-net split-plane, or local power pour zones) and safe island-verified `B.Cu` `GND` pours on 2-layer boards, with plane-layer track discipline, thermal-spoke reservation, post-route island flood-fill stitching, and off-layer via taps. |
| `--power-stage-pours` | off | Synthesize priority-nested switching power-stage polygon bridges (`SW` priority 4, `VIN` and `VOUT` priority 3, multilayer `GND` priority 0) and linked parallel output zones with a deterministic multi-via transfer cluster at the inductor terminal pad. Default routes do not change when this option is off. |
| `--plane SPEC` | | Explicit plane assignment `NET:LAYER` (repeatable or comma-separated, e.g. `GND:In1.Cu,+3V3:In2.Cu,+5V:In2.Cu`). Works standalone on 2+ layer boards or as overrides on top of `--auto-planes`. |
| `--plane-share UM` | 0 | Hierarchical 3-level leader/follower plane-via sharing radius in µm (0 = dedicated via per off-layer pad): leaders spaced `>= 2.4 R` drop dedicated vias, nearby followers within `R` may share a leader or existing stitching via when cheaper, and high-current or large thermal pads keep dedicated vias. |
| `--relax-thermal-gap` | off | For a starved outer pad, first try 80% and 65% of the thermal gap at full spoke width. Keep the clearance to other nets and holes. If necessary, use the usual smaller spokes or a solid connection. |
| `--current-plane LAYER` | off | Name a continuous copper plane next to a trace. Repeat for more planes. Supply `--pcb-in` and a current demand. The IPC-2152 estimate uses the nearest adjacent plane with known copper and dielectric thickness. It assumes still air and continuous copper. The stackup cannot verify plane coverage. Check the actual temperature before use. |
| `--plane-solid-nets NAMES` | | Comma-separated (or `@FILE`, repeatable) net names emitted with solid pad connections (`(connect_pads yes ...)`) instead of thermal relief spokes. |
| `--net-current SPEC` | | Declare continuous current for a net (repeatable, e.g. `+5V:3.0A` or `+12V:5.0A@20C`). Enforces IPC-2152 per-layer copper-weight track width (with SES ceiling rounding) on trace-routed nets and current-aware multi-via taps on plane-served nets, recording `current_sizing` in `--report`. |
| `--currents-file FILE` | | JSON file mapping nets or connections to continuous currents (and optional `temp_rise_c` / `ambient_temp_c` overrides). CLI `--net-current` flags combine with or override file entries. |
| `--temp-rise-c N` | 10 | Default allowed copper temperature rise in °C for IPC-2152 current sizing (range `1..100`). |
| `--stitch-spacing-mm N` | 0 | Deterministic plane stitching via grid spacing in mm (`0` = off, or `0.5..1000`). Places clearance-verified stitching vias bridging same-net plane layers plus ground return vias beside foreign signal vias. |
| `--auto-stitch` | off | Compute an automatic ground stitching pitch (`2`–`5 mm` from board size) while avoiding foreign copper pours. |
| `--power-width-fallback` | off | Retry incomplete wide power nets at netclass width, keep the better verified result, and report nets left narrow. |
| `--obstacle-zones` | off | Treat pre-existing foreign copper pour zones on the board as explicit hard copper obstacles when routing signals so signal tracks never slice through kept zones. |
| `--copper-layers N` | | Write a new native board with an approved even copper count from 2 to 32. Use `--pcb-in` and `--pcb-out`. |
| `--try-layers LIST` | | Test approved counts such as `2,4,6` on copies of `--pcb-in`. Stop at the first verified pass. |
| `--layer-profiles DIR` | Board directory | Read the approved `N.stackup` files for the layer command from this directory. |
| `--save-hr FILE` | | Convert the board given by `--pcb-in` to a distinct `.hr` file without routing. |
| `--circuit-json-in FILE` | | Read a tscircuit JSON array offline. Use `--pcb-out BOARD.kicad_pcb`. Check the loss report on standard output or set `--report LOSS.json`. |
| `--circuit-json-out FILE` | | Write a tscircuit JSON array offline. Use `--pcb-in BOARD.kicad_pcb`. Check the loss report on standard output or set `--report LOSS.json`. |
| `--export-hyp FILE` | | Export a routed `--pcb-in` board (`.kicad_pcb` or `.hr`) to a distinct `.hyp` file for signal analysis. Supply the stackup and zone fills. Review each loss on standard error. See the HyperLynx 2.10 subset in docs/ARCHITECTURE.md. |
| `--export-kicad FILE` | | Export the `.hr` board given by `--pcb-in` to a distinct `.kicad_pcb` file without routing. |
| `--view-only` | off | Permit only inspection commands with output to the console. Use with `--board-facts`, `--list-diff-pairs`, `--inspect-hr` or `--pcb-in BOARD --audit-board`. Refuse file output and changes to the design. |
| `--inspect-hr FILE` | | Verify the entire binary board and print its size and entity counts as JSON. Use alone. |
| `--pcb-in FILE` | | Optional native `.hr` or `.kicad_pcb` sidecar read alongside `--input` to capture per-layer copper thickness from the physical stackup for `power_planes` reporting and lossless write-back with `--pcb-out`, or used on its own for placement, layout reuse, audits, teardrops and hygiene repairs. |
| `--pcb-out FILE` | | Write a lossless native `.hr` or `.kicad_pcb` (use `--pcb-in` for routing or `--circuit-json-in` for KiCad import) containing all generated KiCad 10 `(zone ...)` power planes plus routed tracks and vias (and opt-in gated teardrops / hygiene repairs) while preserving untouched footprints, silkscreen, metadata, and retained copper verbatim. Direct incremental output applies the removals reported by the router even on a partial route. |
| `--verify-against-input FILE` | | Compare a native `.kicad_pcb` against reference input `FILE`. Checks component references, copper layers, 2D rigid pad poses, pad geometry and drills, courtyards, locks, outline, cutouts, net partitions, and multilayer zone-family semantic signatures. Use standalone with `--pcb-in` (read-only) or before `--pcb-out` write-back. |
| `--eco-in FILE` | | Read an item 70 or item 125 ECO JSON file that lists permitted pin swaps or equal-part swaps for `--verify-against-input`. |
| `--no-verify-against-input` | off | Disable the automatic input board check before `--pcb-out` write-back in `--autoroute` and `--plan`. |
| `--base FILE` | | Read the common ancestor. Use with `merge-driver`. |
| `--ours FILE` | | Read the current revision. Use with `merge-driver`. |
| `--theirs FILE` | | Read the other revision. Use with `merge-driver`. |
| `--out FILE` | | Write the verified result. Use with `merge-driver`. |
| `--companion-base FILE` | | Read the common companion file. Use with `merge-driver`. |
| `--companion-ours FILE` | | Read the current companion file. Use with `merge-driver`. |
| `--companion-theirs FILE` | | Read the other companion file. Use with `merge-driver`. |
| `--companion-out FILE` | | Write the verified companion file. Use with `merge-driver`. |
| `--merge-project FILE` | | Read the fixed KiCad project and its optional rule file. Use with `merge-driver`. |
| `--card-base A` | | Set the base directory or local revision for `ci-card`. |
| `--card-head B` | | Set the candidate directory or local revision for `ci-card`. |
| `--card-repo DIR` | | Read both revisions from this local Git repository. Omit for directories. |
| `--card-out DIR` | | Write the card to a new directory outside the inputs and Git work trees. |
| `--audit-board` | off | Run read-only whole-board stackup impedance, signal-integrity, hygiene, fab-drill, open-pin, and decoupling proximity audits on `--pcb-in` (standalone without `--input`, or post-route on the routed copper) and print a concise summary and verdict. |
| `--audit-json FILE` | | Write the deterministic `schema_version = 1` unified audit JSON report, including `passive_entry`, to `FILE` (implies `--audit-board`; never aliases another input or output file). |
| `--position-csv FILE` | off | Compare a KiCad 10 position CSV with the selected assembly. Supply `--pcb-in` and the adjacent project. |
| `--position-profile SPEC` | unassessed | Give seven comma-separated fields in order. Use `mm` or `in`, `all` or `front` or `back`, `board` or `drill`, `normal` or `negate` for bottom X, `all` or `smd`, then `include` or `exclude` for through-hole pads and for DNP parts separately. |
| `--explain-rule BOARD ...` | off | Put first for a read-only JSON precedence trace of `clearance` or `track_width` on a copper layer for `net:`, `pad:`, `track:`, `via:`, or `region:` IDs. See "Explain a rule and review a waiver" above. |
| `--dft-coverage FILE` | off | Read a JSON assembly test plan and local BSDL files for `--pcb-in`. Report fixture access and revision-bound fault evidence on standard output or with `--audit-json` and `--report-html`. See docs/USER_GUIDE.md. |
| `--test-access FILE` | off | Report physical probe access for each net on `--pcb-in`. Give a JSON fixture or `{}` for HyperRoute ICT 100 mil. Read JSON on standard output or use `--audit-json` and `--report-html`. See docs/USER_GUIDE.md. |
| `--tool-access FILE` | off | Check vertical tool access on one side with explicit body and tool dimensions. Supply the adjacent project. See docs/USER_GUIDE.md. |
| `--regulator-feedback FILE` | off | Check the sense path and output range for each specified regulator on the selected assembly. Supply the adjacent project and the data sheet limits. See docs/USER_GUIDE.md. |
| `--assembly-list` | off | Show the base assembly in a read-only audit. Supply `--pcb-in` and the adjacent KiCad project. |
| `--assembly-variant NAME` | base | Select a named variant for the assembly list. |
| `--assembly-bom FILE` | off | Compare the list with a KiCad schematic BOM CSV. Use the columns Refs, Value, Footprint, Qty, DNP and MPN. |
| `--bom-variant NAME` | | Check the variant name of the BOM export against the selected name. |
| `--bom-revision REV` | | Check the BOM revision against the revision in the board title block. |
| `--bom-exclude-dnp` | off | Omit DNP parts from both export sets. Use this option if the KiCad export excludes DNP parts. |
| `--commutation-loops FILE` | off | Audit declared switching commutation loops from JSON on `--pcb-in` (implies `--audit-board`). Report copper loop geometry, planar loop area, vertical flux area, via transitions, and return-plane slot crossings in `--audit-json` and `--report-html`. The audit reports loop area only and gives no inductance figure. |
| `--emc-profile NAME` | `fcc_part15_b` | Select the regulatory frequency-band profile for unified EMC pre-compliance screening (`fcc_part15_b`, `fcc_part15_a`, `cispr32_b`, `cispr32_a`, or `cispr25`; implies `--audit-board`). Geometry screening only; never alters the board verdict or exit code. |
| `--emc-config FILE` | off | Read clock and switching-regulator frequencies, rise times, external I/O connector declarations, and EMC screening limits from strict JSON on `--pcb-in` (implies `--audit-board`). Missing frequencies or rise times report `emc.unassessed`. |
| `--emc-json FILE` | | Write the standalone deterministic EMC pre-compliance JSON report to `FILE` (implies `--audit-board`). |
| `--emc-html FILE` | | Write the standalone offline HTML EMC pre-compliance report (zero external scripts or URLs) to `FILE` (implies `--audit-board`). |
| `--density-profile FILE` | no limits | Check copper density and layer symmetry against user limits in JSON. Use a read-only audit on a saved board after zone refill. The HTML maps are a review aid. See docs/USER_GUIDE.md. |
| `--net-bounds FILE` | off | Check the final copper on `--pcb-in` against JSON limits for each named net. Use `max_area_mm2`, `max_length_mm` and `min_width_mm`. This option implies `--audit-board`. The results appear in `--audit-json` and `--report-html`. They do not change the board verdict or the exit code. See docs/USER_GUIDE.md. |
| `--route-surface` | off | Check each front track for air clearance and creepage. This experiment needs direct DSN input, `--pcb-in` and `--insulation-domains`. Use two nets and one net per domain. See the user guide for the limits. |
| `--insulation-domains FILE` | off | Check the final copper and conductive hardware on `--pcb-in` against your JSON records for each pair of voltage domains. A mounting hole without an envelope prevents a pass. This option implies `--audit-board`. Each requirement gives pass, fail or unknown in `--audit-json` and `--report-html`. The exit code is 3 for a failure or 2 for an unknown result. See docs/USER_GUIDE.md. |
| `--copper-overlap FILE` | off | Estimate the parallel-plate capacitance between overlapping copper of named net pairs on different layers of `--pcb-in`, using net roles (`switching`, `quiet`, `driven_shield`) and pair limits in pF from JSON. Implies `--audit-board`. Missing stackup thickness or `epsilon_r`, or unmeasured copper, gives unknown. A failed pair gives exit code 3. An unknown pair gives exit code 2. See docs/USER_GUIDE.md. |
| `--tdr-net FILE` | off | Read a TDR request for one routed xSignal. Use `--pcb-in`. Add `--xsignals` for external paths. The CLI writes the profile to standard output as JSON. See the TDR section below. |
| `--xsignals FILE` | off | Read named paths, groups and discovery data from JSON. Use `--match-lengths` to tune paths through series parts. With `--pcb-in`, the audit shows each path, its vias, length, delay and skew. A failed check gives exit code 3. An incomplete check gives exit code 2. |
| `--report-html FILE` | | Write an offline audit report, supply states for `--supply-order`, current and temperature maps for `--dc-cases`, waveforms for `--spice`, or a 2D and 3D viewer for `--em-cutout`. Use a separate output file. |
| `--finding-page N=FILE` | | Write one SVG page about finding `N` of the audit of `--pcb-in`: the board with a mark, the copper near the finding, the measured value and the limit. `N.M=FILE` selects joined finding `M`. Repeat the option for more pages. It implies `--audit-board` and does not operate together with a route. See docs/USER_GUIDE.md. |
| `--verify-intervals FILE` | off | Check the tolerance ranges and copper capacities in a JSON file. Use this option alone. See [Interval checks](#interval-checks). |
| `--dc-cases FILE` | off | Simulate named DC loads, via currents and pin voltages on `--pcb-in` without routing. Use `--part-data CACHE` for optional `V_min` data. Add `current_limits` to a case to check demand against guaranteed regulator limits and fuse hold currents. Write JSON to `--report` or stdout. See docs/USER_GUIDE.md for the input format, assumptions and exit codes. |
| `--supply-order FILE` | off | Check pin voltages for each reachable supply state on `--pcb-in`. Add `boot_straps` to a profile to check logic levels at reset release for each specified variant. Use `--plan` for protection checks. Read the shortest event sequences and the search limits in `--report` or stdout. See docs/USER_GUIDE.md. |
| `--teardrop-operation VALUE` | | Set `operation` (add, update or remove). |
| `--teardrop-style VALUE` | | Set `style` (zone, arc or track). |
| `--teardrop-sizing VALUE` | | Set `sizing` (ratio_clamped, percentage_of_diameter or absolute_dimension). |
| `--teardrop-layer-scope VALUE` | | Set `layer_scope` (all_copper, outer_only, inner_only or explicit). |
| `--teardrop-best-length-ratio VALUE` | | Set `best_length_ratio` (number). |
| `--teardrop-max-length-mm VALUE` | | Set `max_length_mm` (mm or a value with the mil suffix). |
| `--teardrop-best-width-ratio VALUE` | | Set `best_width_ratio` (number). |
| `--teardrop-max-width-mm VALUE` | | Set `max_width_mm` (mm or a value with the mil suffix). |
| `--teardrop-filter-ratio VALUE` | | Set `filter_ratio` (number). |
| `--teardrop-length-percent VALUE` | | Set `length_percent` (number). |
| `--teardrop-width-percent VALUE` | | Set `width_percent` (number). |
| `--teardrop-length-mm VALUE` | | Set `length_mm` (mm or a value with the mil suffix). |
| `--teardrop-width-mm VALUE` | | Set `width_mm` (mm or a value with the mil suffix). |
| `--teardrop-min-length-mm VALUE` | | Set `min_length_mm` (mm or a value with the mil suffix). |
| `--teardrop-min-width-mm VALUE` | | Set `min_width_mm` (mm or a value with the mil suffix). |
| `--teardrop-width-change-min-ratio VALUE` | | Set `width_change_min_ratio` (number). |
| `--teardrop-min-clearance-um VALUE` | | Set `min_clearance_um` (clearance floor in um). |
| `--teardrop-min-edge-clearance-um VALUE` | | Set `min_edge_clearance_um` (clearance floor in um). |
| `--teardrop-min-hole-clearance-um VALUE` | | Set `min_hole_clearance_um` (clearance floor in um). |
| `--teardrop-clearance-margin-um VALUE` | | Set `clearance_margin_um` (clearance floor in um). |
| `--teardrop-curved-edges VALUE` | | Set `curved_edges` (yes or no). |
| `--teardrop-allow-two-segments VALUE` | | Set `allow_two_segments` (yes or no). |
| `--teardrop-prefer-zone-connections VALUE` | | Set `prefer_zone_connections` (yes or no). |
| `--teardrop-only-when-needed VALUE` | | Set `only_when_needed` (yes or no). |
| `--teardrop-td-onpadinzone VALUE` | | Set `td_onpadinzone` (yes or no). |
| `--teardrop-board-setup VALUE` | | Set `board_setup` (yes or no). |
| `--teardrop-adjust-to-fit VALUE` | | Set `adjust_to_fit` (yes or no). |
| `--teardrop-allow-asymmetric-fit VALUE` | | Set `allow_asymmetric_fit` (yes or no). |
| `--teardrop-force-teardrops VALUE` | | Set `force_teardrops` (yes or no). |
| `--teardrop-enable-vias VALUE` | | Set `enable_vias` (yes or no). |
| `--teardrop-enable-through-vias VALUE` | | Set `enable_through_vias` (yes or no). |
| `--teardrop-enable-blind-buried-vias VALUE` | | Set `enable_blind_buried_vias` (yes or no). |
| `--teardrop-enable-microvias VALUE` | | Set `enable_microvias` (yes or no). |
| `--teardrop-enable-pads VALUE` | | Set `enable_pads` (yes or no). |
| `--teardrop-enable-pth-pads VALUE` | | Set `enable_pth_pads` (yes or no). |
| `--teardrop-enable-smd-pads VALUE` | | Set `enable_smd_pads` (yes or no). |
| `--teardrop-enable-round-oval-pads VALUE` | | Set `enable_round_oval_pads` (yes or no). |
| `--teardrop-enable-rect-custom-pads VALUE` | | Set `enable_rect_custom_pads` (yes or no). |
| `--teardrop-enable-npth-testpoints VALUE` | | Set `enable_npth_testpoints` (yes or no). |
| `--teardrop-enable-t-junctions VALUE` | | Set `enable_t_junctions` (yes or no). |
| `--teardrop-enable-width-changes VALUE` | | Set `enable_width_changes` (yes or no). |
| `--teardrop-skip-protected-high-speed VALUE` | | Set `skip_protected_high_speed` (yes or no). |
| `--teardrop-allow-on-high-speed VALUE` | | Set `allow_on_high_speed` (yes or no). |
| `--teardrop-allowed-layers VALUE` | | Set `allowed_layers` (names separated by semicolons). |
| `--teardrop-net-allowlist VALUE` | | Set `net_allowlist` (names separated by semicolons). |
| `--teardrop-net-denylist VALUE` | | Set `net_denylist` (names separated by semicolons). |
| `--teardrop-net-class-allowlist VALUE` | | Set `net_class_allowlist` (names separated by semicolons). |
| `--teardrop-footprint-allowlist VALUE` | | Set `footprint_allowlist` (names separated by semicolons). |
| `--teardrop-selected-uuids VALUE` | | Set `selected_uuids` (UUIDs separated by semicolons). |
| `--teardrop-differential-nets VALUE` | | Set `differential_nets` (names separated by semicolons). |
| `--teardrop-length-matched-nets VALUE` | | Set `length_matched_nets` (names separated by semicolons). |
| `--teardrop-delay-matched-nets VALUE` | | Set `delay_matched_nets` (names separated by semicolons). |
| `--teardrop-impedance-classes VALUE` | | Set `impedance_classes` (names separated by semicolons). |
| `--teardrop-region-bbox-um VALUE` | | Set `region_bbox_um` (x0:y0:x1:y1 in um). |
| `--teardrop-curved-edge-steps VALUE` | | Set `curved_edge_steps` (1 to 1024). |
| `--teardrop-options LIST` | | Set comma-separated `key=value` pairs for `--add-teardrops`. See Teardrop properties. |
| `--add-teardrops` | off | Apply clearance-verified native KiCad 8/9/10 teardrops gated by `ImprovementGate` when writing `--pcb-out` (requires `--pcb-in` and `--pcb-out`). |
| `--repair-hygiene` | off | Apply safe deterministic hygiene repairs (orphan stub and dangling via pruning) gated by `ImprovementGate` when writing `--pcb-out` (requires `--pcb-in` and `--pcb-out`). |
| `--return-via-mm N` | 2.5 | Set the advisory return distance in mm (0 < N <= 1000). This option starts the board audit. It does not change the via-only check or the routing score. |
| `--return-cap-mhz N` | 10 | Set the frequency in MHz (0 < N <= 1000000) used to calculate stitching capacitor reactance in the advisory return-path check. This option starts the board audit. |
| `--return-cap-max-ohm N` | 10 | Set the maximum stitching capacitor reactance in ohm (0 < N <= 1000000) accepted by the advisory return-path check. This option starts the board audit. |
| `--plane-edge-h N` | 3 | Set the limit in multiples of dielectric height `H` (`0 <= N <= 1000`) above the reference plane for fast signals near a reference copper edge (`0` disables the check). Starts the read-only board audit. Does not change the exit code. |
| `--board-edge-h N` | 3 | Set the limit in multiples of dielectric height `H` (`0 <= N <= 1000`) above the reference plane for fast signals near the board edge (`0` disables the check). Starts the read-only board audit. Does not change the exit code. |
| `--assembler-profile NAME` | off | Use `jlcpcb-smd` for advisory package gaps and decoupling conflicts in the board audit JSON. The measurement boundary awaits confirmation. |
| `--solder-heat-near-mm N` | 2.7 | Set the minimum edge-to-edge distance in mm (`0 <= N <= 1000`) from small SMT parts to heavy thermal-mass or solid-pour pads (`0` disables the check). Starts the read-only board audit. |
| `--hole-head-clear-mm N` | auto (`3.3` for M3) | Set the screw-head clearance radius in mm (`0 <= N <= 1000`) around mounting holes (`0` disables the check; unset scales automatically for M2, M2.5, M3, and M4 drills). Starts the read-only board audit. |
| `--cap-stress-mm N` | `5` | Set the maximum edge distance in mm (`0 <= N <= 1000`) from a two-pad ceramic chip capacitor to a break line, screw hole or connector (`0` disables the check; Knowles 5 mm stress zone). Without a panel profile, board edges emit a note only. Reports a stress risk, not a failure rate. Starts the read-only board audit. |
| `--cap-stress-angle-deg N` | `45` | Set the minimum angle in degrees (`0 <= N <= 90`) from parallel for `capacitor-stress` findings (`45` checks perpendicular parts only; `0` includes all angles; ignored for a cutting disc per Murata). Starts the read-only board audit. |
| `--cap-stress-min-size-mm N` | `0` | Set the smallest chip capacitor body length in mm (`0 <= N <= 1000`) to check for `capacitor-stress` (`0` checks all sizes). Starts the read-only board audit. |
| `--converter-input-cap-mm N` | `5` | Set the maximum copper path in mm (`0 <= N <= 1000`) from the input pin of a step-down converter to a ceramic input capacitor (`0` disables the check). The default is a choice of HyperRoute. A finding is a warning and does not change the exit code. Starts the read-only board audit. |
| `--via-stub-net-um NET=N` | none | Set the maximum via stub length in µm for one net. Repeat for other nets. |
| `--via-stub-class-um CLASS=N` | none | Set the maximum via stub length in µm for a net class. The smallest applicable limit controls the check. |
| `--backdrill-tolerance-um N` | unknown | Set the depth tolerance in µm in both directions. The audit compares the longest possible stub with the limit. |
| `--passive-ratings` | off | Check capacitor voltage ratios, resistor power ratios and inductor current ratios against cached qualified ratings and stated class margins. Starts the read-only board audit. Use `--part-data CACHE` to supply cached ratings and `--plan FILE` for rail voltages and margins. |
| `--passive-cap-margin N` | `2.0` | Set the rated-to-working voltage margin factor (`1 <= N <= 1000`) for capacitors. The default of `2.0` is an assumption with no published source. Implies `--passive-ratings`. |
| `--passive-res-margin N` | `2.0` | Set the rated-to-operating power margin factor (`1 <= N <= 1000`) for resistors. The default of `2.0` is an assumption with no published source. Implies `--passive-ratings`. |
| `--passive-ind-margin N` | `2.0` | Set the rated-to-operating current margin factor (`1 <= N <= 1000`) for inductors. The default of `2.0` is an assumption with no published source. Implies `--passive-ratings`. |
| `--aging-years N` | off | Check ripple, load-step droop and impedance at nominal values, Day 1 and year N. Use a positive integer. Supply a PDN target and a `hyperroute.aging.NET` board property (see `docs/ARCHITECTURE.md`). Read the results in the console or the PDN rail notes in the audit JSON. |
| `--pdn-cavity SPEC` | off | Check one rail with `NET=LOAD:VRM[:FMAX_MHZ[:RISE_NS:HOLD_NS:VMIN:VMAX]]`. Specify each port as `Reference.Pin`. Supply the VRM and load data in `--plan` under `pdn_rails`. The default AC upper limit is 1 GHz. This limit has no effect on the load step. This option enables `--pdn-impedance`. |
| `--pdn-impedance` | off | Report lumped-element supply rail impedance from `1 kHz` to the plane quarter-wave limit at each supply pin, with resonance and anti-resonance peak causes and Item 342 DC-bias capacitance when cached. Relative comparison only with no pass or fail verdict (plan item 343 kill criterion). Implies `--audit-board`. |
| `--pdn-target SPEC` | off | Set explicit target impedance inputs `NET=VOLTAGE:RIPPLE:STEP` (`Z_target = VOLTAGE * RIPPLE / STEP`, repeatable). Used for relative comparison only with no pass or fail verdict. Implies `--pdn-impedance`. |
| `--max-parallel SPEC` | off | Set up to 4 `(gap, length)` limits in mm for one net class (`CLASS:GAP1=LEN1[,GAP2=LEN2...]`, repeatable). Starts the read-only board audit. Without limits, the audit lists parallel runs with no verdict. See docs/USER_GUIDE.md. |
| `--max-drill-aspect N` | 8 | Report larger ratios of depth to finished diameter. This is an assumed limit. |
| `--min-inside-radius-mm N` | 0.25 | Report smaller inside radii on the outline, cut-outs and slots. The audit also uses this assumed cutter radius for isolation slots. If only creepage fails, `--insulation-domains` checks slot alternatives without a board edit. |
| `--max-drill-mm N` | 6.3 | Maximum allowed drill diameter in millimetres for the `fab-rules.max-drill` audit (must be finite and `> 0`). |
| `--fab-price-class NAME` | off | Use with `--pcb-in FILE` alone. Write JSON to stdout for `precision_standard` or `eurocircuits_pool`. Each crossed limit lists the features and how many must change. No prices. |
| `--fab-profile NAME` | from the copper layer count | Select a dated fabrication capability profile (`2026-standard-multilayer`, `2026-standard-2layer`) or layer-matched fabrication profile (`jlcpcb_2l_standard`, `jlcpcb_2l_2oz`, `jlcpcb_4l_standard`, `jlcpcb_6l_standard`, `jlcpcb_8l_hdi`, `oshpark_2l`, `oshpark_4l`) for hole-class clearances (`pth_to_copper_outer`, `pth_to_copper_inner`, `npth_to_copper`, `pth_to_hole`, `via_to_via`, `via_to_copper`), process surcharges (`small_via_surcharge`, `filled_capped_via_required`), via protection types (`via_protection_not_offered`, `via_protection_not_confirmed`, `via_in_pad_not_permitted`), width-eroded Gerber connectivity, track width, copper spacing, via ring and copper-to-edge distance of a board file (`below_min_track_width`, `copper_spacing_violation`, `below_min_via_annular_ring`, `copper_to_board_edge`), copper layer-count checks, critical vs advisory DRC splits, and report provenance. A routing run puts no new via in a pad unless the profile offers filled and capped vias and the board gives new vias that type. Without the option, a board audit uses the `jlcpcb_*` profile for 2, 4 or 6 copper layers (a board with 1 layer or no layer list counts as 2 layers) and `2026-standard-multilayer` for other counts. Select `jlcpcb_2l_2oz` or `jlcpcb_8l_hdi` by name. Reports include the profile version and explicit `unchecked_limits`. The board audit skips limits that disagree with the specified copper thickness and lists them with their source and conditions. With an explicit profile this gives `incomplete` (exit 2) unless another check fails. With `--audit-board`, an applicable unconfirmed HDI width or spacing check also gives `incomplete`. The same applies to via clearance to foreign inner copper on `oshpark_4l`. The report gives `fab_unverified_limit=NAME`. A confirmed failure still takes priority. A Gerber check defaults to the `2026-standard-multilayer` reference. An explicit profile must match the Gerber copper layer count. The report names the profile that the audit used, and it lists each limit that the audit did not check. If you give this option, a finding for track width, copper spacing, via ring or edge distance gives the verdict `drc-failed`. Reference profile only, not a live vendor price quote. Conflicts with `--fab-limits-file`. |
| `--fab-recommended` | off | On a direct route with `--pcb-in`, try the profile's preferred outer component hole clearance and via ring first. For the standard process these are 0.35 mm and 0.075 mm. Keep the copper from this pass. Retry only open connections at 0.28 mm and 0.05 mm. Stricter board rules still apply. The router can omit an assigned via. It does not change pad sizes. Use through vias and straight tracks without a plan, a checkpoint or another retry mode. |
| `--copper-weight OZ` | off | Run a read-only `--pcb-in` audit with a built-in profile. Use `auto` to read the copper and mask color from the stackup. A positive number in ounces supplies only missing foil thicknesses. The audit uses exact supplier rows for width, spacing, component rings and mask strips between openings on different nets. An unknown weight or a missing applicable mask row gives `incomplete` unless a hard limit fails. The JSON field `fab_weight_mask` lists the layer limits in µm and the warnings for recommended margins. Warnings do not change the verdict. |
| `--fab-limits-file FILE` | off | Load user-supplied fabrication limits from a strict JSON file with explicit units (`"mm"` or `"um"`) and a `limits` object. Rejects unknown keys, duplicate keys, missing units, and non-finite or non-positive values. Labels reports with `source: "user-supplied"` and lists every omitted or unconfirmed standard limit in `unchecked_limits`. Audits both `.kicad_pcb` and Gerber packages deterministically. Conflicts with `--fab-profile`. |
| `--layer-cost SPEC` | | Per-layer routing cost multiplier `LAYER:MULT` (repeatable, finite `> 0`, e.g. `In1.Cu:4.0`). Scales planar routing cost on matching copper layers while keeping the A* heuristic admissible. |
| `--pour-layer-cost` | off | Set the track cost multiplier to 3 on inner layers with at least 80% pour cover. Manual `--layer-cost` values take priority. With `--report`, a change in cost can cause a second route to measure the effect. |
| `--net-layers SPEC` | | Restrict matching nets or net classes to listed copper layers `PATTERN:L1,L2,...` (repeatable, e.g. `CLK*:F.Cu,B.Cu` or `class:RF:F.Cu`). Enforced during search and verification. |
| `--protect-thermal-spokes` | off | Use `--pcb-in` to reserve clear thermal spokes before routing. Other nets must avoid these lanes. Check the final fill with KiCad DRC. |
| `--protect-area ZONE=NET` | | Protect a named DSN keepout or KiCad zone on its layer(s) so only `NET` may enter it (repeatable). Keeps tracks, vias and generated pours of all other nets out of the area while other layers stay unchanged. Refuses an unknown zone or net name. |
| `--keep-away SPEC` | | Symmetric pairwise hard and optional soft keep-away rule `GROUPA:GROUPB:MM[:SOFT_MM:PENALTY]` (repeatable, e.g. `class:HV:class:LV:1.5` or `net:SW:net:FB:0.8:2.5:15.0`). Hard `MM` tightens exact pair clearance; soft `SOFT_MM:PENALTY` adds a deterministic A* proximity penalty without rejecting legal paths. |
| `--no-neckdown-classes LIST` | | Comma-separated net-class globs forbidden from track neckdown or width narrowing (repeatable, e.g. `RF*,HV`), respected by both normal routing and `--fab-tier` recovery. |
| `--fab-tier TIER` | off | Try smaller sizes on incomplete nets after strict routing. Select `standard`, `advanced`, or `hdi`. The CLI reports the original and disclosed checks in `rule_checks`. Exit 3 indicates a failure. Exit 2 requires a native KiCad check. Do not combine this option with `--strict-sizes`. |
| `--strict-sizes` | on | Explicitly enforce strict board and `.kicad_dru` track/clearance/via sizes with zero fab-floor escalation (default; conflicts with `--fab-tier`). |
| `--max-iterations N` | 20 (40 with `--no-wide-batch`) | Negotiation passes. |
| `--placement-trial N` | off | Print JSON counts for one DSN. Specify `--input`, `--grid-um` and `--max-iterations`. Stop at the first search check after N fine expansions. Count all work. Do not write a session. |
| `--self-check` | off | Compare the routing data in memory with a new calculation. Show counts on stderr and in the JSON report. A difference stops the final write. |
| `--yield-stop-exp N` | 40000000 | With `--no-wide-batch`, set the maximum expansions per conflict removed over four passes, from pass 10. Use 0 to disable this stop. |
| `--protect-nets LIST` | | Protect nets from routing, removal and plane assignment. Use comma-separated patterns or `@FILE`. With `--pcb-in`, the router also normalizes other wires. |
| `--normalize-existing` | off | With `--pcb-in`, align wire ends and split T-junctions on the input copper before routing. |
| `--edge-pad-windows` | off | Permit track access at an edge pad only on its net and layer. Vias and cutouts keep the full clearance. |
| `--via-span FROM:TO:KIND[:DIAMETER_UM:DRILL_UM]` | | Add a rule for a through, blind, buried or micro via. Repeat for each layer pair. This enables `--allow-partial-vias`. |
| `--stall-iterations N` | 6 | Stop negotiating after N passes without fewer conflicts (0 = never) and let the endgame settle the rest. |
| `--via-cost N` | auto | Via cost in grid steps. |
| `--time-limit-s N` | none | Limit the job to N seconds across all phases. |
| `--threads N` | all cores | Worker threads. The output is identical for any N; the pool is also capped by a memory budget for per-thread search state, the batch size (not with `--first-pass-at-once`) and the number of routable nets. |
| `--batch-size N` | 32 | Nets routed together per batch. 1 = strictly sequential (slower, and on some boards routes a little more); with `--first-pass-at-once` the first pass is still spread over the threads, with the same routes. |
| `--crowded-source` | off | Start strict A* at the end with more obstacles. With a portfolio, the first attempt uses this option. The second uses the standard direction. |
| `--reachability-abort` | off | After 100,000 strict expansions, search from both ends. Stop only if the two ends cannot connect in this window. |
| `--search-mem-mb N` | 0 | Limit the active A* state and queues per window in MiB. Zero removes the limit. Reduce the queue capacity from eight entries per cell to four, then to one. Reduce the window if necessary. Refuse a search if its terminals do not fit. The board and reusable worker arrays have separate budgets. A small limit can leave connections open. |
| `--max-scratch-mb N` | 2048 | Memory the worker threads' search state may take, in MiB. Every worker keeps its own search state over the whole grid (16 bytes per cell of every layer and 8 per cell, more with padded classes), so on a large board this budget, not `--threads`, is what limits the workers: at the default KiCad's video demo gets 4 workers and coldfire 9 whatever `--threads` says (plan item 12). The report's `workers` says how many a run had. The routes are the same for any value. |
| `--snapshot-batch N` | 0 | **Experiment (plan item 12), changes the routes.** In negotiation take the nets N at a time in their fixed order, whatever their windows, rip the group up, route its nets side by side and unclipped against the maps as they then stand, and stamp them back in order. The result depends on N and never on `--threads`. 0 = off. |
| `--snapshot-halve-every P` | 0 | With `--snapshot-batch`: halve the group size every P passes, down to 1. 0 = the same size in every pass. |
| `--snapshot-apart M` | -1 | With `--snapshot-batch`: two nets share a group only if the boxes of the routes they hold (their pads' box before they have one), each grown by its stamp reach and M cells, do not overlap; the group is filled from the next nets in order that fit. -1 = off. |
| `--first-pass-at-once` | off | Plan item 12. Route all the nets of the first negotiation pass in one run of the worker threads, instead of batch after batch of nets whose windows do not overlap. Sharing is free in that pass, so no net's search can see another's route: each net is routed exactly as its batch would have routed it, and the routes, the expansions and the report's work counts are the same with it on or off, for any thread count. Only how many threads have work in that pass changes: with the option the batch size no longer caps the worker threads, since every net of that pass can be routed at the same time (`--batch-size 1` then routes it unclipped on all of them). Does nothing with `--global-route` or `--snapshot-batch`. Off by default until it is timed on the PC; the report's `at_once_nets` says how many nets a pass routed this way. |
| `--wide-batch`, `--no-wide-batch` | on | Plan item 64. True Jacobi wide-batch CPU routing: per-context own-stamp subtraction, `K=4` hash-partitioned negotiation waves with wave-0 power-net co-scheduling, small-tail fallback and best-pass restoration, chunked batched second chance with interference-filtered retries and parallel reverse-clearance retries, parallel rip-up repair, and batched clean-up. Default on (Step S8), stays byte-identical across thread counts, and defaults `--max-iterations` to 20 unless set explicitly. `--no-wide-batch` turns it off and restores sequential negotiation (defaulting `--max-iterations` to 40 with the marginal-yield stop rule). |
| `--parallel-astar` | off | Plan item 77. Opt-in single-CCD sharded-ownership deterministic parallel A* for slow solo default-class searches (> 100,000 expansions): partitions the open list and node ownership across `Q=8` fixed 2D shards on up to 8 physical cores sharing one L3 cache. Works standalone or with `--wide-batch`, preserves exact path optimality, and stays byte-identical across any `--threads` count (including `--threads 1`). |
| `--learned-potential` | off | Use the frozen integer model with `--search-contract index` or `straight`. The router checks all step classes and goals before each fine search. If a check fails, the search uses the ordinary contract. The report gives the counts and causes in `work.learned_potential`. |
| `--search-contract RULE` | off | Plan item 207, for tests only: it does about two times the search work of the usual search, and some boards lose connections. The 29 benchmark boards have 6,750 connections with `index` and 6,788 with `straight`, against 6,745. The path of each search is the path of least integer cost. It does not depend on the order in which the search expands cells. `RULE` decides between equal costs. `index` takes the smaller cell index. `straight` first takes the step without a bend, then the smaller cell index. `off` is the usual search. Each limit on expansions becomes a limit on cost. The routes are different from the default routes, and are the same for any `--threads` count. `--parallel-astar` and `--astar-weight` do nothing with a rule. |
| `--rnd-decompose` | off | Item 81 (MC9). Use Region-Based Net Decomposition (RND) and the parallel endgame. A split needs at least 500 routable nets and 16 connections across a region boundary. The fixed tree has up to four regions below 2,000 nets, eight at 2,000 nets and 16 at 4,500 nets. The thread count does not change the tree. Each wave tries one net per region first. After recovery, workers route fragments of open connections to portals. The router checks clearance and connectivity before it keeps a join. Global corridors stay unchanged. RND can lose individual connections. See `bench/sweeps/2026-12-21_item81-pc-functional` in the repository. |
| `--parallel-endgame` | off | Item 81 (MC9). The endgame tries up to 32 nets per wave. Each worker uses a separate sparse overlay. The router commits results in serial priority order. It discards a result if an earlier commit changes copper near the original route or in a search window. All waves in a second chance batch use the same copper. The router checks the budget before each reverse clearance retry round. The routes can differ from the default. For both options, `rnd_endgame` gives the region, portal, wave and deferral statistics for each phase. |
| `--gpu-mis` | off | Item 83. Use a maximal independent set (MIS) to select routes in wide batches of at least 2,048 candidates. The CPU checks the scores and resolves conflicts. To get GPU proposals from a discrete `gfx1201` adapter, build with `-DKR_ENABLE_GPU_MIS_HIP=ON`. If HIP or a compatible adapter is unavailable, the CPU does all the work. The `gpu_mis` report gives the device, the cause of CPU fallback, and the wave counts. |
| `--large-pages` | off | Ask the system for large pages for the grid's large arrays (the search's node records and the per-cell maps). Windows: `VirtualAlloc` with `MEM_LARGE_PAGES`, which needs the "Lock pages in memory" right on the account. Linux: transparent huge pages by `madvise`, which is advice only. An array the system refuses is allocated as without the option; the routes are the same either way. The report's `large_pages` and a note on standard error say how much was obtained, per array. |
| `--speculate N` | 1 (off) | Opt-in. Second chance and repair: while the routing thread runs one attempt (a pass of a net's second chance, a net's repair), the N-1 attempts that would follow it are tried ahead on copies of the router, and what they found is kept if nothing changed meanwhile. The routes, the expansions counted and the work budget are the same for any N. 1 = off, the default; 0 = the thread count, at most 8. Each copy is a whole router and takes about as much memory as a run with one thread (on Lee's PC at 8 threads video took 6.5 GB against 2.7 GB and coldfire 6.9 GB against 1.8 GB, for a few per cent of the run); with 0 no more copies are made than fit in 8 GB (by an estimate of 128 bytes a grid node), and none until those phases have cost 2 million expansions. The report's `speculation` object (per phase) says what was tried and what was used. |
| `--portfolio N` | 1 (off) | Opt-in deterministic parallel portfolio (plan item 78, `1..16`). Runs `N` independent deterministic routing configurations concurrently across available CPU cores (attempt 0 is always the unmodified baseline, so quality never regresses below a single run) and picks the single best legal solution by a strict total order: fewest verifier violations (`0` beats `>0`), most connections routed, fewest vias, shortest total track length, then lowest attempt index. Output is byte-identical for any `--threads` count. Per-attempt telemetry appears under `portfolio` in `--report`. |
| `--portfolio-pareto` | off | With `--portfolio 2` through `16`, `--input`, `--output` and `--report`, include the verified alternatives in `portfolio_pareto.frontier`. The automatic session still goes to `--output`. Use a direct route without plans, placement, estimates, replay, checkpoints, power width fallback, `--require-complete` or `--swap-was-is`. |
| `--variant-portfolio` | off | Compare the normal route with five variants that must pass verification and keep the original pad connections. All attempts share one time limit. Only the first writes session checkpoints. In `--report`, `variant_portfolio` shows each rejection, the selected route and the gap to the best clean attempt. Do not combine this option with `--portfolio` above 1, `--pass-rollback`, `--no-pass-rollback`, `--prune-unroutable`, `--parallel-astar`, `--global-route` or `--bus-lane-orders`. Do not use it with `--plan`, `--autoroute`, `--save-plan`, `--resume` or `--replay-wave`. |
| `--layer-dir LAYER=DIR` | | Prefer `H`, `V`, `45`, `135` or `ANY` on one copper layer. Repeat for other layers. The last value for each layer wins. |
| `--router-profile FILE` | | Load a project JSON file with via weight, off-axis penalty, avoidance multipliers and layer directions. |
| `--layer-direction-cost N` | 0 | Extra cost, as a multiple of a step, for moving against a layer's preferred direction (even layers horizontal, odd layers vertical; diagonals pay half). |
| `--pres-growth N` | 1.7 | Tuning flag: how fast the cost of sharing a cell grows with each negotiation pass. The tuning sweep found no setting better than the default on the demos. |
| `--hist-increment N` | 0.5 | Tuning flag: history cost added to a cell per conflict per negotiation pass. The sweep found no better setting. |
| `--astar-weight N` | 1 | Tuning flag: weight on the A* heuristic (0.5 to 10). Above 1 searches faster and finds longer paths. The sweep found no better setting. |
| `--progress` | | JSON progress lines on stderr after each negotiation pass and at each phase change: `{"progress": phase, "pass": N, "nets_in_conflict": N, "seconds": S}`. |
| `--estimate` | off | Print the grid dimensions, layer count, connection count, peak memory range, StudyPC wall-time range, and fit record IDs (`pc/0038`, `krt-boards/0032`) without routing. Writes JSON to `--report FILE` if given. |
| `--live-record FILE` | off | Save negotiation events and heat for one untimed DSN route. Use a separate file. Add `--live --live-hold` to inspect stalls. |
| `--live-replay FILE` | off | Check the recording. Write the events as JSONL to standard output. Use this option alone. Missing frames cause a nonzero exit. |
| `--live` | off | Start an embedded local browser live viewer bound strictly to `127.0.0.1` on an OS-assigned ephemeral port by default (also accepts `--live=PORT` or `--live-port N`). Serves a zero-dependency HTML5 Canvas UI with pan/zoom, layer toggles, net highlight, pass progress charts, rolling logs, and an interactive Stop button (`POST /api/stop`). Produces byte-identical `.ses` output unless Stop is pressed. |
| `--live-board FILE` | off | Open a KiCad board or a HyperRoute package GLB in the local WebGL2 viewer. Only board scenes need the KiCad 10 CLI. |
| `--live-hold` | off | Keep `--live` open until Stop or Ctrl+C. Supply `--pcb-in` and `--pcb-out` to see the finished board in 3D. |
| `--live-port N` | 0 (ephemeral) | Loopback TCP port (`0..65535`) for the live viewer on `127.0.0.1` (implies `--live`); `0` (default) lets the OS assign an ephemeral port so simultaneous runs never collide. |
| `--cancel-file PATH` | | Stop early once PATH exists, keeping what has been routed (exit code 2). The KiCad plugin uses it for its Cancel button. |
| `--require-complete` | off | For DSN routing, save the session and optional board only after all required pad groups pass the copper and rule checks. Keep the old files on failure or cancellation. Use separate paths for reports. Do not use checkpoints, resume or pin swaps. |
| `--checkpoint` | off | Atomically write the best routed `.ses` so far to `--output` after escape/prepare and whenever a negotiation, endgame, repair or clean-up pass improves the score (fewer violations, then more connections routed, fewer vias, shorter track length). With `--plan` or `--autoroute` and `--pcb-in`/`--pcb-out`, atomically write the updated `.kicad_pcb` board and `<pcb-out>.checkpoint.json` after each completed stage. |
| `--resume FILE` | | Resume a native plan (`--plan` or `--autoroute` with `--input`, `--output`, `--pcb-in` and `--pcb-out`) from a version 1 checkpoint JSON file. HyperRoute checks the SHA-256 digests of all input files, companion `.kicad_pro`/`.kicad_dru` files, the plan JSON, the checkpoint board file and all relevant routing options before it resumes, and refuses any change. |
| `--initial-session FILE` | | Replace all net-owned DSN wiring with the wires and vias from an existing Specctra `.ses` file so incremental routing can resume from a prior session or checkpoint. Copper omitted from a partial session is dropped (and mirrored as removals in `--pcb-out`), netless copper is preserved, and imported items that violate current board rules, clearances, keepouts or minimum-width floors are rejected with warnings so routing can replace them. |
| `--watchdog-s N` | 30 | Emit periodic progress lines to stderr naming the active stage, pass, and last committed net/connection when a stage runs longer than `N` seconds (`0` disables). |
| `--partial-negotiation` | | Each negotiation pass reroutes only the conflicting connections of a net in conflict, keeping its clean ones. Better on StickHub (231/233 vs 217) and interf_u (+7), much worse on the dense 4-layer video board (965 vs 1349 in 600 s), so it is off by default. |
| `--converge LIST` | none | Experiments of plan item 28, off by default; each changes the routes. A comma-separated list of: `order` (after the first pass, the nets in conflict longest are routed first), `handoff=N` (stop negotiating once at most N nets are in conflict and let the endgame settle them), `tail-partial=N` (a pass of at most N nets reroutes only their conflicting connections), `big-partial=N` (in every pass after the first, a net of at least N connections reroutes only its conflicting connections), `two-phase` (once conflicts stop falling, the present cost grows slower and history faster), `spread` (after a pass without progress, history is also added over the footprint round each conflict), `decay` (a history step that shrinks with the pass and the conflict left), `soft-margin` (sharing is priced on the wider margin map). What each did on the 8 demos is in docs/PERFORMANCE.md. |
| `--repair-rounds N` | 3 | Rip-up repair after the endgame: each incomplete net takes its least-conflicting path and the nets in its way are rerouted around it; kept only if the board then routes more, conflict-free. 0 turns it off. |
| `--local-blocker-repair PAD=NET` | off | Give a pad and the net that blocks its exit, for example `U3-B15=ECP5_VREF`. Repeat the option for each blocker. The router tries the pad first. It keeps a change only if all affected nets are complete and pass the clearance check. See `local_blocker_repair` in the JSON report. |
| `--conflict-repair` | off | After cleanup, the router tries joint repair in groups of 5 to 20 nets. Each new assignment must increase the connection count and pass exact clearance and copper connectivity checks. The `conflict_repair` report gives the work and the result, and `unrouted_details` adds `scoped_core` data for open connections. |
| `--post-smooth-recovery` | off | After pull-tight, try direct routes and local gaps to connect open pads. The `clear_path_recovery` report gives the results. |
| `--gnd-conegotiate` | off | Try to move a GND track on the bottom layer to connect an open signal. Keep all previous pad connections. See `gnd_conegotiate` in the report. |
| `--relax-rescue` | off | Use a standard route without a plan, conflict replay, recommended fabrication margins or an expansion limit. Try open connections at 60% and 80% clearance. Move tracks and vias to meet the original rules. Retry rejected connections at full clearance. See `relax_rescue` in the report. |
| `--legalize-subdivide-um N` | 0 | With `--relax-rescue`, split a track at a clearance conflict into spans of about N µm. Use a whole number from 1 to 1000000. Zero disables subdivision. |
| `--core-grow` | off | Double the window of each bounded UNSAT core until the model is satisfiable, the window limit is reached, or the bare board has no path. Commit a solution only when exact clearance and copper connectivity checks pass. The `core_grow` report records each window result, the moved nets, solver conflicts, and A* expansions. |
| `--repair-bar-locked` | off | In repair, the copper of the nets already moved, and of the net that started the repair, is barred to the search of the next net moved: it goes round them instead of crossing them and being undone. |
| `--query-point NET@X,Y,LAYER` | | Check a track of the net width at X,Y. List each obstacle, its clearance and the shortfall in µm. |
| `--query-via-sites NET@X,Y,R` | | List legal through-via sites in a disk of radius R. The grid starts at X,Y. The pitch is `--grid-um` (100 µm if zero or omitted). Use a pitch of at least 0.001 µm and a radius up to 500 steps. |
| `--preview-conflicts NET` | off | Show one open connection on NET in the `conflict_preview` field of `--report FILE.json`. The path and named conflicts are display-only. This option never writes `--output` `.ses` or `--pcb-out` files, even when every net routes legally. |
| `--ai-guide` | | Opt in to deterministic first-pass net ordering. Blend shortest-first rank with local demand (extra pads beyond two), using no model or network. The route report includes `ai_guidance` with the blend, fallback flag, changed positions and proposed net IDs. Clearance checks are unchanged. |
| `--studio-render` | FILE | Render a .kicad_pcb board to `--output FILE.png` or `--output FILE.exr`. Use Metal if available. Use the CPU if Metal fails. |
| `--camera` | NAME | Studio (default), Iso, Top, Bottom or HeroMacro. |
| `--width` | N | Studio width in pixels, 1–4096. Defaults to 1024. |
| `--height` | N | Studio height in pixels, 1–4096. Defaults to 700. Up to 8,388,608 pixels total. |
| `--tone-map` | NAME | Tone Map (agx, aces, default agx). |
| `--stage` | NAME | Tabletop (mat, bench, walnut, sweep, default mat). |
| `--denoise` | NAME | Denoise (off, local, oidn, default local). |
| `--png-bits` | NAME | PNG Bits (8, 16, default 8). |
| `--mask-color` | NAME | Solder Mask (green, black, white, blue, red, purple, default green). |
| `--finish` | NAME | Surface Finish (ENIG, HASL, silver, OSP, default ENIG). |
| `--lighting` | NAME | Lighting (softbox, rim, overcast, default softbox). |
| `--emblem` | NAME | Mat Emblem (off, on, default off). |
| `--studio-device` | NAME | Render Device (auto, cpu, default auto). |
| `--focal-mm` | N | Focal Length in mm (35..105, default 65). |
| `--f-stop` | N | F-Stop (1.8..16, default 8). |
| `--orbit-yaw` | N | Orbit Yaw in degrees (-360..360, default 0). |
| `--orbit-pitch` | N | Orbit Pitch in degrees (-180..180, default 0). |
| `--studio-zoom` | N | Zoom after camera fit (0.25..12, default 1). |
| `--pan-x` | N | Horizontal Pan in frame widths (-2..2, default 0). |
| `--pan-y` | N | Vertical Pan in frame heights (-2..2, default 0). |
| `--focus-x` | N | Focus X from the left with --focus-y (0..1, default off). |
| `--focus-y` | N | Focus Y from the top with --focus-x (0..1, default off). |
| `--focus-mm` | N | Focus Distance in mm (0..1000000, default 0). |
| `--spp` | N | Samples per pixel, 1–256. Defaults to 32. |
| `--ai-guide-alpha` | N | Set a finite weight in [0, 1]. Defaults to 0.35 with `--ai-guide`. Without the flag the effective weight is zero. Zero bypasses ordering and telemetry. |
| `--diagnose-opens` | off | Test each open connection on a copy. Read the probes and verified repair paths in `diagnose_opens` in the JSON report or on stderr without `--report`. The first successful depth is an upper bound. The session does not change. |
| `--explain-unrouted` | | For each pad left unrouted, list the nets blocking its cheapest path, the congestion there, the bounded window minimal UNSAT core or stated reason (`scoped_core`), and the stage that lost it, on stderr and in the `--report` JSON without changing any route. Bounded window cores state `no solution among K candidates in this window`; `no path` appears only after an obstacle-only bare-board proof. Each blocker also has the number of its own vertices the path would put in conflict (`reverse_cells`). |
| `--gpu-escape-macros` | off | Give the first search pass BGA escape paths and preferred signal layers. Keep the escape planner on. Build with `-DKR_GPU_ESCAPE_MACROS=ON` for HIP on a discrete `gfx1201` GPU. The CPU checks each score and selects each path. Without HIP or a compatible GPU, the CPU calculates all scores. The JSON report gives the device, fallback reason and batch counts. |
| `--escape-planner`, `--no-escape-planner` | on | Before routing, give each pin of a fine-pitch part (pins too close for a track to pass between them) a reserved stub and via, alternately outward and inward, kept only where a connection uses it. Default on (Step C9, plan item 15); `--no-escape-planner` turns it off. |
| `--escape-lanes`, `--no-escape-lanes` | off | Plan directional escape lanes for regular BGA arrays and ordered fan-outs for connectors. For a BGA with a pitch of 0.5 mm or less on both axes, the first pass uses the lanes as guides. If the planner finds at least two such lanes on one BGA, all connector lanes on the board also become guides. Other BGA arrays keep fixed lanes. Add `--allow-partial-vias` to include permitted blind vias and microvias in the BGA guides. The `escape_lanes` report marks each region with guides as `negotiable`. If a connector and a BGA share a net, check for `mixed_escape_rollback`. The router can discard the lane plan if no BGA has exits for half its routable pads. |
| `--allow-partial-vias` | off | Allow span-aware blind, buried, micro-via and via-in-pad routing when the board's padstacks permit partial spans (plan item 66). Default off so through-via routing stays unchanged. |
| `--bus-corridors` | off | Plan endpoint-clustered parallel bus corridors with middle-out routing order, neighbour attraction and pre-route stub layer swapping (plan item 70), emitting `bus_clusters_planned`, `bus_nets_guided` and `bus_stub_layer_swaps` in `--report`. |
| `--bus-lane-orders` | off | Try up to five orders across all buses (`default`, `middle-out`, `reversed`, `outside-in` and `pad-row-position`). Keep the best verified result. With at least eight copper layers and 162 active bus nets, the limit uses bus width and layer count (items 131 and 293). Write `bus_lane_orders` in `--report`. Do not use this option with `--portfolio` values above 1. |
| `--guide-layer LAYER` | | Parse KiCad `User.*` guide polylines (`User.Drawings`, `User.Comments`, `User.Eco1`, `User.Eco2`, `User.1`..`User.9`) from `--pcb-in` (repeatable; requires `--pcb-in`) and steer matched nets along those corridors, emitting `guide_polylines_applied` in `--report`. |
| `--guide-mode MODE` | `soft` | Corridor adherence mode for `--guide-layer` polylines: `soft` (penalise deviation outside the corridor) or `hard` (reject paths beyond the corridor hard limit). |
| `--qfn-escape` | off | Enable QFN under-pad and paired-channel escape parity (plan item 70). |
| `--autoroute` | off | Run the deterministic multi-stage `RoutingPlan` orchestrator (plan item 72) across the default whole-board stage sequence (`auto_planes` when `--auto-planes` or `--plane` is set, `escape`, `diff_pairs`, `route`, `length_match`, `cleanup_hygiene`, `verify`) graded by the stage improvement gate and rollback on regression. |
| `--seed-routing-plan` | | Make a version 1 draft from `--pcb-in board.kicad_pcb`. All items start as `pending`. The command prints JSON. To save the file, add `--output board.hr_floorplan.json`. To use the draft for routing, include `--input board.dsn` when you make it. |
| `--require-approved-plan FILE` | | Before a route, check each item against the PCB, obstacles and DSN export. Use the same `--pcb-in` and `--input` files as for the draft. Specify `--output board.ses`. Review the groups, corridors, via estimates and plane regions. Change only the `state` values in the JSON file. Each item must be `approved` or `locked`. A missing, `pending`, `rejected` or stale item stops the route. Make a new draft and review it again after an edit. The check permits the usual route. The draft does not force tracks or add copper. |
| `--plan FILE` | | Load and strictly validate a declarative `schema_version = 1` JSON routing plan (rejecting unknown keys or out-of-range values with the exact JSON path) and execute it via the multi-stage orchestrator. A route stage can set `track_targets` for minimum and nominal widths and clearances. The plan report gives each shortfall. |
| `--save-plan FILE` | | Atomically serialize the active `schema_version = 1` JSON routing plan to `FILE`. Works standalone without `--input` to export a template plan, or alongside `--input`, `--autoroute` or `--plan`. Never aliases an input or other output file. |
| `--plan-report FILE` | | Write the deterministic multi-stage plan execution JSON report (requires `--autoroute` or `--plan`; never aliases an input or other output file). |
| `--place MODE` | `off` | Run the closed-loop place-route-solve-verify driver over real copper on `--pcb-in` (plan item 49): `off` (default), `missing` (place only off-board unlocked parts), or `all` (place all unlocked parts). Writes the updated board to `--pcb-out` when set; reported temperatures are simulated. |
| `--reuse-layout FILE` | off | Use a reference board to place the unlocked parts of `--pcb-in` without routing. Use an unrouted target. The command writes the delta as JSON to stdout or `--place-report`. Use `--pcb-out` to save the result. |
| `--reuse-variant MODE` | `keep` | With `--reuse-layout`, keep legal reference poses (`keep`), move parts toward the reference before legalization (`pull`), or use only the target for placement (`ignore`). |
| `--floorplan-svg FILE` | | Draw the input board, functional regions, pin groups and bus net counts in an SVG file. Requires `--pcb-in`. Without `--place`, stop before placement. Use `--report FILE` for the region JSON in this mode. |
| `--no-floorplan-signals` | | Hide the pin groups and buses in `--floorplan-svg`. The report and placement stay the same. |
| `--floorplan-out FILE` | | Write the inferred blocks, keep-away, adjacency and part rules as an editable `schema_version = 1` JSON floorplan (plan item 347). Each block and rule carries a `source` (`user`, `kicad_group`, `sheet` or `inferred`), and no position or box comes from a movable part. Requires `--pcb-in` and `--place-weights inferred`. Without `--place`, stop before placement. Refuses to write if an active rule cannot be held without loss. |
| `--floorplan FILE` | | Use a `schema_version = 1` JSON floorplan with `--reuse-layout` or `--place`. Without a mode, `--floorplan-svg` or `--floorplan-out`, this option selects `--place missing`. It requires `--pcb-in` and conflicts with `--place off`. |
| `--check-heights FILE` | | Check the part heights on the board of `--pcb-in` against a JSON plan. Write JSON to standard output. |
| `--place-heights FILE` | | With `--place missing` or `--place all`, apply the height plan as a hard limit. |
| `--check-floorplan FILE` | | Measure each rule of a `schema_version = 1` JSON floorplan on the board of `--pcb-in` and write no board (plan item 346). Give each rule the state `met`, `not_met` or `not_checked`. Use `--report FILE` for the JSON. Exit code 3 shows that a hard rule is not met. Exit code 2 shows that a hard rule has no result. In these two cases, `ok` in the JSON is `false`. |
| `--rule-areas MODE` | `soft` | Use active KiCad placement rule areas (`sheet` including child sheets, `component_class`, and `group`) as block regions with their polygon and board side: `off`, `soft` (default), or `hard` (plan item 348). Explicit `--floorplan` blocks have priority. Reports duplicate sources, areas without matching parts, and undersized areas. |
| `--place-closure` | off | Try up to 64 changes after placement. Route each trial for one round. Check each result with KiCad 10.0.9. |
| `--closure-prior FILE` | none | Read initial trial and success counts for `--place-closure` from a JSON file. |
| `--decap-hold-mm N` | off | During placement, penalize the part of each decoupling pin span above N mm (0 to 1000). |
| `--decap-standoff-mm N` | 0 | Set the minimum span in mm. Specify `--decap-hold-mm` at or above this value. |
| `--place-rounds N` | 4 | Maximum bounded closed-loop place-route-verify correction rounds (`1..20`; requires `--place missing\|all` or `--floorplan`). |
| `--place-report FILE` | | Write the deterministic JSON report to `FILE` atomically. For `--reuse-layout`, the report gives the revision delta. For `--place-only`, it gives the placer JSON report. For `--place missing\|all` or `--floorplan`, it gives the closed-loop result with simulated temperatures. |
| `--placer-gpu` | off | Try eight grid starts with `--place missing\|all` or `--floorplan`. Use one routing round. Omit copper pours, automatic planes, time limits, `--place-only`, `--reuse-layout` and `--layout-templates`. |
| `--roles-from FILE` | | Compare the placed board in `--pcb-in` with this reference board. Use KiCad 10.0.9. The command writes JSON to standard output. Only `--place-weights` and `--threads` are optional. |
| `--place-only` | off | With `--place missing\|all` or `--floorplan`, run placement and legality checks without routing or thermal simulation. |
| `--stop-on-ignored-rule` | off | With `--pcb-in` and placement, routing or an audit, stop before the job if it does not apply a copper or placement rule of the `.kicad_dru` file in full. Without this option, the job writes a warning for each such rule. |
| `--bypass-loops FILE` | | With `--place missing\|all` or `--floorplan`, read `decoupling_loops` from a routing plan or a JSON file (plan item 205). On each legal placement, try each loop that sets `reserve_before_routing` and misses its limit. Keep the ordinary route if the trial fails a check. Do not use this option with `--place-only`. |
| `--place-weights MODE` | `inferred` | Use inferred weights and region rules. The `uniform` mode sets all weights to 1 and disables the inferred rules. For trials with `--place-only`, `equal` sets all weights to 1 and keeps the rules. The modes `half:ROLE` and `double:ROLE` change only the final weights of one role. Use `power_rail`, `ground_rail`, `switching_node`, `clock_or_high_speed`, `analog_or_rf`, `control_or_enable` or `digital_signal`. |
| `--layout-templates FILE` | | With `--place missing\|all` or `--floorplan`, read layout templates of IC datasheets (plan item 388). Find each IC and its supporting parts on the board by the part number, the pins and the nets. Place the parts as the datasheet suggests. The closed loop tries the suggested copper and checks clearance and connectivity. Run KiCad DRC on the result. The placement report gives the source, the parts, the deviations and the reason for each deviation. Make the file with `tools/part_data_fetch.py --layout-cache`. |
| `--place-crystals V` | `off` | With `on`, place each crystal and its load capacitors near the oscillator pins. |
| `--place-protection V` | `off` | With `on`, place each protection part near the connector pin. |
| `--place-series V` | `off` | With `on`, place each series termination resistor near the driver pin. |
| `--place-parallel V` | `off` | With `on`, place each parallel termination resistor near the receiver pin. |
| `--place-feedback V` | `off` | With `on`, place each feedback divider near the feedback pin. |
| `--place-decoupling V` | `off` | With `on`, `--place` puts each decoupling capacitor near one supply pin of one IC (items 328 and 376). The placer and the proximity audit also check reference and bias pins such as `VREF` and `VBIAS`. The placement report gives the pin, the distance, the limit and the reason for a missed limit. |
| `--place-designators V` | `on` | With `on` (default), `--place` moves the reference designator of each moved part to a free silkscreen position in one or two reading directions (plan item 337). It keeps the text size, skips locked or hidden designators, and lists each unplaced designator and dense group in the placement report. Use `off` to keep the designator offsets unchanged. |
| `--place-seed N` | `1` | Set the deterministic integer seed (`1..1000000000`) for `--place`. |
| `--region-switching-analog-mm N` | `8` | Set the soft gap from switching power to analog or RF. All four region gaps are engineering assumptions. Use inferred placement and 0 to 1000 mm. Zero disables one gap. A floorplan distance has priority. |
| `--region-linear-analog-mm N` | `5` | Set the soft gap from linear power to analog or RF, in mm. |
| `--region-switching-clock-mm N` | `5` | Set the soft gap from switching power to a clock or high-speed region, in mm. |
| `--region-digital-analog-mm N` | `5` | Set the soft gap from a digital or high-speed region to analog or RF, in mm. |
| `--place-gap-um N` | `250` | Set the minimum gap between two courtyards on one side for `--place` (`0..10000` µm). A larger `courtyard_clearance` or `physical_clearance` rule of the board applies. |
| `--placer-fast-legalize` | off | Skip blocked sites and stage trial moves in a private buffer during placement. The same gap and clearance rules apply. |
| `--place-grid-um N` | `250` | Set the grid for the part positions for `--place` (`1..10000` µm). |
| `--global-route`, `--no-global-route` | off | Run a capacity-constrained coarse global router before detailed negotiation (plan item 11), guiding detailed searches along adaptively widened corridors and re-planning conflicting nets on real occupancy once after pass 3. Opt-in: cuts expansions by ~41% on `video` with 5 fewer routed connections, while costing 3–9 connections on 2-layer `interf_u`. `--no-global-route` turns it off again. |
| `--c10-pad-recovery` | off | After cleanup, try local off-grid tracks on one layer. Then try short tracks and legal vias to a different layer. Keep the new copper only if it connects all pads on the net and passes the clearance check. The router keeps all previous copper. `--report` gives the cause for each net that stays open. |
| `--detour-retry` | off | Try two 45-degree paths on flagged nets after verification. Keep only a clean improvement. Requires verification. |
| `--detour-ratio` | 3 | Flag a connection if its track length divided by its pad-centre distance exceeds this limit. A zero distance gives a null ratio. |
| `--detour-vias` | 2 | Flag a connection if its via count exceeds this integer. Either limit can flag the path. Both limits allow zero. |
| `--no-cleanup` | | Skip the clean-up passes: rerouting each net that has vias, keeping the result only if it has fewer vias (or as many and less track) with no new conflicts, and pull-tight, which straightens wires into octilinear segments and 45° doglegs with exact clearance checks. |
| `--route-tidy` | off | Straighten pad entries after routing. The router checks clearance and connectivity at session resolution. It rejects changes to protected copper and edits that leave a new open track end. The report lists the disabled jog and via-pair passes. |
| `--taut-corridor` | off | Shorten single-ended routes with a taut path in a rule-aware corridor after verification. The router checks clearance and connectivity at session resolution and leaves matched lengths, differential pairs and protected nets unchanged. |
| `--tangent-paths` | off | Apply `--taut-corridor` and `--arc-fillets`. Try whole paths around round pads on connected nets. Both native arcs and session chords must pass clearance checks and reduce track length. |
| `--topological-cdt` | off | Try a planar route for two-pad nets. Check cut capacity and curved copper. Use `--pcb-out` for native arcs. Sessions use chords. |
| `--arc-fillets` | off | Replace eligible routed corners with tangent arcs after routing. The router checks exact arc clearance, board edges, keepouts, holes, connectivity and Specctra session chords, and leaves matched lengths, differential pairs and protected nets unchanged. Native `(arc ...)` tracks go to `--pcb-out`; chords with at most 0.5 µm error go to `--output` `.ses`. |
| `--prune-unroutable` | off | Plan item 87. Opt-in mid-negotiation solo-unroutable pruning and rip-up cascade cap: after 2 consecutive passes with unrouted connections, probes on a static-only board to mark proven solo-unroutable pads unreachable, caps whole-net rip-up cascades on failing nets by seeding their clean connections, and skips pruned nets in second chance, repair and clean-up second chance once every reachable connection is routed. |
| `--pass-rollback`, `--no-pass-rollback` | on | Plan item 87 & Decision 52. Mid-negotiation bad-pass explosion rollback and end-of-negotiation best-snapshot dual-settlement: tracks the best negotiation pass snapshot, cleanly rolls back `states` and occupancy maps if a pass triggers a severe conflict or unrouted explosion after pass 2 while retaining accumulated history penalties, and settles the best snapshot against the final pass at endgame keeping whichever conflict-free result routes more connections. Default on; `--no-pass-rollback` turns it off. |
| `--incremental`, `--no-incremental` | on when the DSN has wiring | Incremental routing. Existing copper (the DSN's `wiring`: the tracks and vias already on the board) joins the pads it touches, by exact geometry: those connections count as routed (`connections_existing` in the report), only the missing ones are routed, and a new connection may end anywhere on existing copper of its net. Existing copper is never moved. `--no-incremental` routes every connection again, with existing copper only as an obstacle (the behaviour of 0.1). Existing copper that breaks a clearance rule is kept and listed in the report (`existing_violations`). |
| `--only-nets LIST` | all nets | Route only these nets: comma-separated, repeatable, or `@FILE` with one name per line. The other nets keep their copper and are not touched (`nets_not_selected` in the report). |
| `--without-parts REFS` | | Compare routes with and without these terminals. Use exact references separated by commas or `@FILE` with one reference per line. Repeat as necessary. Write only JSON to stdout or `--report FILE.json`. |
| `--without-dnp` | | Exclude the parts marked DNP in `--pcb-in FILE.kicad_pcb` from the second run. Use the DSN from that board. Do not specify `--output` or `--pcb-out`. |
| `--only-parts REFS` | | Route only the nets with a pad on these parts (comma-separated, repeatable, or `@FILE`), e.g. the part just moved. Combines with `--only-nets`. |
| `--preroute FILE` | off | Check and lock manual paths and vias before routing. Use version 1 JSON as shown in docs/USER_GUIDE.md. |
| `--reroute-box NET@X0,Y0,X1,Y1` | off | Route only NET. Remove unlocked segments with both ends strictly inside the box and unlocked vias with centres strictly inside. Use increasing limits in DSN micrometres. |
| `--reroute-nets LIST` | | Remove these nets' existing copper and route them afresh (comma-separated, repeatable, or `@FILE`). They are routed even when `--only-nets` or `--only-parts` leave them out. |
| `--drop-dangling` | | Remove existing copper of the nets being routed that no longer reaches a pad, such as the tracks a moved part leaves behind: back from each loose end to the first junction (a pad, a pour of the net, or copper joining two or more others), and copper islands. The session leaves it out; the report lists it per net (`removed_copper`). |
| `--conflict-replay FILE` | off | Save the conflict locations for one DSN route without a time limit. Use a separate JSON file for offline review with `tools/conflict_replay.py`. The file holds up to 65,536 cells across 4,096 passes and identifies incomplete passes. It contains no session copper. |
| `--record-wave FILE` | | For developers of search kernels: write one wave of negotiation to a file. The file has the occupancy and history maps before the wave, each search, and the path, cost and expansions that the CPU found. The routes do not change. The file has no names or paths, but it does have the routes of the board: do not publish a wave of a private board. |
| `--wave-index N` | 1 | The wave that `--record-wave` writes, counted from 1. If the run has fewer waves, the command gives the number of waves and exits with 1. |
| `--replay-wave FILE` | | Run the searches of a recorded wave again on the CPU and compare each result with the file. Repeat the other options of the recorded run; only `--threads` can differ. The command writes no session. It exits with 0 if all results are the same, and with 1 if not. |
| `--profile-searches N` | 0 | List the N A* searches that expanded the most nodes (net, phase, window, path length, corridor or not) on stderr and in the `--report` JSON. The report always has the per-phase profile (`phases`: wall time, expansions, searches, coarse expansions, for negotiation passes batch accounting, and `repeats`: failed searches, searches asked before, and fallback searches skipped as known to fail) and the work outside A* (`work`); `-v` prints both as a table. See `docs/PERFORMANCE.md` in the repository. |
| `--profile-budget` | | Include the shared expansion limit, cumulative charges at entry and exit, and per-net budget decisions for second chance, repair and cleanup second chance in the JSON report. Each admitted pass or repair attempt can spend beyond its opening balance. |
| `--profile-residual` | off | Include the endgame trace, clean-up eligibility, commits and rollbacks, and existing speculation crew cancellation and final wait in the report. With `--large-pages`, report each replica’s named page-array high-water bytes. |
| `--profile-endgame` | off | Record each serial endgame selection in `phases[].endgame_attempts` in the report. Each row gives the net index, seed availability, the route-call nanoseconds and expansions for the seeded and whole-net branches (null if skipped), the state kept, and the seed-launch to fallback-launch nanoseconds when both calls ran. Array order is selection order. |
| `--stage-hashes` | | Add copper and live airline hashes to `--report` at each route stage. This uses the viewer without opening a server. Off by default. |
| `--profile-nets` | | Record every net routed in every negotiation pass in the `--report` JSON (`phases[].nets`: its place in the pass's order, its batch, its search window in grid cells, its A* expansions, whether what it routed stayed inside its window). `tools/ready_set.py` reads them to say how many nets could be routed at once under another rule of scheduling (plan item 27). Routes the same. |
| `--profile-corridors` | | Record each negotiation pass's search corridors, padded by the net's clearance margin, in the `--report` JSON (`phases[].corridors`: expansions in coarse corridors, sub-board windows and full-board fallbacks, peak single-cell expansion load, and 8-worker disjoint-corridor schedule spans, concurrent expansion counts and an oracle ceiling; plan item 12). Routes nothing differently. |
| `--count-cost-first` | | Count the legality tests of the A* loop (cell, disk, exact, cached edge) that a cost test placed before them would skip, in `-v` and in the `--report` JSON (`work.legality`). A measurement for a possible optimisation: it routes nothing differently, and costs a few loads per neighbour while on. |
| `--wave-occupancy-bound` | off | CPU diagnostic. Before each negotiation wave, tabulate static disk blockers and frozen occupancy for padded classes. The CPU corrects own copper. In `--report`, each phase's `table_bounds` gives peak payload bytes, build seconds and seconds excluding the build. |
| `--static-distance-bound` | off | CPU diagnostic for ordinary floating-point search. Run full-grid reverse Dijkstra to the current goals before each negotiation search. This can change routes and is expensive. Compare negotiation expansions with the default. The report gives cumulative table payload bytes and summed worker build seconds (overlap is possible). |
| `--count-target-failures` | | On each failed search, flood backwards from the target inside the same window (capped at 100,001 cells; checks static/hard-occupancy, corridor, forbid, own-via and BFS-tree via spacing) and count how many failures end within 1k, 10k and 100k cells (`work.target_failures` in `-v` and `--report`). Measurement option (plan item 33): routes nothing differently. |
| `--pin-order ORDER` | `prim` | Measurement option (plan item 33): order in which a net's pads join its growing tree: `prim` (nearest first, default), `farthest` (farthest first), or `dsn` (the order in the DSN). |
| `--diff-staggered-crossover` | off | Allow a joint `diff_pairs` stage in `--plan` to cross a mirrored pair with two staggered vias. Supply `--pcb-in` and `--pcb-out`. Keep the pin assignments and the direction of travel. The crossover requires continuous reference copper. |
| `--diff-escape-guard` | off | After a `diff_pairs` stage routes and locks differential pairs, run a bounded deterministic escape-trap probe on adjacent unrouted non-pair pads, re-route only affected pairs outside deterministic guard halos (up to 3 outer passes, rolling back atomically on any invariant failure or regression), leave routes untouched when 0 pads are trapped, and verify pad-center + via-barrel length invariance within 1 um across `.kicad_pcb` write-back and reload. Reports `diff_escape_guard` telemetry in `--report` and `--plan-report`. |
| `--tune-diff-pair NAME` | | Adjust the skew of a pair on a native board. Use `--output` to save the board and `--report` to save the JSON report. |
| `--pin-swap REF:PAD,PAD` | | Permit swaps only within the specified group on a native board. Repeat for each group. Use `--output` to save the board. The JSON report gives the pin changes. |
| `--swap-contract FILE` | | Read the permitted swaps of pins, channels and differential pairs from a JSON contract. Use it with `--input board.kicad_pcb` and `--swap-permutation`, `--swap-channels`, `--swap-bus-pins` or `--swap-pairs`. |
| `--swap-permutation FILE` | | Check the moves in this JSON file against `--swap-contract`. The JSON on stdout or in `--report` gives the moves, the inverse and the net changes, or each refusal. |
| `--swap-channels` | | Select or apply complete-channel swaps from `--swap-contract` on a native board (item 259). Keep shared pins and unequal channels fixed. Use `--output` to write the verified board and `--report` for JSON. |
| `--swap-bus-pins GROUP` | off | On an unrouted native board, match one group of 2 to 512 pins from `--swap-contract` and try two-pin exchanges. Keep only an assignment that routes more connections and loses none. Use `--threads` to run independent trials, `--output` for the pad changes and `--swap-change-record` for their inverse. |
| `--swap-pairs GROUP` | | Route two assignments of the differential pairs in one contract group (item 261). Select the assignment with fewer open connections, then less total absolute skew. For a group of two pairs, the default proposal exchanges the pairs. Use `--swap-permutation` for other proposals. The output board contains only the selected pad changes. |
| `--swap-change-record FILE` | | Write the forward and inverse changes for KiCad 10.0.9 to a JSON file (item 260). Use `--swap-contract` with `--swap-permutation`, `--swap-bus-pins` or `--swap-pairs`. Add `--output swapped.kicad_pcb` to write the board. |
| `--apply-swap-record FILE` | | Apply the forward swap in change record `FILE` to `--input board.kicad_pcb` and write `--output new.kicad_pcb` (item 260). |
| `--revert-swap-record FILE` | | Apply the inverse swap in change record `FILE` to `--input board.kicad_pcb` and write `--output new.kicad_pcb` to restore the initial pad nets (item 260). |
| `--compare-schematic-netlist FILE` | | Compare a KiCad schematic netlist (`.net` from `kicad-cli sch export netlist --format kicadsexpr`) against `--input board.kicad_pcb` and report each pin or net difference (item 260). |
| `--swap-was-is FILE` | | Emit a Specctra `(was_is (pins ...))` block in the routed `.ses` file from an accepted swap change record, swap record, or permutation JSON file (item 260). |
| `--preflight` | | Check a native board and its rules. Write all faults to stdout or `--report` as JSON. |
| `--infer-currents` | | Calculate currents and power from a native board. Write JSON to stdout or `--report`. |
| `--part-data CACHE` | | Find the parts of a native board in a local JSON cache. With `--input`, write matches and missing keys to stdout or `--report`. With `--pcb-in` and `--audit-board` or `--passive-ratings`, supply the cached ratings to the board audit. |
| `--board-facts [--] FILE` | | Print a stable summary of a KiCad board for Git. Use this option alone. |
| `--list-diff-pairs [--] FILE` | | Print all net names, explicit pairs and name matches as JSON. Use this option alone. Use `python3 tools/check_diff_pairs.py FILE --router build/hyperroute` for the KiCad 10.0.9 check. |
| `--inspect-diff-pair NAME` | | Read-only inspection of one declared differential pair on a native `.kicad_pcb` (`--input board.kicad_pcb`; plan item 58). Never modifies the board and writes versioned JSON (`schema_version: 1`, explicit units) with leg lengths, signed end-to-end and peak local mismatch, uncoupled runs, estimated or calibrated delay skew, differential impedance profile, reference-copper gaps, and return-via checks to stdout or `--report FILE`. |
| `--inspect-channel SPEC` | | Check a differential channel on the board from `--input` (item 189). With `--plan FILE`, give a channel name or `all`. Without a plan, give the path to a channel JSON file. The command sends JSON to standard output or `--report FILE`. It does not change the board. |
| `--certify-gerber-netlist MANIFEST` | off | Check the Gerber copper against the schematic pins. Write the certificate to standard output. See [Gerber certificate](#gerber-certificate). |
| `--inspect-gerber PATH` | | Read a Gerber and drill folder or job/manifest file (plan item 147) without loading a design netlist. Write physical surviving copper islands, plated drill contacts, connected groups, registration issues and X2/X3 attribute conflicts as versioned JSON (`schema_version: 1`) to stdout or `--report FILE`. |
| `--check-apertures BOARD.kicad_pcb` | off | With `--inspect-gerber DIR`, compare both mask and paste faces with the native pads and vias. Use KiCad 10.0.9 X2 plots with the board origin. Read the JSON on stdout. Exit 0 means agreement, 2 means unknown and 3 means a difference. |
| `--inspect-gerber-html FILE.html` | off | With `--inspect-gerber PATH`, write a local page for a plot folder, a release package or a ZIP file. Keep the page outside the input folder. A partial page has a red banner and exit code 1. |
| `--gerber-audit FILE.json` | off | With `--inspect-gerber-html`, show the results from `tools/fab_output_check.py` on the plots. Use the same files and origin for both commands. |
| `--match-lengths FILE` | | Opt-in single-ended length matching and bus/group delay matching on a native `.kicad_pcb` (plan item 69). Generates exact-clearance-verified multi-run 45° trombone meanders, marks tuned segments `(locked yes)` with lossless protection metadata, writes the tuned board to `--output FILE` (when provided; never overwrites the input), and emits a structured versioned JSON report to `--length-report FILE` (or stdout). Default routing is unchanged unless requested. |
| `--time-matching` | off | With `--match-lengths`: match end-to-end propagation delay in picoseconds instead of physical length, distinguishing outer microstrip vs inner stripline from the board stackup, plus via-barrel delay and per-pad `die_length`/`die_delay`. |
| `--length-group SPEC` | auto + profiles | With `--match-lengths`: define a matching group (repeatable): `auto` (DDR2–DDR5 / LPDDR4/5 byte lanes, clock pairs, and addr/cmd), `profiles` (KiCad 10 `.kicad_pro` tuning profiles), `NAME:PAT1,PAT2[;tol=Nmm\|Nps][;target=Nmm\|Nps][;pair=P]`, or `@FILE.json`. |
| `--length-report FILE` | | With `--match-lengths`: write the structured versioned JSON length/delay matching report to `FILE` (never aliasing the input or output file). |
| `--cross-format-report FILE` | | Inspect `--input` (`.kicad_pcb`, `.dsn`, `.PcbDoc`, `.PrjPcb`, `.brd`, or `.gbrjob`). The contents of a `.brd` file select EAGLE XML or Allegro binary. Eligible boards get routing, verification and lossless `.ses` round-trip checks. Write JSON to `FILE` or `-` for stdout. See `docs/CROSS_FORMAT.md` in the repository. |
| `--input-supplement FILE` | | With `--cross-format-report`: attach a declared Gerber JSON design supplement or Allegro Extracta tabular report. The tool checks pinned SHA-256 digests and rejects stale files. |
| `--truth-manifest FILE` | | With `--cross-format-report`: compare canonical extracted facts against an independent expected-truth JSON manifest at source resolution. |
| `--lint-schematic FILE.kicad_sch` | | Check one sheet without KiCad. The JSON report gives each code, object, related object and position in mm. |
| `--preflight-schematic-plan FILE.json` | | Check a block plan in memory. Add `--sch-out FILE.kicad_sch` to write the sheet only if all checks pass. |
| `--text-collisions FILE` | | Check a root `.kicad_sch` or a `.kicad_pcb` without edits. JSON on stdout or in `--report FILE` identifies each pair and includes its SVG image. A collision or unavailable data gives a nonzero exit. |
| `--sch-create FILE` | | Create deterministic KiCad 10 `.kicad_sch` files from a `schema_version = 1` JSON specification (plan item 400). Writes files into `--sch-out DIR` and a JSON summary to `--report FILE` or stdout. |
| `--sch-edit FILE` | | Apply repeatable byte-span edits from a `schema_version = 1` JSON file to `--sch-in FILE.kicad_sch` while keeping untouched UUIDs, coordinates and formatting unchanged. |
| `--sch-in FILE` | | Root `.kicad_sch` input file for `--sch-edit` or `--sch-sync`. |
| `--sch-out PATH` | | Output directory for `--sch-create` or multi-sheet operations, or output `.kicad_sch` file for single-sheet `--sch-edit`. |
| `--sch-sync DIR` | | Synchronize `--sch-in` and `--pcb-in`: `forward` updates netlists, footprint references, values and pad nets in `--pcb-out` while preserving existing placement and copper; `backward` updates schematic symbols and renamed net labels in `--sch-out` (or in place). Reports every added, removed or modified net and footprint as JSON. |
| `--gen-footprint SPEC` | | Generate an IPC-7351 KiCad 10 `.kicad_mod` footprint from a JSON specification file or built-in preset name (`0201`–`2512`, `SOT-23`, `SOT-223`, `SOIC-8`, `TSSOP-16`, `LQFP-32`, `QFN-24`, `DFN-8`, `BGA-64`, `THT-Radial-5mm`, `THT-Axial-10mm`, `PinHeader-1x4`, `PinHeader-2x5`). Write the footprint to `--output` and optional JSON metrics to `--report` or standard output. |
| `--package-3d` | off | Use with `--gen-footprint` to write a STEP model and a GLB mesh beside the footprint. Put the STEP file in the KiCad project directory. |
| `--ipc-density LEVEL` | `nominal` | Set the IPC-7351 density level (`least`, `nominal`, or `most`) for `--gen-footprint`. |
| `--fdtd-extract FILE` | | Compare a native board with a straight control. See [Discontinuity extraction](#discontinuity-extraction). |
| `--em-cutout FILE` | off | Read a JSON request for a local 3D EM cutout from `--pcb-in`. Write the version 1 package to `--report FILE` or stdout. Use `--report-html FILE` for the offline viewer. |
| `--extract-pex FILE` | | Extract post-layout parasitic R, L and C networks from `--pcb-in` or `--input` (`.kicad_pcb`) to a deterministic SPICE `.subckt` file (plan item 403). Writes the JSON manifest to `--report FILE` or stdout. |
| `--pex-fmax-mhz N` | `1000` | With `--extract-pex`: set the maximum frequency in MHz for `<= lambda / 20` mesh partitioning and skin-effect resistance. |
| `--pex-nets LIST` | all non-reference nets | With `--extract-pex`: restrict extraction to matching net names or globs (comma-separated, repeatable, or `@FILE`). |
| `--pex-reduce-r-ohm N` | `0` (off) | With `--extract-pex`: opt-in passive RC reduction that shorts internal series resistors below `N` ohm while conserving total capacitance. |
| `--pex-reduce-tau-ps N` | `0` (off) | With `--extract-pex`: opt-in passive RC reduction that collapses internal RC nodes with time constant below `N` ps while conserving total capacitance. |
| `--pex-no-coupling` | off | With `--extract-pex`: omit mutual inductance (`K`) and mutual coupling capacitance (`CC`). |
| `--spice FILE` | off | Run one analysis. Use `.op`, `.dc`, `.ac`, `.tran` or `.noise`. Only ngspice supports `.sp`, `.pz` and `.disto`. Write JSON to `--report` or stdout. See docs/USER_GUIDE.md for models, ports and limits. |
| `--spice-max-points N` | 200000 | Limit the waveform rows. Keep each probe's minimum and maximum in each bin. |
| `--spice-tune SPEC` | off | Search `ref,series,min,max,metric,node,target` with E12, E24 or E96. |
| `--sim-triage FILE` | off | Select a simulation method and estimate serial sweep costs. With `--pcb-in BOARD`, FILE is the JSON request. Otherwise FILE is the board and standard input supplies the request. Append `text` (default), `json` or `html`. See `--sim-triage --help` for the fields. |
| `--lint-spice-model FILE` | off | Check a local model alone. Record the source and SHA-256 in `FILE.source.json`. |
| `--spice-engine NAME` | `native` | Select the native CPU solver, `ngspice` or `xyce`. The external solvers use PATH. Install Xyce for `.op`, `.dc`, `.ac` and `.tran` comparisons. |
| `--spice-schematic FILE` | | Read components and nets from a root KiCad schematic for `--spice`. |
| `--spice-pex FILE` | | Connect the ports from `--extract-pex` to schematic pins or deck nodes for `--spice`. |
| `--spice-ibis FILE` | | Use a local IBIS file with `--spice-pex` and native `.tran`. Specify the port, component, pin, model and corner on each `.ibis` card. |
| `--audit-land-patterns DIR` | off | Check `--pcb-in` against reviewed JSON drawings. Use `--report` for JSON or `--report-html` for the pad map. Add `--pcb-out` to route. See docs/AUDIT_COVERAGE.md for the file format. |
| `--trusted-brands FILE` | none | Supply the JSON manufacturer list for `--audit-land-patterns`. |
| `--strict-land-patterns` | off | Stop before routing if a footprint lacks a verified match. Return exit code 3. |
| `--audit-cuts` | off | Check saved copper with `--pcb-in` or `--input`. Omit the output to skip routing. With a route output, check the final copper. Read `cut_audit` in `--report` or on stdout. Board samples are advisory. A partial audit lists the number of unsupported shapes. |
| `--cut-max-gap-mm N` | 2.0 | Set the maximum gap between pad or via edges for `--audit-cuts`, in mm (0 to 1000). |
| `--report FILE` | | JSON summary: build `version` and `commit`, counts, unrouted nets, notes, and `unrouted_details`, which says per net how many connections are missing and why, pad by pad (no legal grid terminal, boxed in, dropped or removed in the endgame, time limit, no room left by other nets, verifier). `-v` prints the same reasons on stderr. Each phase gives `memory` (process peak and array capacities in bytes) and `connection_attempts` (a histogram for the endgame, second chance and repair phases, `null` for the others). The grid is `grid_um`, `grid_nx` and `grid_ny` (cells per layer). `connections_not_attempted` and `pins_not_found` (each a net and the pin reference) are the connections of the DSN that the counts above leave out because a pin was not found. It also gives the work done, `expansions` and `searches` (A* node expansions and searches over the whole run: the same on any machine and for any `--threads`), and `stopped_early` (true when the time limit or a cancel cut work short, so the run depends on timing). |
| `--check-ses-target TARGET` | | Read-only check of a Specctra `.ses` file (`--input`) against the documented import feature list for `altium` or `allegro`. Write the JSON report to `--report` or stdout. Exit `0` when no unsupported feature is found, or `3` when the target import drops, alters, or rejects a feature. See `docs/USER_GUIDE.md` in the repository. |
| `--report FILE` | | JSON summary: counts, unrouted nets, notes, and `unrouted_details`, which says per net how many connections are missing and why, pad by pad (no legal grid terminal, boxed in, dropped or removed in the endgame, time limit, no room left by other nets, verifier). `-v` prints the same reasons on stderr. Each phase gives `memory` (process peak and array capacities in bytes) and `connection_attempts` (a histogram for the endgame, second chance and repair phases, `null` for the others). The grid is `grid_um`, `grid_nx` and `grid_ny` (cells per layer). `connections_not_attempted` and `pins_not_found` (each a net and the pin reference) are the connections of the DSN that the counts above leave out because a pin was not found. It also gives the work done, `expansions` and `searches` (A* node expansions and searches over the whole run: the same on any machine and for any `--threads`), and `stopped_early` (true when the time limit or a cancel cut work short, so the run depends on timing). |
| `-v`, `--verbose` | | Progress and warnings on stderr. |
| `-h`, `--help` | | Print the options and exit. |
| `--job-file FILE` | | Run one UTF-8 `kr.job.v1` request. Use this option alone. |
| `--ai-npus` | | List local AMD and Intel neural accelerators, driver access and firmware as JSON. Runs alone and loads no model or execution provider. Qualification requires an approved local runtime and CPU comparison. |
| `--version` | | Print the version on the first line and the build commit on the second line, then exit. |
| `--doctor[=json]` | | Check the local environment. Use this option alone. Use `--doctor=json` for JSON on standard output. |

Each `--doctor` line gives a status, a capability and a reason.
`ok` means that the check passed. `info` gives details about an optional feature.
`fail` means that the CPU router could not allocate 4096 bytes of ordinary memory.
The command does not open a board, write files, start KiCad or contact a server.

For a separate check of the IPC plugin calls, run
`python tools/check_kipy.py --python "<plugin Python executable>"` from the source directory.
The JSON report lists the `kicad-python` version and the problems for each action.
This check does not connect to KiCad.

| Exit code | Result |
|---|---|
| `0` | The route, audit or required environment check passed. A fabrication tier requires an additional KiCad check. |
| `2` | The route or audit is incomplete. Possible causes include a missing pin or an incomplete KiCad check. |
| `3` | The audit or a rule check failed. By default the CLI keeps the output for inspection. |
| `1` | An input or run-time error stopped the command. Only `--report` is written on failure. It lists any outputs already completed. |
| `64` | The command line is incorrect. |
| `4` | The DC simulation failed. Check the board, case file and solver message. |

With `--reuse-layout`, a placement error writes a delta and leaves the output board unchanged.

With `--require-complete`, use the route files only after exit code 0. On failure, old files can still exist.
The report lists the required pad groups and exclusions in `notes`.
`complete_route_verified` gives the result of the checks before the file writes.

A pad that is not wholly inside the board outline is **off the board**: outside it, across it
(a pad that touches or crosses the outline could not be manufactured), or in a cut-out. Nothing
is routed to such a pad and its connections are not counted, so a board with every pad on the
board joined is complete and exits `0`. It is never silent: the summary says `routed 160/160
connections (40 off the board, not counted: 44 pads not wholly inside the outline)`, each pad
has a note, and the report has `connections_off_board` and `off_board_pads` (the pad, its net
and why). A board with no outline has no pad off it.

The route stage of a `--plan` file accepts an optional `clearance_scale` in `params`.
The factor must be finite and at least 1. For example, 1.5 increases a 200 µm net rule to
300 µm for that stage. The increase stops at 500 µm. Larger rules stay in force.
Omit the key to use the original clearance.

The routing report includes `detours.connections`. Each row gives the pad names and
indices, `routed_mm`, `airline_mm`, `ratio`, `vias` and `flagged`. The router selects
a minimum spanning tree of pad centres and finds the shortest direct copper path
for each pair. A missing path gives null length, ratio and via count. The audit
excludes zones. Copper inside a pad can make the ratio less than one.

Use `python tools/compare_routes.py A.kicad_pcb B.kicad_pcb --detours --json paths.json`
to compare two boards. The JSON file includes every pair. Markdown shows flagged
pairs first. Use `--detour-ratio` and `--detour-vias` to change the limits in either tool.
The limits come from the designer survey in `bench/sweeps/2026-12-19_item120-detours`.

The routing report (`--report`) compares each new track segment with foreign copper on the same layer.
For each pair, it divides the gap between copper edges by the applicable positive clearance rule.
`clearance_min_ratio` is the smallest of these ratios.
`tight_segment_share` is the fraction of applicable segments with a ratio of 1.10 or less.
Both values have no units. Both are `null` if no pair qualifies.

If a net in the DSN names a pin that no placed part has, the rest of the board is still routed
and the session written, and the run says so every time: a line after the summary
(`1 more connection not attempted: 1 pin in the DSN not found`), a `pin not found: net ...: pin
...` line for each on stderr, `connections_not_attempted` and `pins_not_found` in the report,
and exit code `2`, whichever nets the run was asked to route. The counts of routed connections
are of the pads the router was given, so they do not include such a connection.

### Schematic block plans

Run `hyperroute --preflight-schematic-plan pair.json --sch-out pair.kicad_sch`.
Omit `--sch-out` to check the plan without a write. A finding gives a nonzero exit.
An invalid key stops the check. The error message gives the key name.

```json
{
  "project":"pair",
  "blocks":[
    {"name":"input","origin":[40,40],
     "symbols":[{"ref":"R1","lib_id":"Device:R","at":[0,0]}],
     "wires":[{"from":[-10,3],"to":[0,3]},{"from":[0,-3],"to":[20,-3]},{"from":[0,3],"to":[20,3]}],
     "labels":[{"text":"TOP","at":[0,-3]},{"text":"BOT","at":[-10,3]}]},
    {"name":"load","origin":[60,40],
     "symbols":[{"ref":"R2","lib_id":"Device:R","at":[0,0]}]}
  ],
  "expected_nets":{"TOP":["R1.1","R2.1"],"BOT":["R1.2","R2.2"]}
}
```

Use a unique name for each block and a unique reference for each symbol.
Each grid step is 1.27 mm (50 mil). Give the block origin in integer steps
from the top left of the sheet. Give each position in the block in integer
steps from that origin. Positive Y goes down. Use the built-in symbols or
give a `lib_symbols` array in the `--sch-create` format. Library dimensions
stay in mm. A symbol can also have a `value`, an `angle` of 0, 90, 180 or
270 degrees and a `mirror` of `x` or `y`. Use `"junctions":[{"at":[x,y]}]`
for wire junctions. The default paper is A4. Set `paper` to change it.
The project name is optional.

Give each net one label or power name. List all component pins as
`REF.NUMBER` in `expected_nets`. Omit power symbols and flags from the pin
lists. Use an empty object for a plan with only power symbols. The check
compares the exact pin sets. It checks output conflicts and the need for
a power flag on each connected net.

The checks use symbol and text bounds, a 10 mm sheet margin and a
108 mm by 32 mm title area at the bottom right. They do not read custom
drawing sheets. The checks apply to one sheet at a time. Run KiCad ERC
on the full project to check connections between sheets and library data.

### Fabrication tiers

The CLI keeps the original project rules. The report lists the selected nets in
`escalated_nets`. The `escalation_report` also includes changes that the router did
not use. The `rule_checks` object identifies the selected rules and the internal errors.
The plan report and the audit verdict include the same object.

A saved plan keeps the tier and the protected classes. A tier requires one active route stage.
The CLI rejects a tier that conflicts with the saved plan.
The plan must specify a tier by name. The CLI rejects automatic selection and project writeback.

A tier request requires a separate KiCad check, even if the router kept the strict result.
The CLI writes the session for inspection. It returns 3 for a rule failure or 2 for an
incomplete check. The CLI cannot certify native KiCad DRC.

Run a tier trial against the original project rules and read `fab_check` in the JSON.

```bash
python3 tools/bench.py bench/corpus/krt/cap_chain.kicad_pcb --router build/hyperroute --json tier.json -- --fab-tier standard
```

A new KiCad error or a class width error always fails the check.
A complete route with a legal size change has the verdict `complete-escalated`.
The benchmark returns 0 only if all requested tier checks pass and all connections are complete.

### Things KiCad leaves out of the DSN

KiCad's DSN export omits a few things the router needs to respect. `tools/kicad_roundtrip.py`
handles them for you (it is also the benchmark harness):

- **Copper text/graphics and solder-mask openings** are not exported. The harness turns them
  into temporary keepouts before export and removes them after import.
- **Every rule area is exported as a full routing keepout**, even placement-only areas and
  areas that forbid only tracks or only vias. The harness drops rule areas that forbid neither.
  It writes those that forbid one of the two into the DSN as `wire_keepout` or `via_keepout`
  itself, so vias can still pass a track-only area. The stripped board keeps them all for DRC.
- **Edge, hole and minimum clearances** live in the `.kicad_pro`; the harness passes them as
  options.
- **Copper pours** are removed before routing by default, and their nets are routed as tracks.
  With `--keep-pours` the harness keeps them instead, passes their nets to the router as
  `--skip-net`, and refills zones before DRC. KiCad exports the pours as DSN `plane`s, and
  the router gives each pad of a skipped pour net that has no copper on a pour layer a short
  stub and a via into the pour (`--plane-fanout-um`). On StickHub this cuts the unconnected
  pads from 34 to 31 (+5V: 21 to 13), at the cost of two signal connections. Pads on the pour
  layer that our tracks cut off from the pour stay unconnected (pic_programmer: 2 GND pads), and
  through-hole pads can end up with starved thermal reliefs where tracks crowd them
  (interf_u: 4).

```bash
python3 tools/kicad_roundtrip.py run my_board.kicad_pcb out/ build/hyperroute
```

The command writes a routed copy (`out/my_board.routed.kicad_pcb`) and KiCad DRC reports.
It keeps the original board intact. The harness needs `kicad-cli`.
For ERC on sheets outside the project, add `--erc-sheet-root DIR` after the router name.
The tool copies sheets only from the project folder and the specified folder.
It uses the Python reader if it cannot import `pcbnew`.
Use `--no-swig` before `run` to select the Python reader.
The native and Python readers refuse board versions after `20260206`.
For a KiCad 11 release candidate file, use its `kicad-cli pcb downgrade --target 10.0 -o copy.kicad_pcb original.kicad_pcb`.
Check the copy before use. The project still requires KiCad 10.0.9.

## TDR profile for a routed xSignal

Select a named xSignal on the board or in an xSignal file.
Supply one request for each edge specification.

```text
hyperroute --pcb-in board.kicad_pcb --xsignals paths.json --tdr-net tdr.json
```

This example uses a single-ended path and a 15 ps Gaussian edge.

```json
{
  "schema_version": 1, "name": "CLK", "planes": ["B.Cu"],
  "material_reference_hz": 1000000000, "reference_ohm": 50, "load_ohm": 50,
  "shape": "gaussian", "levels": "10-90", "rise_ps": 15,
  "velocity_uncertainty_fraction": 0.05
}
```

Use the frequency of the dielectric data on a plain KiCad board.
Specify the return planes adjacent to each signal layer.
For a differential pair, select one member.
Use differential impedances for the reference and the load.

Select `gaussian` or `raised_cosine`.
Set `levels` to `10-90` or `20-80`.
The filter multiplies a 20–80% rise time by 1.52 for the equivalent 10–90% edge.

To add local models, supply a `blocks` array.
Use one object per UUID on the selected path.
For example, use `{"uuid":"PAD_UUID","shunt_pf":0.35}` for a pad.
For a plane slot, use `{"uuid":"TRACK_UUID","offset_mm":9.75,"slot_mm":0.5,"series_nh":0.8}`.

Measure the offset from the start of the track in the direction of travel.
Supply the inductance of the slot.
For a via stub, supply `open_stub_ps`.
For a fixture, supply `fixture` with a local `.s2p` or differential `.s4p` file name.

For a calibrated capture, add `"capture":"scope.csv","plane_offset_ps":5` to the request.
Use `time_ps,z_ohm` for a TDR capture at the specified edge.
Use `ghz,s11_re,s11_im` for S11 data from DC.
Use the same impedance reference as the model.
The inspector subtracts the time offset and resolves relative paths from the request folder.

In **All Options**, select **TDR request** under `Length & Delay Matching`.
Select **Named xSignals JSON** for external paths.
Open the local board.
Expand **TDR** in the inspector.
Select **Load TDR**.

Select a point on the graph or move the slider.
Select **Center on echo** to show the location on the active layer.

The distance error shows the velocity uncertainty.
The resolution shows the width of one cell.
A null measurement means that the capture has no data at that time.

## Gerber certificate

Run `hyperroute --certify-gerber-netlist MANIFEST`. Save standard output as JSON.
The exit codes are 0 for `certified`, 3 for `failed` and 2 for `inconclusive`.
Use a separate text manifest. For example, this manifest specifies two copper
layers, through holes and two schematic pins on one net.

```text
layer front.gbr
layer back.gbr
pth plated.drl
npth holes.drl
pin 1 1000000 2000000 J1 1 GND
pin 2 3000000 2000000 U1 4 GND
```

Put all files in the manifest folder. List all copper layers from top to bottom.
Then list the drill files, if applicable. Use `pth` for plated holes, `npth`
for unplated holes and `mixed` for a file that gives a plating attribute
(`TA.AperFunction`) for each tool. For a blind or buried hole, give the first
and last copper layer numbers after the file name, as in `pth vias.drl 1 2`,
or specify them in the drill file. Without a span the drill passes through
the board. The manifest, `TF.FileFunction`, `TYPE`, `DRILL_SPAN` and tool
attributes must agree. A conflict gives `inconclusive`.

Each pin line gives the layer number
(start at 1), X and Y in integer nm, component, pin number and schematic net.
Use one unique point on the pad copper for each pin. Keep the plot origin and
axis directions. Supply the complete schematic pin list independently of the
plot. The check compares the connectivity of these pins. It cannot detect a
missing entry in the manifest. X2 pin attributes also identify pin swaps.
Use `tie J1 1 2` only for a specified net tie. Only copper with the component
attribute and no pin attribute can connect the two pads of that component.

Use metric absolute plots with six decimal places, round draws, round,
rectangular or oblong flashes, and convex regions. Use decimal metric drill
coordinates. Use G85 or one straight G00/M15/G01/M16 route for a slot.
For a negative plane, put
`outline xmin ymin xmax ymax` in nm before the first layer. Use a rectangular
board only for this operation. The coordinate limit is ±500000000 nm.
Use whole nm for radii. The limits are 512 pins and 2048 atoms per bound.
An unsupported operation, such as an arc or an aperture macro, or a contact
without an exact proof gives `inconclusive`. A round clear stroke removes
its outer box from the minimum copper and an inner rectangle from the maximum
copper. The two results must agree. Use exact cuts for net ties.

Run `python tools/verify_gerber_netlist.py REPORT.json` to check the evidence.
For a board with drill files, add `--manifest MANIFEST`. The checker reads
the original drill files and checks the tool, plating, span and coordinates
against the report. It checks each barrel in both copper bounds. It uses the
plot atoms and pins from the report. It returns 0 for a valid proof of success
or failure, and 2 for an invalid or inconclusive report. In each bound, `C` gives a contact in nm,
`T` gives a possible local tie contact, and `S` gives a separating normal.
For other groups, different layers or disjoint coordinate intervals give the
separation. Faults give the two pin indices and their coordinates in nm.

## Interval checks

Use `hyperroute --verify-intervals checks.json` to check independent tolerances.
The file must contain a nonempty JSON array. Use signed 64-bit integers.
Each range `[lo,hi]` includes both limits. You can repeat or omit any type of check.

```json
[
  {"kind":"divider","vin":[4900,5100],"r1":[990,1010],"r2":[990,1010],"limits":[0,3300]},
  {"kind":"impedance","width":120,"etch":10,"table":[[100,55],[120,50],[140,46]],"limits":[45,55]},
  {"kind":"timing","a":[[10,11],[5,6]],"b":[[10,10],[5,6]],"limits":[45,70],"skew":[-10,16]},
  {"kind":"junction","ta":[20000,30000],"vin":[4900,5100],"vout":[3200,3400],"load":[90,110],"theta":[35,45],"max":85000},
  {"kind":"dimensions","terms":[[98,102],[-12,-8]],"limits":[86,94]},
  {"kind":"slot","x":[0,2],"y":[0,10],"a":[-3,4],"b":[5,4],"thickness":5,"minimum":13},
  {"kind":"rail","source":0,"sink":2,"load":500,"edges":[["track",0,1,15,25,[600,800]],["via",1,2,20,25,[500,650]]]}
]
```

- For a divider, use mV for the supply and ADC limits. Use the same resistance unit
  for both positive resistors. Connect r1 to the supply and r2 to ground.
- For impedance, give the nominal width and the maximum etch error in micrometres.
  Give the stackup table as pairs of width and impedance in ohms. Use positive values
  and increasing widths. The check uses linear interpolation across the full range.
  It rejects widths outside the table.
- For timing, give each path as a length range in micrometres and a delay range in
  fs per micrometre. Both delays must be within the limits in fs. Skew is A minus B in fs.
- For junction temperature, use millidegrees Celsius for ambient and maximum temperatures,
  mV for voltages, mA for current and K/W for thermal resistance. The minimum input
  voltage must be at least the maximum output voltage. Use nonnegative electrical values.
- For a dimension stack, give signed terms and limits in one unit. Use a negative
  range for a dimension that reduces the total.
- For creepage, give a rectangle that is fully inside a through slot. Give two surface
  points in the same units, one to the left and one to the right, within its height.
  Use zero thickness for one face or the minimum board thickness for opposite faces.
  The check rounds vector lengths down and allows diagonal travel on a wall.
  A lower bound below the minimum cannot certify the distance. This check covers
  only the specified points. It does not search for the nearest copper.
- For a rail, supply the complete copper network between two different node numbers.
  Use nonnegative node numbers and mA for the required load. Each edge gives the type
  (`track`, `via` or `pour`), two nodes, the x and y location and the capacity range
  in mA. Use one coordinate unit for all locations. Give each physical connection once.
  Current can go in either direction. The check uses all minimum capacities together.
  It verifies the supplied ratings and connections only. It does not derive them from a board
  or calculate voltage drop. The report gives signed currents in input order at maximum flow.
  A positive current goes from the first node to the second. Cut indices start at zero.

The command writes JSON to standard output in input order. It rounds fractional bounds
outwards. Exit code 0 means all checks pass. Code 3 means one or more checks fail.
Code 1 indicates a file error, invalid data or arithmetic overflow. Code 64 indicates
a command error. The command does not start a route or change a board.

### Discontinuity extraction

Run `hyperroute --pcb-in board.kicad_pcb --fdtd-extract sweep.json --output launch.s2p`.
Use new paths for the Touchstone file and its companion `launch.json`.
Use `.s3p` for three ports, and the corresponding extension for more ports.
The command does not change the board.

Supply these fields in the JSON file.

| Field | Value |
| --- | --- |
| `dut`, `straight` | Two region objects. Supply a straight control with the same port order and reference impedances. |
| `straight_board` | Path to the control board relative to the JSON file. |
| `hz` | Increasing frequencies in Hz. The first and last frequencies set the band. |
| `loss`, `pulse_sigma_hz` | Use `"debye"` or `"conductivity"`. Set the Gaussian width in Hz. Zero selects half the bandwidth. |
| `steps`, `cpml` | Positive integers. Set the number of time steps and the absorber depth in cells on each face. |
| `isolation_floor` | Measured linear amplitude limit between 0 and 1. |
| `backend`, `disable_gpu` | Use `"reference"` or `"planes"` for CPU operation. Set `disable_gpu` to `true` to force GPU requests to the reference CPU. |

This example shows one region object. Replace the dimensions, contacts and refill record with data for each board.

```json
{
  "box_um": [0, 0, 0, 6000, 4000, 3500],
  "stackup_confirmed": true, "feed": "J1.1", "refill_source": "KiCad 10.0.9 refill record",
  "pitch_um": 500, "air_um": 2375, "refine": false,
  "launches": [
    {"signal_net":"RF","signal_layer":"F.Cu","return_net":"GND","return_layer":"In1.Cu",
     "direction":"+x","plane_um":0,"strips_um":[1000,1500,2000,2500,3000],"z0":50},
    {"signal_net":"RF","signal_layer":"In2.Cu","return_net":"GND","return_layer":"B.Cu",
     "direction":"-x","plane_um":6000,"strips_um":[1000,1500,2000,2500,3000],"z0":50}
  ]
}
```

Use KiCad coordinates in µm. Give the minimum x, y, z and then the maximum x, y, z.
Include the full stack from z = 0 and keep the crop clear of copper that crosses its boundary.
Leave at least one air cell between the board and the absorber.
Give the first signal pad in `feed`. Specify each launch direction as `+x`, `-x`, `+y` or `-y`.
Put the plane and its transverse strips on mesh nodes. Each vertical gap must touch both named terminals.
The solver drives one port at a time and terminates all ports at their specified resistances in ohms.
The reference planes stay at the gaps. The control gives a separate comparison of S11 and S21 magnitudes.

The experimental `"vulkan"` backend requires a build with `KR_FDTD_VULKAN` and `disable_gpu` set to `false`.
It checks the magnitudes against the CPU with a 0.5 dB limit above the isolation floor.
No device has an exclusive speed result for this command. The command does not select a GPU automatically.

## Benchmarks

### Apple Silicon and large boards

Each Mac ratio divides that Mac's scalar time by the time for the same grid on
NEON or Metal. The M1 Max and M4 Pro used 128 × 128 × 64. The M5 Max used
129 × 129 × 65. Each result is the median of five rounds after warm-up.

![Apple fields. Metal ratios were 1.11× on M1 Max, 1.09× on M4 Pro and 1.10× on M5 Max, each relative to its own scalar CPU.](https://github.com/lfarrand/hyperroute/blob/main/docs/graphs/apple-fields.svg?raw=true)

The Linux `ub-4` study tiled `video` from 1× to 32×. At 32× the router made
44,996 of 46,656 connections. Peak resident memory reached 9,124.14 MiB with
four threads. The grid pitch increased under the cell limit. This study checks
scaling and determinism only.

![Input connections and peak memory for six tile counts on Linux x86-64. All one-thread and four-thread sessions matched at each size.](https://github.com/lfarrand/hyperroute/blob/main/docs/graphs/video-scaling.svg?raw=true)

### Reproduce the measurements

The graphs above load from the repository when online. The source checkout
includes offline copies and the measurement details in `docs/BENCHMARKS.md`.
Verify them with `python3 tools/qualification_graphs.py --check`. To run the
default suites from a checkout, use the following commands.

```bash
python3 tools/bench.py --router build/hyperroute --demos --route-timeout 1200 --out demos-out --json demos.json
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --route-timeout 1200 --out krt-out --json krt.json
```

Run the suites one at a time with KiCad 10.0.9. Each board is scored against
its own unrouted copy. The PC records track HyperRoute over time. The
[comparison above](#autorouter-comparison) uses separate GitHub Actions runners.

The HyperRoute JSON rows compare track widths, wide track length, inner layers and
vias with the original board. To check one saved pair, run
`python3 tools/compare_routes.py survey ORIGINAL.kicad_pcb ROUTED.kicad_pcb`.
Use two copies of the same board. See `docs/BENCHMARKS.md` for the definitions.

For local comparisons, see the build prerequisites in `docs/OTHER_ROUTERS.md`
for Freerouting, fastroute, AutoRoute, KiCad Routing Tools, pcb-routing,
tscircuit, TraceMaker, gpuroute, Topola, GridLess and Kelvin. Fetch their latest versions outside the repository,
then pass the generated manifest to the benchmark.

```bash
python3 tools/other_routers.py update ~/routers
python3 tools/bench.py --demos --route-timeout 1200 --router build/hyperroute --others ~/routers/routers.json
python3 tools/bench.py --boards bench/corpus/krt --route-timeout 1200 --router build/hyperroute --others ~/routers/routers.json --out krt-comparison
```

To investigate missing connections, add `--explain-unrouted` to the benchmark
options before the router's `--`. It writes a cause table and a `BOARD.gaps.json`
file for each board. Run `python3 tools/gap_report.py demos-out --json gaps.json`
to inspect the saved demo results again.

To make a small case with generated names from a board that you cannot share, run
`python3 tools/reduce_case.py my_board.kicad_pcb --router build/hyperroute --out case`.
The user guide tells you how to attach the case to a defect report.

Your own boards, as a corpus: put the KiCad projects in a folder and route them all, each with
its own project's rules, scored the same way:

```bash
python3 tools/corpus.py manifest ~/boards            # what is in the folder: layers, classes, largest clearance, pours
python3 tools/bench.py --router build/hyperroute --boards ~/boards --route-timeout 1200 --json run.json
python3 tools/bench_history.py record run.json --series my-boards --label "first run" --commit $(git rev-parse --short HEAD)
```

A corpus is recorded in a series of its own, apart from the demos; see
A corpus of your own boards in `docs/BENCHMARKS.md`. The `synthetic-hv` and
`rule-corpus` series use synthetic boards derived from KiCad's demos. Keep
their results separate from real designs.

The `power-boards` series uses three public motor controllers.
Run `python3 tools/corpus.py show bench/corpus/power` to check the files and their source records.

CI runs the **regression gate** on pull requests and pushes to `main`. It takes five demo
boards and two copies carrying POWER-width and high-voltage custom rules through KiCad.
The gate checks for new DRC violations and lost connections, limits extra A*
expansions to 5%, applies a loose wall-time guard and compares repeated runs
across thread counts. See
The regression gate in `docs/BENCHMARKS.md`.

See `docs/OTHER_ROUTERS.md` for the alternatives and how each is run,
`docs/BENCHMARKS.md` for the latest results, and
`docs/BENCHMARK_HISTORY.md` for every version's results, newest first.

## Repository layout

| Path | What |
|---|---|
| `include/kr/`, `src/` | Router library and CLI (`docs/ARCHITECTURE.md`) |
| `src/router*.cpp` | The grid router: one class, `GridRouter`, declared in `src/router_internal.hpp` with its threading rules and split by stage (grid, search, negotiate, endgame, repair, escape, clean-up, incremental) |
| `AGENTS.md`, `CLAUDE.md` | The brief for agents working on the repository: gates, how work is done, environment, traps. `CLAUDE.md` points to it |
| `STATUS.md` | What is merged, what is open and who it waits for, and the latest measurements, each dated. The repository's state wins where they disagree |
| `tests/` | Catch2 unit tests (synthetic boards, mutation fuzzing; about 95% line coverage) and Python tool, plugin and brief tests (`tests/python/test_briefs.py` keeps `AGENTS.md` and `docs/PLAN.md` consistent; `tests/python/test_ci_kicad.py` keeps the workflows installing one pinned KiCad from the package store) |
| `fuzz/` | CTest and CI run the native board readback checks. With Clang and `-DKR_FUZZ=ON`, CI replays `fuzz/regressions` and runs fixed-seed mutations on `fuzz/corpus` (DSN) and `fuzz/kicad_pcb_corpus` (native boards with `fuzz/kicad_pcb.dict`). |
| `tools/` | KiCad round-trip harness, benchmark runner, cross-platform interleaved A/B harness (`ab_bench.py`), windowless command wrapper for Windows (batch files accept spaces but reject shell metacharacters; `hidden.py`, e.g. `python tools/hidden.py ctest --test-dir build -C Release -j 8`), benchmark history, other routers' fetcher and the bridge that runs tscircuit's router on a DSN (`tscircuit_bridge.py`, `tscircuit_run.mjs`), a comparison of two routed copies of one board (`compare_routes.py`), a reducer that makes a small shareable case from a failing board (`reduce_case.py`), regression gate (`ci_regression.py`, `determinism.py`), custom-rules corpus and the synthetic high-voltage stand-in (`rule_corpus.py`), corpus manifests (`corpus.py`), the session reader the IPC plugin applies results with (`session_copper.py`), the IPC plugin's check against a headless PCB editor (`ipc_headless_check.py`), the tool that writes the counts, the order of work and the graph of the plan from its tables (`plan_graph.py`), and the checks on options, the version and the release zips (`check_options.py`, `check_version.py`, `check_release_zip.py`) |
| `bench/corpus/krt/` | 21 boards copied from KiCad Routing Tools: the benchmark's second suite, beside the 8 KiCad demos (series `krt-boards`). Not HyperRoute's files: each keeps the licence of where it came from, listed with its sha256 in the folder's README and PROVENANCE.json |
| `bench/corpus/copperhead/` | 18 synthetic Copperhead microboards for verifier and routing tests. The folder contains the Apache 2.0 license, the copyright notice and a SHA-256 manifest. The two benchmark suites exclude these boards. |
| `bench/history/` | One condensed JSON record per benchmarked version, rendered into docs/BENCHMARK_HISTORY.md. Cloud VM records stop at 0015; since 2026-11-21 PC benchmark records live in their own series `pc/` (`--series pc`). Other subfolders hold separate corpora numbered on their own (`synthetic-hv/`, `rule-corpus/`: synthetic boards) |
| `kicad_plugin/` | The two KiCad plugins: `hyperroute_ipc` on KiCad's IPC API (route, route selected nets, re-route selected parts, explain unrouted) and `hyperroute`, the older SWIG action plugin (one-click route) |
| `examples/tutorial/` | Three self-contained KiCad 10 example projects for the first-run tutorial (`docs/TUTORIAL.md`): a simple board, a two-layer bus with custom rules, and an array escape with one open connection |
| `docs/` | First-run tutorial (`docs/TUTORIAL.md`), user guide, architecture, roadmap, the plan (`docs/PLAN.md`), the literature survey (`docs/LITERATURE.md`), benchmark results and history, comparison with other routers |
| `docs/research/` | Archived Grok handover, Specctra notes and a generated literature report (reference only, not built) |

## Licence

Copyright (C) 2026 Lee Farrand. This program is free software: you can redistribute it and/or
modify it under the terms of the GNU Affero General Public License as published by the Free
Software Foundation, either version 3 of the License, or (at your option) any later version.
It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even
the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See
[LICENSE](LICENSE) for the full text. Each source file carries the SPDX identifier
`AGPL-3.0-or-later`.

Under the AGPL, anyone who distributes the router, or modifies it and lets others use it over a
network (for example as a web service), must make their source available under the same licence.

Third-party material under `docs/research/` and `bench/corpus/` retains its own
licensing terms. The reconstructed KiCad snippets remain under GPL-3.0.
See the research notices in `docs/research/README.md` and each corpus's notices
before redistributing those files.
