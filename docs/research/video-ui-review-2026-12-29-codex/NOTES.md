# A compact inspection view for a mixed electrical and mechanical design

29 December 2026 · [Plan](../../PLAN.md) at `7d88d68a08bcb35ea52a347680a38f07e9c7a5bd` · [Ranked candidates](proposed_plan_items.json)

**The most useful frame is at 00:03.** All seven checks say signed. The same panel says
release is on hold and names the outstanding work. At 00:17.03 another panel says that the
displayed board still needs extraction. A reviewer should see both qualifications while
looking at the board, even after closing the menu. Start there.

## Evidence and limits

The source is a 17,812,989-byte portrait recording, SHA-256
`2301a8e710ce4f552919c9f7df9cbb1d4a0dce9a3e8aa7f735ab22e63d0c9c72`.
FFprobe reports H.264, 666 × 1464, 30 frames/s, 33.17 s. **Transcript — silence throughout.**
There is a 48 kHz stereo AAC track. FFmpeg `astats` reports both peak and RMS at −∞ dB
on **each** channel over 1,591,295 decoded samples per channel.

I compared an overview with native PNGs at one-second intervals, the last frame and
22 scene-change samples (`gt(scene,0.08)`). I checked a four-frame/s contact sheet,
a frame-by-frame menu crop, the 22.5–25 s interruption and enlarged crops of the controls,
chart and reports. Times below are relative to the recording, rounded to hundredths
where a cut is clear. The player clock inside the recording is a different clock.
No media is in this directory.

This is a browser presentation of a **28 mm inductive actuator**. The images establish
what was displayed. They cannot establish the solver, accuracy, authenticity of a signature,
whether data was streamed or precomputed, or which input device caused a view change.
A visible button alone establishes a label. The comparison is a source and plan audit,
without launching the applications or reproducing the design.

## Timeline

| Time | What changes on screen |
|---|---|
| 00:00–00:00.90 | Rounded portrait frame. Circular purple board, large central controller, component markings, two headers and gold contacts on a dark vignette. Upper-left device/Menu button, bottom-left **Controller / logic** caption. Play triangle, hand pointer and 0:22 badge over the recording. Address bar, playback, tab count and overflow controls at the bottom belong to the surrounding browser. |
| 00:00.90–00:01.17 | Black frame with a blue loading ring. The same board returns without the central play overlay. |
| 00:01.17–00:02.70 | Board starts turning at about 01.77. The lettering turns with the packages. The menu button flashes violet around 02.60. |
| 00:02.70–00:04.47 | Left inspector opens over the still-moving board. **Inspect**, **7 Controller**, **Verification**, **Wave 5**, **Wave 5 Live** selected. Angle advances, spread 0%, Spin and Labels checked, Bare PCB and Orbit clear. Two moving chart markers, the seven rows and hold strip are visible together. |
| 00:04.47–00:07.10 | **Stack overview** replaces the menu. Camera pulls back from a black motor, printed disc, winding board and populated controller. The diagonal separated stack tips almost edge-on around 06.00, exposing gold sectors, pins and long dark links, then swings back. The winding pattern stays legible in the oblique view. |
| 00:07.10–00:08.70 | Inspector returns with **1 Exploded**, Spread 100%, Motor checked in place of Bare PCB. Angle and plotted values continue changing. **2 Assembled** highlights just before the transition. |
| 00:08.70–00:11.30 | **Assembled / compact stack**. Close view of the black cylinder in a translucent violet housing. Camera passes the side opening, connector face, underside plate and mounting ears, then comes back above the stack. Internal spacing remains visible through the shell. |
| 00:11.30–00:12.50 | **2 Assembled**, Spread 0%, Spin, Motor and Labels checked. Angle has wrapped through zero. Same verification chart, rows and release hold. |
| 00:12.50–00:14.30 | **Electro-Thermal / IR**. A shallow full-width case selector remains below Menu. Thermal map over a fixed board silhouette, ringed hot spot above and right of centre, copper visible beneath, two lines of figures above, output drops and a five-tick scale below. |
| 00:14.30–00:15.30 | Menu expands over that map. The lower half changes to case details, overlays, contact loading, loss, rail drops, rating and a previous-copper comparison. The scale stays visible below. |
| 00:15.30–00:17.03 | **3D Field / Eddy J**. Two vertically stacked circular maps with separate legends. Upper winding outline and notch, lower segmented lobes and keyed centre. The patterns change position. Footer gives frequency and pose count. These are planar views. |
| 00:17.03–00:18.00 | Menu on top of maps. Angle, plane selector and **Maxwell EMI & fixes** replace the verification plot with coupling deltas, a timing budget bar, revision warning and change audit. The lower map legend remains visible. |
| 00:18.00–00:19.87 | **Housing Cutaway**. Camera reframes the complete angled support, base with mounting holes, motor and exposed electronics. Small assembly centred in substantial empty space. |
| 00:19.87–00:21.33 | Cutaway menu. Zoom 1.00× occupies the Spread slot. Motor returns, Verification with trace markers and signed rows returns. Bottom I/O highlights as the view changes. |
| 00:21.33–00:22.73 | **Controller / ports** starts edge-on at the sockets, tips to a tilted underside by 21.53 and settles face-on. BUS_IN above, BUS_OUT below, USB_PROG left, USB_PWR right, driver and inductor in the middle. Board and package text identify orientation. |
| 00:22.73–00:24.57 | A cropped dark rectangle with a blue control intrudes at the upper left. The ports remain visible until 24.37, then **Controller / logic** reappears underneath. No readable command identifies the rectangle. Treat it as an occlusion of unknown origin. |
| 00:24.57–00:25.60 | Menu button visible again. Logic face turns to the same oblique angle as at the start. |
| 00:25.60–00:27.37 | Controller verification panel repeats with changing numeric readouts and chart cursor. |
| 00:27.37–00:30.03 | Stack overview repeats the pullback, edge-on traverse and return. |
| 00:30.03–00:31.60 | Exploded selection and 100% spread reappear, followed by the assembled selection. |
| 00:31.60–00:33.17 | Compact assembled view repeats the tilt towards the underside. The clip ends mid-view. No export, solve, edit or release action is shown. |

## What fits inside the inspector

**Navigation, 00:03 and 00:08.** Stacked-layer icon, device identifier, size and type,
then a full-width Close menu button. Inspect 1–8 and MCU Co-Sim R share a row.
Four pairs follow — 1 Exploded / 2 Assembled, 3 Coils / 4 Bottom I/O,
5 Silkscreen / 6 ENIG lobes, 7 Controller / 8 Ferrite. Three wide actions below carry
F for field and eddy current density, C for cutaway and T for electro-thermal and IR.
The two sliders and four switches below depend on the view. Keys are printed, but no
keyboard events are visible. There is no separate visit to 3, 5, 6, 8 or R. Seeing
windings or markings during a turn does not establish how those dedicated modes work.

**Trace, 00:02.70–00:04.47.** Two tabs choose Verification or EMI & fixes.
Wave 5, Wave 2, ADC angle and RX spacing form a second row. The active graph is
error in degrees over 0–360°, ticks every 90°, vertical range ±0.12°, 72 angles and
a 0.80 mm gap. Gold Idx and cyan Fit values sit directly over two traces, a vertical
cursor and hollow markers. At 00:03 the scene reads 194.7° while the graph reads
283° with +0.0128 and −0.0093. At 00:12 they read 18.4° and 129°. They move together
in time but the coordinate relationship is unspecified. No manual scrubbing is visible.
Wave 2 Brief and Wave 5 Live appear next to the gate count. Only the latter is shown active.

**Seven rows, 00:03.** Each has a green dot, heading, figures, a right-aligned SIGNED
and one or two quieter lines. Values below are screen text, without independent validation.

| Row | Evidence displayed |
|---|---|
| BOM | 153 parts, $31.42/set, 70.4% (basis unspecified), 58/58 SKUs in stock and a time of 07:11 EST. |
| EMF | 0.04282° electrical, masked transmitter, 22 arcseconds mechanical and 13.53 mV peak. |
| SPICE | 4,173 decks, 48,957 checks, 540/540 buck reset, 324/324 analogue front end, 0.000 µA reverse and 0.0218 W sleep. |
| Board pair | Zero ERC, DRC, unconnected and parity counts, Wave 5, inner ground shield. |
| Audit | 101/101 tests, 149/149 placement entries, U2 90°, L1 180°, 87.4 °C at 2 A, zero DFM and stray islands, 6/6 DFA. |
| Firmware | 12,860 B flash, 4,952 B RAM, PB5 to DPPU, simulation label, four haptic modes, emulator name, four-drive CAN FD and I²t latch. |
| Mechanical | Seven meshes, 36.20 mm stack, 97,740 pairs, zero collisions, watertight claim. |

**7/7 GATES** sits above the rows. **DESIGN SIGNED — RELEASE ON HOLD** sits below.
The follow-up line names CAM, rotations, USB and 3 MHz review. No approval controls,
identity, signing method, release policy or resolution of that hold appear.

**Thermal, 00:13 and 00:15.** The compact grid offers 0.5 A Bench, 1.2 A Peak,
2.0 A Chain and 3.0 A Stress, 25 or 45 °C ambient, and Thermal (°C) or IR Drop (mV).
Only Chain, 25 °C and Thermal are demonstrated. A hardware label sits beside 0.178 W.
The maximum over four layers has ticks 73.3, 76.8, 80.4, 83.9 and 87.4 °C.
The expanded panel identifies case 03, 0.5 A local plus 1.5 A passthrough and
1.00 A per contact at 100%. Copper and Peak checked, In2.Cu and In1.Cu clear.
Large figures separate peak copper temperature from Joule loss. Aligned drops in mV
are VBUS output 164.3, raw bus switch 14.14, VM out 57.96 and ground out 24.83.
The rating line says the chain is in device curves and 46.2 °C cooler than interim
copper. It lists 54.1 / 82.8 / 87.4 °C rated and a 3 A comparison of 841.3 → 167.2 °C
(−674.1 °C). These extreme numbers need model validity information. No IR map or new case
is actually selected on screen.

**Fields, 00:16–00:18.** Upper stator |Bz| at 0.4175 mm has 0 / 22.59 / 45.19 µT ticks.
Lower rotor |J| on B.Cu has 0 / 1.32 / 2.647 A/mm². Both use the same colour sequence
for different quantities. Footer says 3 MHz, six poses. The panel offers 0.2000,
0.4175 and 0.8175 mm planes. Spin and Labels are on, Motor and Orbit off. The lower
inspector contains three groups.

- **3D PCB crosstalk** reports 42× lower pickup, 19.02 → 0.45 mV and 2.19° → 0.0517°.
  CLK to C_POS, U to CANH and V to CANL read 159.9 → 3.49, 320.1 → 53.68 and
  350.4 → 88.35 fF. It names crossings over a shield, a 2 ns edge and 15 ns delay.
  Extraction belongs to `4a876f0b8869`. The shown board `a35075e35e9b` still needs extraction.
- **3D PWM model** lists 12 teeth, +45° duct, 36.20 mm, 200 V/µs, 60 ns and timer sync.
  A short green bar encodes 0.0340° electrical / 0.37 LSB against 0.10°. Flat and twisted
  mechanical readings are 17.48″ and 17.38″. The 10 ns case exceeds budget at 0.1732°.
  Earlier inputs and a hover hint are explicit.
- **Audit / Wave 5 changes** lists oscillator transconductance, reference supply, PB5
  voltage and resistance, three-channel bandwidth, post clearance, stator rings and masking,
  controller trim (1.55° → 0.044° RMS) and prescaler, memory guard and barrier changes.
  A ring exception (J1.2, 0.1825 mm), “Hover for parts” and four hot-plug tests exceeding
  5.25 V at J1 close the list. No hover card, automatic fix or rerun is shown.

## Why the density works, and where it fails

### Colour, type and rhythm

At 00:03 the app occupies about x=9–661, y=100–1341. The menu runs from x≈19 to
466 and y≈110 to 1161. It takes **69% of the app width and 85% of its height**.
An inset of about 20 recorded pixels aligns the title, controls, chart and verdict.
Most paired buttons are about 198 × 26 with a narrow central gutter. These are decoded
pixels, not CSS units or target sizes. The strip of board on the right and caption below
keep orientation, but the menu hides the object under review. The thermal view solves
this better by retaining just the active controls when closed. No dock handles, movable
panes or persistent desktop split appear in the clip.

| Approximate RGB sample at 00:03 | Visual job | Desktop role to reuse |
|---|---|---|
| `#0a0a12` to `#0d1019` | Near-black field, slightly lighter towards the model | `canvas_bg` |
| `#10131e` | One raised inspector, thin perimeter and hairline dividers | `card_bg`, `border_subtle` |
| `#202637` | Controls share a surface, with almost no individual outlines | `input_bg`, `button_bg` |
| `#50377f` | Selected mode and submode | `accent_subtle_bg` with its paired foreground |
| `#f2bc62` | Slider thumb and checks, also a trace and warnings | Keep active control, data and warning roles distinct |
| `#143a30` | Verdict background | Use separate `status_ok_*` and `status_warn_*` regions |

Samples are from flat areas of compressed video. They describe the hierarchy. Preserve
each client's own contrast-tested colours where available. White headings, cool grey
secondary lines and compact, apparently monospaced digits keep changing figures in place.
A larger identifier, small uppercase metadata and just two enlarged thermal values do most
of the typographic work. Repeating SIGNED in a fixed column lets the eye scan vertically.
The hold in amber on a green background is too easy to miss. Give it its own labelled
area with a reason visible even in the collapsed state.

The inset plot is about 346 × 36 pixels of data with a zero line, light grid, matching
numeric keys and point markers. It earns its space by showing both the shape and the
current sample. The timing bar shows a fraction of a stated limit. No collection of
per-row sparklines is visible. Use a sparkline only for ordered samples with units and
a numeric alternative. Keep a fixed range across comparable cases and independent
scales for different physical quantities. Use different marker shapes or line styles
as well as colour. Label the maximum and its source layer outside the colour ramp.

The current button stays purple while the incoming button briefly lightens, for example
at 00:04.40, 00:12.43 and 00:21.27. A check mark survives a loss of colour. Hover
instructions appear without their tooltips. Offer the same detail on focus and tap,
keep focus visible, restore focus to the opener and permit direct jumps with motion off.
Reserve text width for signs, units and unknown values. At larger text sizes let the
second line wrap before hiding any warning.

### Where to apply it

- **Desktop layout.** [GuiApp](../../../src/gui_app.cpp) at lines 460, 617, 1524,
  1680 and 2176 distinguishes Quick Start, the options workspace with a draggable
  execution dock, and the local board. The local board reserves 26% width clamped
  to 200–286 for layers above the inspector. The upper 24% of the centre currently
  hosts board search or a reserved message despite its 3D label. Do not assume that
  item 417 puts the Quick Start scene there. Put the compact verdict beside the
  active board, expand details in the existing inspector and leave the run log in its dock.
- **Desktop presentation.** [Tokens](../../../include/kr/gui_theme.hpp#L38) and
  [palettes](../../../src/gui_theme.cpp#L147) already supply dark canvas `#0E1116`,
  card `#161B22`, light counterparts, focus, semantic foreground/background pairs and
  an accent. Reuse `fonts_.mono` for the measurement columns. Measure the longest value
  at current DPI and UI zoom. Draw a two-line row when its label, value and state cannot
  fit. Keep controls sized for input and scrolling independent of the canvas.
- **Canvas behaviour.** [Quick Start](../../../src/gui_quick_canvas.cpp#L262) wraps its
  Iso, Top, Bottom and Fit controls and drops hints first. The [X-Ray pair](../../../src/gui_xray_canvas.cpp#L236)
  shares camera and picking. The [layer grid](../../../src/gui_layer_grid_canvas.cpp#L441)
  shares zoom and makes a hovered title a solo target. The [schematic viewer](../../../src/gui_schematic_view.cpp#L205)
  links sheet and board picks. Reuse world coordinates, selection identity and the solo/back
  pattern when descending from a summary to a layer. Leave a visible way back.
- **Browser.** [Studio](../../../tools/prompt_studio_ui.py#L272) uses a 32% prompt
  column with a 300 px floor, six stage positions, four inspection tabs, a dark dotted
  SVG viewport, light/dark paper and teal accents. Below the 920 px breakpoint it stacks
  the columns and uses three stage columns. [progress and inspect](../../../tools/prompt_studio_ui.py#L455)
  already expose warnings, previous-revision text, a verified/review banner, assumptions,
  parts, file hashes and a JSON proof. Keep those tabs and the live region. Bring the
  leading hold, evidence revision and count next to the preview, with a details disclosure
  above the raw proof. Use tabular numerals, right-aligned metric cells and existing
  `--paper`, `--edge`, `--pass`, `--warn` and `--fail` variables. Announce state changes
  once. Keep the viewport, warnings and keyboard controls usable after reflow and Undo.
- **Surface boundary.** [Architecture](../../ARCHITECTURE.md#L319) and the
  [Studio flow](../../ARCHITECTURE.md#L361) distinguish a job-scoped generated SVG
  from the [live 3D browser scene](../../../src/live_scene.cpp#L1627). The latter
  already has a flythrough and turntable recording. Studio has no such scene embedded.
  A report from another job must never be attached by filename or silently promoted
  to a verified result.

## Comparison with items 1–722

I enumerated the 722 numbered section headings in order, checked for missing and repeated
numbers, searched the full section bodies for each family of capabilities and checked
the closest sections, including their scope and exclusions, against the implementation.
The early plan includes the solvers and live viewer. Later items cover much of the
presentation under separate readers, reports and export tools. “Covered” means the
specific operation exists somewhere in this revision. “Partial” identifies a material
difference in workflow or scope. “Planned” includes open and in-progress work.
“New Gap” names the additional behaviour only. The numbers on those rows are the
closest neighbours, **not** assignments of new plan numbers. Ranks refer to the list below.

| Screen or operation | Assessment | Items and boundary |
|---|---|---|
| Portrait player, spinner, address strip, unidentified popover | Partial | 85, 523, 646 provide browser surfaces and feedback. Player and browser chrome are external. Exclude them. |
| Canvas with rendered parts, gold, mask, silk, both faces and orbit | Covered | 378, 413, 442, 517, 581 cover rendered scenes, picks, materials and camera views. 197 and 337 cover orientation and reference labelling. |
| Parametric package creation | Planned | 402 is in progress. The video only displays packages. No modelling workflow is demonstrated. |
| Rotation, smooth camera moves, close inspection and fit | Covered | 378, 442, 523 plus the live scene and Quick Start controls. A second turntable or generic camera toolbar would duplicate work. |
| Contextual menu, paired buttons, shortcut badges, toggles, mode caption and legend | Partial | 416, 439–441, 519, 521–523, 646 cover panels, status, keyboard and responsive feedback. They do not unify the scene-specific view state and evidence shown here. |
| Dark surfaces, scales, high-contrast states, selection and explanatory detail | Covered | 418, 421, 439, 444, 452, 521–524. Apply the hierarchy within existing themes. No standalone palette or tooltip item. |
| Assembly separation, housing visibility, connector access, collision and stack witnesses | Partial | 443, 455, 456, 490, 614. Item 490 separates packages along face normals in an exported scene. 614 verifies assembled transforms. Neither supplies the in-canvas multi-body sequence. The mesh watertight claim alone does not show a test method. |
| Case creation, folded previews and change exchange | Planned | 673, 693, 694 address different authoring workflows. A cutaway picture alone gives no evidence of shell generation or editing. |
| Exploded, compact, ports, logic, winding, finish, ferrite and housing inspection states | New Gap | 413, 439, 442, 443, 490, 614 lack a recalled combination of instance groups, section, separation and camera in the interactive view (rank 4). Only a subset of the buttons is exercised. |
| Mini plot, paired readouts, saved runs, cursor and summary/live labels | Partial | 85 has pass charts. 478, 513 cover probe overlays, cursors and peak handling. 635 checks transient equivalence. None supplies the rotating sensor interpretation. |
| Seven compact check rows, highlighted state and hold reason on canvas | New Gap | 277, 437, 440, 441, 566, 605, 646 provide review records, counters, check evidence and job status. Missing is the persistent two-part display spanning report families and both clients (rank 1). |
| Signing authority, waivers, factory follow-up and formal release | Planned | 270, 488, 508, 605 already handle packages and freshness. 677 and 687 cover supplier disposition and signed approval governance. No new approval engine. |
| Parts, cost, stock and timestamp | Covered | 199, 431, 463, 615 cover population, fresh stock, quantity pricing and allocation. The unlabeled percentage has no inferable formula. |
| Simulation totals, reset and power checks, board pair and audit | Partial | 71, 186, 198, 204, 404, 420, 459, 460, 513, 564, 566, 645 cover board checks, power states, simulation and evidence. A summary count cannot prove coverage of any particular deck. |
| Rotation, DFM/DFA, copper islands and mechanical evidence | Partial | 68, 200, 201, 237, 333, 443, 445, 596, 614, 616, 619 cover related checks. Source definitions for the clip's counts are unavailable. |
| Firmware pin, memory, modes, communications, protection and MCU Co-Sim label | Partial | 397, 410, 460 cover programming access, interface changes and reset straps. 665 plans event-driven mixed-signal exchange. No executable session is visible. A bounded build/trace check remains distinct (rank 8). |
| Named load, ambient, Joule heating, rail and return voltage loss, via current and before/after copper | Covered | 45, 117, 150–156, 188, 306, 324, 477. [DC cases](../../../src/dc_cases.cpp#L688) already report peak coordinates and layer. [Branch estimates](../../../include/kr/dc_drop_bottleneck.hpp) have separate assumptions. |
| Thermal/IR selector, copper and peak toggles, inner planes and case grid | Partial | 117, 188, 416, 477 provide the calculations and views. 666 plans time-dependent derating. No evidence that switching the clip's tabs triggers a solve. |
| Spatial maximum over layers with a way to inspect its source | New Gap | 117, 156, 477. [The HTML loop](../../../src/dc_cases.cpp#L795) draws outer layers. A single global maximum cannot identify the winning layer at every point (rank 2). |
| Local plus passthrough load and percentage of each contact rating | New Gap | 188, 324, 457, 462, 477, 614. Pad sharing assumes an ideal terminal. [Cable checks](../../../tools/cable_check.py) connect roles and voltage limits. Neither computes individual resistive contact loading along a chain (rank 3). |
| Field planes, layer and frequency, current density, legends and peak linkage | Covered | 539, 545, 558, 559, 562 cover field calculations, slices, coordinates, scales and AC current-density data. Hardware labels do not establish a performance advantage. |
| GPU field updates, installed RF environments, coil and ferrite design | Planned | 546, 714, 719. Item 714 concerns a loaded 13.56 MHz resonator. Seeing a coil is insufficient evidence of synthesis. |
| Matched moving stator and rotor maps | New Gap | 545, 558, 562, 614, 714 do not pair two local frames at discrete mechanical poses or refuse unmatched pose pairs (rank 6). |
| Coupling, shielding, driver edge, delay, induced voltage, EMI risk and stress | Partial | 338, 341, 403, 406, 476, 542, 564 already cover extraction, crossings, receiver noise, port coupling and switching stress. 667 plans system fixtures. |
| Before/after pickup and mitigation rows with a third, unanalysed board visible | New Gap | 398, 412, 413, 437, 476, 557, 605, 687 handle diffs and freshness. The missing comparison distinguishes two extraction inputs from the displayed revision and checks the comparability of the numbers (rank 5). |
| Index/fit, gap, converter angle, receiver spacing, trim, timing and mechanical versus electrical error | New Gap | 404, 478, 513, 564, 566, 665, 714 lack the cyclic estimator and explicit conversion of pickup into angle budget (rank 7). ADC and spacing are labels only. |
| Audit rows, exception footnote, part and revision hover hints, hot-plug failure | Partial | 204, 382, 412, 421, 437, 459, 564, 598 already provide findings, links, supply scenarios and change-sensitive exceptions. Do not infer interactive remediation from text. |

## Ranked additions

Rank reflects breadth of use, risk of a wrong decision and distance from the existing data.
The [candidate file](proposed_plan_items.json) defines tests and stop conditions. Each
proposal names the increment over the nearest items. The tests include extensions inspired
by the clip, such as inspecting a maximum or rejecting a stale pair, which the clip does
not demonstrate.

1. **Keep check coverage and release holds visible together.** Start with a compact, read-only
   inspector on desktop and a disclosure next to the Studio preview. A held release must
   survive a collapsed inspector, old preview or apparently perfect check count.
2. **Trace a temperature maximum to its copper layer.** Keep the selected board coordinate
   when switching between the composite and individual layers or cases.
3. **Check passthrough current per mated contact.** Unequal parallel paths can overload one
   pin while the aggregate current looks acceptable.
4. **Recall assembly inspection views.** Bind a camera, groups, spread and section to
   instance paths. Separate display transforms from the assembled geometry used for checks.
5. **Compare two extractions against the board on screen.** The third revision is the
   important case. Keep the historical result readable without crediting it to the current design.
6. **Replay paired field maps by mechanical pose.** Use discrete samples, explicit coordinate
   frames and independent legends. No new field solver.
7. **Measure cyclic sensor error and timing margin.** Convert sampled signals into a
   reproducible angular residual with the conversion assumptions visible.
8. **Check firmware build and trace evidence against the fitted board.** Lowest confidence.
   Only a row and a button are visible. Start with imported evidence and defer execution.

Before implementation, get real reports with revision, variant, units and scope. For the
last three proposals, require pose transforms, calibrated sensor data or a build-linked
trace respectively before drawing engineering conclusions. No solver accuracy, performance,
manufacturability or release-readiness claim follows from this recording.
