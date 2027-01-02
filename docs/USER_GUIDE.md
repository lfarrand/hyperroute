# HyperRoute user guide

HyperRoute (`hyperroute`) routes KiCad boards through the Specctra round trip: KiCad exports a DSN, the
router writes a session (SES), KiCad imports it. HyperRoute checks the copper with its internal
geometry verifier. KiCad checks the result against the original project rules after import.

Use the [standalone desktop app](#standalone-desktop-archives), the
[KiCad 10 IPC plugin](#install-the-ipc-package-with-kicad-10) or the
[command line](#route-by-hand-command-line). The [format matrix](CROSS_FORMAT.md)
lists supported native files and inspection limits. GPU acceleration is
experimental. The CPU router needs no model pack.

For a first run with three example projects, follow the [first-run tutorial](TUTORIAL.md).
For command examples and report interpretation, see the [CLI User Guide](CLI_USER_GUIDE.md)
or its [printable PDF edition](CLI_USER_GUIDE.pdf).

## Offline practice projects

Open **Setup Wizard...** and go to **Your Project**. Select a tutorial.
Each button makes the specified edit or runs a check. The next task appears
only after the check passes. Use **Return to setup** to change tutorials.
If you close the app during a tutorial, the wizard opens that tutorial again.

**Build Your First Board** uses a fixed practice circuit. Put R1 and C1 on
the sheet. Connect the two pairs of pins. Run the electrical rules check
(ERC). Update the PCB, route both nets, and fill the ground area. Run the
design rules check (DRC). Inspect the two component heights in the 3D view.
Export the copper to `copper.svg`. The app reads the export back and checks
all its bytes.

The practice ERC checks pin connections and drivers. The practice DRC checks
connections and 0.2 mm clearance for rectangular copper on one layer.
The component boxes show nominal heights. The SVG is a reference image.
Use KiCad for full ERC, DRC and production checks on `first.kicad_sch` and
`first.kicad_pcb`.

**Offline SPICE Quick-Start** uses a separate low-pass filter with a 1 kOhm
series resistor and a 100 nF capacitor to ground. Load the circuit. Select
**Probe AC cutoff** to use local ngspice on PATH, or **Use native SPICE** to
use the built-in solver. Select **Probe transient**. Move the pointer over
a trace to read a sample. The expected cutoff is 1591.55 Hz at half power
(approximately -3 dB). The expected time constant is 100 us at 63.2% of
the final voltage. Each result must be within 0.1%. Only the supplied
circuit can run. The app saves `rc.cir`, `ac.csv` and `transient.csv`.

The wizard shows the practice folder. The two folders are
`projects/tutorials/first-board` and `projects/tutorials/spice` beside
the preferences file. Keep them on a local disk. The wizard keeps your
open design separate. It replaces practice files when you repeat an edit.
Save personal changes elsewhere. Each folder has its own `progress.json`.
On return, the wizard checks the folder, the files and the step hashes.
It runs saved probes again. If a file changes or a check fails, repeat the
first unverified step. A copy in a different folder cannot use the saved
progress. The tutorials require no account, download or network connection.

## Windows x64 runtime prerequisite

Prebuilt Windows x86-64 release archives (`hyperroute.exe`, manual plugin, and KiCad PCM package)
dynamically link the x64 Microsoft Visual C++ Runtime (`MSVCP140.dll`, `MSVCP140_2.dll`,
`MSVCP140_ATOMIC_WAIT.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`). On a clean Windows 10/11
installation without Visual Studio, install the Microsoft Visual C++ Redistributable (x64) before
running `hyperroute.exe` or installing the KiCad plugin.

## Route one copper side

Use an unrouted KiCad 10.0.9 board with one outline and a single schematic sheet.
Keep the schematic and the project rules beside the board. Use the same base name for these files.
Use surface pads on the selected side only. The tool rejects zones, rule areas and copper graphics.
Keep fields, targets and dimensions on non-copper layers. The tool rejects unknown objects and ambiguous layer sets.

1. Select the net and the pin that can move to a new net.
2. Give that pin a separate local label on the schematic. Keep the same label name on the other pins.
3. Reserve space for the jumper symbol. The two pins are 3.81 mm above and below its center.
4. Put the permitted parts, sites and net changes in `jumpers.json`. Use integer micrometers.

```json
{
  "side": "F.Cu",
  "limit": 4,
  "parts": [
    {"footprint": "Insulated_4000", "length_um": 4000, "pad_um": 1000, "clearance_um": 250}
  ],
  "sites_um": [[10000, 10000]],
  "splits": [
    {"net": "/A", "moved_pin": ["R2", "1"], "label_um": [101600, 46990], "symbol_um": [152400, 50800]}
  ]
}
```

Each footprint name identifies a local pattern for an insulated wire with two square surface pads.
The tool makes the pattern from the center distance and the pad width. It does not read a footprint library.

The wire must fit within the pad width. The clearance applies around the full rectangle that contains the pads and wire.
The tool checks pads, courtyards, other jumpers and the board edge. Supply courtyards for parts that extend beyond their pads.

Each site gives a center on the board. The tool tries four directions at each center.
Each split gives the original net, the reference and pin number, the original label position and the new symbol position.
Use one split per net. Use `B.Cu` for the other side. Use an empty parts list for copper only.

```bash
python3 tools/single_side.py board.kicad_pcb jumpers.json result --router build/hyperroute
```

The tool tries copper alone first. It then tries up to `limit` assignments (1 to 256). A blocked assignment counts as one trial.
The best trial has the fewest open connections, then the fewest jumpers, then the shortest total jumper length.
The search covers only the specified sites within the trial limit.

Open the new project in `result`. Check `report.json` for open nets, terminal positions in nanometers, and the effect of each omitted part.

Check the parts in `parts.csv` before assembly. KiCad exports this list from the schematic without parts marked DNP.
The example moves R2 pin 1 to `/HR_JP1`. Only the fitted jumper connects this net to `/A`.
The tool rejects vias, tracks on other layers, new DRC violations and differences between the board and schematic.

KiCad plots each unused copper layer before the tool writes the result.
The `empty_copper_plots` list identifies the layers that passed this check.
If a plot contains artwork or the tool cannot confirm an empty plot, the tool stops without a result directory.

## Generate parametric IPC-7351 footprints

HyperRoute generates deterministic KiCad 10 `.kicad_mod` footprints from package dimensions or built-in presets:

```bash
hyperroute --gen-footprint QFN-24 --ipc-density nominal --output QFN-24_N.kicad_mod --report QFN-24_N.json
hyperroute --gen-footprint spec.json --ipc-density most --output custom.kicad_mod --report custom.json
```

Supported package families cover SMD and through-hole parts:

- Two-terminal chips (`0201`, `0402`, `0603`, `0805`, `1206`, `1210`, `1812`, `2010`, `2512`).
- Small-outline transistors (`SOT-23`, `SOT-23-5`, `SOT-23-6`, `SOT-223`).
- Dual-row gull-wing ICs (`SOIC-8`, `SOIC-14`, `SOIC-16`, `TSSOP-8`, `TSSOP-14`, `TSSOP-16`, `TSSOP-20`).
- Quad flat packs (`LQFP-32`, `LQFP-48`).
- Quad and dual flat no-lead packages with exposed thermal pads and segmented solder-paste grids (`QFN-24`, `QFN-32`, `DFN-8`).
- Ball grid arrays with JEDEC ball names (`BGA-64`).
- Radial and axial through-hole parts (`THT-Radial-5mm`, `THT-Axial-10mm`, `THT-Axial-Diode-10mm`).
- Single-row and dual-row pin headers (`PinHeader-1x4`, `PinHeader-2x5`).

Select the IPC-7351B/C density level with `--ipc-density`: `least` (Level C), `nominal` (Level B, default), or `most` (Level A). All internal geometry uses exact 1 nm integer coordinates and deterministic UUIDv5 identifiers, so repeated runs produce identical bytes.

The generator computes:

- Land sizes from IPC-7351B/C fillet goals and RMS fabrication, placement, and component tolerances (`Z_max`, `G_min`, `X_max`), NSMD ball reduction (`0.75`, `0.80`, `0.85` of ball diameter) for BGA, and IPC-7251 hole and annular-ring allowances for through-hole pins.
- Solder-mask expansion capped to keep at least the minimum solder-mask bridge (`0.10 mm` default), solder-paste reduction on SMD pads, and segmented paste grids (`50%` to `75%` paste ratio, `62%` default) on exposed thermal pads.
- Fabrication outlines (`F.Fab`), IPC courtyard rectangles (`F.CrtYd`) with exact courtyard excess, silkscreen outlines (`F.SilkS`) clipped clear of copper and mask openings, and external pin-1 or polarity marks aligned with the semantic silkscreen audit.

A JSON specification file uses `schema_version: 1`. Set `"preset"` to start from a built-in package and override fields, or set `"family"` with explicit millimetre dimensions (`body_x_mm`, `body_y_mm`, `lead_span_x_mm`, `lead_length_mm`, `lead_width_mm`, `pitch_mm`, `pin_count`, `ep_width_mm`, `ep_length_mm`, `target_paste_ratio`, `ball_diameter_mm`, `lead_diameter_mm`, `lead_spacing_mm`, `polarity`).

### Generate a STEP model and a GLB mesh

Use `--package-3d` with any of the footprint presets or a JSON specification.
For a custom part, specify the total height above the board in `body_height_mm`.

```bash
hyperroute --gen-footprint QFN-24 --package-3d --output case.kicad_mod
hyperroute --live-board case.glb
```

The first command writes `case.kicad_mod`, `case.step` and `case.glb` in the same directory.
The footprint refers to `${KIPRJMOD}/case.step`.
Keep the STEP file in the directory of the KiCad board.
You can move the footprint to a footprint library.

The second command opens the GLB file directly in the local WebGL2 viewer.
This command accepts the package files from HyperRoute and needs no KiCad installation.
Use **Stop** or press Ctrl+C to close the server.

The model uses nominal dimensions. The center of the package at the board surface is the origin.
The leads stop at Z = 0. The model omits the tails below the board.
The model uses flat faces for curved surfaces and square bends for the leads.
The height of the header insulator is 30% of the total height.
The dot identifies the first pad. On a part without polarity, it shows the pad order only.

### Check a local component model

Use this check for one footprint with one model, a pad 1 and unique pad numbers.
It supports rectangular, round, oval and rounded rectangular surface pads, and straight pins in round holes.
The check uses the faces that you identify. It cannot verify the source of the mesh or the map.

1. Export the component as a Wavefront OBJ mesh before you apply the KiCad transforms.
   Keep the model origin and axes. Use positive vertex indices and outward face normals.
2. Count the `f` records from 1. Select one planar polygon for each complete contact.
   For a straight pin, select both ends. Use the outer end as `face` and the end through the board as `tip`.
3. Identify the face for pin one from the part drawing. Identify the highest face of the body.
4. Make a JSON file such as this example for two surface pads. Replace the example dimensions and sources.

```json
{
  "units": "mm", "body_top": 3, "height_mm": 3, "pin_one": 1,
  "terminals": {
    "1": {"face": 1, "area_mm2": 0.08},
    "2": {"face": 2, "area_mm2": 0.08}
  },
  "tolerances": {
    "position_mm": {"value": 0.02, "source": "Example drawing A, note 4"},
    "seat_mm": {"value": 0.01, "source": "Example drawing A, note 5"},
    "axis_mm": {"value": 0.02, "source": "Example drawing A, note 6"},
    "height_mm": {"value": 0.05, "source": "Example drawing A, note 7"},
    "area_mm2": {"value": 0.01, "source": "Example drawing A, note 8"}
  }
}
```

For a pin in a hole, use an entry such as `"1": {"face": 1, "tip": 4, "area_mm2": 0.08}`.
The `units` field applies only to OBJ vertices. Use `mm` or `in`.
Give all five tolerances and their sources. Give the nominal dimensions after scale in mm and mm².

Use a new name for the HTML file.

```bash
python3 tools/model_check.py board.kicad_pcb J1 part.obj --map pins.json --sections sections.html > result.json
```

The JSON report uses board X to the right, Y down and Z out of the front face.
The front surface is at zero. The back surface is at minus the board thickness.
The position limit applies to contact centers and pin one. The seat limit applies to contact height and pin depth.
The axis limit applies at both ends of a pin. Each end must fit inside the drill.
Each `area_mm2` in the terminal map specifies the physical area after the model transforms.
The JSON result gives the measured physical areas as `area_mm2` and `tip_area_mm2`.
The fields `projected_area_mm2` and `tip_projected_area_mm2` give their areas in the board plane.
The field `overlap_mm2` gives the area of the projection inside the surface pad.
The tool checks the physical area of each face against the nominal area.
It also checks the shortfall from the nominal area at the same tilt and the projected area outside the pad.

Use simple, planar faces. A face with a zero projection, a warped face or a face that crosses itself gives a mismatch.
The tool rejects negative scale and reversed terminal faces.

Exit code 0 means `match`. Code 1 means `mismatch` or `unknown`. Code 2 means an input or output error.
An absent or empty terminal map gives `unknown`. A partial map gives a mismatch at each missing pad.
Open the HTML file to see each error. The side view uses the axis with the larger position error.
For a centered terminal, it shows the direction of tilt.

## Check the drill depth and inside corners

Run the [fabrication audit](FABRICATION_AUDIT.md) on the original board.
Use `--max-drill-aspect` and `--min-inside-radius-mm` with the limits from
your fabricator. The defaults of 8 and 0.25 mm are assumptions. Read the
**Fabrication advice** section of the HTML report. If the stackup is missing,
the depth check shows `not_run`. These checks do not change the route or verdict.
The corner check uses the radius of a rounded rectangle and the arcs of a polygon.

## Check the unused ends of a via

Use the original board with its stackup and filled zones. Run the board audit.
For example, if the design permits 300 µm on CLK and 400 µm on the Fast class,
and the fabricator gives a depth tolerance of ±25 µm, use this command.

```bash
hyperroute --pcb-in board.kicad_pcb --audit-board --via-stub-net-um CLK=300 --via-stub-class-um Fast=400 --backdrill-tolerance-um 25 --audit-json audit.json --report-html audit.html
```

Read **Longest via stubs** in the HTML report or `via_stubs` in JSON.
The audit has no default limit. Repeat either limit option for other names.
Use exact net and class names. Keep the project file beside the board for class assignments.
If more than one limit applies, the smallest limit controls the check. Zero is a valid limit.

- `longest` gives up to ten unused ends in decreasing order of nominal length.
  A via can have two entries. For equal lengths, the file order applies, then the top end comes first.
  The first via has index 0. An end with zero length has no entry.
- `exceeded` gives all ends that exceed a limit, including ends outside the first ten.
  The check uses the maximum length at the shallow drill depth. Equality is permitted.
- `attention` gives all ends with missing data or a risk to a contact.
  `unknown` lists vias with no known contact, unknown pad copper at an unused end, an invalid span or a drill that removes a contact.
  `unmatched_classes` lists classes that have no known via assignment.
  The status is `partial` if any of these three lists has entries. If the stackup or a thickness is missing,
  the status is `unknown`. The check has no effect on routing or the board verdict.

The audit finds contacts with tracks, arcs, pads, other vias and filled zones on the same net.
It measures from the first and last contacts to the ends of the barrel. It uses the centre of each
copper foil. A blind or buried via stops at its specified layers. For a back drill, the nominal stop
is the centre of the last layer that the drill removes. The tolerance changes the length in both
directions, within the original barrel. If the deep cut reaches the contact foil, check
`contact_at_risk`. Without a tolerance, the nominal length stays available, the range is unknown
and a limit comparison gives `unknown`. Give zero only for an exact nominal depth.

The quarter-wave frequency is an estimate. For each gap, multiply the distance between copper
centres in µm by the thickness-weighted mean of the square roots of the ply dielectric constants.
Add these values to get the electrical length L. The nominal frequency in GHz is
`299792.458 / (4 × L)`. A missing dielectric constant gives a null frequency for that end.
This model excludes pad capacitance and drill tip geometry.

## Check physical test access for each net

Save `{}` in `fixture.json` to select **HyperRoute ICT 100 mil**.
Run the first command for a JSON report on standard output.
Run the second command to include `test_access` in the board audit.

```bash
build/hyperroute --pcb-in board.kicad_pcb --test-access fixture.json
build/hyperroute --pcb-in board.kicad_pcb --test-access fixture.json --audit-json audit.json --report-html audit.html
```

The default fixture uses both sides. It requires a target diameter of at least 890 µm
and a pitch of at least 2540 µm. The assumed gap from the probe centre to a part body
is 500 µm. It increases to 2540 µm for parts higher than 5.08 mm.
Check these gaps with your fixture supplier.

To use other limits, supply all seven fields of `profile`. Each pair in `body_clearance_um`
gives a height in mm and a gap in µm. Start at zero. A higher threshold applies only
when the part exceeds that height. Use `F.Cu`, `B.Cu` or `Both` for `side`.

```json
{
  "profile": {
    "name": "Fine front fixture",
    "source": "Example limits",
    "date": "2026-12-29",
    "side": "F.Cu",
    "min_diameter_um": 890,
    "min_pitch_um": 1270,
    "body_clearance_um": [[0, 500], [5.08, 2540]]
  },
  "do_not_probe": ["V_HIGH", "CLK"],
  "heights": {"parts_mm": {"ABC123": 6.1}}
}
```

All three top-level fields are optional. Use exact net names in `do_not_probe`.
Excluded nets consume no pitch and do not appear in `no_access`.
The optional `heights` object uses the height plan of `--check-heights`.
The audit reads the height field, part data and model in that order. Only the part
heights apply here. The check skips bodies marked DNP. For `unknown_height`, it uses the
largest gap. It uses the fabrication outline or the courtyard on the probe side.
For `missing_body_outline`, check the gap yourself.

Read `nets` for the selected test pads, plated through-hole pins and exposed vias.
The coordinates are in µm in the KiCad board frame. Y increases downwards.
The smaller of the mask opening and the copper land limits the diameter.
For a drilled land the diameter is the outer diameter. Check tip fit separately.
The audit lists unverified faces in `unknown_mask` and excludes them from the count.
It tries nets with fewer choices first, then adds spare targets. The pitch applies
across nets and both sides. See `pitch_conflicts` for rejected alternatives.
Another selection can give access to more nets.

The result measures physical access only. It gives no fault coverage and does not
change the board or its verdict.

## Check assembly fault coverage

Use the default fitted assembly of a KiCad board. Put the JSON plan and the BSDL files
in one local directory. Run either command. The first writes JSON to standard output.
The second includes the same data in the board audit. Neither command changes the board
or its verdict.

```bash
build/hyperroute --pcb-in board.kicad_pcb --dft-coverage plan.json
build/hyperroute --pcb-in board.kicad_pcb --dft-coverage plan.json --audit-json audit.json --report-html audit.html
```

This synthetic plan has two required faults. The open has a planned scan check and a
recorded ICT result. The optical check has no result.

```json
{
  "revision": "A",
  "bsdl": {"U1": "logic.bsdl", "U2": "receiver.bsdl"},
  "fixtures": {
    "ict": {
      "name": "Front fixture", "source": "Example limits", "date": "2026-12-29",
      "side": "F.Cu", "min_diameter_um": 900, "min_pitch_um": 2540,
      "body_clearance_um": [[0, 500]],
      "probes": {
        "F.Cu": {"type": "spring", "tip_radius_um": 200, "slope": 0.2,
                 "shaft_radius_um": 2000, "grid_um": [1270, 0, 0],
                 "keepouts_um": [[8000, 0, 9000, 4000]]}
      }
    }
  },
  "do_not_probe": ["HV"],
  "heights": {"parts_mm": {"ABC123": 6.1}},
  "faults": [
    {"ref": "U1", "net": "DATA", "fault": "open", "checks": [
      {"method": "bsdl", "stimulus": "Drive U1.2 high",
       "observation": "Capture U2.4", "limit": "Bit is 1"},
      {"method": "ict", "stimulus": "Inject 1 mA", "observation": "Measure voltage",
       "limit": "Below 5 mV", "result": {"revision": "A", "evidence_id": "run-42", "detected": true}}
    ]},
    {"ref": "D1", "net": "HV", "fault": "reversed", "checks": [
      {"method": "aoi", "stimulus": "Illuminate D1", "observation": "Locate band",
       "limit": "Band at pad 1"}
    ]}
  ]
}
```

Supply `revision` and `faults`. Give each combination of fitted reference, connected net and
fault once. Use `missing`, `reversed`, `open` or `short`. List all checks for that fault
together. Use an empty array for a fault without a check. The report counts each fault
once if any eligible check has a result with a nonempty evidence ID, the current
revision and `detected` set to true. This records evidence that the check detected the
fault. It does not say the assembly passed. Keep the original results when you change
the plan revision. Old results remain visible and lose credit. The audit trusts the
supplied records. It does not run a tester or authenticate the evidence.

Only `ict` and `flying_probe` require a selected target on the net. Supply a separate
profile for each method under `fixtures`. Use the seven fields from the physical
access check and add a `probes` entry for each enabled side, `F.Cu` or `B.Cu`.
Give the probe type and the three cone limits. At height Z in µm the probe radius
is the smaller of `shaft_radius_um` and `tip_radius_um + slope × Z`. The cone
must clear the body at its full height. Contact blocks the probe. An unknown height
uses the shaft radius. Check each entry in `missing_body_outline` by hand. The audit
cannot check a gap without a body outline or courtyard. The tip diameter must fit the land. Check drilled land fit
separately. An optional square `grid_um` gives the pitch and the X and Y origin.
Omit it for free movement. Each optional `keepouts_um` box gives the minimum X and Y,
then the maximum X and Y in board coordinates. The audit expands each edge by the tip
radius. See `shadowed`, `off_grid` and `in_keepout` for excluded targets.

For `bsdl`, map references to local file names. The reader accepts one IEEE 1149.1
entity, scalar BIT ports, BIT_VECTOR ports, a literal PIN_MAP or a PHYSICAL_PIN_MAP
with a PIN_MAP_STRING constant, and BOUNDARY_REGISTER cells of types BC_1 to BC_10.
Other cell types give no control or observation. Select the correct
package for the fitted part. The report lists control and observation by reference,
pad number and net. A scan check needs two distinct pins on that net, one to drive
and one to sense. The reference under test must supply one of them. A missing file
or assignment gives no scan credit. See `unknown_bsdl` for fitted U or IC references,
assigned models and scan checks without files. The audit skips DNP components.

Use `aoi`, `axi` or `functional` for optical, X-ray or functional checks.
These checks keep their own results without probe or scan access.
Read `uncovered_nets` for nets without assigned faults and nets with any required
fault that still lacks evidence.

## Prepare boundary scan and ICT vectors

Use the C++ library in `kr/boundary_scan_ict_proof.hpp`. The library reads
local data only. Use the synthetic example in
`tests/test_boundary_scan_ict_proof.cpp` to prepare a `kr::scan::Board`.

1. Put the device reference and BSDL text in `chain` for each device.
   Start at TDO and continue to TDI. Check the package and register lengths.
2. Set `pads` from `kr::cosynth::pad_states(files, power, phase)`.
   Include each other connected terminal, its voltage in mV and its pull.
   Use the same schematic revision for all inputs.
3. List the live rails in `powered`. List only physically disconnected
   pads in `isolated`. Add each permitted output to `permit`.
   Release its system driver before the test.
4. Set `clamps` for each power enable, FET gate and relay control.
   Use `false` for inactive low and `true` for inactive high.
   Supply a pull that holds the safe level when the driver releases the net.
5. Put each AC path in `differential`, positive net first. Use a common
   signal name for both ends of each path across the coupling capacitor.
   Check that the devices support the two-clock EXTEST_PULSE profile.
6. Copy the fixed ICT contacts from the electrical test program to
   `contacts`. Use one high impedance input per selected fixture pin.
   Keep these inputs connected during capture. Do not apply a probe voltage.

Call `kr::scan::generate(board)`. Invalid input can cause
`std::invalid_argument`. If `program.proof.failure` has a value, stop.
Read the scan number, step, net, pin and reason. Correct the model or
the fixture. Do not bypass a mask.

Use `kr::scan::check(board, program.scans)` to repeat the proof.
The JSON output gives the serial bits in time order. A mask bit of one
selects a comparison. Each ICT entry gives the site, fixture pin and
expected value at capture. The SVF and STAPL outputs use hexadecimal
words. Keep the JSON probe schedule with these files.

Compare `accessible` and `excluded` with the required net list.
For N accessible nets, require 2N stuck faults and N(N - 1)/2 bridge faults
for full model coverage. An empty list gives no test evidence. The results
describe the test model. They do not show that a board passed a test.
Before use on hardware, verify the rail sequence, pulse timing, current
limits and safe exit procedure with the fixture manufacturer.

## Find an input pin without a connection

An open input can float and change the function of the circuit. The board audit finds such a pin:

```bash
build/hyperroute --pcb-in board.kicad_pcb --audit-board --audit-json audit.json --report-html audit.html
```

Read **Pins without a connection** in the HTML report, or `open_pins` in the JSON file.

- `findings` has each `input` or `power_in` pin that is alone on its net or has no net.
- `notes` has each open pin that can drive: output, tri-state, bidirectional, open collector, open emitter or power output.
- A passive pin gives no message.
- Each row has the part, the pin number, the pin name, the pin type, the net, the layer and the position.

The pads with one number in one part are one pin. The `unnumbered` list gives one `pin.missing_number` entry for each typed copper pad without a number. The check cannot identify its pin. A pin with a no-connect mark in the schematic is not a finding.
With an assembly list, only fitted parts in that assembly can connect pins. Without a list, the check skips DNP parts but counts their pads as connections.

The pin types come from the schematic. A board without pin types gives the status `not_run`. This is not a pass.
The status `partial` means that the check examined some pins but other pins have no type or typed pads have no number. `pins_without_type` counts pins without a type. The text report also gives this number.

These rows do not change the verdict or the exit code. `verdict.reasons` has `open_input_pins=N`.
The check reads the net list. It does not read the copper: a pin that the router left open has a net with other pins.
The [review record](#write-a-review-record) also has the messages of KiCad's electrical rules check for the same pins.

## Merge KiCad revisions offline

Install HyperRoute and KiCad CLI 10.0.9 on the local computer.
Put both programs on the search path.
Use a flat schematic with one symbol per reference.
Give each symbol and footprint a permanent UUID.

### Set the Git driver

Add these lines to `.gitattributes`.

```gitattributes
*.kicad_pcb merge=hyperroute
*.kicad_sch merge=hyperroute
```

Run these commands at the root of the repository in Git Bash.
Replace `unit.kicad_pro` with the path to the fixed project file.

```sh
git config --local merge.hyperroute.name 'HyperRoute KiCad merge'
git config --local merge.hyperroute.driver 'hyperroute merge-driver --base %O --ours %A --theirs %B --out %A --merge-project unit.kicad_pro'
git config --local merge.hyperroute.recursive binary
```

Git supplies one file at a time. The driver reads the file type from the root of the syntax tree.
Git can omit the driver for a change on only one branch.
Use the paired command below to check the complete design before you accept the merge.
The single-file command cannot certify schematic parity.

### Check a board and its schematic together

Keep the project rules fixed across the three revisions.
Put the optional `.kicad_dru` file next to the project file with the same stem.
Create the output directory before you start.

```sh
hyperroute merge-driver --base base/unit.kicad_pcb --ours left/unit.kicad_pcb \
  --theirs right/unit.kicad_pcb --out merged/unit.kicad_pcb \
  --companion-base base/unit.kicad_sch --companion-ours left/unit.kicad_sch \
  --companion-theirs right/unit.kicad_sch --companion-out merged/unit.kicad_sch \
  --merge-project unit.kicad_pro --report merged/check.json
```

In the desktop application, select **Semantic Merge** under **Audits & Sign-Off**.
Supply the same paths. Use a different path for the report.
Without `--merge-project`, the driver compares the project files and rule files beside all three inputs.
If these files differ, specify one fixed project.
If all three inputs lack a project, KiCad uses its default rules.

- Exit 0 means that the checks passed. Review the reference changes and the copper repairs.
- Exit 1 means that the driver found a conflict. Read `conflict` and `witness` in the JSON report.
- Exit 2 means that the checks are incomplete. Correct the input or the local tool installation.

On a conflict, the driver keeps the design files intact.
It writes the conflict marker to standard output and to the optional report.
The marker identifies a field or a rule and the affected objects.
For copper, `copper_box_nm` gives the lower and upper corners in nanometers.
The `library_warnings` list identifies library link problems from the input branches.

For a reproducible regression, the witness lists the smallest set of edits from both branches for that rule.
The search can take exponential time.

The CLI checks the KiCad rules. Use the C++ interface for additional project contracts.
Set `kr::merge::Options::guarantees` to a function that checks each supplied design.
Return a stable identifier for each failed SI or project rule.
For circuit crates, return `kr::merge::failures(kr::crate::prove(catalog, lock, board))` for that revision.
Stop with an exception if the revision lacks the necessary evidence.

## Check circuit crates before layout

Use the C++ library in `kr/circuit_crate.hpp`. Keep the archive and the lock in binary mode.
The library uses no network service. No command-line option or GUI setting changes.

1. Put the module files and the five boundary contracts in a `kr::crate::Module`.
2. Call `pack(module, seed)` on a trusted computer. Save the returned bytes as a `.hrcrate` file.
3. Keep the private seed outside the project. Give the public key to the receiver through an independent channel.
4. Set `Catalog::trusted_keys` by module name. Supply the local archives and the required root versions.
5. Call `resolve(catalog)`. Save the exact result as `hr.lock`.
6. Specify the board limits, one site per module and each return path in `Board`.
7. Call `prove(catalog, lock, board)` before placement. Stop on an exception or a negative margin.
8. Call `replay(catalog, board, proof)` before you accept a proof. Continue only if the result is true.

Use a full SemVer version with three numbers from 0 to 1,000,000.
Examples of ranges are `1.2.3`, `^0.2.1`, `~1.2.3` and `>=1.2.0 <2.0.0`.
Use one space between comparisons. A prerelease needs an explicit prerelease comparison with the same three numbers.
Build metadata does not change precedence. Keep one archive per version.
If the local catalog changes, use `verify_lock` to check the selection again.

Use the same rail, return and bus names for connected ports.
Use a unique board reference and pad number for each pad.
Specify the extra inrush above steady current. Include all simultaneous starts.
Give each receiver its permitted skew. Give the driver the worst skew at the receivers.
Specify absolute temperature in millikelvins. Specify the trace, space and drill floors in micrometers.

For a project with a power tree, set `Board::power` to the Item 959 tree and intent.
For a full pad check, also set `Board::firmware` to the Item 960 files for the same revision.
Include a valid `.hremcomp` or `.hrintent.json` file when the module uses that data.

Each proof row gives the domain, assumption, consumer, contributors, resource, actual value and limit.
For example, a peak of 1,050 mA on an 800 mA rail gives a margin of -250 mA.
A larger regulator can correct that failure. It cannot correct a shared return with excessive ground bounce.
Use a separate return or reduce the current slope. Repeat the check after each change.

A pass applies to the declared envelopes. The publisher must qualify the limits against the actual module.
The check does not derive field strength from EM samples or check the final copper geometry.
Do the layout checks and KiCad DRC after routing.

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
- `hyperroute-kicad-pcm-<version>-<os>.zip` contains the IPC plugin and the router for KiCad 10.

**From source** (CMake 3.20+ and a C++20 compiler):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --parallel 8   # optional: the test suite
```

The binary is `build/hyperroute` (`build/Release/hyperroute.exe` with Visual Studio).

### Standalone desktop archives

The release workflow builds the following artifacts separately from the nine
CLI, manual plugin and PCM archives. When available, open the release workflow
run and select the artifact for your machine. The combined `release-files`
artifact keeps these ZIPs in `gui/`. At `42e19c128` the tag publisher uploads
only `dist/`. Check the workflow run if the GitHub release lacks a desktop ZIP.

| Platform | Actions artifact | Archive | Start after extraction |
|---|---|---|---|
| Apple Silicon | `gui-macos-arm64` | `hyperroute-gui-<tag>-macos-arm64.zip` | Open `hyperroute-gui.app` |
| Windows x86-64 | `gui-windows-x86_64` | `hyperroute-gui-<tag>-windows-x86_64.zip` | Run `hyperroute-gui.exe` |
| Linux x86-64 | `gui-linux-x86_64` | `hyperroute-gui-<tag>-linux-x86_64.zip` | Run `./hyperroute-gui` |

Extract the whole archive. Keep the router, local worker and `setup/` resources
together. The macOS app carries them inside the bundle. The worker alone
does not supply a qualified model. See [Desktop GUI](#desktop-gui-hyperroute-gui)
to build from source and [Local AI](#local-ai-quick-start) for setup.

The December [Windows](../bench/sweeps/2026-12-30_item137-studypc-windows-x86_64-release-dryrun/README.md),
[Linux](../bench/sweeps/2026-12-30_item137-ub1-linux-release-dryrun/README.md)
and [M4 Pro](../bench/sweeps/2026-12-30_item137-m4pro-macos-arm64-release-dryrun/README.md)
dry runs found that standalone `--prompt` needed the Python helpers. Use
[Prompt Studio](#prompt-studio) from a checkout or keep the matching `tools/`
directory beside the router. The dry runs predate these GUI packages.

### Check a release archive

Each CLI, manual plugin and PCM ZIP has a CycloneDX 1.5 software bill of materials (`.sbom.json`) and an in-toto statement
(`.provenance.json`). The statement uses SLSA build provenance v1. The records have no digital
signature. The digest alone cannot identify the publisher.

1. Get the ZIP, both records and `<os>.manifest.json` from the same trusted release.
2. Read the `signature` field in the manifest. It applies to the router executable only.
   - `unsigned` means that the workflow supplies no publisher signature.
   - For `signed`, check the publisher on the **Digital Signatures** tab of the Windows executable.
   - For `signed and notarized`, run `codesign --verify --strict hyperroute` in the folder of the extracted macOS router.
     Then run `spctl --assess --type execute hyperroute`.
3. Calculate the SHA-256 digest of the ZIP. Replace `FILE` with its path.
   - On Windows, use `Get-FileHash -Algorithm SHA256 FILE`
   - On Linux, use `sha256sum FILE`
   - On macOS, use `shasum -a 256 FILE`
4. Compare the digest with the manifest entry, `metadata.component.hashes[0].content` in the SBOM and `subject[0].digest.sha256` in the statement.
5. Compare `predicate.buildDefinition.resolvedDependencies[0].digest.gitCommit` with the release commit.
6. If a check fails, stop. Do not install the package.

### Install the IPC package with KiCad 10

The release workflow makes a local package. It does not submit a package to the KiCad catalog.

1. Select the PCM ZIP for `windows-x86_64`, `linux-x86_64` or `macos-arm64`.
2. Check the archive as specified above.
3. Open **Plugin and Content Manager** in the KiCad project manager.
4. Select **Install from File**.
5. Select the intact PCM ZIP.
6. Apply the changes.
   Do not install a second copy of the IPC plugin.
7. Continue at step 3 of the IPC procedure below to enable the API.

### Reproducible release builds

Use the same Git commit and toolchain for both builds. Save each `dist` folder as `dist-a` or `dist-b` before the comparison.
Compare the unsigned archives. A publisher signature changes the executable and the ZIP files.
For this Linux example, install Ninja and the Vulkan development files.
Use Python 3.12 and CMake 3.22.1 or later. Start each build in a new directory.

```bash
export SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)
COMMIT=$(git rev-parse HEAD)
python3 tools/build_ai_runtime.py ai-sdk
ZERO_AR_DATE=1 cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DKR_REPRODUCIBLE_BUILD=ON -DKR_AI_RELEASE_SDK=ai-sdk -DKR_BUILD_COMMIT="$COMMIT"
ZERO_AR_DATE=1 cmake --build build --target hyperroute hyperroute-ai-worker --parallel
python3 tools/package_ai_runtime.py package ai-runtime.zip --runtime-only \
  --worker build/hyperroute-ai-worker --manifest build/ai_runtime_manifest.json \
  --notice llama_cpp=ai-sdk/llama_cpp.LICENSE.txt --notice onnxruntime=ai-sdk/onnxruntime.LICENSE.txt
python3 tools/package_ai_runtime.py verify ai-runtime.zip --expected-sha256 "$(sha256sum ai-runtime.zip | cut -d' ' -f1)"
python3 tools/package_release.py --ai-runtime ai-runtime.zip --binary build/hyperroute --tag "v$(python3 tools/check_version.py)" \
  --platform linux-x86_64 --out-dir dist --source-date-epoch "$SOURCE_DATE_EPOCH"
python3 tools/build_pcm_package.py linux-x86_64 --ai-runtime ai-runtime.zip --binary build/hyperroute --source-date-epoch "$SOURCE_DATE_EPOCH"
python3 tools/check_reproducible.py dist-a dist-b
```

`-DKR_REPRODUCIBLE_BUILD=ON` removes build directory paths, timestamps, and non-deterministic linker metadata on Linux, macOS, and Windows MSVC. `tools/package_release.py` writes sorted zip entries with fixed permissions and the `SOURCE_DATE_EPOCH` UTC timestamp. `tools/check_reproducible.py` compares two binaries or archive folders bit for bit and prints the first differing ELF, PE, Mach-O, or ZIP location when they differ.

## Job files

Use `hyperroute --job-file request.json` to avoid the command line length limit.
Use only trusted requests. A request can run any CLI operation with your file permissions.

```json
{
  "schema": "kr.job.v1",
  "v": 1,
  "request_id": "route-8",
  "document_id": "amplifier",
  "revision": 8,
  "working_dir": "project",
  "args": ["--input", "power stage.dsn", "--output", "power stage.ses", "--report", "route.json"],
  "result_path": "result-8.json"
}
```

Only `schema`, `v` and `args` are mandatory. Use strings for the identifiers and a nonnegative 64-bit signed integer for `revision`.
Supply the exact argument strings without the program name or shell quotes.
The CLI rejects other command line arguments, nested `--job-file` arguments, unknown fields, duplicate keys and NUL characters.
Use UTF-8 and a maximum of 1 MiB for each JSON file.

The CLI resolves `working_dir` from the directory of the caller. The job uses that directory for all relative paths, including `result_path`.
Use a new result file in an existing directory. Keep this path separate from all job outputs.
The CLI writes the result atomically after the command returns. It keeps the usual output streams and exit code.
A malformed request returns 64. A result write failure returns 1.

The result has `schema` equal to `kr.job-result.v1`, `v` equal to 1, `exit_code`, `status`, `elapsed_ms` and `artifacts`.
It includes the original `request_id` and `revision` if present. It can also include `summary` and `error` strings.
The status values are `ok` (0), `error` (1 or 4), `partial` (2), `drc_failed` (3) and `usage_error` (64).
The format also permits `cancelled` (2). A forced stop can prevent the process from returning a result.
The artifact map lists published routing outputs such as `session`, `pcb_out` and `report`. Other commands can return an empty map.

### Private worker

Construct `kr::WorkerClient` with the path to the CLI. Call `start()` and then `ping()`.
Call `run_job(request, callback)` once per job. Wait for the result before the next request.
The callback receives a numeric request ID, a sequence number and the event name.
Use this numeric ID for `cancel(id)`, even if the job has its own string `request_id`.
Another thread can call `cancel`. The router checks the stop flag at its usual cancellation points.

Each job uses the original process directory as the base for `working_dir`.
The worker returns a `JobResult` even if you omit `result_path`.
It rejects nested worker and editor sessions.
Use `stdout_tail()` and `stderr_tail()` for the last 64 KiB of each diagnostic stream.

Call `shutdown()` for a normal exit. If the parent closes the control pipe, the worker requests cancellation and exits.
A transport failure raises `kr::WorkerError`. Call `start()` again for a new worker.
Check the output files before you repeat an interrupted job. The client never repeats a job automatically.

#### Route an open DSN

1. Call `open_document(path, rules)` with a UTF-8 DSN path. Keep the returned `document` with its ID and revision.
   The optional `kr::worker::Rules` sets the minimum, edge, hole and hole-to-hole clearances in micrometres.
   As in the CLI DSN mode, check the diagnostic stream for project minima and custom rules that the DSN cannot carry.
2. Set `document`, `session` and `report` in a `kr::worker::DocumentRoute`. Use separate output paths.
   Leave `only_nets` empty for the whole board. The default is one thread. A positive `max_expansions` requires one thread.
3. Call `route_document(route, callback)`. Each progress sample gives the request ID, revision, sequence,
   phase, pass, conflicts, provisional connection counts and expansions. The worker can skip intermediate samples.
   Use `cancel(sample.id)` to stop the active request. A stop before publication leaves both output files unchanged.
4. Check the result for `ok`, `partial`, `cancelled` or `error`. The JSON report gives the same counts,
   fingerprint and cache hits. The result lists each file that the worker published, even if the next write failed.
5. Call `close_document(document)` when you finish. Open the DSN again after an input or rule change,
   a worker restart or eviction. The worker retains at most four open handles and evicts the oldest first.

For the activity overlay, give one display thread the numeric request ID and revision from the progress callback.
Call `client.display_activity({id, revision})` with these two unsigned values.
Replace the complete overlay on each refresh. An empty frame clears it.
Each frame shows up to 32 segments from the latest route checkpoint in KiCad coordinates (micrometers).
Cancellation, completion and a lost worker clear the overlay.

#### Python worker for the IPC plugin

The plugin starts a new CLI process for each route by default.
Set `HYPERROUTE_WORKER=1` to reuse one private worker for HyperRoute jobs in the same plugin process.
This option keeps the full CLI report and works with candidate previews.
The plugin closes the worker at process exit. It never repeats a failed job automatically.

For direct access to the document cache, use the standard-library client from the IPC plugin directory.
The callback receives a dictionary for each progress event or heartbeat.

```python
from worker_client import WorkerClient

with WorkerClient(router_path) as client:
    document = client.open_document(dsn_path)
    if document["status"] != "ok":
        raise RuntimeError(document["error"])
    result = client.route_document(document, session_path, report_path, progress=print)
    client.close_document(document)
```

Check `result["status"]` and `result["artifacts"]` before you use the output.
Use `client.cancel(event["id"])` to stop the active job.
After a transport error, call `start()` and open the document again.

## Mobile Studio

The hub is off by default. Start it from a checkout on the computer that renders the board.
Select a local project folder. A paired device can list and render all eligible boards in that folder and its subfolders.
Use only trusted boards and a local model library. The hub copies only the board to a temporary folder for each pass.
Project-relative models can be absent. The renderer can then use substitute shapes.

For a local check, run the command below. Open the private link on the same computer.
The default address is `127.0.0.1`. Port `0` selects a free port.

```sh
python3 tools/studio_render_hub.py --project examples/tutorial --executable build/hyperroute --port 0
```

For a phone or tablet, connect both devices to the same trusted LAN.
Replace `192.168.1.20` with the address of the selected desktop interface.
Use a local PEM certificate chain and its private key. The device must trust the certificate.
The certificate must include the selected IP address in its subject alternative names.
Do not ignore a certificate warning.

```sh
python3 tools/studio_render_hub.py --project examples/tutorial --executable build/hyperroute \
  --allow-lan-interface 192.168.1.20 --port 8080 --cert server.pem --key server-key.pem --qr pair.svg
```

1. Open the new SVG file on the desktop. Scan the code with the device. Open the link in Safari on iOS or Chrome on Android.
   You can also open the address before the `#` and enter the token after the `#` in **Pair**.
2. Select the board and camera. Drag one finger to turn the view. Pinch to zoom. Move two fingers together to pan.
   Tap the board or a part to focus on the nearest surface. Select **Reset view** to clear the changes.
3. Select the solder mask, finish, stage and tone map. Each change stops the previous render.
   The first preview uses one sample per pixel at 320 × 200. The second uses four at 768 × 480.
   The last pass uses 16 at 2048 × 1280. For less noise, select 64 or 256 samples per pixel.
   Select **Save 2K PNG** after the last pass. Each pass has a limit of 300 seconds.
   If the renderer reaches the limit, select fewer samples.
4. Press Ctrl-C on the desktop to close the socket and remove the QR file. Remove the file manually after an abnormal stop.

### Access limits

- The hub accepts one numeric IPv4 address. Use loopback or an address in `10.0.0.0/8`, `172.16.0.0/12` or `192.168.0.0/16`.
  Wildcards, public addresses, host names and IPv6 are refused. Do not forward the port. Keep the firewall restricted to the trusted LAN.
- Keep the terminal, private link and QR file private. The link contains a new secret for each start.
  The browser removes the fragment and signs each API request. Only the empty pairing page is public.
  Keep the clocks less than 30 seconds apart. Repeated signatures and expired tokens fail.
- The session expires after 600 idle seconds or one hour in total. Use `--idle N` for an idle limit of 1 to 3600 seconds.
  Expiry stops active renders. Restart the hub and pair again to get a new token.
- Without `--cert` and `--key`, the hub uses HTTP. Request signatures do not encrypt board names or images.
  An intermediary can change the page and obtain the secret. Use TLS on a LAN. The hub needs no internet access.
- The default device is automatic. The renderer can use the CPU if Metal is unavailable. Use `--device cpu` to select the CPU.
  The default is one render at a time. Use `--concurrency N` for one to four render slots.

## Prompt Studio

From a checkout, run `python tools/prompt_studio_ui.py --port 0 --browser`.
Put the router on PATH or set `KR_ROUTER` to its executable. Install KiCad CLI for
electrical and design rule checks and ngspice for the supported analog checks.
The browser connects to the printed loopback address. Choose a starter or write
a low-voltage description and select **Generate PCB**. Check **Assumptions & Spec**,
the BOM, the preview and **DRC & SPICE Proof** before opening the project.
Use **Download KiCad schematic** in the proof panel to save the generated sheet.
SPICE is marked as not applicable when there are no analog checks.
The indicator starter supports one or two LEDs on a shared supply. Requests for
more LEDs or a separate terminal per indicator need a different design.
The schematic catalog accepts supplies up to 17 V. Individual parts can have lower limits.
The CLI returns 2 for a safety refusal and saves the details in `pipeline_report.json`.

Enter a change under **Follow-Up Refinement** and select **Refine**. Invalid sizes leave
the last board available. **Undo Previous Revision** returns to the preceding project.
Use **Stop studio** to end the local session. Files remain under `HyperRoute/Boards`
in your home directory unless you set `--output`.

## Local AI Quick Start

See the [Local AI User Guide](AI_USER_GUIDE.md) or its [printable PDF](AI_USER_GUIDE.pdf)
for a worked board query, model selection, evidence checks and deployment.

### What works in the desktop app

The desktop app connects the Local AI panel to a local worker for setup,
board questions and review. It can show evidence and export a review pack.
Routing works with AI disabled. The Studio hardware ray tracer, spatial
review overlays, guided design review and privacy inspector have separate
library tests. Their timings do not mean the desktop app exposes those tools.

**Model status on 31 December 2026.** None of the four [Round 5 exports](../bench/sweeps/2026-12-30_v8-optionb-r5-m5max/README.md)
passed every check. No Round 5 pack was signed, installed or activated. The
tiers below describe hardware targets. The catalog in an installed build can
offer a different set. Round 6 and verifier-guided training are planned.

### Pin a design requirement

Open the board and its root schematic. Select **Copilot**, **Watch**, then
**Pin a requirement**. Enter a unique ID. Select a metric and enter the object
and value. Select **Pin card**. For a sentence, enter the ID and select **Pin English**.

The editor accepts complete sentences in a limited vocabulary. Examples follow.

- `Keep VDD voltage between 3100 and 3500 mV`
- `Keep VDD ripple at most 25 mV`
- `Keep VDD current at most 500 mA at 80 percent`
- `Keep HV:LV creepage at least 8000000 nm per IEC60664-1 at 400000 mV`
- `Keep U1 junction at most 95000 mC`
- `Keep CLK outside analog ADC on F.Cu from 1000000 2000000 to 3000000 4000000 nm`
- `Keep PA2 pinmux at UART_RX`
- `Keep U1.1 boot at low`
- `Keep VDD:PLL delay at least 200 us`

The editor adds the pin to `.hrintent.json` in the board directory.
The current example permits 400 mA. The voltage window includes both endpoints.
Use integer values. The unit `mC` means millidegrees Celsius.

Use `.hrintent.insulation.json` in the same directory for the two named domains.
Use the format of `--insulation-domains`. Use `pinmux.c` for active item 822
records such as `PINMUX(UART_RX, PA2);`. The boot check reads direct
connections to GND, VCC or VDD. It cannot determine the state of a floating pin.

For each heat source, supply `PowerDissipation` with units, `HR_Ambient_C`
and `HR_ThetaJB_C_per_W` as footprint properties. Supply `HR_ThetaJC_C_per_W`
for a case temperature. Use the same ambient temperature for all heat sources.
Rail and sequence checks need a host measurement for the current revision.
**Unassessed** means that the check lacks evidence. It does not indicate compliance.

An **Intent Drift** alert gives the ID, the measurement and the limit.
If only the board or sheet changed since a pass, select **Check previous revision
as Ghost Fix**. This candidate restores the complete previous document.
Enter the Ghost review inputs and select **Check on CPU**. Examine all changes
before you select **Accept**. Reject leaves the document unchanged.
Undo restores the original bytes in one step. For the Rev B changelog,
use `.hrintent.eco.jsonl` in the same directory. Each accepted fix adds
one record with the revision hashes, the measured values and the Ghost digest.

### Read a table or curve from a PDF on macOS

1. Activate a local vision pack with its matching `mmproj` file. Select one
   fitted part. For pins, open the matching schematic next to the board.
2. In Local AI, expand **Digitize local datasheet**. Set the page number.
   Select 100% for 300 dpi or 200% for 600 dpi. Select **Open PDF page**.
3. Check the displayed part, PDF and page. Use **Find region** or drag a
   box around one table, map or plot. Include the axes and units. Select
   the region type. For an SOA plot, enter a known power limit in whole
   watts if available. Zero omits this check.
4. Select **Read crop**. If the image exceeds 4,180,000 pixels or 4,096
   pixels on one side, use a smaller box or 300 dpi. A pin table must
   include the complete symbol. An `unassessed` result has no usable values.
5. Compare each numbered field with the image. Check the pin designations,
   units, scale and sample order. A confidence score is only an estimate.
   Correct the text if necessary. Select **Confirm** or **Reject** for
   each field. A rejected or edited field blocks the write until confirmed.
6. Select **Commit confirmed region** to append the evidence to the local
   project index. **Undo datasheet commit** restores the previous index if
   no other edit occurred. The project keeps its local copy of the PDF.

### Run with zero cloud access

1. Open a board. Select **Copilot** and **Routing heatmap**. Check the
   orange areas first. This local estimate works before you add a language
   model. The first layer has index zero. Rows start at the top.
2. Open **Local AI: Setup**. Read the recommendation. If necessary, open
   **Advanced** and select **Trust public key...**. Use the public key from
   your administrator. Select **Import .hrpack...** or **Install recommended
   pack**. Leave experimental packs off. For an online installation with a
   signed download list, select **Download or resume recommended pack**.
   Select the same button after an interruption to resume.
3. Wait for **Pack verified. Local chat is ready.** Check that system isolation
   is active. If a check fails, use the board tools. Outside the editors,
   press Ctrl+K or Command+K to open the copilot. Select **Ask** to submit a
   board question. Select **Stop** or press Esc to cancel. Check the
   citations and board revision.
4. For the separate [Prompt Studio](#prompt-studio) translator, set
   `HYPERROUTE_AI_PACK_PATH` to a verified local GGUF file and
   `HYPERROUTE_AI_PACK_SHA256` to that file's digest. Set `KR_AI_WORKER` to the
   matching worker executable. **Local AI (offline)** identifies a translation.
   **Deterministic Fallback** means the rule parser ran. Inspect the parts,
   assumptions and proof before accepting either result.

### Check a bench capture

Open the PCB and its matching root schematic. In the desktop, drop a local `.png`
or `.csv` file on the window. Put the calibration file beside it. For example, use
`scan.png.bench` for `scan.png`. Start the calibration file with the SHA-256 digest
of the capture bytes in lower case, a space, then one of the lines below.
Use spaces between fields. Use the native KiCad coordinates in mm with Y down.

| Capture | Fields after the digest |
| --- | --- |
| FLIR PNG | `thermal F.Cu 0.5 N`, then N marks, ambient C, minimum rise in C and one temperature in C per pixel in row order |
| Assembly PNG | `optical F.Cu 0.5 N`, then N marks and one or more observations such as `bridge 15 20 35 40` |
| Scope | `scope F.Cu 0 "GATE" 0 3.3 5` for segment 0, low and high voltage, then probe distance in mm |
| TDR | `time F.Cu 0 "GATE" 4 50 20 -1` for effective permittivity, nominal ohms, rise time in ps and reference fill index. Use `distance` for a distance axis. Use -1 for no reference. |
| Near field | `field F.Cu 0 0 0 40` for X and Y offset in mm, angle in degrees and minimum field in dBuV/m |

Replace F.Cu with the measured layer. Use 4 to 128 distinct marks. Each mark has
four numbers, pixel X and Y from the top left, then PCB X and Y at a pad center or
an outline vertex. Use more than four marks to check the fit. The maximum allowed
error is 0.5 mm. Decrease it for small pads. Check the orientation before you use
the results. For optical observations use `bridge`, `tombstone`, `reversed` or
`missing` followed by the left, top, right and bottom edges in pixels.

For a scope, TDR or field scan, supply a CSV with the header `time_s,voltage_v`,
`time_s,z_ohm`, `distance_mm,z_ohm` or `x_mm,y_mm,field_dbuv_m,freq_mhz`.
For a PNG plot put the same CSV table below the calibration line. Use increasing
time or distance. Measure from the start of the selected straight segment. Segment
and filled polygon indices start at zero in file order. Omit keepouts and islands
when you count fills. Use a single reference fill only when it covers the return path.

In **Bench diagnosis**, check the maximum and RMS error. Select **Probe PCB and
schematic** to see the pin and net. Check both pads of a bridge. A local model with
a vision projector can confirm a measured observation. The checks work without it.
For an unlocked hot trace or impedance step, select **Review Rev B trace width**.
For ringing at a fitted zero ohm resistor, select **Review 10 ohm link**.
Review the proposed copy as described below. Other remedies require manual design work.
Repeat the bench test after a change.

### Use canvas commands

Open Local Board and the matching root sheet. Select a part, a track, a via,
a net or a marker. You can also drag a box around an area. In the schematic
editor, use the Select tool. Press **Ctrl+K** or **Command+K** to see up to
three edits. Right-click to open the radial menu. A right drag pans the view.

Point to an edit or use the arrow keys, Tab, Shift+Tab or 1 to 3. The canvas
shows the proposed geometry. An unverified edit has no solver readings. Compare the DRC and ERC counts,
the change in pad HPWL and the change in peak temperature. Press **Esc** to
discard the preview. Press **Enter** or click an edit to repeat the checks and
apply it. Use **Undo** in the review to restore the original document.

If the project inputs are missing, **Enter** opens the review form below.
Select **Use fixed loads for canvas commands on this revision** only if the
same SPICE deck and heat loads are valid for all proposed edits. Enter the same
values for both copies. Select **Check on CPU** and then **Reject** to return
to the canvas with the approved inputs. A change to the design requires new
inputs. For a pull-up or protection edit, first check the circuit limits in
the schematic coach.

### Review an AI edit on the desktop

1. Open the board and its matching root sheet. The project must specify the minimum
   copper clearance. Open Enclosure CAD Studio before you propose a cutout.
2. Select **Preview** for a placement or support circuit. For a wider trace, select
   an unlocked segment in Local Board and enter its new width in the copilot.
   For a cutout, enter a Code Mode command such as `slot(8,8,-1,8,2,4)`.
3. In **Review AI edit**, enter the project limits. Supply the SPICE deck with its
   voltage probe and the heat loads for each revision. Enter pairs such as
   `U1 0.15 R1 0.02` for the loads in watts. For each differential pair, enter
   both net names, width, gap and tolerance in micrometres, target impedance and
   tolerance in ohms, maximum skew in ps and maximum reflection. For example,
   `TX_P TX_N 200 200 25 100 25 1.1 0.16`. Select **Check on CPU**.
4. Compare **Before** and **After** on the canvas. Toggle each layer to inspect
   changes that overlap. Check the rule counts, voltage
   margin and peak temperature. A new fault blocks **Accept**. If a check cannot
   finish, correct its inputs and request a new preview.
5. Select **Reject** to discard the edit or **Accept** to change the open document.
   Select **Undo** before another edit to restore the original bytes. Save separately.
   Run KiCad checks on the saved project before release.

### Check a net and stop a reply

Select a pad on a net with two pads. In **Local AI**, select **Check selected
net**. The local worker checks the logical connection and the distance between
pad centres. The snapshot and request must fit in one 1 MiB JSON line. A
logical connection does not prove that copper joins the pads.

Each tool shows its name, arguments, state and elapsed time. Select a verified
reference or net to locate it on the board. Read generated text as an
unverified estimate. Click **Stop** or press **Esc** to discard the draft.
Completed verified results and their links stay on the card. A board change
clears the card. If the worker connection fails, reload the local pack.

Expand **Watch** or use **Pre-flight coach**. Move the pointer to a dangling
via or orphan stub warning. When the check is ready, select **Fix** to open
the **Ghost Diff**. The preview can include other unlocked items of the same
type. It checks connectivity and DFM on a private copy. It does not change
the board or certify DRC, ERC or SI. Move away to cancel the calculation.
The limit is 8 MiB per board. Foreground work can pause this check.

### Review evidence in the KiCad IPC copilot

In the KiCad 10 PCB Editor, open **HyperRoute: Open Copilot** from the plugin
actions. The toolbar button is hidden by default. Select a part, pad or net and
refresh the selection to inspect board facts and **Watch** offline. Chat
requires a host-supplied qualified pack and a sandboxed worker with the
matching runtime whose loaded model answers a known question and refuses a
missing fact. Snooze **Watch** for ten minutes or dismiss the current findings.
When the host supplies a placement preview, check the wire length, crossing and
loop inductance changes before applying the group. Use **Undo Placement** to
reverse that group. The desktop exporter prompts for a folder. The plugin uses
its own review directory.

Read each claim's evidence badge. **Solver-Verified** means a local check supports
it. **Datasheet-Cited** points to a specific page. **Board-Read** reports a fact
from the current board. Treat estimates and unresolved references as unverified.
Keep the hash-chained review ledger with its entry count and final digest stored
separately so reviewers can detect changes or missing entries. **Export Design Review Pack** saves a local HTML, Markdown and JSON snapshot under
`HyperRoute/Reviews` in your home directory by default. Keep the displayed
SHA-256 of `SHA256SUMS` separately to check the exported files.

### Choose a starting tier

Allow extra memory for the board, other applications and longer conversations.

| Tier | Suggested hardware | Good first use |
| --- | --- | --- |
| Lite 1.7B | CPU with 6–8 GB RAM | Short questions on small selections |
| Fast 4B | GPU with 8–16 GB VRAM or Apple Silicon with 16 GB unified memory | Interactive board review |
| Pro 8B | GPU with 16–24 GB VRAM or Apple Silicon with 32+ GB unified memory | Longer reviews with more context |
| Sparse MoE Expert (~30B-A3B) | GPU with 12–16 GB VRAM and 32–128 GB system RAM | Use `--n-cpu-moe` on a compatible backend to keep some expert layers in RAM |

On a Windows 11 Copilot+ PC with an AMD XDNA2 NPU, use a qualified INT8 QDQ
model with `VitisAIExecutionProvider` if your runtime supports it. Keep the default
FP16 cache for normal use. To use less memory, select Q8_0 in **Advanced**.
The production worker refuses Q4_0 because it can give incorrect answers.
Where supported, offload idle
state to RAM or local NVMe storage. Resuming can take longer.

### Share signed packs on an air-gapped team

Obtain the publisher's public keys and revocations in `trust.json` through an
independent trusted channel. Start with a local `releases` folder containing
the signed `catalog.json` and its `.hrpack` archives. Mirror it on the staging
machine, then copy the entire `team-packs` folder by USB or over an isolated LAN.
Run the last two commands on each workstation. Replace `my-pack` with the catalog ID.

```sh
python3 tools/hrpack_registry.py mirror --source releases --dest team-packs --trust trust.json
python3 tools/hrpack_registry.py verify --source team-packs --trust trust.json
python3 tools/hrpack_registry.py install --source team-packs --pack-id my-pack --store models --trust trust.json
```

These local paths need no internet access. The registry checks Ed25519 signatures
and payload hashes. Stop if verification fails. The installed archive and the GGUF
file inside a model release have different digests.

### Reproduce a route with optional guidance

The core autorouter is bit-for-bit deterministic for the same inputs and settings.
Opening the copilot leaves the route unchanged. The optional Tier-2 GNN supplies
fixed scores (priors) for net order and search costs. It cannot relax clearance or
open a forbidden cell. To reproduce a guided run, keep the exact FP32 or INT8
priors, their order, the model digest and the guidance weight with the job.
The CLI uses `--ai-guide` to blend short-net order with demand estimated from
extra pads, without loading a model. `--ai-guide-alpha` defaults to 0.35 with
that switch. Zero bypasses the override. See the [guidance contract](ARCHITECTURE.md#routing-guidance-and-ghost-moves).

## Desktop GUI (`hyperroute-gui`)

For a walkthrough with screenshots, see the [Desktop GUI User Guide](GUI_USER_GUIDE.md)
or its [printable PDF edition](GUI_USER_GUIDE.pdf).

HyperRoute includes an optional native C++20 desktop GUI that exposes the CLI options with live validation, a command preview and a log.
Run HyperRoute and Route Board use private job files for structured results. The GUI removes its temporary files after the process exits.
To run your own request, select **Job Request** in the advanced options and leave the other options at their defaults.

### Build the desktop GUI

Configure CMake with `-DKR_BUILD_GUI=ON`. The GUI target uses vendored Dear ImGui sources under `third_party/imgui` (MIT license) and builds offline.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_GUI=ON
cmake --build build --config Release --target hyperroute hyperroute-gui --parallel
```

- **Windows:** links built-in Win32, DirectX 11, DWM, and Shell COM libraries from the Windows SDK.
- **Linux and macOS:** uses local `glfw3` and OpenGL packages (`libglfw3-dev` on Debian/Ubuntu, `glfw` on Homebrew).

### Use the desktop GUI

Start in **Quick Start**. Open a native `.hr` file, KiCad board or Specctra DSN and choose **2D + 3D**,
**2D Only**, **3D Only**, **Layers** or **X-Ray**. Use **Fit** after zooming.
X-Ray follows the active theme until you select a different background.
The DSN preview shows copper and the board outline. Polygon pads use their bounding
rectangles. **Route Board** writes a session for DSN input and a routed copy for native input.
Quick Start keeps the selected routing scope and publishes successful output under an unused name.
Choose **View Routed Board** to inspect it. DSN pads spanning layers use a visual bore when
the file omits the drill diameter. Check the original board for manufacturing dimensions.
**Inspect a region.** Open a native board in Quick Start or Local Board, or open the
Schematic Editor. Select **Lasso**. In the 3D pane, the view changes to the board
plane on the side that faces you. Drag a rectangle around the complete objects.
Click a highlighted outline or its number to read the object names, positions and
reason for the finding. With the pointer on the canvas, press **Tab** for the next
group of overlapping objects. Press **Esc** to stop the check or clear the result.

For a thermal check, select **Thermal** in Local Board and drag over the area.
Set part power, for example with the **PowerDissipation** property. Refill copper
zones first. The heat map uses the hottest visible layer at each cell. A highlight
marks a peak at or above 85 C. If the solver has no result, read the status on
the canvas. The copper checks remain available.

The C++ checks use the selected objects. They check copper gaps, silkscreen and
polarity marks on pads, gaps in adjacent GND fill, and output pins that drive
the same net. Use KiCad DRC and ERC for the complete design. With a qualified
local model and its matching mmproj file, the worker can select findings from
these checks. If the status shows **C++ checks**, no vision result was used.

At high zoom, scroll the board toolbar for more actions. Choose **All Options** for the following controls.

1. **Choose a theme.** Switch between **Dark**, **Light**, and **Auto** (OS system theme) in the lower-left Appearance control. The GUI saves your theme preference and recent paths in your local OS user configuration directory (never inside the repository).
2. **Select a preset or section.** Pick one of the six **Quick Presets** (Default Route, Board Audit & Sign-Off, Placement + Route, Diff Pairs & Length Match, Thermal & DC Analysis, or Live 3D Viewer) or browse Local Board and the ten option categories in the left rail. Modified counts appear as badges beside each section.
3. **Search and filter controls.** Press `Ctrl+F` (Command+F on macOS) or type in the top search bar to fuzzy-search across option labels, CLI flags, descriptions, groups, and units. Use **Basic / Advanced** to focus on common settings or expand every expert flag, and click **Modified** to review every changed option.
4. **Import, save, and load settings.** Click **Import CLI** to paste an existing `hyperroute` command line directly into the GUI controls. Click **Save** or **Load** to store versioned JSON GUI presets.
5. **Validate and run.** Review the inline validation banner for missing paths, out-of-range numbers, or conflicting flags. Copy the live command preview for PowerShell, POSIX, or cmd, or click **Run HyperRoute** to run the `hyperroute` executable asynchronously with live log streaming, **Stop HyperRoute** cancellation, **Open HTML** report launching, and **Live 3D** viewer integration.

### Use the desktop workspace

1. In **Explorer**, select **Add project** for each local `.kicad_pro` file. Type a project or file name in the search box.
2. Open a board or a sheet under **Source Documents**. Select a rule file under **Settings** to read it in **Rules & Violations**.
3. Select **View > Split view** to put the schematic beside the board. Use **3D** to orbit the board. Drag a tab outside the main window to detach it. Drop it on a dock target to attach it.
4. Use **Selection Filter** in **Inspector** to select the types of objects that a click can pick. Use **Document** to save or discard board edits before you change boards.
5. Select **View > Reset layout** to restore the panels. HyperRoute saves your layout and preset in user preferences. Add the projects again after a restart.

Use **Tools** to open **Quick Start**, **All Options** or **Studio Render**.

### Change keyboard shortcuts

1. Select **Preferences**.
2. Select **HyperRoute Classic**, **KiCad 10**, **Altium two-key chords** or **EAGLE aliases**. The desktop starts with Altium two-key chords and saturated layer colors. A preset change clears custom bindings.
3. Select **Keyboard shortcuts...**.
4. Set the time between keys from 100 to 5000 ms. The default is 1200 ms.
5. Close the menu. Press the first key to see the next keys. Press **Esc** to cancel.

In Altium mode, press **P** then **T** to start a track. Use **P** then **V** to
select the via tool. Use **E** then **M** for Fast Placement. Use **D** then **R** for
clearance options. In EAGLE mode, type `route` outside a text field.
These commands open tools. They do not change copper.

To change bindings, copy a JSON object such as `{"route":["F6","T"],"via":[]}`.
Select **Import JSON from clipboard**. This example sets the route keys to **F6**
then **T**. It disables the via shortcut. Use the command names in the menu.
Use physical modifier names such as `Ctrl+Shift+R` or `Cmd+R`. The built-in
shortcuts use Command on the Mac. The GUI reserves Escape and the zoom keys.
A failed import keeps the previous settings.

Select **Copy JSON** to copy the current overrides. Save them before you change
presets or close the application. The settings apply to this session only.
Import the overrides with the same preset. Import `{}` to restore its defaults.

<a name="view-a-schematic"></a>

### Edit a schematic

1. Select **Schematic Editor** in Quick Start or All Options. Start on the empty page or select
   **Open** for a root `.kicad_sch`. The **Sheets** tab lists the sheet instances.
2. Press **A** for components or **P** for power. Search by name or load a `.kicad_sym` library.
   Press **R** to rotate or **X** or **Y** to mirror, then click to place. Click again for another part.
3. Press **W** for a wire or **B** for a bus. Click the start, press **Space** to change the bend
   and click the end. The inspector offers 45-degree bends. Landing on the middle of a wire
   adds a junction. **J** places a junction and **Q** marks an unused pin.
4. Press **L**, **G** or **H** for local, global or hierarchical labels. Enter the net name in
   the inspector. Turn off **Increment suffix** to repeat a numbered name.
5. Press **Esc** to select. Drag an object to move it or drag from empty space to select a group.
   Edit fields in the inspector. **Delete** and **Backspace** remove the selection.
   Use **Ctrl+Z** to undo and **Ctrl+Y** or **Ctrl+Shift+Z** to redo. Confirm changes to shared sheets.
6. Select **Run ERC** to check the current revision with KiCad 10.0.9. Click a finding in the
   **ERC** tab to centre its marker. **Preview PCB sync** lists proposed changes without writing the board.
7. Select **Save As** for the first save and **Save** or **Ctrl+S** thereafter. An asterisk marks
   unsaved changes. **Reload** reads the files again. **Split PCB Cross-Probe** opens the saved
   schematic and matching board. Click a pin to inspect its reference, unit and number.

Use the wheel to zoom at the pointer, drag with the right or middle button to pan and select
**Fit** to see the full sheet.

Each instance keeps its own view, even when two sheets use the same file.
Uppercase and lowercase hex digits in a sheet UUID identify the same instance.
If the root fails to load, the last open view stays on the screen.
Select a sheet in the tree to read any drawing issues.
If the viewer cannot identify the reference and unit for a child symbol, it omits the symbol and reports the cause.

The tree accepts up to 64 levels and 4096 instances.
The viewer cannot show images, tables or text boxes. It uses the desktop font and colors.
It shows global labels as text.
Use KiCad to check the final plot. The editor reads and saves `.kicad_sch` files.
Convert `.hr_sch` assets before you edit them.
Load a `.kicad_sym` library to place its exact definitions.

#### Save the built-in symbols with the project

Select **Project symbols** before you save. For `--sch-create` or `--sch-edit`, set
`"register_symbol_library": true` at the top level of the JSON file. Include each sheet
that needs the new symbol names in the edit batch.

HyperRoute writes all 30 editor symbols to `HyperRoute.kicad_sym` beside the root sheet.
It adds one entry to `sym-lib-table`. KiCad needs a project file to read this table.
HyperRoute creates an empty `.kicad_pro` file only if the project has none.
Keep these files with the schematic when you move it.

The writer changes the library name only for matching built-in symbols. For example,
`Device:R` becomes `HyperRoute:R`. A custom resistor keeps its original name.
If a different library uses the same file or entry, the save stops.
Use **Save As** in a new folder to keep both libraries.

### Inspect model packs and the local worker

Use `python tools/hrpack_registry.py inspect --help` for a single `.hrpack` archive.
The `verify` command checks a signed `catalog.json` and the packs it lists against your trust file.
Run `hyperroute-ai-worker --help` for the JSON line protocol. Send one request per line on
standard input and match each reply on standard output by its id. Start with `probe_capabilities`.

### Edit a local board

1. Select **Local Board** on the left.
2. Enter the path to a `.kicad_pcb` or `.hr` file or use **Browse**.
3. Select **Open**.

The upper pane shows Board Search once you open a board. The lower pane shows the board in 2D.
The panel on the right shows the active layer by name, even if you hide it.

- To change the active layer, click its name or turn the wheel over the layer panel.
- To hide or show a layer, click its check box.
- To zoom, turn the wheel over the 2D canvas.
- To move the view, drag with the middle mouse button.
- To see the full board, select **Fit**.
- To inspect a part, click its center mark or a pad.
- To see the net or area data, click a track, arc, via or zone.
- To clear the selection, click an empty position.

The view shows copper layers, zone boundaries and cutouts, and the board edges.
The active layer has priority where tracks cross. A click in a zone away from copper selects the zone.
The inspector shows the net and area data for the selected object.

#### Properties

Select **Properties** above the canvas to show or hide the dock. In the PCB command bar,
press **P** to show or hide it. Press **I** to move the keyboard focus to the dock.

- Select **Route**, **Pair**, **Via** or **Place** before you click. Set the copper layer and grid.
  For a trace, set the width and angle mode (`45`, `90` or `Free`). For a pair, set the gap.
  For a via, set the diameter, drill and structure (`Through`, `Blind`, `Buried` or `Micro`).
  The cursor shows the position on the grid and the size of the tool. These settings apply
  to the current document session. The preview does not add copper or move parts.
- Click an object. Hold Shift and click to add or remove objects. Use **Select objects**
  to include text, graphics or objects under other objects. Clear the selection to see the tool again.
- The number after each field gives the number of targets. A field applies only to objects
  that have that field. The dock shows `<mixed>` if their values differ. Enter a value and
  press Enter to change only that field. Use **Undo** to cancel the full change.
- Use `mm`, `mil` or `um` for dimensions. Use a decimal point. The range is 1 nm to 100 mm
  in steps of 1 nm. Use -360 to 360 degrees for rotation. Use `yes` or `no` for **Locked**.
  Unlock the targets before you change other fields.
- Change a reference on one part at a time. **Footprint** changes the library identifier.
  It keeps the pad geometry. **Net class** changes the project assignment for each target net.
  The assignment applies to all objects on the net. A conflicting class pattern stops the edit.
  Check the board with KiCad after a change to geometry or rules.

#### Preview a value

- To change a board property, enter its name and value on the left. Select **Preview**.
- To change an unlocked part, select it. Change its **Value** field in the inspector. Select **Preview value**.

Check the new value. Select **Accept** to change the document or **Cancel** to discard the preview.
Use **Undo** or **Redo** for either type of edit.
Select **Save board** to write the accepted revision. To make a copy, enter a new board path and select **Save As**.

If you hide the part layer, the inspector cancels the part preview.
A through pad can stay visible on another layer. Show the part layer again to change the part.

Save As copies the adjacent `.kicad_pro` and `.kicad_dru` files if they exist.
Use a new name for all three files. Save As stops if a file already exists.
The document refuses a save if another program changes a source file.
**Discard edits and reload** replaces all unsaved edits with the files on disk.
The router uses the paths in the option panel. Save the board before you run the router.

### Route on the local board

1. Show the copper layer. Select **Route** above the 2D view.
2. Select **Walkaround** to bend the new track around an obstacle.
   Select **Push and Shove** to move adjacent tracks. **Hug and Push** tries a bend first.
3. Click a pad, a via or a track end. Click each corner. For **Arc**, click one midpoint.
4. Click a second contact on the same net. Press Esc to cancel before this click.
5. Check the result. **Undo** restores the old tracks in one step. **Redo** restores the edit.

**Gloss** can remove corners from the new path. Clear **Gloss** to keep your corners.
The router removes an old path between the same two ends only if the connection stays safe.
To keep an intentional loop, set the board property `KeepLoop` to its net name.
Use `KeepLoop.<net name>` for each additional net.

To use a stackup profile, set a property such as `RoutingProfile.F.Cu` to the JSON
for that class and layer. Use a separate property for each profile. Start on a
plated pad or via to change the active layer before you finish. Check the width
and gap above the canvas. For **Pair**, start on the positive net. Both legs must
have a straight path at the calculated pitch. The tool does not add a via.
It rejects a route if a pad on a changed net remains disconnected.

### Route a bus with one stroke

Use **Trunk** to connect two rows of contacts on one signal layer.
Each row is an escape front. Select 2 to 64 open nets. Give the bus
space to narrow at the first row and spread at the second row.

1. Open the local board. Show the signal layer and make it active.
2. Select **Trunk** above the 2D view. Click one pad, via or track end
   per net on the first row. A ring marks each selection. Click a
   selected net again to remove it.
3. Hold the left mouse button. Draw the centre of the bus from the
   first row to the second row. Release the button near the centre
   of the target row. The tool finds the nearest contact on each
   selected net at this end of the stroke.
4. Check the ends and the translucent tracks. Select **Reject** to
   keep the selection and draw again. Press Esc to clear the selection.
5. Select **Apply trunk** to add all tracks. **Undo** removes the
   complete edit. **Redo** restores it. Save the board and run KiCad DRC.

The tool uses the largest project track width and clearance of the
selected nets. It adds the routing safety margin. It can move the
bundle away from an angled edge, a cutout or existing copper. It
does not move other tracks or add vias. A crossing can block a
single-layer route. A net with an open pad also blocks the edit.
If no preview appears, check the message above the canvas. Try a
wider corridor or select a smaller group of nets. A change of layer
clears the selection and the preview.

### Route a bus to two or more pin banks

Use **Trunk** and **Sketch** for contacts with different pitches, for
crossed connections or for branches. The sketch can use more than one
signal layer. It does not change the pin assignments or move existing
copper.

1. On the source layer, select **Trunk** and **Sketch**. Click one
   source contact on each of 2 to 64 open nets.
2. Set **Width (mm)** for the next stroke. Include the track width and
   one gap per lane. Use zero for automatic width. Drag the root stroke
   in the direction of the targets. Leave space between the contacts
   and the start of the stroke for the tracks to come together.
3. Draw each branch near the end of its parent stroke. The nearest
   previous end is the parent. Leave space for the turn. End each last
   branch near its target bank. Keep space for the tracks to spread.
   Each net goes to the nearest branch end with a target on that net.
4. To change layers, make the next signal layer active. Start the next
   stroke at the dot on the previous end. The start snaps to the dot
   within five pixels. Leave space for a row of vias. A gap between
   strokes lets the router put the vias at different points in the gap.
5. Select **Preview sketch**. Check the translucent tracks and via rings.
   **Reject** removes the preview. **Remove last** removes one stroke.
   Esc clears all strokes and contacts.
6. Select **Apply trunk**. **Undo** removes all new tracks and vias in
   one step. **Redo** restores them. Save the board and run KiCad DRC.

The router can use the first other signal layer to pass a crossing at
an escape. A via must have a legal padstack and a clear drill path.
The router checks the width at each branch and the clearance along
each track. It can pass between vias or around a cutout. The search
has a limit of ten lane pitches to each side. If the router cannot
connect every selected net, it makes no edit. Check for an unused
branch, an equal distance to two branch ends, a blocked via or an
opening that is too small. Move the stroke or increase the width.

### Route with other engineers on a local network

Use the **LAN** button above the 2D board. The button is available on
Windows and on builds with OpenSSL Crypto. The session is off at startup.
It does not use a cloud service, a relay, DNS or automatic discovery.

1. Give each engineer a local copy of the same board, project and rule files.
   Keep the initial copies for a new connection. Open the board at each seat.
2. Select **LAN**. For a test on one computer, keep `127.0.0.1`.
   For a trusted LAN, enter the host interface address in `10.0.0.0/8`,
   `172.16.0.0/12` or `192.168.0.0/16`. Select **Host**. Read the port.
3. Enter a different **Engineer** name for each guest. Select **Create token**.
   Give that engineer the address, port and private token through a secure
   channel. Keep each token secret. It permits access for eight hours.
4. At each guest seat, enter the host IPv4 address, port and token. Select
   **Join**. Check the cursor labels and the locks in **LAN on**.
5. Enter a **Net** or select **Lock an area**. Enter the left, top, right
   and bottom coordinates in whole mm. An area includes all copper layers.
   A net and an area together give access to either one. Use **Part** to
   protect the pads of a reference. Select **Lock for 60 s**. Select it
   again to replace or renew the lock. Select **Release** when you finish.
6. Close the panel to see the board. Use **Route** to add a path on one
   layer. The host checks each path and fills the copper zones. The canvas
   requests updates every 200 ms while it is open. If another edit arrives
   first, review the new board and submit your path again.
7. To reverse a path, keep or renew its lock. Enter its log number in
   **Revision** and select **Undo my route**. You can undo only your own
   paths. First undo any later path on the same net. Other nets stay in place.
8. After a connection failure, select **Retry**. Check the log before you
   repeat a request. To join again from a new window, use the initial files
   and the same valid token. Save the board at the host before you select
   **Leave**. When the host leaves, the listener stops and the log is lost.

The session holds up to 16 seats and 256 changes, including undo. Each
path has up to 64 points. Use a new path that connects the net. The host
refuses removal of existing tracks, pushes, arcs and pair edits. Keep
local property and placement edits for a separate session. Run KiCad DRC
on the saved board before you use it for manufacture.

### Share a schematic, Constraint Matrix and PCB on the LAN

Give each seat the same initial KiCad files, including the root schematic
and all child sheets. Use the same software build. Synchronize the schematic and PCB first.
Keep the root sheet,
board and project in one folder with the same file stem. Use local files
on each computer. Do not use a common writable folder.

1. Open a clean board. Select **LAN** and **Share sheets and rules** at
   each seat before **Host** or **Join**. The address and token rules above
   apply. No connection opens when you select the check box.
2. Select **View shared project** to see the current sheet and the board.
   Expand **Constraint Matrix** to see the class and clearance tables.
   Use the **Edit** list in the LAN panel for shared changes. Keep the
   separate schematic editor closed.
3. For **Symbol value**, enter the sheet file and reference, for example
   `R1`. For **Rename net**, enter the label text without the sheet path.
   For **Pin label**, enter a reference and pin, for example `R1.1`.
   This changes the matching net labels on that sheet. For **Sheet name**,
   enter the child sheet UUID on its parent sheet. Enter the new value.
   **Delete label** removes a label only if the pins stay connected.
4. For **Matrix**, enter the class and an existing numeric field. Use
   `clearance`, `width`, `diff_pair_gap` or `diff_pair_width`. Enter a
   higher limit in whole micrometres. A seat cannot lower a project or
   fabrication limit. Change widths and pair dimensions before routing
   the class. A clearance change must pass the live copper check.
5. For **Placement**, enter the part reference and the absolute X and Y
   position in micrometres. Move an unlocked part before you add tracks,
   vias or zones. For **Route**, use the PCB locks and canvas above.
6. Select **Lock for 60 s**. Select **Submit edit** for a sheet, matrix or
   placement change. Check the revision and the project SHA-256. If the host
   refuses the edit, review the named revision or lock before you try again.
   Release the lock when you finish.
7. To reverse an edit, acquire its lock, enter its revision and select
   **Undo my edit**. Reverse dependent edits first. Save with **Save board**
   at the host. This saves the complete shared project in its original
   folder. Check that each seat shows the same SHA-256 before you leave.

A change to a net, pin label or sheet name requires the other seats to
release PCB and class locks. Make these changes before shared routes.
The host refuses a net merge, an orphan pin, a class change on rename,
and a rename with custom or layer rules. It also refuses a change to the
sheet file list. The live checks do not replace KiCad. Run ERC, refill
the zones and run DRC with schematic parity before manufacture.
### Check copper during a route

Select **Route** on a board with a copper zone. Move the pointer from a
contact. The tint shows the proposed fill on the active layer. A new
track can cut a channel in the pour. When you move the track away, the
copper can join again. The zone setting controls which islands remain.
Press Esc to discard the preview. Finish the route to save the tracks and
the new fill in one edit. **Undo** and **Redo** include both changes.

The canvas moves tracks. Vias and parts stay fixed during a shove.
An editor that moves a via or a part can pass the changed board to
`zone::IncrementalCopperHealer::update`. Include all lands and drills.
Use `InstanceRule` with the zone, pad or stroke index in that snapshot.
Use a separate rule for each via land. A pad setting takes precedence
over the zone setting. Select solid, thermal or isolated
copper. For relief, use two or four spokes and an angle in steps of
45 degrees. Give widths, gaps and clearances in nanometres. A smaller
clearance than the input floor stops the edit. These API settings affect
the trial fill. They do not change the project rules or the KiCad zone
settings. A later KiCad refill uses the saved KiCad settings.

The preview uses the native trial engine. It approximates curves with
polygons and uses a convex envelope for custom pads. The 16 ms target
applies to a copper update. Board loading, drawing, route checks and file
output take additional time. Refill the zones and run DRC in KiCad before
you release the board.
### Read the pair timing bars

Select **Route** and **Pair**. Start on the positive net. Move the pointer along
a clear path. The canvas shows the proposed route to the pointer, including the
source and load package delays. A blocked preview clears the readings.

| Bar | Measurement |
| --- | --- |
| Delay | The larger propagation delay of the two legs. |
| Group error | The larger absolute difference from the match group target. |
| Static skew | The difference between the two legs at the load. |
| Window skew | The largest local difference in a moving window. Opposite bends can cancel at the load and still exceed this limit. |

The bar shows the magnitude and the limit. **OK** is green below 80 percent.
**Near** is yellow from 80 percent through the limit. **Over** is red above
the limit. Zero error passes a zero limit. If time and length limits apply,
the bar shows the higher use of the two limits. The inspector reports signed
values. A positive value means that the positive leg is longer or later.

Supply a physical stackup with dielectric data or a delay calibration for each
used layer and transition. Use the same pair name in the two xSignals. Set
their maximum delay, the group target and tolerance, and the pair skew limits.
Use one declared delay for each series component on each leg. The two legs
must have the same number of series components. A missing input or limit gives
**Unavailable** for the affected reading. An unavailable result is not a pass.

The window is 5000 um unless you set a board property. For example, use
`hyperroute.phase_window_um.DATA_P` with value `2500` for a 2.5 mm window
on the positive net `DATA_P`. The window uses the mean copper distance along
the legs. A shorter pair uses its full length. A window includes its end and
excludes its start, except at the source. By default the window uses the
static skew limits. Use `hyperroute.phase_limit_ps.DATA_P` or
`hyperroute.phase_limit_um.DATA_P` to change the applicable window limits.
Use a positive window length and nonnegative limits. The bars give guidance
only. Check the completed pair before release.

### Stamp an HDI via structure

Use this tool to join existing copper on an 8-, 10- or 12-layer board.
Get the process limits from the fabricator. Set one board property named
`HdiTemplates` to a JSON object. This example gives four templates.
The dimensions are in nanometers. Replace them with the approved values.

```json
{
  "schema_version": 1, "build": "2+N+2", "presses": 2, "max_stack": 2,
  "min_stagger_nm": 500000, "width_nm": 200000,
  "ipc4761_vii": false, "reference": "GND",
  "templates": {
    "A": {"kind": "stack", "diameter_nm": 400000, "drill_nm": 150000,
          "antipad_nm": 300000, "step_nm": [0,0], "mate_nm": [0,0], "return_nm": [0,0]},
    "B": {"kind": "stagger", "diameter_nm": 400000, "drill_nm": 150000,
          "antipad_nm": 300000, "step_nm": [600000,0], "mate_nm": [0,0], "return_nm": [0,0]},
    "C": {"kind": "vippo", "diameter_nm": 400000, "drill_nm": 150000,
          "antipad_nm": 300000, "step_nm": [0,0], "mate_nm": [0,0], "return_nm": [0,0]},
    "D": {"kind": "pair", "diameter_nm": 400000, "drill_nm": 150000,
          "antipad_nm": 300000, "step_nm": [0,0], "mate_nm": [0,2000000], "return_nm": [0,-2000000]}
  }
}
```

1. In **Local Board**, show the source layer. Select **Route**.
2. Change **Track** to **HDI Auto**. The tool tries single-signal templates in name order.
   To limit the choice, select **HDI Stack**, **HDI Stagger**, or **VIPPO**.
   For two signals and two return paths, select **HDI Pair**.
3. Select **To layer**. Point to a pad, via, or track end on the source layer.
   For a pair, point to the positive signal. Check the template name, via count,
   links, and clearance circles. Press Esc to cancel.
4. Click once to place all the vias and links. The destination layer becomes active.
   **Undo** and **Redo** apply to the complete structure.
5. Save the board. Refill the zones in KiCad and run the design rule check.

Use `1+N+1`, `2+N+2`, `3+N+3`, or `any` for the build. Only `any` permits laser
drilling through the center gap. Each hop crosses one gap. The tool refuses a
missing laser step or too many sequential presses. Set `max_stack` to the permitted
number of filled microvias at one position. Set `width_nm` to the dogbone width.
Use integer X and Y offsets. Positive Y points down. `step_nm` moves each successive
via from front to back. The tool reverses the step for travel toward the front.

For VIPPO, center one end on a surface mount pad. Set `ipc4761_vii` to `true` only
if the fabricator permits IPC-4761 Type VII. Also set the separate board property
`HdiVIPPO` to `allow`. The example keeps VIPPO disabled. A board prohibition takes priority.

For a pair, measure `mate_nm` and `return_nm` from the positive signal. The second
return is at `mate_nm` minus `return_nm`. Both returns use the `reference` net.
All four paths must touch copper at both ends. The check uses existing zone
fills for contact. It reserves the plane outlines and respects their windows.
The `antipad_nm` value is a minimum edge clearance to other nets. The tool checks
the available space. It does not cut a plane or change the zone rules.

### Automated screenshots and options

Use `hyperroute-gui -h` or `--help` for the full list and `--version` for the build.
Set `--theme dark|light|system`, `--zoom 1.5` or `--zoom 150%` (75% to 250%),
`--router PATH`, `--width N` (800 to 3840), `--height N` (600 to 2160) and
`--exit-after-frames N` (a positive integer). Each screenshot flag takes a PNG path.

- Use `--screenshot-dark`, `--screenshot-light`, `--screenshot-search` or `--screenshot-run` for All Options.
- Supply `--demo-board PATH` for `--screenshot-quickstart`, `--screenshot-layers` or
  `--screenshot-xray`. X-Ray requires a board and accepts `--xray-net NAME`.
  The other two show their empty states without a board.

## Project and library tools

### Check a private project save

Use this separate check before you transfer a project to KiCad 10.0.9.
Keep the board and root schematic together. Use the same base name for both.
Supply local KiCad libraries through `sym-lib-table` and `fp-lib-table`.
Use project-relative paths or the `${KIPRJMOD}/` prefix.
Each relative sheet path starts in the directory of its parent sheet.

KiCad must load each symbol and footprint from the local libraries.
The check stops if KiCad cannot export a part, even if the board or sheet contains a copy.

```bash
python3 tools/project_save_check.py original/unit.kicad_pcb --candidate copy/unit.kicad_pcb
```

1. Omit `--candidate` to check the original project alone.
2. Check `files` for each format change. The report shows the writer version separately.
3. Check `changes` and `errors` for incorrect links or missing files.
4. If the status is `approval_required`, review each upgrade. Add `--approve-upgrade` only if you accept all upgrades.

The command returns zero only for `passed`. Approval cannot override a link error.
The tool writes the report to standard output. It does not replace project files or change the desktop Save command.

### Freeze and review a project library

Save the project and close the editor. Keep the board, root sheet, library tables and
`kr_library.json` together. Use the same base name for the board and root sheet.
The manifest uses schema 1. Give each entry a permanent, distinct UUID in lower case.
Keep that UUID when you change a display name. The tool never searches for a replacement
by name, MPN or revision.

This example shows one gate and two pins. Use the actual UUID path from the sheet instance
followed by the placed symbol UUID. Each use of a repeated sheet needs its own path.
Bind a symbol without a footprint to its component UUID. Bind a board-only footprint
by its board UUID to a part UUID.

```json
{
  "schema_version": 1,
  "symbols": {
    "00000000-0000-4000-8000-000000000020": {
      "name": "Graphic", "lib_id": "Local:Part", "pins": {"1": "1", "2": "1"}
    }
  },
  "components": {
    "00000000-0000-4000-8000-000000000021": {
      "name": "Logical",
      "signals": {"a": {"name": "A", "type": "passive"}, "b": {"name": "B", "type": "passive"}},
      "gates": {"1": {"symbol": "00000000-0000-4000-8000-000000000020", "pins": {"1": "a", "2": "b"}}}
    }
  },
  "packages": {
    "00000000-0000-4000-8000-000000000022": {
      "name": "Body", "lib_id": "Local:Case", "pads": ["1", "2"], "dimensions_mm": [4, 2, 1]
    }
  },
  "devices": {
    "00000000-0000-4000-8000-000000000023": {
      "name": "Device A", "component": "00000000-0000-4000-8000-000000000021",
      "package": "00000000-0000-4000-8000-000000000022",
      "map": {"a": "1", "b": "2"}, "datasheet_revision": "R1"
    }
  },
  "parts": {
    "00000000-0000-4000-8000-000000000025": {
      "name": "Stock A", "device": "00000000-0000-4000-8000-000000000023",
      "manufacturer": "Example", "mpn": "P1", "alternates": [],
      "sourcing": [{"date": "2026-12-01", "note": "Approved"}]
    }
  },
  "instances": {
    "/00000000-0000-4000-8000-000000000001/00000000-0000-4000-8000-000000000006": "00000000-0000-4000-8000-000000000025"
  }
}
```

- A symbol maps each graphic pin number to its unit. Use `"0"` for common pins.
  Each component gate maps its pin numbers to component signal keys.
  Give repeated supply pins distinct keys even if they have the same signal name.
- A package lists numbered pads and the body length, width and height in mm.
  A device maps each signal key to one pad. The emitted pin number must equal that pad number.
  The tool checks these bindings against the libraries and the schematic cache.
- List approved alternate part UUIDs for the same device. Use ISO dates for sourcing notes.
- Use project-relative paths or `${KIPRJMOD}/` for library tables, 3D models and
  `Sim.Library` or `Spice_Lib_File` properties. For absolute local paths, specify
  `--external DIR` with the common parent. The tool changes only path tokens in the
  private design copies and copies external assets below `kr_external`.
  Use relative paths for nested simulation includes. Expand inherited symbol definitions
  and remove global library variables before freezing.

```bash
python3 tools/library_snapshot.py freeze snapshots original/unit.kicad_pcb
python3 tools/library_snapshot.py verify snapshots
python3 tools/library_snapshot.py update snapshots candidate/unit.kicad_pcb
python3 tools/library_snapshot.py update snapshots candidate/unit.kicad_pcb --approve TOKEN
```

1. Freeze once. The report gives the board path relative to the store. Keep each revision
   read-only. Copy the complete store to move the project offline.
2. Verify the SHA-256 index, every listed file and all bindings before use.
   The tool generates the `assets` fields in the snapshot manifest.
3. Prepare changes in a separate project copy. Run `update` without approval.
   Review the changed fields, files, devices and instance paths. Only display name
   changes on the same IDs are cosmetic. Correct all broken devices together.
   A library update cannot replace the board, sheets, project settings or rules.
4. To cancel, omit the last command. To apply, replace `TOKEN` with the preview's
   `approval` value. The tool checks both revisions again before it switches `CURRENT`.
   To go back, preview and approve the board in the previous revision as the candidate.

### Repeat a sheet and copy room formats

Use the C++ interface in `include/kr/multichannel_rooms.hpp`. Use KiCad 10.0.9
with named nets. Put `kicad-cli` on the search path.

1. Set `RepeatCircuit::sheet.expression` to `Repeat(Driver, 1, N)`.
   Set `sheet.count` to 4 for four phases. Supply the schematic components
   in `parts`. Give each pin a number and a net. Use `PWM[1..N]` for one
   bus member per phase. List common nets such as `VCC` in `sheet.shared`.
   Set `ref_format` and `net_format` on the sheet to change the defaults
   `{ref}_CH{index}` and `{net}_CH{index}`.
2. Set the room origin, size and pitch in micrometres. Call `compile_circuits`
   with all ranges. Each result has a placement slice, a room, a net map and
   the components with their new references and pins.
3. For a manual room, supply a name, a binding and a simple polygon.
   Add `room.rule_area()` to `DruEngineConfig::extra_rule_areas`.
   Use `InRoom('Driver/CH1')` in a rule. The boundary belongs to the room.
   Use `room.scope()` as the region of a workbook clearance pair.
   Both objects must be in the room for this pair to match.
4. Place and route the source channel. Keep each copper item inside the room.
   Supply the matching footprints on the same board sides for the other channels.
   Leave the target rooms free of routed copper. Supply the board, project and
   rule bytes in `ZoneRefillInput`. Call `copy_room_formats` with all targets.
   Each transform turns the board coordinates about the origin in quarter turns
   from +X towards +Y. It then adds the offset in micrometres.
5. Use `command.apply(board)` to get the new board. Use
   `command.apply(new_board, true)` to undo all copies. A stale board, a
   missing pin or net, a changed pour, a DRC violation or an open connection
   stops the edit.

For an offline library, use `save_design_snippet` with one complete leaf sheet
and its board. Give each connected pad a unique pin number on its component.
Use named labels for nets that you want to rename. Use `paste_design_snippet`
with the destination project, a one-to-one map for all references, a one-to-one
map for all nets and a board transform. The copper layer names must match.
The result contains a separate sheet document and one board command.
The caller adds that sheet to the destination hierarchy. See
`tests/test_multichannel_rooms.cpp` for both operations.

### Synchronize a linked design block

Build the `kr_block_check` target. Put it on the search path or set
`KR_BLOCK_CHECK` to the executable. Install KiCad 10.0.9. Save and close the projects.
All commands use local files.

Prepare a one-sheet master with one symbol per footprint. Use the project library
manifest above. Connect each numbered pin to a named net. Use local labels for
internal nets and hierarchical labels for boundary ports. Give each label a simple
name with letters, digits, underscores or hyphens. Use explicit net class assignments.
A local custom rule can set a minimum track width, clearance or via diameter in mm.
Give it one condition of the form `A.NetName == '/IN'`. The command refuses global
labels, power symbols and rules that it cannot limit to the instance.

Use a separate block store. The first command freezes the master and writes schema 1
of `kr_block.json`. The origin is the point in mm that will move to the target position.

```bash
python3 tools/design_block.py capture blocks kr_block.json --master filter/filter.kicad_pcb --origin 10 10
```

Prepare empty child sheets on the target board project. A repeated empty sheet can
share one file. Each parent must have a unique path. Install the same local symbol,
footprint and model files and library tables. Keep each sheet name unique among
its siblings. Make one entry per target in `targets.json`. For example, the master
has two parts and one input port. The parent sheet has a pin named IN connected
to a label named INPUT1.

```json
[
  {
    "path": "/00000000-0000-4000-8000-000000000200/00000000-0000-4000-8000-000000000221",
    "at": [25, 20],
    "rotation": 90,
    "mirror": false,
    "references": {"U1": "U711", "U2": "U712"},
    "ports": {
      "IN": {"pin": "00000000-0000-4000-8000-000000000241", "name": "IN", "net": "/INPUT1"}
    }
  }
]
```

Start the path with the root UUID. Append each sheet symbol UUID down to the leaf.
Use the UUID of the parent pin in `pin`. Supply all ports, pin names, net names and
reference mappings. Each channel must have its own nets and references.
Set `rotation` to 0, 90, 180 or 270 degrees counterclockwise. Mirroring reverses
local Y and swaps front and back before rotation. The tool refuses internal layer
mirrors and unsupported asymmetric pad geometry.

```bash
python3 tools/design_block.py preview blocks kr_block.json host/host.kicad_pcb targets.json
python3 tools/design_block.py apply blocks kr_block.json host/host.kicad_pcb targets.json PATH APPROVAL first
python3 tools/design_block.py undo first UNDO restored
```

1. Review the changes and conflicts for each path. An `override` keeps a local
   change. A `conflict` stops that instance. Resolve it in the project or master
   and preview again. The preview writes no project files.
2. Replace `PATH` and `APPROVAL` with the selected path and its approval digest.
   Apply checks the inputs and reruns the native checks and KiCad. It publishes
   the checked design and local dependencies under `first/project` in one rename.
   Use a new output directory for each transaction. Keep the returned undo token.
3. Preview the next channel against `first/project/host.kicad_pcb`. An approval
   applies to one exact input project. Keep `kr_links.json` with the result.
4. To undo, substitute the token for `UNDO`. The tool verifies the published files
   and writes the exact prior project files under `restored/project`. The input,
   published project and other channels stay intact.
5. To propagate an edit, save the changed master. Capture a new manifest with
   `--base kr_block.json` and the same origin. Use the new manifest in preview
   and apply. Keep the store and all prior manifests. Update in revision order.

The native check requires a path of tracks, arcs and vias between the pads.
A zone alone cannot complete that path. KiCad refills zones in a private copy.
The output keeps the zone outlines and teardrop settings. Refill before fabrication.
A change to an unrelated pour, a new DRC finding, an open connection or a parity
finding stops the transaction.

### Import a CSV pin table

Build the `kr_pin_table` target. Supply a symbol name, CSV file, footprint and datasheet pin count.
Use the header below. Enter the electrical type for every pin. Use `power_in` or `power_out`
for supply and ground pins. Numeric tables run from 1 to the datasheet count.
Ball names and pad identifiers are strings.

```csv
pin,signal,type,pad
1,VDD,power_in,1
2,GND,power_in,2
```

```bash
build/kr_pin_table Supply pins.csv Supply.kicad_mod 2 > new.kicad_sym
```

Use a new output path. Shell redirection opens the file before validation.
The program sends a KiCad 10 symbol library to standard output after all rows pass.
It retains different datasheet numbers in hidden `HR.Pin.*` properties.

## Check the installation

Use `hyperroute --doctor` alone. Each line gives a status, a capability and a reason.
For JSON on standard output, use `hyperroute --doctor=json`.
The JSON object contains `schema_version` (1) and a `checks` array in the same order as the text.
The command does not open a board, write files or contact a server.

- The CPU router must allocate 4096 bytes of ordinary memory. Success gives `ok` and exit code `0`.
  Failure gives `fail` and exit code `1`. A write error on standard output also gives `1`.
  Other arguments with this command give exit code `64`.
- Check the compiler, the HyperRoute version, the hardware thread count and the active SIMD mode.
  The L3 cache groups give an estimate of the CCD layout. They do not identify physical dies.
  The report gives `unknown` when the system supplies no count.
- The large page check reads the system settings. It does not change privileges or allocate large pages.
  The GPU check identifies the backends in this build. It does not load a driver or verify a device.
- The KiCad checks look for the CLI and the Python files for `pcbnew` and `kipy` in standard local directories.
  They skip links, custom paths and virtual environments. They do not start programs or import modules.
  Use `kicad-cli version` separately to verify KiCad 10.0.9.
- The SWIG harness needs `pcbnew`. The SWIG-free harness uses Python and needs `kicad-cli` for DRC.
  The harness line shows the selection from `KR_NO_SWIG`. Use `1` for SWIG-free or `0` for SWIG.
  Automatic selection uses SWIG if Python can import `pcbnew`.
- The IPC check reports the presence of `KICAD_API_SOCKET` and `KICAD_API_TOKEN`.
  It does not show their values. An absent IPC server or other optional feature gives `info` and permits exit code `0`.

### Check the Python API for the IPC plugin

Use this check after KiCad creates the Python environment for HyperRoute.
Use the Python executable in the environment for `com.github.lfarrand.hyperroute`.
On Windows, the executable is `Scripts\python.exe`. On Linux and macOS, it is `bin/python`.
Run this command from the source directory.

```text
python tools/check_kipy.py --python "<full path to the plugin Python executable>"
```

The check imports `kipy` in a separate process. It does not install packages, open a project or contact the editor.
The JSON report gives the `kicad-python` version and a list of problems for each action.
An empty list means that the check found no API problem. The report always gives `live_editor` as `not_checked`.

- Exit code `0` means that the API matches the list of plugin calls.
- Exit code `1` identifies an API problem. Read the member name and the reason under each affected action.
  `missing` means that the member is absent. `incompatible_signature` means that the method cannot accept the plugin arguments.
  `unknown_signature` means that Python cannot inspect the arguments.
  `member_kind_mismatch` means that the plugin expects a value but the API supplies a method or another callable object.
- Exit code `2` means that the check cannot run or cannot verify the package version.
  For `interpreter_unavailable`, check the executable path.

## Route from inside KiCad (plugins)

For installation steps and screenshots, see the [KiCad Plug-in User Guide](KICAD_PLUGIN_USER_GUIDE.md)
or its [printable PDF edition](KICAD_PLUGIN_USER_GUIDE.pdf).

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
   `tools/kicad_roundtrip.py`, `tools/drc_physical_compare.py`, `tools/kicad_noswig.py`,
   `tools/session_copper.py`, `tools/connectivity_score.py`, `tools/connectivity_diff.py` and
   `tools/board_fact_verify.py` into the copy.
   The release archive contains all seven files.
   For **Routing settings > Describe Your Board**, set `HYPERROUTE_SOURCE` to the checkout
   before starting KiCad or install the six additional Prompt Studio files under
   `hyperroute_ipc/tools/` as described in README.md.
2. With a source build, put `hyperroute` in the plugin's `bin/` folder, put it on the PATH, or
   set the environment variable `HYPERROUTE` to its full path.
3. In KiCad: **Preferences > Preferences...**, the **Plugins** page: tick **Enable KiCad API**.
   Under the interpreter path it should say "Found Python ..." and, once on, "Listening at
   ...". Restart KiCad.
4. Open the PCB editor. The first time, KiCad builds a Python environment for the plugin and
   installs `kicad-python` (and, on Windows and macOS, wxPython) into it from the internet.
   Two buttons then appear at the right end of the top toolbar: green for **Route unrouted**,
   orange for **Re-route selected parts**. **Preferences > PCB Editor > Plugins** lists all
   available actions with a **Show Button** box for each action. It also offers
   **Recreate Plugin Environment** on a right click if the environment went wrong. KiCad 10
   starts these actions from their buttons only: they are not in **Tools > External Plugins**.

The actions:

| Action | What it does | Router options |
|---|---|---|
| **Route unrouted** | Routes every connection the board lacks. Existing tracks are kept. | |
| **Route selected nets** | Routes only the nets of the selected pads, tracks, vias and zones, and of every pad of a selected part. | `--only-nets` |
| **Route guided net** | Routes one selected net along selected graphic lines, arcs, or polylines on a `User.*` layer. Shows the corridor before routing starts, reports any corridor departure and its cause, and keeps the guide line on its `User.*` layer. | `--only-nets`, `--pcb-in`, `--guide-layer`, `--guide-mode` |
| **Re-route selected parts** | After you move parts: select them, and it removes the tracks left pointing at where their pads were and routes their nets again. | `--only-parts`, `--drop-dangling` |
| **Explain unrouted** | Tries the route on a copy. Each row shows the pads, cause code, blocking objects and proof scope. Select a row to zoom to the connection and select its pads and matching blockers in KiCad. | `--explain-unrouted` |
| **Routing settings** | Edit the eight tabs, compare two routes or inspect the selected pair. | `--autoroute`, `--plan` |

In **Explain unrouted**, a `window` proof covers only the candidates tested in the displayed
rectangle. A `bare_board` proof means no path was found even with other nets’ routed copper
removed. `unknown` means the report gives no confirmed scope. On a multi-pad net, `(tree)`
identifies a representative pad on the connected part of the net. A question mark means the
endpoint could not be identified. The diagram shows pads in blue, blockers in red and any
separate diagnostic point in amber. It includes candidate tracks and grid cells that exist
only in the report. Selecting a row adds nothing to the board.

Select **Show Button** for **Routing settings**. Open the dialog from the toolbar.

- Select **Run Autoroute** to use the automatic sequence.
- Select **Run Plan** to use the file in **Log/Plan**. With no file, the plugin uses the current tabs.
- Use **Compare Default and Autoroute** to compare the two modes on one copy with the same scope.
- Select both nets of a differential pair. Use **Inspect Selected Pair** to see the proposed correction.
- Drag the preview to pan. Use **Zoom +** or **Zoom -** to change the scale.
- Select **Apply** to commit the selected proposal. Select **Discard** to keep the board unchanged.

The route tab stores placement options for the separate `--place` command. The copper preview does not move parts.
**Focus in KiCad** selects a pad. The editor can pan and zoom only if the IPC host supports these commands.

What to expect:
- **Your file is not saved.** The plugin asks KiCad for a copy of the board as it stands in the
  editor, unsaved changes included, and routes the copy.
- **One undo step.** The plugin puts track, via and supported zone changes in one IPC commit.
  One **Undo** reverses this commit. A part move before the action is a separate edit.
- **Do not edit the board while it routes.** The progress window does not stop you, but the
  plugin compares the board before routing and before adding the result (footprints, tracks,
  vias, zone outlines, graphics; a pour's fill is not compared). If anything changed, the
  result is not added and the board stays as you left it: run the action again.
- **Cancel during routing** stops the router. You can review the partial route.
  **Cancel during preview preparation** closes the request. **Discard** closes an open preview.
  Neither action changes the board.
- **Apply** checks the board, the rules, the input files and the proposed copper again.
  If a check fails, start a new preview. Each preview uses a separate work folder.
  If KiCad cannot confirm a rollback, check the board and the undo history before you continue.
- **Pours are not refilled.** Nets with a copper pour are left to the pour, as with the older
  plugin, but a refill through KiCad's API is an undo step of its own, so it is left to you:
  press **B**.
- Only what the router names is ever removed. If a track or via it removed cannot be found on
  the board again, or several different ones match, nothing is added or removed: the router
  planned its new copper with that one gone. Copper with no net is never removed.
- All of the result or none of it. If a track or via the router added cannot be made on the
  board (its net or layer is not there, or the session does not give a via's size), nothing is
  added or removed, and the message names what could not be made.
- During DSN export, **Cancel** stops the export before routing starts. The board stays unchanged.
- The project's design rules and custom rules go with the board, as described under
  [Custom design rules](#custom-design-rules).

#### Preview one open connection

Set `HYPERROUTE_ARGS="--preview-conflicts DATA"` before starting KiCad,
using the exact net name in place of `DATA`. Choose **Route unrouted**.
The IPC plugin shows a dashed path. Match each numbered mark to the
blocking object, layer and position in millimetres in the table.
**Close** leaves the editor untouched. This also holds with
`HYPERROUTE_PREVIEW=0`. Clear the option before routing again.

The preview starts at the first on-board pad and ends at the first pad
in another disconnected group on that net, in board order. It minimizes
the number of additional verifier findings on a small grid, then path
length, step count and node order. Each axis includes both pad coordinates,
their midpoint, and offsets of 1, 4 and 16 routing pitches in both directions
from each pad. A conflict on this grid does not prove that the board has
no legal route. The search handles straight tracks and through vias. If
the rules or geometry are unsupported, the preview gives a reason.
Even a draft with zero conflicts has no Apply command.

#### Draw a guide path in KiCad

Use **HyperRoute: Route guided net** to sketch a preferred route on a non-copper layer:

1. Draw one connected path of graphic lines, arcs, or an open polyline on a `User.*` layer
   (`User.Drawings`, `User.Comments`, `User.Eco1`, `User.Eco2`, or `User.1` to `User.9`).
   Do not draw the guide on a copper layer; the plugin refuses copper graphic lines and never
   converts a guide line into copper.
2. Select the guide graphic item(s) together with one net (for example a pad, track, via, zone,
   or part on that net).
3. Run **HyperRoute: Route guided net**.
4. Review the pre-route corridor preview. It shows the guide centerline and the `+/-0.500 mm`
   corridor half-width band (plus the `+/-1.000 mm` hard limit when `HYPERROUTE_ARGS` includes
   `--guide-mode hard`). Click **Start Route** to run the router, or **Cancel** to leave the
   board unchanged.
5. Review the result message. If the routed copper stays inside the corridor, the message
   reports the maximum deviation. If an obstacle forces the route outside the corridor, the
   message and `.route.json` (`guide_corridor_reports`) report each departure location in mm,
   the deviation distance, and the cause (`board_edge`, `keepout`, `obstacle_clearance`,
   `via_transition`, or `corridor_width_exceeded`).
6. The routed copper arrives as one KiCad Undo step. The graphic guide line stays untouched on
   its `User.*` layer.

Settings are environment variables, read when an action starts: `HYPERROUTE` (the router),
`HYPERROUTE_ARGS` (extra router options, e.g. `--escape-planner --time-limit-s 600`; the
default limit is 300 s), `HYPERROUTE_KICAD_PYTHON` (see below), `HYPERROUTE_UI=none` (no
windows: messages go to `hyperroute-ipc.log` in the temporary folder), `HYPERROUTE_KEEP=1`
(keep the working folder), `HYPERROUTE_WORKDIR` (use this folder for the working files).

If no window appears at all, wxPython could not be loaded in the plugin's environment: the
action still runs, and what it would have said is in `hyperroute-ipc.log` in your temporary
folder.

#### How the board reaches the router on KiCad 10

The plugin saves a private copy of the open board and the project rules.
A worker starts `hr_bridge.py` to export the DSN. The bridge uses `pcbnew` if available.
If Python cannot import `pcbnew`, the native reader exports the board.
Set `KR_NO_SWIG=1` to select the native reader. Set `HYPERROUTE_KICAD_PYTHON` to select the interpreter.

For a preview, `kicad-cli` refills the zones and checks both copies with the same rules.
A new DRC error prevents **Apply**. The plugin also checks for board edits and rule changes before **Apply**.
If the IPC host cannot commit zones, the plugin refuses the zone change.

The exporter uses separate DSN names for repeated component references.
For example, the second `TP4` becomes `TP4@1` if that name is available.
For a footprint with pads and no reference, the exporter gives the footprint a free
name such as `REF@1`. The message gives the footprint number and the DSN name.
The board keeps its original references.

If the reader reports an open edge, check the position in the message.
KiCad 10.0.9 joins ends up to 0.01 mm apart. A larger gap in the outer edge can
make the DSN use a rectangle around the board. Repair the outline before you route it.

The [KiCad 11 comparison](../bench/sweeps/2026-12-21_item136-kicad11-matrix/README.md) used a separate installation.
The candidate saves version `20261031`. The readers refuse that version.
Use the candidate's `kicad-cli pcb downgrade --target 10.0` on a separate copy.
Check the conversion report and the board before use. Keep the original file.

The result does not come back through `pcbnew` at all. `tools/session_copper.py` reads the
session and the DSN as text: the router repeats the DSN's wiring number for number, so the
difference between the two is exactly what to add and what to remove.

#### Identify copper from a previous job after a board reload

After Apply, `kicad_plugin/hyperroute_ipc/hr_kicad.py` reads the actual KiCad item UUIDs that
`create_items()` returns. `kicad_plugin/hyperroute_ipc/route_preview.py` builds a read-only
provenance record scoped to the board identity and job.

When you check a reloaded board (`identify_previous_job_copper_on_file` or
`identify_previous_job_copper_on_live`), HyperRoute matches each added track or via by board
identity, KiCad UUID, net, exact integer nanometre geometry, layer span, and dimensions.
It checks the lock state separately.

The read-only report puts every tracked item into one of five buckets:
- `unchanged`: exact match on ID, net, geometry, layer span, and dimensions, and unlocked.
- `changed`: same ID, unlocked, with at least one changed attribute (such as width, endpoints,
  layer, net, position, diameter, drill, layer span, or via type).
- `locked`: same ID, currently locked in KiCad.
- `absent`: ID is not on the board and no overlapping copper sits in its place (for example,
  after Undo).
- `uncertain`: protected item whose origin cannot be proved (missing or invalid record, record
  from another board, board with no persisted anchor UUIDs, missing or duplicate item UUID,
  recreated copper with a new UUID, or copper imported from a Specctra `.ses` file).

Known KiCad 10.0.9 limits:
- KiCad 10.0.9 does not persist a board-level UUID in `.kicad_pcb` files (`BOARD.m_Uuid` changes
  on each reload, and IPC `DocumentSpecifier` holds no board UUID). HyperRoute derives board
  identity from persisted footprint, pad, and `Edge.Cuts` UUIDs. A board without those anchors
  stays `uncertain`.
- Importing a Specctra `.ses` file replaces unlocked tracks and vias with new UUIDs. Shape alone
  proves nothing after a session import, so those items stay `uncertain`.
- This report is strictly read-only. It leaves the `.kicad_pcb` bytes unchanged and grants no
  right to remove or edit copper.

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

## Route from Copperhead

[Register HyperRoute as a separate process](OTHER_ROUTERS.md#run-hyperroute-from-copperhead).
Use the specified Copperhead revision. Select the full board and replace
all routes. Use 2 to 6 copper layers, through vias and the default rules.
Check the exported board with KiCad DRC and the original project rules.

## Route by hand (command line)

1. In the PCB editor: **File > Export > Specctra DSN...** → `board.dsn`.
2. `hyperroute --input board.dsn --output board.ses --report board.json`
3. **File > Import > Specctra Session...** → `board.ses`, then run DRC.

The router takes the board-wide rules that the DSN doesn't carry from options. The plugin and
`tools/kicad_roundtrip.py` read them from the project for you; by hand, pass them yourself:
- `--edge-clearance-um`: copper to board edge.
- `--min-clearance-um`: the board's minimum clearance.
- `--hole-clearance-um`: via drill to other copper.
- `--hole-to-hole-um`: drill to drill (same net, and floor for all nets).
- `--hole-to-hole-other-net-um`: drill to drill of different nets, when larger than `--hole-to-hole-um`.

Custom rules (`.kicad_dru`) are not in the DSN either; see [Custom design rules](#custom-design-rules).

Run `hyperroute --version` to identify a build. The first line gives `hyperroute <version>`.
The second gives `commit: <id>`. The ID is the full Git hash, with `-dirty` if tracked files
had staged or unstaged changes. A source archive without Git data gives `unknown`. To supply
the ID when building an archive, pass `-DKR_BUILD_COMMIT=<id>` to CMake. Use letters,
digits, dots, underscores, plus signs or hyphens.

The route and preflight JSON reports give `version` and `commit` at the top level, including
input errors. In the unified audit report, look for `report_meta.commit`. In the routing plan
report, look for `provenance.commit`.

Run `hyperroute --help` for every option. The README has the full table.
If an option, routing plan key or floorplan key is unknown, the command stops with exit code 64.
It suggests a correction only when one valid name is one edit away. For example,
`--threds` gives `--threads`. With `--report`, the JSON gives `ok: false` and the code `input.invalid`.
Correct the name and run the command again.

#### Save only a complete route

Use `--require-complete` if another process reads the route files.

```sh
hyperroute --input job.dsn --output job.ses --require-complete --report job.json \
  --pcb-in job.kicad_pcb --pcb-out routed.kicad_pcb
```

Omit both board options for a session only. Give each file a separate path.
Do not combine this option with checkpoints, resume, pin swaps, `--live-hold` or a disabled input check.

Before routing, HyperRoute lists the required groups and exclusions in the report notes and on stderr.
Each group contains the pads of one net. The session check excludes off-board pads.
The board check includes all native groups with two or more pads.
The checks omit nets with fewer than two pads and pads without a net.
An explicit `--skip-net` excludes a net unless plane vias or plane generation can require it.
A net selection limits the work. It does not exempt other nets from the checks.

HyperRoute checks the copper in the session and the optional board before it replaces either file.
Two tracks that cross without an endpoint at the intersection do not connect in the session check.
The native board must contain each required DSN pad on the same net.
An open group, an unknown result, a new violation or a stop request prevents publication.
Reports have separate paths and can remain after a failure.
The field `complete_route_verified` gives the check result before the save.
Wait for exit code 0 before you use the files. A failed run can leave files from an earlier run.
The save restores the old files on a write error or cancellation. It cannot restore them after a power loss or forced process termination.
Run KiCad DRC on the final board.

#### Exit codes

These exit codes describe the default file writes. With `--require-complete`, only exit code 0 permits new route files.
For a tier, see [Check a fabrication tier](#check-a-fabrication-tier).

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
  custom `.kicad_dru` disallow/keepout, insulation clearance below its record, or DRC failure).
- `1` indicates an input or run-time error. If you specified `--report`, check `code`, `message` and
  `completed_outputs` before you use any file. Layout reuse can still write a delta report.
- `64`: bad command line.

### See a finished board

Put `kicad-cli` from KiCad 10 on `PATH`. Use a browser with WebGL2 and floating-point color buffers.
To open a board without a routing job, run this command.

```sh
hyperroute --live-board board.kicad_pcb
```

The command opens the local viewer. If the system cannot start a browser, open the URL in the terminal.
Set `KR_LIVE_NO_OPEN=1` to print the URL without starting a browser.
Use `--live-port N` to select a loopback port. Use **Stop** or Ctrl+C to stop the server.
Closing a tab keeps the server available for a new tab.

To inspect a rejected path, add `--live-record run.log` to an untimed DSN route.
Use **Inspect** in the 2D viewer. Select **Catch up** to dismiss a freeze.
See [Inspect a routing attempt](../README.md#inspect-a-routing-attempt) for replay controls.

To keep a routing job on the screen, add `--live-hold` to `--live`.
Open the URL in the terminal. For the finished scene, supply both KiCad file options.
Use the same board that supplied the DSN.

```sh
hyperroute --input board.dsn --output board.ses --pcb-in board.kicad_pcb --pcb-out result.kicad_pcb --live --live-hold
```

The viewer shows the route while KiCad prepares the scene. It uses the final output board and the original project folder.
With only a DSN, the regular views stay available. Without `--live-hold`, the server stops when the job ends.

- Drag to turn. Hold Shift and drag to move. Use the wheel or a touch pad to zoom.
- Use the arrow keys to turn. Hold Shift with an arrow key to move. Use **+** and **−** to zoom.
- Select a graphical projection to fit the assembly in the window:
  - **Multiview (Orthographic):** **Plan**, **Elevation**, **First-angle** (ISO 3-view), and **Third-angle** (ASME 3-view).
  - **Axonometric (Orthographic):** **Isometric**, **Dimetric**, and **Trimetric**.
  - **Oblique (Parallel shear):** **Cabinet** (0.5 depth at 45°), **Cavalier** (1.0 depth at 45°), and **Military** (45° true-scale plan with vertical axis).
  - **Perspective (Central):** **1-point**, **2-point** (level horizon with parallel vertical edges), **3-point**, and **Curvilinear** (fisheye lens warp), plus **Bottom** for the back side.
- Click a surface to set the camera target. Click a part to see its reference.
- For a 1-point, 2-point, or 3-point view, select **Depth of field** to use the lens controls.
  **Focus** sets the focus distance as a percentage of the target distance. **Aperture** sets the lens diameter in millimeters.
  A larger aperture gives less depth of field. The initial setting keeps all distances sharp.
- Use **Parts** to hide or show the parts. Use **Grid** to show or hide the cutting-mat grid on the studio floor. **Mask** starts with the front mask color if the file specifies a supported color. Use **Stage** to select **Studio Gray** (default), **Lightbox White**, or **Studio Dark**.
- Press **H** to hide or show the controls. Use **Layers / X-ray** for the layer switches, net selection and X-ray view.
- Select a size and click **Save PNG**. The viewer keeps the proportions and waits for 96 samples before it writes the picture.
  The size is the length of the longer side. The picture has a limit of 4,096 pixels per side and 10 million pixels in all.
- Click **Save Video** to record an offline 360° turntable video (`HyperRoute.webm` or `.mp4`) with the local browser `MediaRecorder` API and no network access. Click **Stop Video** to finish early.
- Click **Fly-through** to play a bottom-up assembly sequence that shows the bare substrate, each copper layer with traces and vias from the bottom layer upward, solder mask and silkscreen, and the components descending onto their pads.
- Click **Fly-through Video** to record and download the full offline fly-through sequence (`HyperRoute-flythrough.webm` or `.mp4`) with no network access.
  The viewer combines four samples for each video frame.
- Click **BOM & Details** in the 3D scene (or open the **BOM** tab in the 2D sidebar) to view read-only **Board Details** (exact outline dimensions, copper layer count, board thickness, footprint count) and the grouped BOM (`ICs`, `Passives`, `Connectors`, `Other`; columns `Ref`, `Qty`, `Value`, `Footprint`, `MPN`, `DNP`). Identical parts collapse into expandable reference groups. Click a group or an individual reference to highlight and focus that component in both the 2D and 3D views.
- Click **2D Layout** in the 3D scene for a smooth camera transition from the 3D view to the top-down orthographic 2D layout view. Click **3D Scene** in the 2D header to return smoothly to the 3D scene.

The viewer estimates the solder profile from the position of each metal lead. The text on an IC shows the board reference.
Use the board data and the part model for dimensions.

Use trusted boards and model files. Add the absolute path of the KiCad program folder to `PATH`.
The viewer gives KiCad a private copy of the board. It keeps embedded models and maps old library names to KiCad 10 STEP files.
It removes network model paths, URLs and unknown variables from the copy. If you open a project on a share, use relative model paths below the project folder.
The viewer removes the temporary files after export. On Windows, it tries again for up to two seconds if a file is in use.
If the folder stays, the terminal shows the path and the error code. Close the program that holds the file before you remove the folder.
The server keeps the scene in memory for reloads. Restart it to see changes.

The size limits are 128 MiB for the board, 256 MiB for the GLB file and 48 MiB for its JSON data.
The viewer stops an export after five minutes or if the log exceeds 4 MiB.
A scene transfer can take five minutes. The server closes the connection after two seconds without progress.

Select the model count to see which references have no model. This list includes models that the viewer refused.
It excludes parts with the DNP attribute. The viewer gives each private reference a number.
A footprint for a logo or a hole can also have no model.
KiCad can return an error and supply a usable board. The viewer shows the available shapes and the error code.
Check the terminal for the KiCad messages. If the scene cannot open, use the regular views.

### Open a local assembly in Blender

Use the board and a local GLB of the same revision. Use the HyperRoute scene or a
KiCad GLB with the default origin. Keep both inputs and the output on local storage.
The tool reads the board placements and the geometry in the GLB. It does not load
model files, run project scripts or start Blender during file export.

```sh
python tools/blender_assembly_export.py board.kicad_pcb scene.glb assembled.glb
python tools/blender_assembly_export.py board.kicad_pcb assembled.glb open.glb --explode-mm 7.5
python tools/blender_assembly_export.py board.kicad_pcb open.glb restored.glb --explode-mm 0
```

Import the GLB in Blender with **File > Import > glTF 2.0**. To start Blender after
export, add `--open-blender`. Use `--blender` with the full path of a trusted installation
outside the project if necessary. Blender must support `--offline-mode`.

Select **Bare board** or a reference in the Outliner. Each part has its own origin,
even when two parts share a mesh. The tool lists references with missing models and
keeps an empty node for each part without geometry. Front parts move up and back
parts move down. Use the exported GLB for restoration. The tool reads the assembled
position, rotation and scale from the part properties in that file.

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

### Check branch currents against independent loads

Use the C++ function `compare_branch_currents` for one board and one operating condition at a time.
Give the board a name that identifies its revision. Record the supply voltage, load state and temperature.

Keep the reference table separate from the board data and the overrides.
For each branch, give the net, both pin identifiers, the reference current in amperes and the source.
Use the same tree for the reference and the calculation. A part rating alone does not establish the load.

The first pass excludes voltage, current and power overrides. The second pass uses the specified overrides.
The JSON report gives both results, the limiting part, the derivation and each shortfall.

For positive references, each ratio is the calculated maximum divided by the reference current.
The summary gives the minimum, median and maximum of these ratios. A zero reference has a null ratio.
An unknown current fails the comparison even if the reference is zero.

Check `ready_for_sizing` before you use `current_specs`.
The comparison requires one reference per branch, a source for each value and complete final estimates.
If a final estimate is below its reference, the comparison supplies no currents to item 17.

An override on a tap does not change the feed. Check both branches.
The [private board check](../bench/sweeps/2026-12-28_item177-branch-currents/README.md) lists the missing evidence.

### Check a pin swap against a contract

KiCad does not check that two pins are equivalent. Write the permitted swaps in a contract file.
Then check each list of moves against the contract before you use it.

```text
hyperroute --input bank.kicad_pcb --swap-contract contract.json --swap-permutation moves.json --report record.json
hyperroute --input bank.kicad_pcb --swap-contract contract.json --swap-channels --output swapped.kicad_pcb --report record.json
```

With only `--swap-contract` and `--swap-permutation`, the command checks the moves and does not change the board.
With `--swap-channels`, the command selects minimum-length swaps among equal channels, or checks `--swap-permutation` if you supply it, and writes `--output` after the input integrity check passes.
It returns 0 if it accepts the permutation, 2 if it refuses the permutation and 1 if it cannot read a file.
A refusal gives a [code](#finding-and-refusal-codes) for each fault.

This contract has one group of each type:

```json
{
  "schema_version": 1,
  "groups": [
    {"name": "data", "type": "pins", "ref": "U1", "pins": ["3", "4", "5"]},
    {"name": "buffer", "type": "channels", "ref": "U2", "shared_pins": ["1", "7", "14"], "channels": [
      {"name": "A", "equal": true, "terminals": {"in": "2", "out": "18"}},
      {"name": "B", "equal": true, "terminals": {"in": "4", "out": "16"}},
      {"name": "D", "equal": false, "terminals": {"in": "8", "out": "12"}}
    ]},
    {"name": "lanes", "type": "pairs", "ref": "J1", "allow_polarity_reversal": false, "pairs": [
      {"name": "L0", "p": "1", "n": "2"},
      {"name": "L1", "p": "3", "n": "4"}
    ]}
  ]
}
```

- `ref` is the footprint reference. All swaps of a group stay on this footprint and in this group.
- `pins` lists single pins that can exchange nets in any order.
- `channels` lists units with the same roles, for example the gates of a buffer. You select the role names.
  All terminals of a channel move together, and each net keeps its role.
- `pairs` lists differential pairs. The two pins move together. The polarity can change only if
  `allow_polarity_reversal` is `true`. The default is `false`.
- Each group needs a minimum of two entries. A group that permits a reversal can have one pair.
- `shared_pins` (optional on a `channels` group) lists shared pins on `ref`, for example an enable pin or supply pins.
  These pins stay fixed in place. Any move that touches a shared pin is refused with `swap.shared_pin_moved`.
- `equal` (optional boolean on a channel, default `true`) and `class` (optional string on a channel) mark which channels are equal.
  Two channels in a group can swap only if both have `equal` set to `true` and the same `class`.
  A swap between unequal channels is refused with `swap.channel_unequal`.
- Do not put shared pins in a channel terminal list. List them in `shared_pins`, or omit them from the contract.
- Use each group name once, each entry name once in a group and each pad once in the contract.
  Write pad numbers as strings. The reader refuses unknown keys.

The permutation file lists the moves. The net on `from` goes to `to`. All moves occur at the same time.
Write a pad as `REF:PAD`. This file exchanges channels A and B:

```json
{
  "schema_version": 1,
  "moves": [
    {"from": "U2:2", "to": "U2:4"},
    {"from": "U2:4", "to": "U2:2"},
    {"from": "U2:18", "to": "U2:16"},
    {"from": "U2:16", "to": "U2:18"}
  ]
}
```

The record has these fields:

- `accepted` is `true` or `false`.
- `permutation` and `inverse` are complete permutation files. Copy `inverse` to a file to remove the change.
  Both are `null` after a refusal.
- `final_assignments` gives `old_net` and `new_net` for each pad whose net changes.
  Use the record with `--eco-in` to compare the changed board with the first board.
  `--eco-in` refuses a changed pad number that occurs more than once on the footprint.
- `refusals` gives the `code`, `group`, `object` and `message` of each fault.

The contract is the only source of permission. Unlike `--pin-swap`, the check does not refuse power pins
or pads with routed copper. Examine these before you put them in a contract. Make the change in the
schematic and in the board, then run the design rule check in KiCad 10.0.9.

### Select a bus pin assignment

Use a copy without tracks, arcs or vias. Keep the project and custom rules beside it.
For the `data` group in the example contract, run

```text
hyperroute --input bank.kicad_pcb --swap-contract contract.json --swap-bus-pins data \
  --report trials.json --swap-change-record change.json --output selected.kicad_pcb
```

This option is off by default. It considers one group of 2 to 512 single pins.
Each pin must identify one copper pad.
The first assignment minimizes the sum of the Manhattan distances in nanometres from
each destination to the nearest fixed pad on the source net. A net without a fixed pad
has zero cost. The matching visits sources in contract order and breaks equal slack
by the first destination in that order.

HyperRoute routes the declared assignment and tries the matching and exchanges of two pins.
Each route has the same limit of 1,000,000 A* expansions. After the declared route, each
trial costs the full number of required board connections, including those left open.
The search allows up to 65,536 connections and 64 additional trials. It skips duplicates.
Use `--threads N` to run up to eight trials at once. The default is one.

The search keeps a change only if it closes more connections and preserves every previously
joined group of terminals. Among eligible trials it prefers fewer opens, then fewer vias,
then less track. An exact tie keeps the first trial in contract order. The search stops
when a round finds no improvement or the budget runs out. Above eight pins it also
stops once all connections close. A fully connected declared board always stays unchanged.
The JSON gives both open counts, the work spent after the declared route and the change
record. The output board has only the selected pad changes. Check the schematic and run
KiCad DRC before using the result.

### Compare two assignments of differential pairs

Use the `lanes` group in the example contract. Start with an unrouted board.

```text
hyperroute --input bank.kicad_pcb --swap-contract contract.json --swap-pairs lanes \
  --report trials.json --swap-change-record change.json --output selected.kicad_pcb
```

The command compares the original assignment with an exchange of L0 and L1 on J1.
Each pair keeps its positive and negative roles.
For a different proposal, add `--swap-permutation moves.json`.
This file is necessary if the group has more or fewer than two pairs.
Only the selected group can supply permission for a reversal.

Each leg must have a different net with two pads on different footprints.
The command refuses nets with tracks, arcs, vias or zones.
Both assignments must agree with explicit pair properties on the board.
The source and load of each leg must refer to the two different pads on its net.

If a pair has no result or a hard rule prevents a trial, the command stops.
It reports the error and writes no board or change record.

The router uses the same rules, pair order and expansion limits for both trials.
If the search finds no route for a pair, the router adds two open connections to `opens`.
The assignment with fewer open connections wins.
For equal counts, the router selects the smaller sum of absolute length differences (`total_abs_skew_nm`).
It rounds each difference to the nearest nanometer.
If both results are equal, it keeps the original assignment.

The report gives both scores, the selected assignment and its change record.
The output board contains the selected pad changes only. The trial tracks and vias stay out of the file.
If the original assignment wins, the change record has no moves.
Use the procedure below to apply or remove a change.

### Write and apply a swap change record in KiCad 10.0.9

A pin, channel, or differential-pair swap on the board is not complete until the schematic has the same
net change. KiCad 10.0.9 does not import a separate swap file into the schematic editor, and `kicad-cli`
10.0.9 has no headless back-annotation command. Instead, KiCad 10.0.9 reads the changed pad nets from the
`.kicad_pcb` file when you run **Tools > Update Schematic from PCB...**.

KiCad 10.0.9 also accepts a Specctra `(was_is (pins <from> <to>) ...)` block inside a `.ses` file.
`ImportSpecctraSES` parses that block cleanly, but it does not change footprint pad nets on its own.
HyperRoute writes both forms: a structured JSON change record with forward and inverse operations for
`.kicad_pcb` back-annotation, and an optional Specctra `(was_is ...)` block for `.ses` files.

#### 1. Create the forward and inverse change record

Run `--swap-change-record` with `--swap-contract` and `--swap-permutation`. Add `--output` to write the
updated board file at the same time:

```text
hyperroute --input project.kicad_pcb --swap-contract contract.json --swap-permutation moves.json \
  --swap-change-record swap_change.json --output project.swapped.kicad_pcb
```

- If the check accepts the permutation, HyperRoute writes `swap_change.json` (`schema_version: 1`) and
  verifies that the forward change followed by the inverse change restores the board bytes exactly.
- `swap_change.json` contains `board_sha256_before`, `board_sha256_after`, `forward`, `inverse`, and
  top-level `final_assignments` (readable by `--eco-in`).
- Each direction (`forward` and `inverse`) contains `permutation`, `final_assignments`, `was_is_ses`, and
  the KiCad 10.0.9 `procedure` steps.
- If the check refuses the permutation, HyperRoute sets `accepted` to `false`, sets `forward` and
  `inverse` to `null`, leaves `--output` unwritten, and returns exit code 2.

To include Specctra `(was_is (pins ...))` in a routed session file, pass `--swap-was-is` during routing:

```text
hyperroute --input project.dsn --output project.ses --swap-was-is swap_change.json
```

When you omit `--swap-was-is`, HyperRoute writes no `(was_is ...)` section and default sessions do not
change.

#### 2. Apply the swap in KiCad 10.0.9

1. Open the project in KiCad 10.0.9 Schematic Editor.
2. Select **Preferences > Preferences > Schematic Editor > Editing Options**, and turn on **Allow
   unconstrained pin swaps**. Without this setting, KiCad refuses to swap pins to match the board.
3. Replace `project.kicad_pcb` with `project.swapped.kicad_pcb`, or apply the record directly:

```text
hyperroute --input project.kicad_pcb --apply-swap-record swap_change.json --output project.swapped.kicad_pcb
```

4. In KiCad 10.0.9, select **Tools > Update Schematic from PCB...**.
5. Turn on **Update schematic net labels to match net names from the PCB editor**.
6. Select **Prefer symbol pin swaps over label swaps**. For multi-unit parts (gates or channels), also
   select **Prefer symbol unit swaps over label swaps**.
7. Select **Update Schematic**, inspect the list of changes, and save the schematic.

Note on KiCad 10.0.9 limits: KiCad disables pin swaps for symbols shared across other projects or used by
multiple sheet instances. Duplicate the sheet first if you must edit those pins independently.

#### 3. Check schematic netlist parity against the board

Export the updated schematic netlist with `kicad-cli` 10.0.9 and compare every pin and net against the
board:

```text
kicad-cli sch export netlist --format kicadsexpr --output project.net project.kicad_sch
hyperroute --input project.kicad_pcb --compare-schematic-netlist project.net --report netlist_diff.json
python3 tools/kicad_roundtrip.py drc project.kicad_pcb --schematic-parity
```

- `--compare-schematic-netlist` returns exit code 0 when all schematic pins match the board, and exit
  code 2 when one or more differences remain (`net_mismatch`, `only_in_schematic`, `only_in_board`, or
  `board_pad_ambiguous`).
- `kicad_roundtrip.py drc --schematic-parity` runs KiCad 10.0.9's own schematic parity check (item 198).

#### 4. Remove the swap with the inverse record

To undo an applied swap and restore the initial project state:

1. Apply the inverse record to the board file:

```text
hyperroute --input project.kicad_pcb --revert-swap-record swap_change.json --output project.reverted.kicad_pcb
```

   Confirm that `matches_expected_sha256` is `true` in the JSON output.
2. Replace `project.kicad_pcb` with `project.reverted.kicad_pcb`, then run **Tools > Update Schematic
   from PCB...** in KiCad 10.0.9 with the same swap options and save the schematic.
3. Export `project.net` again and re-run `--compare-schematic-netlist` and
   `kicad_roundtrip.py drc --schematic-parity`. Both checks must pass with zero differences.

### Read local data sheets

Use only PDFs that you have permission to read and quote. Keep the folder and the
cache private. The cache contains short extracts from the sheets.

Install the optional pypdf package. Put each PDF in one folder. Use the manufacturer
part number as the file name, for example `X1.pdf`. The reader ignores letter case.
It skips subfolders and symbolic links. It rejects duplicate matches.

For a family PDF, keep the family file name. The reader removes trailing letters
from the file name before the extension. If the result ends in a digit and starts
the part number, the reader checks the ordering table. For example, `Z42.pdf`
can contain the order code `Z42AB/R`. The slash stays in the query.
The full code must occur in a supported order row. A prefix alone is insufficient.

Save a list of part keys in `queries.json`. To match a board, use the five fields
in the part report key. Map `mpn`, `mfr`, `val`, `fp` and `pkg` to `mpn`,
`manufacturer`, `value`, `footprint_name` and `package_hint`, in that order.
This example selects the 16-pin column.

```json
[{"mpn":"X1","package_hint":"QFN-16"}]
```

```text
python -m pip install "pypdf>=5"
python tools/part_data_fetch.py --offline --datasheet-dir sheets --queries queries.json --cache parts.json --json
```

The folder option disables both online clients. It checks each matching file even
on a cache hit. It fills gaps and replaces a negative result. It does not change
a corrected entry. If the value, unit or qualification differs, the tool reports
both readings, keeps the entire cached part and returns 1. Check the source before
you correct the cache. The folder option takes precedence over `--refresh`.

The PDF must contain text. The reader accepts tables such as this one.

```text
Parameter QFN-8 QFN-16 Unit
ThetaJA   52    41     C/W
ThetaJC   7     4.5    C/W
ThetaJB   12    9      C/W
TJmax     130   150    C
```

Use a package name with a pin count. If the hint is empty, the reader uses the
footprint name before the first underscore, without the library prefix.
A single `Value`, `Typ` or `Max` column can replace the package columns.
The reader also parses structured electrical and thermal rows (`Imax`, `Iout`, `ID`, `IF`,
`VIN`, `VDS`, `VRRM`, `Vout`, `RDS(on)`, `Pmax`, `VF`, `Isat`, `Irms`, `DCR`, `RthJA`,
`RthJC`, `RthJB`, `TJ`, `TA`, `TC`, and nominal passives) with an optional trailing `Conditions` column.
For `Typ Max` or `Min Typ Max`, each row must have all columns. The reader takes
the maximum. It accepts `TJ` only in a maximum column. It never takes a typical
junction temperature as a limit. It skips scans and rows it cannot identify.
For a `THERMAL METRIC` table, the order row must give the package name,
drawing code and pin count. The reader checks all three against the column.
It skips duplicate codes. It reads junction to case at the top of the package.
In a table with separate EVM and JEDEC groups, it reads the JEDEC group.
For junction limits, check the cited section. An absolute maximum can exceed
the recommended operating limit. Do not use it as an operating target.

Check the revision of the PDF. The reader does not verify revisions.
Check the file name, page, header and row in each rating's `conditions`.
For a family table, also check the cited order row.

### Try an optional routing strategy

Keep a default result for comparison. Use a separate output and report per
trial. Check opens, lengths and vias, import the result into a copy of the
project and run KiCad DRC. Each of these choices is off by default.

| Goal | Option | How to interpret the result |
|---|---|---|
| Try five alternatives to the normal route | `--variant-portfolio` | The normal route goes first. All attempts share the time budget. Inspect `variant_portfolio` in the report. A better selected route can take more total work. |
| Review the trade-off between opens, vias and length | `--portfolio 4 --portfolio-pareto` | Use a direct route with `--input`, `--output` and `--report`. Review `portfolio_pareto.frontier`. The automatic winner still goes to the output file. |
| Exchange permitted bus pins | `--swap-contract contract.json --swap-bus-pins data` | Use an unrouted native copy and one declared group. Review the [pin assignment](#select-a-bus-pin-assignment) and apply the matching schematic changes. |
| Try remaining open pads after smoothing | `--post-smooth-recovery` | Check `clear_path_recovery`. In the December six-board screen this recovered 14 connections on four boards. Results depend on geometry. |

The [default routing results](BENCHMARKS.md#studypc-on-31-december-2026)
cover 29 development boards. A separate [large-board test](PERFORMANCE.md#slot-4-large-boards-and-interactive-work)
found undersized via drills. Check the project minimum hole size against
the routed vias before fabrication.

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
- `--protect-area ZONE=NET` protects a named DSN keepout or KiCad zone on its copper
  layer(s) so only `NET` may enter it. Repeat the option for several areas, or list
  `{"zone": "ZONE", "net": "NET"}` objects in the top-level `protected_areas` array
  of a version 1 routing plan. Tracks, vias and generated pours of every other net stay
  out of the area on that layer, and other layers do not change. The program refuses an
  unknown zone name, an unknown net name or conflicting nets for the same zone.
  In KiCad, a rule area cannot set a permitted net directly; use `--protect-area` with a
  named rule area (with `allowed` flags) or a named zone, and optionally add a matching
  `.kicad_dru` rule `(condition "A.intersectsArea('ZONE') && A.NetName != 'NET'")` with
  `(constraint disallow track via zone)` so KiCad DRC enforces the same rule.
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
See the [finding and refusal codes](#finding-and-refusal-codes) for the usual corrections.

### Tracks and vias near a rule area

Supply the matching PCB with `--pcb-in`. The router keeps the copper edge of each
prohibited track or via at least the safety margin from a rule area (10 µm by
default). A track-only restriction lets vias through, and a via-only restriction
lets tracks through.

A standalone DSN keepout also requires the net clearance. The router retains that
clearance when it cannot identify a unique copy of the rule area in a KiCad or
HyperRoute export. Check the layer, restrictions, outline and cutouts if a narrow
channel stays closed. A duplicate, a named DSN keepout or rounding that moves a
vertex can prevent a match.

### Track cost on inner layers with pours

Use `--pour-layer-cost` to increase the track cost on inner layers with at least 80% pour cover.
The multiplier is 3. The layer stays available. A manual `--layer-cost` takes priority in either argument order.
For example, `--layer-cost In1.Cu:1` cancels the increase on `In1.Cu` only.

When poured inner-layer costs are active, post-export narrow-gap recovery connects open signal pads through sub-grid outer-layer corridors with exact clearance checks and keeps existing routes unchanged.
Check open power connections after you refill the pours. The option can increase the via count, and separate filled copper islands can leave power opens after refill.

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
produce Joule heat. Temperatures are simulation results. The placement report gives a separate
comparison with published measurements in `assumptions.validation_comparison`.

## Place connectors at the board edge

Use `--place missing` for unlocked parts that are off the board. Use `--place all`
to include unlocked parts on the board. Lock each part that must stay in position.
The placer recognizes J and P references followed by a digit, connector names,
pin headers and pin sockets. It excludes push-buttons and switches. A vertical
header keeps its angle and has no automatic edge.

A lock on a group also
locks the parts in its nested groups. An existing connector can overhang
the board if its pads are on the board.

Use the optional `connectors` array in a version 1 floorplan to specify an edge.
For example, save this file and give its path to `--floorplan`.

```json
{
  "schema_version": 1,
  "connectors": [
    {"ref": "J1", "edge": "left"},
    {"ref": "J2", "edge": "bottom", "angle_deg": 90},
    {"ref": "J3", "edge": "none"}
  ]
}
```

Use one entry per reference. Use `right`, `top`, `left` or `bottom` for the board
edge. Use `none` to disable the rule for that part. An explicit angle of 0, 90,
180 or 270 degrees takes priority over the automatic turn. Do not use this array
with `--reuse-layout`.

A `part_rules` entry can specify `board_edge`. The values `east`, `north`, `west`
and `south` select the right, top, left and bottom edges, respectively.
The placer uses [part rules](#place-parts-with-floorplan-rules) for connectors and other parts.
If both arrays specify an edge, use the same edge in both arrays.

Without a specified edge, the placer selects the edge nearest the center of the first
matching region in block name order. It uses the hard fence before the target
box in that block. Without a region it uses the center of the board bounds.
Equal distances select right, top, left, then bottom.

The first search uses the four sides of the board bounds and checks the actual outline.
If a part has no position there, the placer solves for the exact free positions
between the courtyards and the outline. An edge connector then keeps its copper gap from the
real edge, also on a curve. An automatic connector can use another edge,
and the decision has the reason `alternate_edge`. A specified edge does not change.
If a part still has no position, the placer packs the movable parts again.
It keeps the result that places the most parts.

The report gives the search in `legalizer_pass` (`nearest`, `exact` or `repack`).
`no_legal_position` gives each part that does not fit and the reason. `--place-only`
also writes these parts to standard error and exits with code 3.
On a curved edge (`gr_arc` or `gr_circle`), the placer calculates the outward normal at the nearest point and aligns the mating face with that normal or with the nearest permitted angle.
On a recessed edge, the placer uses the recess only if its opening is wider than the connector body plus the plug clearance (2.0 mm by default) and has a free straight path to the outside.
The board audit reports an edge connector whose mating face has no free path to the outside with code `connector.mating_face_blocked`.

The placer compares opposite extensions of the fabrication outline beyond the
pad bounds. If the outline is missing, it uses the courtyard. The longer extension
faces out. If there is no unique direction, the part keeps its angle.
The placer keeps the original side if it permits the outward turn.
A change of side requires permission from the placer options and the part.

The body can extend past the selected edge. The pad bounds stay at the copper clearance plus
250 µm. This gap also applies to cutouts. Hard fences and keepouts still apply.

The placer includes pad offsets and the copper shapes that the reader can
measure. It refuses an edge placement if it cannot bound the copper. Examples
include trapezoidal pads, layer-specific pad stacks and custom pads with
arcs. Check the placement violations for the reference and the reason.

Check `rounds[].connectors` in the `--place-report` file. Each decision gives the
reference, edge, reason, rotation reason, angle and required gap. A vertical
header has an empty edge and the reason `vertical_header`. Check placement
legality before you use the board. If a part does not fit, its decision gives the first edge and
angle that the placer tried.

### Place parts with floorplan rules

Use `part_rules` in a version 1 floorplan. Give each rule a `ref` and one or more conditions.
Use a footprint UUID if two parts have the same reference.

- `fixed_point_mm` or `fixed_point` gives the part origin as `[x, y]` in mm. The Y axis points up.
  The maximum error is 0.05 mm. You can specify a point between grid lines.

- `board_edge` selects `east`, `north`, `west` or `south`. Use `any` for the nearest edge.
  `edge_margin_mm` gives the maximum gap from the courtyard to the board bounds. The default is 2 mm.

- `attach_to_part` selects the anchor origin. To select a pad, add `attach_to_pin` with a pad number or a net name.
  You can also use `"attach_to_pin": "U1.1"` or `"attach_to_pin": "U1:1"` alone.
  Set `max_distance_mm` to a positive value. The placer uses the shortest distance from the part origin or a pad center to the anchor.

For a side or a region, use a block with `refs`, `preferred_side`, `target_box_um` or `hard_fence_um`.
The placer can move either part of a distance rule. It keeps locked parts in position.
The [final check](#check-each-floorplan-rule-on-a-placed-board) gives the measured distance and the limit for each unmet condition.

Save this example as `rules.json`.

The position of U1 in KiCad is (9.125 mm, 8.125 mm).

```json
{
  "schema_version": 1,
  "part_rules": [
    {"ref": "U1", "fixed_point_mm": [9.125, -8.125]},
    {"ref": "R1", "attach_to_pin": "U1.1", "max_distance_mm": 3},
    {"ref": "D1", "board_edge": "east", "edge_margin_mm": 1}
  ]
}
```

```bash
hyperroute --pcb-in board.kicad_pcb --floorplan rules.json --place all --place-only --pcb-out placed.kicad_pcb --place-report place.json
```

## Inspect the floorplan before placement

```bash
hyperroute --pcb-in board.kicad_pcb --floorplan-svg board.svg --report regions.json
```

This command reads the input positions. It does not move parts or route the board.
Add `--floorplan FILE` to supply named blocks and fences. A block can select its parts by
reference, glob, sheet name or group name. The preview does not check whether a fence is feasible.
Use separate paths for the input, the SVG and the optional JSON report.

Match the numbers to the domain legend. A shaded box shows the extent of a block.
Black dashes show a hard fence. Hatching marks the back. Short dashes mark a part
that is not fitted. The drawing uses the courtyard or, if absent, the pad bounds.
Drills appear as circles. Use KiCad to check the actual hole shape.

Brown dots mark the pin groups. A line connects the two groups of a bus.
The number on the line is the number of signal nets. The picture shows at most
12 buses. It starts with the largest buses and skips lines that cross, are too
close or have no space for a number. The legend gives the number of hidden groups.
Use `--no-floorplan-signals` with `--floorplan-svg` to hide this layer.
The switch has no effect on placement or on the report.

Read `input_pin_groups` in the preview, placement or loop report. Each bus has two
entries with the same `bus_id`. Each entry gives the part, pins, other part and
nets. Part indices start at zero in the input file. Power and ground are excluded.
The report includes hidden groups. All positions are those of the input board.

- `package_side` gives the edge of the unturned package as seen from its component
  side. The estimate uses the extent of the electrical copper pad centres and
  ignores non-plated holes and non-copper apertures. A corner pin can belong to
  either edge. If the pins do not select one edge, the side and angle are `null`.
- `angle_deg` is zero when the edge faces the centre of the other pad field.
  It is 180 when the edge faces away. It is `null` if the centres coincide.
- `crossings` counts crossings between straight connections in the bus. A net
  with several pads on one part uses their mean position.
- `width_um` is an estimate. It adds the track widths and one gap between
  adjacent tracks. Each gap uses the largest clearance in the bus. Missing
  values use the region model defaults. Use the router to check the actual space.

Add `--place missing` or `--place all` to run the placement loop as well.
The SVG still shows the input positions. The report then describes the loop.
Add `--place-only` to run placement and legality checks without routing or thermal
simulation. Use `--place-seed N` to select a deterministic seed.
The default uses inferred net weights and region rules. The `--place-weights uniform`
option sets each net weight to 1 and removes the inferred region rules.

For a net weight trial, use `--place-only` and keep the same seed and input.
Use `--place-weights equal` to set each weight to 1 and keep the inferred rules.
Use `--place-weights half:ground_rail` or `--place-weights double:ground_rail` to change only the ground weights.
The [item 300 protocol](../bench/sweeps/2026-12-26_item300-net-weights/README.md) gives the full comparison.

### Use KiCad placement rule areas

HyperRoute reads active KiCad 10 placement rule areas from the board file (`sheet` including child
sheets, `component_class`, and `group`) and turns each active area into one block region with its
polygon and board side. Keepout areas that only forbid footprints and disabled placement areas are
ignored. An explicit block in `--floorplan FILE` has priority over a board placement rule area for
every part that it selects.

Use `--rule-areas off|soft|hard` with `--place`, `--floorplan`, `--floorplan-svg`, or
`--check-floorplan`:

- `soft` (default): pulls matched parts into the area polygon and prefers its board side without
  failing when a fixed part is outside or the area is tight.
- `hard`: keeps every matched part inside the area polygon and on its board side as a hard fence.
- `off`: ignores board placement rule areas.

When a board has active placement rule areas, the report includes `rule_areas` with each area's
matched parts, `outside_parts` (matching KiCad 10 `insideArea` polygon and side checks), and notes
for two areas with one source (`duplicate_source`), an area without matching parts
(`no_matching_parts`), and an area that is too small (`area_too_small`). Boards without active
placement rule areas produce byte-identical output.

### Set the gap between regions

Use these options with `--place missing` or `--place all` and the default inferred weights.
Each default is an engineering assumption. No standard gives a general distance for these pairs.
A soft rule adds a cost if the parts are too close. It cannot guarantee electrical isolation.

| Regions | Option | Default |
| --- | --- | --- |
| Switching power and analog or RF | `--region-switching-analog-mm N` | 8 mm |
| Linear power and analog or RF | `--region-linear-analog-mm N` | 5 mm |
| Switching power and clock or high speed | `--region-switching-clock-mm N` | 5 mm |
| Digital or high speed and analog or RF | `--region-digital-analog-mm N` | 5 mm |

Set each distance separately from 0 to 1000 mm. Zero disables only that soft rule.
A `keep_away` distance in the floorplan has priority for that pair, even when the option is zero.
The floorplan uses µm. The board clearance rules still apply.

```text
hyperroute --pcb-in board.kicad_pcb --place all --place-only --region-linear-analog-mm 3 --region-switching-clock-mm 0 --place-report gaps.json
```

Read `spacing.region_settings` for all four values and their sources (`engineering_assumption` or `option`).
Read `spacing.region_pairs` for each pair, its setting, source and effective `minimum_mm`.
The source `floorplan` identifies an explicit distance. A pair outside the four groups has a null setting.
The placer uses an inferred rule only if both regions have at least two parts and the distance is positive.
`applied` shows whether the placer used the rule. It does not tell you that the parts meet the target.

Compare `actual_mm` with `minimum_mm`. The actual gap is the shortest distance between the two sets
of courtyard boxes after the last placement. The placer uses the view from above, including parts on opposite sides.
The gap is zero if two boxes touch or overlap. The report gives a null value if placement stops before the search.
It also gives a null value if a part is missing or there is no distinct pair.
Check the placement result before you use the distances.

### Write and edit the inferred floorplan

```bash
hyperroute --pcb-in board.kicad_pcb --floorplan-out floorplan.json
```

This command writes the inferred blocks, keep-away rules, adjacency rules and any user part rules as a `schema_version = 1` JSON floorplan.
Without `--place`, it stops before placement and moves no part.
You can combine `--floorplan-out` with `--floorplan-svg`, `--report` or `--place`.
HyperRoute never writes a position or a box from a movable part.
If an active rule cannot stay in the floorplan file without loss (for example an active `--place-decoupling on` pin rule, a `--bypass-loops` reservation, or a shared reference in two blocks), HyperRoute names the rule and writes no file.

Each block and rule has a `source` field. The placer does not use this field.

| `source` | Meaning |
|----------|---------|
| `user` | Supplied by the user in `--floorplan`. |
| `kicad_group` | Taken from a KiCad `(group ...)` in the board file. |
| `sheet` | Taken from a named schematic sheet. |
| `inferred` | Created by netlist clustering or automatic keep-away and adjacency rules. |

To correct one block, open `floorplan.json` in a text editor and move the part reference from the old block's `refs` list to the target block's `refs` list.
For example, to move `R6` from `digital_U3` to `analog_rf_U2`:

```json
{
  "schema_version": 1,
  "blocks": [
    {
      "name": "analog_rf_U2",
      "domain": "analog_rf",
      "source": "inferred",
      "refs": ["R3", "R4", "R6", "U2"],
      "cohesion_weight": 3.2
    },
    {
      "name": "digital_U3",
      "domain": "digital",
      "source": "inferred",
      "refs": ["R5", "U3"],
      "cohesion_weight": 1.5
    }
  ],
  "keep_away": [],
  "adjacency": [],
  "part_rules": []
}
```

Then pass the edited file back to placement and check the result:

```bash
hyperroute --pcb-in board.kicad_pcb --floorplan floorplan.json --place all --place-only --pcb-out placed.kicad_pcb
hyperroute --pcb-in placed.kicad_pcb --check-floorplan floorplan.json
```

HyperRoute does not infer a second block for any part that already belongs to a block in the file.
Without edits, placement from the written file matches placement from the inferred rules, and writing the file again gives the same bytes.

### Set the gap between the parts

`--place-gap-um N` sets the minimum gap between two courtyards on one side of the board.
`--place-grid-um N` sets the grid for the part positions. Each default is 250 µm.
With a gap of 0, two courtyards can touch, but they cannot overlap.

The custom rules of the board (`.kicad_dru`) set a minimum for each pair of parts:

```
(rule "HV parts" (constraint courtyard_clearance (min 1mm)) (condition "A.hasComponentClass('HV')"))
(rule "Board edge" (constraint physical_clearance (min 2mm)) (condition "B.Layer == 'Edge.Cuts'"))
```

- `courtyard_clearance` applies to two courtyards on the same side.
- `physical_clearance` applies to a courtyard and `Edge.Cuts`, and to two courtyards.
- A rule applies only to the types of its own constraints. `severity ignore` for one type does not change the other type.
- If two rules of one type apply to a pair, the later rule applies, as in KiCad. If the later rule has no `min`, the
  previous minimum stays, and the later rule gives the name and the severity.
- HyperRoute checks each type separately, as KiCad does. The report names each rule that the gap breaks, with
  the severity of that rule. A rule with `severity warning` does not hide an error of a different rule.
- An overlap has the name and the severity of the rule that applies. Without a rule, an overlap is an error.
- The larger of the option and the rule applies. A rule cannot decrease the gap of the option.
- The placer does not move locked parts. If two locked parts break a rule, the report names the parts.
- If HyperRoute cannot evaluate a condition, the placer uses the largest possible gap. The report names
  the rule (`rule_not_evaluated`) if the rule can change the result or the severity for a pair. The verdict
  of `--audit-board` is then `incomplete`, or `drc-failed` if there is also an error.

HyperRoute evaluates these parts of a condition: `Reference`, `Type`, `Layer`, `ComponentClass`, `Library_Link`,
`hasComponentClass()`, `memberOfFootprint()`, `memberOfGroup()`, `memberOfSheet()`, `memberOfSheetOrChildren()`,
`existsOnLayer()` and `getField()`, with `==`, `!=`, `&&`, `||`, `!` and parentheses.
The value of a rule must be one number with `mm`, `mil` or `in`. The number 0 needs no unit.

The placement report gives the gap, the grid and their source in `spacing`. `board_rules` gives the rules of the board.
`board_rule_findings` gives each gap that is too small. `--audit-board` does the same check on a finished board.

These differences from KiCad 10.0.9 stay. Run the KiCad design rule check before you make the board.

In these cases, KiCad can report an error that HyperRoute does not report:

- `physical_clearance` also applies to pads, copper, tracks, holes, text and other drawings. HyperRoute compares only
  the courtyards and `Edge.Cuts`.
- A `physical_clearance` rule without a condition also applies to the drawing lines of one courtyard. KiCad then
  reports errors that no placement can correct. Use a condition such as `B.Layer == 'Edge.Cuts'`.
- If a rule has a property that KiCad does not know, such as `A.Value`, KiCad can report other rules as errors, also
  a rule with `severity warning`.

In these cases, HyperRoute can report an error that KiCad does not report:

- If a `physical_clearance` rule has no condition, KiCad uses the largest value of such rules as its search distance. It
  does not find a larger gap that a rule with a condition refuses.
- KiCad permits an overlap of 5 µm. With a rule for the pair, also with a rule of 0 mm, HyperRoute reports this overlap.
- HyperRoute does not read the severity in the KiCad project (`.kicad_pro`). If the project ignores the courtyard
  check, KiCad does not report the gap.
- If HyperRoute has no result for a condition or a value, it reports the rule. KiCad can have a result without an error.
- If a rule file has an error, KiCad uses none of its rules. HyperRoute uses the rules that it can read and reports
  the rules that it cannot read.

The placer can keep more space than the rule needs:

- The search uses a box around each courtyard. This has an effect on rotated parts.
- For a rule without a result, the search uses the largest possible gap.

The placer does not keep a gap for a courtyard on the side opposite to its footprint. The final check reports such a
gap, and the exit code is 3.

### Place parts near the pins that they serve

Use one or more of these options with `--place missing` or `--place all`.
Each option is off by default.

| Option | Part and target |
|---|---|
| `--place-crystals on` | The crystal needs two oscillator pins on one IC. Each load capacitor of 100 pF or less also uses the ground pads of that IC. |
| `--place-protection on` | The protection part uses the contacts on one connector for each signal. |
| `--place-series on` | A resistor between two signal nets uses the output pin of the driver. |
| `--place-parallel on` | A resistor from a signal to a rail uses the input pin of the receiver. |
| `--place-feedback on` | Both resistors of the divider from the supply to ground use the feedback pin (`FB`). |

The termination rules assume a resistance of 10 to 150 ohms.
The circuit must have one clear driver and one clear receiver.
If the pin types and functions do not show the direction, the placer omits the rule.
See `decoupling.skipped` in the JSON report from `--place-report`.

To specify a rule, add `pin_rules` to the floorplan file.
Use the target pad number for `pin`.
The two parts must share a net at this pin.
The example replaces the inferred rules for R1 and removes the rule for D1.

```json
{
  "schema_version": 1,
  "pin_rules": [
    {"ref": "R1", "target": "U1", "pin": "4", "limit_mm": 3.5},
    {"ref": "D1", "remove": true}
  ]
}
```

Explicit rules also work when the options are off. To specify both pins of a crystal, give one rule for each pin.
A datasheet layout has priority over these rules. The placer does not move a fixed part.
The `decoupling.critical_parts` array gives each pad pair, the distance between the pad centers, and the limit in millimeters.
Without `limit_mm`, the report identifies the 5 mm limit as an assumption.
The limit is a placement preference. If the placement fails a hard constraint, the placer tries again without the pin rules.
If this places at least as many parts, the placer uses that result and sets `decoupling.released` to `true`.
Check the routed connections and the KiCad DRC results before you accept the placement.

### Close open connections after placement

Use this option for a KiCad board with unique part references and
quarter-turn orientations. Install KiCad 10.0.9 and put `kicad-cli` on
the search path. Keep the project and rule files beside the input board.

```bash
hyperroute --pcb-in board.kicad_pcb --place all --place-closure \
  --pcb-out closed.kicad_pcb --place-report closed.json
```

Use `--place missing` to keep the parts already on the board fixed.
Closure uses one routing round per placement. It can try up to 64 changes.
Do not specify a time limit, layout templates, GPU placement or
`--place-only` with closure. The program checks the first route with KiCad.
If it cannot verify that route, it stops. It keeps the last accepted
board when a trial fails. The report notes give the accepted moves,
trial count and final number of open connections in KiCad.

To start with previous counts, add `--closure-prior counts.json`.
For example, use `{"Room":[12,3],"Shift":[5,1]}` for 12 Room trials
with three successes and five Shift trials with one success. The names
are case sensitive. Use Shift, Rotate, Swap, Flip, Room, Far, Window
or Replace. Use each name once. Write two integers from 0 to 4294967295.
The second value cannot exceed the first. An omitted move has no trials.
The program tries unused moves first.

To keep a capacitor near the most suitable supply and ground pins as
the ICs move, add `--decap-hold-mm 4 --decap-standoff-mm 1`. You can
also use these options with `--place-only`. The placer measures the
horizontal distance plus the vertical distance for each pin pair.
It uses the longer of the supply and ground spans. In this example,
a span above 4 mm adds a penalty. A span below 1 mm is not permitted.
The minimum defaults to zero. Use a minimum no larger than the target.
An explicit pin assignment stays in effect.

### Place decoupling capacitors at the supply pins

```bash
hyperroute --pcb-in board.kicad_pcb --place missing --place-only --place-decoupling on \
  --pcb-out placed.kicad_pcb --place-report placement.json
```

This option is off by default, because the router connected fewer nets on some of the [eight demo boards](../bench/sweeps/2026-12-23_item328-decoupling-placement/README.md).
The loss was largest on `video` with `--place all`. Route the board with the option off and on, and compare the results.
The placer and the proximity audit use the same supply and ground names, including names in a sheet such as `/PSU/VCORE`.
They check `U` and `IC` references followed by a digit with at least four copper pads by default.
A capacitor must have two distinct copper pad numbers. Several pads can share a number if they share the same net.
Non-plated holes and paste or mask openings without copper do not count for either test.
A capacitor on `VREF`, `AREF` or `VBIAS` can serve a pin even though the net stays analog in region inference.
The placer balances capacitors on these pins separately from those on supply rails.
Control signals such as `VREF_SEL` and `VBUS_DET` do not qualify.
The audit checks the pads on the board, including those of parts marked as not fitted.

With `on`, the placer gives each decoupling capacitor one supply pin
of one IC, and then holds the capacitor near that pin. The assignment has these rules:

- Each supply pin gets a capacitor before a pin gets a second one.
- The smallest values go to the pins first. The bulk capacitors follow as a separate group.
- An IC on the same schematic sheet comes before an IC on a different sheet.
- If the IC has power pins on the net, the placer uses only those pins. Otherwise it considers all numbered pins on that net.
- A fixed part does not move. A capacitor that is not fitted gets no pin, also if a rule names it.
- An IC that is not fitted gets a capacitor only if a rule of the user names this IC. Its pads stay on the board, and a different assembly variant can use them.

The limit is 3 mm for an IC with a pitch of 0.65 mm or less, or with 32 pads or more.
It is 5 mm for a different IC and 6 mm for a bulk capacitor.
The distance goes from the center of the supply pad of the capacitor to the center of the supply pin.
The placer also keeps space for the escape vias of a fine-pitch IC.
After refinement, the placer can move a capacitor inside its limit if the position is legal and lowers the combined cost of the two pad distances and the escape clearance.

The [gap rules of the board](#set-the-gap-between-the-parts) also apply to the capacitors. If a rule holds a capacitor outside its limit,
the placer obeys the rule, `met` is false, and `reason` names the gap rules as the cause.
With a small `--place-grid-um`, the search for a capacitor can use a larger step, so that it reaches past the side of the IC.

To select the pin or the limit, add a part rule to the floorplan:

```json
{
  "schema_version": 1,
  "part_rules": [
    {"ref": "C4", "attach_to_part": "U2", "attach_to_pin": "13", "max_distance_mm": 2.5}
  ]
}
```

`attach_to_pin` is a pin name or a net name. The letter case has no effect.
Always give `attach_to_pin` together with `max_distance_mm`. Without it, the placer selects a pin on the net that the two parts share,
but the [check of the floorplan rules](#check-each-floorplan-rule-on-a-placed-board) measures to the origin of the IC. The two reports can then disagree.
If the two parts share more than one net that is not a ground net, `attach_to_pin` is necessary.

A loop in the `--bypass-loops` file also gives the pin of its capacitor.

Look at `decoupling` in the report. `--place-only` writes it at the top level, and the
closed loop writes it for each round. `capacitors` gives the pin, `distance_mm`, `limit_mm` and `met` for each capacitor.
If `met` is false, `reason` tells you why. `skipped` gives each capacitor without a pin and the reason.
`pins_without_capacitor` gives each supply pin that has no capacitor.
If `released` is true, the placer did not use this rule. It does this if some parts have no legal position with the rule,
and a second try without the rule gives more parts a legal position.

### Place the parts as the datasheet of an IC suggests

Many datasheets show an example layout. HyperRoute can read it, find the same circuit on your board, and place and route
the parts of that circuit in the same way. This is off by default.

First, write the part numbers in `queries.json`, for example `[{"mpn":"TPS62162DSGR"}]`. Then make a file of layout templates from the datasheets.
The PDF reader needs the optional pypdf package.

```text
python tools/part_data_fetch.py --offline --datasheet-dir sheets --queries queries.json --layout-cache layouts.json
```

Put each PDF in the folder with the part number as its name, as in [Read local data sheets](#read-local-data-sheets).
Add `--cache parts.json` if you also want the ratings of each part. The layout cache can be used on its own.
A template that is in the file does not need the PDF again. To get a PDF from the internet, give a folder for it:

```text
python tools/part_data_fetch.py --service mcp --queries queries.json --fetch-datasheets sheets --layout-cache layouts.json
```

The tool reads the local cache into memory. It checks memory first. All services are off at startup.
Use `--service mcp` for PCB Parts. Use `--service zenode` for Zenode. To select both, give both options.
Use `--pcbparts-url` for the MCP address or `--zenode-url` for the Zenode base address.
Use `--model` if the Zenode endpoint accepts a model name. Use HTTPS. For a local server,
select `--local-service` and give an address with `127.0.0.1` or `[::1]`.

If a service needs a key, install the optional Python package `keyring`. Use `--store-key zenode` or
`--store-key mcp` with the same address options. Enter the key at the prompt. For MCP, add
`--mcp-key` to use the key. Zenode always needs a key. To remove the key, use `--remove-key`
with the same service name and address options. The system store uses the scheme, host and port.
Do not put a key in the address or in a project file. Check the storage terms with `--terms-summary`.

Check the address and the fields before you type `yes` in the terminal. Each request needs new
approval. This includes each retry and each PDF. The PDF request has no service key. The helper
refuses redirects. Press Ctrl+C to stop the tool.
You cannot use it with `--offline`. Examine the license of a datasheet before you give the PDF or the template file to other persons.

Then use the file with `--place` or `--floorplan`:

```bash
hyperroute --pcb-in board.kicad_pcb --place missing --layout-templates layouts.json --pcb-out placed.kicad_pcb --place-report report.json
```

**What a template contains.** Each template has the part number, the package, the pins, the supporting parts and the copper rules.
Each fact has a citation with the page, the section or the figure, and the text. If the datasheet does not give a dimension,
the value is `null`, and `unknown` names it. The tool does not measure a figure.

- Most datasheets give no dimensions. A template then says which pins each part must be near, and the figure gives only a direction.
- Look at the example in the datasheet. You can add `position_mm`, `angle_deg`, `max_distance_mm`, `width_mm` or `polygon_mm` that you know,
  and set `provider` to `user` or `reviewed` to `true`. The tool does not write over such a template.
- Positions are in mm, with y up, as you see the IC on the front of the board. `position_mm` of a part is the center of its pads.
  `angle_deg` is the direction from the pad of the first terminal to the pad of the second one. A template with a position must also have the position of two pins or more.

**How HyperRoute finds the circuit.** The part number or the value of the footprint must agree with the template. A shorter number such as `TPS62162DSG` also agrees.
Then the pad numbers must agree, and most pin names of the schematic. The supporting parts come from the nets that they join.
A reference such as `C7` tells only that the part is a capacitor.
A shared ground cannot identify an output rail. If the inductor is missing, a resistor from the feedback pin can identify the rail.
If the rail remains unknown or the resistors point to different rails, the output capacitor gets no target and the output net gets no copper.
If two parts join the same nets, the part on the same schematic sheet is first, then the nearest fixed part, then the lower number. `alternatives` gives the number of other parts.

**What the placer does.** It places the IC first and then its parts, before the other parts of the board. If the template has a position, it tries that pose first, and an IC that can move goes to
a pose with space for all the positions. If a pose is not legal, the part goes to the nearest legal pose. A fixed part does not move. The board edge, the keepouts and
the [gap rules](#set-the-gap-between-the-parts) apply. An IC on the back gives a mirrored layout. A part stays on its side of the board, so put it on the side of the IC first.

**What the router does.** The closed loop first routes the board as usual. Then it makes the paths, the thermal vias, the pours and the keepouts of the template, holds them, and routes the board again.
It rejects copper if the internal checks find a new violation or a lost connection. If the result still has
open connections, the loop also tries the original placement and routing options without templates. This can
add a full routing pass. It returns the control if that routes more of the same number of connections and has
no more placement or verifier violations. Run KiCad DRC on the result. `--place-only` makes no copper.

- When the layout has placement targets, the router also applies the local clearance on each pad, including pads without a net.
- If the datasheet gives no width, drill or pitch, HyperRoute uses the board rules. `chosen_by_hyperroute` names each such value.
- A thermal via needs a zone of its net on a different layer. HyperRoute adds no via that goes to nothing.
- A pour or a keepout needs an outline. Without one, the result is `not_given`.
- A Kelvin path joins the feedback point to the output capacitor. The router can still join other copper of the net to it.
- A distance between two nets is measured and not enforced. A keepout for parts is also only measured.

**The report.** `--place-only` writes `datasheet_layout` at the top level, and the closed loop writes it for each round.
If the placer stops before it places a part, for example because two parts have the same reference, `stopped` gives the reason and no layout is used.

| Key | Meaning |
|-----|---------|
| `ics[].state` | `matched`, `partial`, `ambiguous` (more than one template agrees) or `pin_mismatch`. `reason` gives the cause. |
| `ics[].template` | The part number, the document, its revision, its SHA-256, the figure and the unknown values. |
| `ics[].parts[]` | Each part of the example with `ref`, or with the reason that no part agrees. |
| `placement.basis` | `position` if the source gives a position, or `relative`. |
| `placement.deviation_mm`, `turn_error_deg` | The difference from the position and the angle of the source. |
| `placement.distances` | The distance between the centers of the pads for each net. |
| `placement.met` | `true` or `false`, or `null` if the source gives nothing to measure. |
| `placement.constraints` | What prevents the position: a fixed part, the board edge, a keepout or a gap rule. |
| `released` | `true` if the control gave more parts legal positions or routed more connections. |
| `release_reason` | For a rejected routing trial, the two routed counts. The reported layout distances describe that trial. The output board and the ordinary routing counts describe the control. |

`datasheet_copper` gives each copper rule with `outcome`: `kept`, `rejected`, `not_possible`, `not_given` or `measured`.

For `thermal_vias`, use an integer from 1 to 400 for `count`. In the report, `requested_vias` gives that count,
or the number of explicit positions if the count is absent. It is `null` if the source gives neither.
`vias` counts only the vias the router kept. A legal partial array can have outcome `kept` with a reason for the shortfall.
Each entry in `omitted_vias` gives the original `position_mm` and the reason for omitting it.
If the router rejects the trial, it restores the control and reports zero vias and all omitted positions.

An example layout is not a proof that your circuit is correct. Compare the result with the datasheet.

### Place reference designators after placement

By default (`--place-designators on`), `--place` moves the visible silkscreen reference designator of each moved part to a free position from a fixed list of candidates (plan item 337).
Use `--place-designators off` to keep the original designator offsets. A run without `--place` changes no text.

- Each placed designator avoids pads, solder mask openings, component bodies, courtyards, drilled holes, board edges, cutouts and other silkscreen text or graphics.
- On `F.SilkS`, designators use `0°` and `90°` (or `270°` if unmoved `F.SilkS` text already uses `270°` and not `90°`). On `B.SilkS`, designators use `0°` and `270°` (or `90°` if unmoved `B.SilkS` text already uses `90°` and not `270°`).
- HyperRoute keeps the text size, stroke thickness and justification of the board. It never moves a locked or hidden designator, and it never makes text smaller.
- If no candidate position is free, HyperRoute leaves the designator in place and lists it in `designators.unplaced` in the placement report. When two or more unplaced parts sit within 3 mm on one side, `designators.dense_groups` lists the group so that you can draw a labeled silkscreen box.

`--audit-board` also checks silkscreen text stroke width (`>= 0.15 mm`), graphic line width (`>= 0.12 mm`), at most two non-opposite reading directions per silkscreen side, and reports one line in `hygiene.board_id` (and in the HTML and console reports) when the board name or revision cannot be read on silkscreen.

### Shared and empty references during placement

- The placer identifies each part by its footprint UUID and keeps the reference designator as a label. If a board has a missing UUID or two footprints share a UUID, the placer builds a deterministic key from the reference and the file order. The placement report lists this fallback in `identity_notes`, and standard error prints each note.
- A part with a shared or empty reference and no connected pad (such as `G***`, `REF**`, `POLY` or a logo) stays fixed as a static obstacle, unless a floorplan rule selects that part by its UUID.
- A floorplan rule, a heat value or a current rule that names a shared reference applies to no part. The report lists the rule and the conflicting UUIDs in `ambiguous_rules`, and `--check-floorplan` marks the rule as `not_checked` with those UUIDs.
- To select one footprint when parts share a reference, put the footprint UUID in place of the reference in `--floorplan` (`blocks[].refs`, `connectors[].ref`, `part_rules[].ref`, `part_rules[].attach_to_part`, `channel_arrays` or `intent`).
- When placement stops (`ok=false`), the terminal summary line prints the stop reason directly in `reason=...`.

### Check each floorplan rule on a placed board

```bash
hyperroute --pcb-in placed.kicad_pcb --check-floorplan rules.json --report check.json
```

This command measures each rule of the file on the board. It moves no part and writes no board.
You can use a board from KiCad or from another tool. A locked part gets the same check as a movable part.
Without `--report`, the JSON goes to standard output. Standard error names each rule that is not met or
not checked. Use only `--pcb-in` and `--report` with this option.

Each rule has one state.

| State | Meaning |
|-------|---------|
| `met` | The measured value obeys the limit. |
| `not_met` | The measured value does not obey the limit. `parts` names the parts. |
| `not_checked` | There is no result. `reason` gives the cause, for example an unknown part, a reference that two parts share, or a glob that selects no part. |

The command returns the first exit code that applies.

| Exit code | Cause |
|-----------|-------|
| 3 | A hard rule is `not_met`. |
| 2 | A hard rule is `not_checked`. |
| 0 | All hard rules are `met`. A soft rule does not change the exit code. |

`--place`, `--floorplan` and `--reuse-layout` make the same check on the new board. The report has the
result in `floorplan_rules`. If a hard rule is `not_met`, the command writes the board and returns exit
code 3. If a hard rule is `not_checked`, it gives a message and keeps its exit code.
In the JSON, `floorplan_rules.ok` is `true` only if all hard rules are `met`. It is `false` if a hard rule is
`not_met` or `not_checked`. The `ok` field at the top of the `--place-only` report gives the result of the
run, so a `not_checked` rule does not change it.
The check does not include the blocks that HyperRoute infers. `legality` in the report of `--place-only`
tells you if the placement is legal. A legal placement can break a rule.

| Rule in the file | `check` | Measured value and limit | Hard |
|------------------|---------|--------------------------|------|
| `part_rules[].fixed_point_mm` | `fixed_point` | Distance from the part origin to the point, 0.05 mm maximum. | Yes |
| `part_rules[].board_edge` | `board_edge` | Distance from the courtyard to that side of the board bounds, `edge_margin_mm` maximum. | Yes |
| `part_rules[].max_distance_mm` | `max_distance` | Smallest distance from the part to its anchor. On the part, the check uses the origin and the centers of all pads. The anchor is the center of the nearest pad that `attach_to_pin` names. Without `attach_to_pin`, it is the origin of `attach_to_part`. | Yes |
| `connectors[].edge` | `connector_edge` | Distance from the connector to the outline on the named side. The limit is 2 mm, or the copper-to-edge distance plus 0.25 mm if that is larger. | Yes |
| `connectors[].angle_deg` | `connector_angle` | Difference from the angle. | Yes |
| `blocks[]` | `members` | Number of parts that the block selects, 1 minimum. | Yes |
| `blocks[].hard_fence_um` | `hard_fence` | Largest distance that the courtyard of a member is outside the fence. | Yes |
| `blocks[].hard_fence_exclusive` | `hard_fence_exclusive` | Largest depth of a different part in the fence. | Yes |
| `blocks[].target_box_um` | `target_box` | Largest distance from a member origin to the box. | No |
| `blocks[].preferred_side` | `preferred_side` | Number of members on the other side. | No |
| `keep_away[]` | `keep_away` | Smallest distance between the courtyards. | If `hard` is `true` |
| `adjacency[]` | `adjacency` | Distance between the mean positions of the two blocks, `max_distance_um` maximum. | No |
| `channel_arrays[]` | `channel_position`, `channel_angle`, `channel_side` | Largest error against the slots, measured from the first slot. | If `mode` is `hard` |
| `channel_arrays[].origin_um` | `channel_origin` | Distance from the first slot to the origin. | No |
| `intent` | See the next table. | See the next table. | Yes, except for `rows` |

A rule without a limit is `not_checked` and is not hard. Examples are an `adjacency` rule without
`max_distance_um` and the connector edge `none`. Weights are not rules, so they have no state.

Lengths in a floorplan file use a Y axis that points up. KiCad uses a Y axis that points down.
Thus the KiCad position (10 mm, 20 mm) is `"fixed_point_mm": [10, -20]`.

Use the optional `intent` object to state limits that the placer does not use as a force.

```json
{
  "schema_version": 1,
  "part_rules": [{"ref": "C1", "attach_to_pin": "U1.4", "max_distance_mm": 2.5}],
  "intent": {
    "hot_loops": [{"name": "buck", "max_area_mm2": 20, "contacts": [
      {"ref": "C1", "net": "VIN"}, {"ref": "U1", "net": "VIN"}, {"ref": "U1", "net": "GND"}, {"ref": "C1", "net": "GND"}]}],
    "chains": [{"name": "input", "refs": ["J1", "F1", "D1", "U1"], "max_detour_ratio": 1.3}],
    "crystal_min_edge_mm": {"Y1": 3},
    "radio_max_edge_mm": {"U2": 5},
    "blocks": [{"name": "analog", "refs": ["U3", "R1", "R2"], "foreign_refs": ["U1", "L1"]}]
  }
}
```

| `intent` field | `check` | Measured value and limit |
|----------------|---------|--------------------------|
| `hot_loops[]` | `hot_loop_area` | Area of the polygon through the pads, in the order of `contacts`. |
| `chains[].refs` | `chain_order` | Number of steps that go back toward the source, 0 maximum. |
| `chains[].max_detour_ratio` | `chain_detour` | Length of the path through the parts divided by the direct distance. |
| `crystal_min_edge_mm` | `crystal_edge` | Distance from the crystal to the board edge, a minimum. |
| `radio_max_edge_mm` | `radio_edge` | Distance from the radio part to the board edge, a maximum. |
| `blocks[]` | `foreign_block_intrusion` | Depth of a foreign part in the area between the block members, 0 maximum. |
| `rows[].slots[]` | `row_offset`, `row_pitch_error` | Signed distances in mm. Each absolute value must be at most `tolerance_mm`. These checks are advisory. |

### Check a row of parts

Add a row to `intent.rows` in the floorplan file. Give the row a unique name.
List the parts in slot order. Use a reference or a footprint UUID for each part.
Give each vacant slot a name.

```json
{
  "schema_version": 1,
  "intent": {
    "rows": [{
      "name": "bias",
      "origin_mm": [10, 10],
      "axis_deg": 90,
      "datum": "min_edge",
      "pitch_mm": 3,
      "tolerance_mm": 0.1,
      "slots": [{"ref": "R1"}, {"vacant": "spare"}, {"ref": "R3"}]
    }]
  }
}
```

Use the first command to measure the deviations. Use the second command to see the guides.

```bash
hyperroute --pcb-in board.kicad_pcb --check-floorplan rules.json --report rows.json
hyperroute --pcb-in board.kicad_pcb --floorplan rules.json --floorplan-svg rows.svg
```

The origin gives the target for slot zero in KiCad board coordinates. X increases to the right. Y increases down.
The axis angle increases clockwise from positive X. Each slot advances one positive pitch along the axis.

In this example, an open circle marks the vacancy at (10, 13) mm. The target for R3 is (10, 16) mm.

- `row_pitch_error` measures the distance along the axis from the slot target to the body center.
  A positive value puts the center beyond the target.
- `row_offset` measures the distance from the axis to the body datum.
  The positive direction is 90 degrees clockwise from the axis. In this example, positive is left.
  Use `center` for the midpoint between the two body edges in this direction.
  Use `min_edge` for the lowest projection or `max_edge` for the highest projection.

The check uses the extent of each body on `F.Fab` or `B.Fab` after the footprint rotation.
The check includes the extreme points of arcs and cubic Bézier curves along both row directions.
KiCad stores the back geometry with the mirror transform. The check applies no second reflection.

If the part is missing or ambiguous, or has no usable fabrication outline, both results are `not_checked`.
The check includes locked parts and ignores parts outside the list.
The guides change no positions, locks, functional rules or exit codes.

### Compare two board revisions

Use `hyperroute --board-facts board.kicad_pcb` to read a board without changing it.
The command prints the outline, copper layers, footprints with pad nets, nets and zones.
See [Compare KiCad boards with Git](../README.md#compare-kicad-boards-with-git) to set up Git and to check what the summary omits.
Use `tools/visual_report.py --before OLD.kicad_pcb --pcb NEW.kicad_pcb --out diff.html` to compare segments, arcs, vias, zone outlines, saved zone fills and pad nets in integer nanometres.
Before comparison, the tool joins touching or overlapping collinear straight tracks with equal net, layer, width and saved flags with zero tolerance, and reports track count changes separately.
The report also compares other board records by kind without UUIDs, and writes `other board data differs` when they do not agree.
By default, the report stays static with zero `<script>` tags.
Add `--interactive-diff` to include a self-contained, zero-network HTML5 Canvas dimmed-overlay revision diff panel (unchanged copper dimmed, removed objects in red, added objects in green, per-layer toggles, and a **Before / Overlay / After** switch) paired with a categorized change list (`Parts`, `Routing`, `Board`, `Other`).
Click a change row to zoom and highlight that object on the board, or click a highlighted object to select and scroll to its row.
Use the full board diff for a patch or to inspect external project files.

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

## Compare routes without optional parts

Export the DSN from the board that you want to check. For example, use
`hyperroute --input board.dsn --without-parts U3,R7 --without-dnp --pcb-in board.kicad_pcb --report compare.json`.
You can use either exclusion option alone. Only `--without-dnp` needs the board file.
The CLI reads the `dnp` attribute and the `DNP` property from each footprint.
A blank property or a value of `0`, `no` or `false` does not set the flag.
The DSN supplies the routing rules and keepouts. The companion board supplies only the DNP list.
Use the same reference spelling as in the DSN. For a long list, use
`--without-parts @parts.txt` with one reference per line.

The command writes only JSON. Omit `--report` to read it on stdout. You can also set
`--threads`, `--grid-um` and `--max-iterations`. These settings apply to both runs.
The command returns zero for a completed comparison, even if some connections stay open.
If no DSN pad has a specified reference, the command stops before the first route.
It returns 1. With `--report`, the JSON gives `ok: false`, code `input.invalid` and the reference in `object`.

- `before` uses all parts. `after` omits the selected terminals. The pads and existing
  copper stay on the board. No new copper can touch an excluded pad.
- `nets_skipped_single_pad` counts nets that had at least two pads on the board and now
  have zero or one. Off-board pads do not count.
- `delta` is `after` minus `before`. Check the total and routed connections as well as
  the opens. An open can disappear when you remove its terminal. The report also gives
  new vias, new track length in millimetres and elapsed seconds. Two runs cannot
  establish a speed change.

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

For direct PCB output, use the same board for the DSN export and `--pcb-in`. With
`--pcb-out` the router removes the original tracks and vias it reports as removed,
even if some connections remain open (exit 2). It keeps untouched copper and its UUIDs.
If a removal cannot be matched or would affect a locked item, the router refuses to
write the PCB.

A reroute can join all pads and still leave a pour isolated. For a complete replacement
on one layer at one width, the router tries to reconnect a lost track endpoint inside
a same-net pour. It keeps the new link only if the exact verifier accepts it. This
does not cover every pour or predict the filled shape. Refill the zones and run KiCad
DRC on a copy of the output, even when the router exits successfully.

KiCad's DSN export rounds coordinates to about six significant digits, so tracks more than
100 mm from the origin come back from any DSN round trip moved by up to 0.5 µm.

### Keep the protection type of a via

KiCad 10 stores tenting, covering and plugging for each face of a via, and capping and filling for the via.
Together they give the IPC-4761 type. A via that states nothing takes the values from the board setup.

- `--pcb-out` keeps the type of each via that stays on the same net, place and layers.
- A new via states nothing, so it takes the type of the board.
- If a via with its own type moves or goes away, the run reports `via_protection_dropped`.
- A session file cannot carry the type. With `--pcb-in` and no `--pcb-out`, the run reports `via_protection_not_carried`.

The report lists these findings in `via_protection_findings`.
The import commands in `tools/kicad_roundtrip.py` also keep the type.
The IPC plugin does not: a via that it replaces takes the type of the board.

With `--fab-profile`, the router puts no new via in a pad unless two conditions are true.
The profile offers type VII (filled and capped), and the board setup gives new vias that type.

| Profile | Types that it lists | Source | Confirmed |
|---|---|---|---|
| `jlcpcb_*` | None, I (tented), IV (plugged and covered) and VII (filled and capped) | JLCPCB help page, 10 November 2026. It gives no layer limit. | Yes |
| `2026-standard-*` | The same types as `jlcpcb_*` | The same page. These profiles do not name a supplier. | Yes |
| `oshpark_2l` | None and I (tented) | The undated 2-layer page confirms tenting only. | **No** |
| `oshpark_4l` | None and I (tented) | The undated 4-layer page confirms tenting only. | **No** |

If a list is not confirmed, the audit does not give a clean pass. It reports `via_protection_not_confirmed` for each via type on the board that the list contains.
The JSON report gives the status in `profile.via_protection`, and the HTML report shows "Not confirmed".
See [JLCPCB via covering](https://jlcpcb.com/help/article/pcb-via-covering) and the OSH Park pages below, read on 25 December 2026.
Both OSH Park services exclude filled and plated vias. Neither confirms the full list of IPC types.
JLCPCB gives additional conditions for holes over 0.5 mm, mask openings and ink plugging close to pads.
The list checks the process type only.

All the lists are references. Confirm the via process with the supplier before you order.

### Board copper against the fabrication profile

The board audit compares the copper of a `.kicad_pcb` file with the fabrication profile:

- `below_min_track_width`: the width of each track segment and each track arc.
- `copper_touching` identifies copper objects that touch or overlap.
- `copper_spacing_violation`: the positive gap between tracks, arcs, vias, pads and filled zones of different nets.
- `below_min_via_annular_ring`: half of the difference between the via diameter and the drill diameter.
- `copper_to_board_edge`: the distance from copper to each `Edge.Cuts` curve, with the limit for a routed edge.

The project rules do not change these limits. With `--fab-profile`, one finding for a confirmed limit gives the verdict `drc-failed` and exit code 3. These are the limits for the track width, copper spacing, routed edge, via ring, via drill, via pad, component-hole ring and the hole distances (`pth_to_copper_outer`, `pth_to_copper_inner`, `npth_to_copper`, `pth_to_hole`, `via_to_via` and `via_to_copper`).
The report lists findings for limits in `profile.unconfirmed_limits` with `"confirmed": false`.
These findings alone cannot give `drc-failed`. Some [unconfirmed physical limits](#know-the-limits-of-the-fabrication-profiles) can prevent a complete board audit.
Without `--fab-profile`, the profile for the copper layer count is only a reference. The report lists the findings, but the verdict and exit code do not change.

The edge check does not compare castellated pads (`pad_prop_castellated`), and it lists them in `limits_not_checked`. It compares pads of the type `connect`. This type means a pad without paste. It does not show an edge connector: the KiCad library also uses it for the copper round mounting holes, and `StickHub` uses it for the solder jumper `JP1`. KiCad 10.0.9 does not compare `connect` pads with the board edge.

The distance from a hole uses the real shape of a slot and of a rounded, oval, rotated or custom pad.

| Profile | Via ring | Copper to a routed edge | Copper to a V-cut edge | Source |
|---|---|---|---|---|
| `jlcpcb_*` and `2026-standard-*` | 0.05 mm | 0.2 mm | 0.4 mm | [JLCPCB capability page](https://jlcpcb.com/capabilities/pcb-capabilities) without a date, read on 23 December 2026. The via diameter must be 0.1 mm more than the hole. |
| `oshpark_2l` | 0.127 mm | 0.381 mm | No value | [OSH Park 2-layer page](https://docs.oshpark.com/services/two-layer/) without a date, read on 23 December 2026 |
| `oshpark_4l` | 0.1016 mm | 0.381 mm | No value | [OSH Park 4-layer page](https://docs.oshpark.com/services/four-layer/) without a date, read on 23 December 2026 |

The JSON report lists each limit that the audit did not check in `limits_not_checked`, with the reason.
If `partial` is true, the audit checked the other objects. If it is false, the verdict also names the limit in `checks_not_run`.
A board file does not identify V-cut edges, so the audit always lists the V-cut limit.
If an `Edge.Cuts` contour has a free end or a branch, the report lists `min_copper_to_routed_edge`, because part of the board edge can be missing. The audit still compares the copper with the lines that exist.
`partial` is true only if the bounding box of each such contour is in the bounding box of one closed contour. In each other case, the contour can be the outline of the board, so `partial` is false and the verdict names the limit.
The audit reads lines, arcs, circles, rectangles with a corner radius, and polygons with arcs. As in KiCad, the largest corner radius is half of the short side.
The distance that KiCad 10.0.9 prints for the round corner of a rectangle can be too large. In tests with a radius of 5 mm, it was less than 0.2 mm too large. The decision of KiCad was correct in each test, and HyperRoute measures to the arc.
The audit does not compare copper with a Bezier curve (`gr_curve`, `fp_curve`) or a shape that it cannot read. The report lists these shapes, and the same box rule gives `partial`. The box of a curve contains its control points. If the box is not known, `partial` is false.
KiCad does not use text, dimensions, tables, barcodes and images on `Edge.Cuts` as a board edge, so the audit ignores them.
As in KiCad 10.0.9, two line ends join if the gap between them is 0.01 mm or less.

Two pads of one footprint can have the same number. The spacing check uses these rules:

- Pads without a number are always different pads.
- Pads with the same number and two different nets are different copper. A gap below the limit is a finding, unless a net tie connects the pads.
- If one or two of the pads have no net, or if the two short net names start with `unconnected-(`, there is no finding. The report lists such a pair in `limits_not_checked` if its gap is below the limit.

KiCad 10.0.9 is different in two cases. For a pad with a net and a pad without a net, its result is random, in contact and with a gap below the limit.
For two different nets, it reports a short also when the gap is above the limit. The board audit does not report this fault.

The Gerber audit does not check the via ring and the edge distances.
For a board with 1 copper layer, the sources give no ring limit. The board audit then makes no ring finding, and it lists `min_via_annular_ring` and `min_pth_annular_ring`.
With vias it skips and lists `min_via_drill` and `min_via_pad`. JLCPCB specifies unplated holes only on one layer.
The Gerber audit uses the component ring limit of the applicable profile.

### Know the limits of the fabrication profiles

Without `--fab-profile`, the audit of a board selects the profile from the number of copper layers.
Boards with 2, 4 and 6 layers use the `jlcpcb_*` profile for that count. A board with 1 layer or no layer list counts as 2 layers.
All other counts use `2026-standard-multilayer`.
The audit uses `jlcpcb_8l_hdi` only if you give its name, because its track and spacing limits are less strict.
Without a profile, a Gerber check keeps `2026-standard-multilayer` as its reference, even on two layers.
With `--fab-profile`, a conflicting Gerber layer count gives `dru.fab_profile_layer_mismatch` (exit 1).
The direct audit retains the requested name and reports a profile gap. It skips the limits and erosion and sets
`hard_limits_passed` to false. An absent copper thickness still uses the profile assumption.

Except for the explicit 2 oz and HDI rows below, the `jlcpcb_*` and `2026-standard-*` limits are from the [JLCPCB capability page](https://jlcpcb.com/capabilities/pcb-capabilities), read on 23 December 2026.
The page shows no date. The limits apply to a rigid FR-4 board with 1 oz copper. All values are minimums in mm.

| Limit | 1 or 2 layers | 3 or more layers | Condition on the page |
|---|---:|---:|---|
| Track width and copper spacing | 0.10 | 0.09 | 1 oz copper. The page permits 3 mil (0.076 mm) in a BGA fan-out only. |
| Via drill and via pad | 0.15 and 0.25 | 0.15 and 0.25 | A drill of 0.10 mm needs a board of 1 mm or less with an ENIG or OSP finish. The profiles do not use it. |
| Component hole ring | 0.18 (2 layers only) | 0.15 | 1 oz copper. The page recommends 0.25 mm and 0.20 mm. |
| Component hole to copper, outer and inner layer | 0.28 and 0.30 | 0.28 and 0.30 | The page recommends 0.35 mm to a track. |
| Unplated hole to copper | 0.20 | 0.20 | None |
| Component hole to hole | 0.45 | 0.45 | None |
| Via hole to via hole, and via hole to copper | 0.20 | 0.20 | None |

**Features outside a fabrication class**

Run this read-only check on a native board with its copper in place.

```sh
hyperroute --pcb-in board.kicad_pcb --fab-price-class precision_standard > class.json
```

Use these two options alone. The check writes JSON to standard output. Exit 0 means the report
was written. A crossing is advisory and does not change a DRC verdict or a routing rule.
The check gives no prices. It cannot tell whether the next class can make the board.

- `precision_standard` uses the [Standard column](https://precisionpcbs.com/pcb-capabilities).
  It checks round drills, trace width and spacing, blind vias, layer count and copper weight.
  It uses the nominal drill as the finished hole and 35 µm per oz/ft² for the finished copper.
- `eurocircuits_pool` uses the [pooling limits](https://www.eurocircuits.com/services/standard-pool).
  It checks round plated and unplated holes separately, trace width and spacing, maximum layer count
  and maximum base foil thickness on one or two layers and on inner layers. It does not check
  membership in the full list of offered builds.

The report gives the profile version and each limit's page, date read and conditions.
Equality meets the limit. Each entry in `crossings` gives the measurement, units and identifiers
of all affected features. For example, a single 0.15 mm drill among 0.30 mm drills crosses
the 0.20 mm Standard limit. Only that via needs a larger hole to clear the drill limit.

`count` and `features_to_change_count` count features for one limit. A width applies to one
segment or arc. A gap applies to a pair of traces on one layer, even on the same net.
One edit can clear several pairs. A board-wide setting counts once. Do not add the counts
to estimate the number of edits. See `unchecked` for missing stackup data, slots and other
measurements the check could not make. The spacing check probes for copper in the closest gap.
It does not reconstruct the full etched outline.

**Price estimates.** The audit reports `small_via_surcharge` separately from physical limits.
The table gives the estimates in HyperRoute. Each row has two independent conditions.
Either condition can cause the report. The second condition needs a known pad diameter.

| Profile | Drill with any pad | Drill with a pad below 0.45 mm |
|---|---|---|
| JLCPCB and both `2026-standard-*` profiles | Below 0.20 mm | 0.25 mm or less |
| `oshpark_2l` | Below 0.30 mm | 0.30 mm or less |
| `oshpark_4l` | Below 0.20 mm | 0.25 mm or less |

We checked these pages on 26 December 2026.
The [JLCPCB capability table](https://jlcpcb.com/capabilities/pcb-capabilities) lists 0.10 and 0.15 mm drills with any pad.
It also lists 0.20 and 0.25 mm drills with pads below 0.45 mm.
The profile extends these sizes to ranges. For example, it includes 0.18 mm with any pad.

Section 4 of [Extra charges](https://jlcpcb.com/help/article/in-what-cases-will-there-be-charged-extra) (update of 10 November 2026) calls holes of 0.30 mm or more standard.
It gives no price table for drill and pad combinations.

[OSH Park](https://docs.oshpark.com/services/) lists prototype prices per square inch for three boards.
The page gives no threshold for a via surcharge.
The four-layer minimum drill of 0.254 mm exceeds both inherited drill thresholds.
The two-layer minimum drill of 0.254 mm causes a price estimate even with a permitted pad.
Neither result confirms the price.

**Unconfirmed physical limits**

With `--audit-board` and an explicit `--fab-profile`, the checks in this table need a confirmed limit.
The audit gives `incomplete` (exit 2) if the check applies, even when the geometry meets the reference value.
A confirmed failure still gives `drc-failed` (exit 3).

| Profile | Limit | When the check applies |
|---|---|---|
| `jlcpcb_8l_hdi` | `min_track_width` | The board has a track segment or arc. |
| `jlcpcb_8l_hdi` | `min_copper_spacing` | Two copper objects on one layer need a clearance check. The usual pad and net tie exceptions apply. |
| `oshpark_4l` | `via_to_copper` | A via spans an inner layer with copper of a different net. |

The audit uses the layer and net of board graphics (`gr_*`) and footprint graphics (`fp_*`) to decide if a clearance check applies.
Two graphics on one copper layer can require an HDI gap check.
The audit treats a graphic with an unknown net as copper of a different net.
It does not measure the gap to a graphic or use its stroke width as a track width.

The summary and verdict give `fab_unverified_limit=NAME` for each applicable limit.
`limits_not_checked` gives the reason. The reference measurements remain in the report.
Price estimates and other unconfirmed limits do not cause this result.
The change does not apply to user files, Gerber checks or reports after routing.

Check `unchecked_limits` before you accept the result.

- `jlcpcb_8l_hdi` keeps 75 µm for track width and gap from commit `5b77f97ae` of 20 December 2026.
  The [HDI FAQ](https://jlcpcb.com/help/article/hdi-pcb-capabilities-faq) gives 3 mil (76.2 µm) on inner and outer layers.
  The [HDI service page](https://jlcpcb.com/pcb-fabrication/hdi-pcb) lists 2.7 mil (68.58 µm) as an extreme process at extra cost.
  The FAQ shows an update on 9 December 2026. We read both pages on 26 December 2026.
  A track or gap of 75 µm meets the reference value but misses the standard minimum.
- For a 1-layer board, the JLCPCB capability table gives the track limit but no ring limit.
  It also gives a minimum drill of 0.3 mm, which the profiles do not have.
- `oshpark_2l` and `oshpark_4l` have OSH Park values only for track, spacing, via drill, via pad, via ring and the distance to a routed edge. The other limits are not OSH Park values.

#### Version and conditions of the process

Version `2026-12-26.1` is the HyperRoute profile revision. It is separate from the date of the numeric table
(`effective_date`) and the date each page was read. The board and Gerber JSON give `profile.sources` by
limit name, with the page, read date, conditions and confirmation status. The HTML report lists the same sources.
The profile name and version also appear in the board summary and the routing plan report.

For a read-only audit, use `--pcb-in board.kicad_pcb --copper-weight auto`.
The audit reads the copper thickness on each layer and the mask color on each face.
For a missing thickness, replace `auto` with the weight in ounces. A value in the stackup takes priority.
A missing or unsupported weight gives `unknown`. The audit does not interpolate between rows.
The report lists the limits and warnings under `fab_weight_mask`. A warning does not change the verdict.

For example, a 1 oz two-layer board needs a component ring of at least 0.18 mm.
A ring of 0.17 mm fails. A ring of 0.20 mm gives a warning. A ring of 0.25 mm meets the recommendation.
At 2 oz the minimum is 0.254 mm. The minimum track width and spacing are both 0.16 mm.

For a direct route with `--pcb-in`, use `--fab-recommended` to try the preferred outer component hole
clearance and via ring first. Only the open connections get a second attempt at the minimum.
The router keeps the first copper fixed and checks the combined result. It does not resize the component pads.

Use `--fab-profile jlcpcb_2l_2oz` for two layers with 2 oz copper. The [capability page](https://jlcpcb.com/capabilities/pcb-capabilities),
read on 25 December 2026, gives 0.16 mm for both track and spacing and 0.254 mm for the component hole ring.
We use the layer-specific metric figures. The page also says 6.5 mil (0.1651 mm) and gives 0.15 mm on **multilayer** 2 oz boards.
The other values follow the same rows as the standard two-layer profile. The audit does not switch profiles automatically.

The board audit compares stated thicknesses with nominal values of 35 µm per oz. It accepts 17.5 or 35 µm on inner
layers of the standard multilayer service. OSH Park also lists 35.6 µm on two layers and 43.2 µm plated outer
copper with 17.5 µm inner copper on four layers. Missing thicknesses use the profile assumption
(`copper_assumed`), including Gerber checks. A nominal match does not qualify an ordered stackup or finish.
No mask color, margin or supplier stackup is selected from the board.

A conflicting thickness skips track width, spacing and component ring. See `limits_not_checked` for the layer and thickness.
An explicit profile gives `fab_profile_condition_mismatch` and `incomplete` (exit 2) if a required condition fails.
Applicable failures such as a routed-edge violation still give `drc-failed` (exit 3). A reference profile alone does not change the verdict.
A wrong layer count still gives the command-line error `dru.fab_profile_layer_mismatch`.

**OSH Park checks on 26 December 2026.** Commit `74abc2bc8` of 20 December 2026 gave the reference profiles their hole limits and price estimates.
Commit `5a8a95d07` of 23 December 2026 kept those values in the OSH Park profiles.
`oshpark_2l` uses the old `2026-standard-2layer` values. `oshpark_4l` uses the old `2026-standard-multilayer` values.
The two-layer reference profile now has different values.

- The [KiCad settings](https://docs.oshpark.com/design-tools/kicad/kicad-design-rules/) specify minimum via diameters of 20 mil on two layers and 18 mil on four layers.
  The general 5 mil copper-to-hole clearance does not distinguish component holes, unplated holes and vias.
- The [two-layer](https://docs.oshpark.com/services/two-layer/) and [four-layer](https://docs.oshpark.com/services/four-layer/) pages recommend 5 mil (0.127 mm) between holes.
  This recommendation does not confirm the 0.45 mm component hole gap or the 0.20 mm via gap.
- The four-layer service requires 0.254 mm from plated drills to inner copper.
  The profile uses 0.30 mm for inner component holes and 0.20 mm for vias on all layers.
  A 0.24 mm gap from a via drill to inner copper meets the reference value but misses the service minimum.
  A two-layer board has no inner copper.
- The [drill rules](https://docs.oshpark.com/submitting-orders/drill-specs/) give rings of 5 mil on two layers and 4 mil on four layers.
  Neither value confirms the inherited 0.15 mm component ring.

JLCPCB lists a minimum SMD pad of 0.25 × 0.25 mm under “SMD pad to pad clearance (different nets)”
on the [capability page](https://jlcpcb.com/capabilities/pcb-capabilities), read on 25 December 2026.
That entry does not define a general width check for the rotated surface pad of item 142.

The [Würth Elektronik BASIC rules](https://www.we-online.com/files/pdf1/basic-design-rules-0423-cbt-en.pdf)
(version 2.0, April 2023, outer conductor spacing) use **starting foil**. Standard spacing is 120, 180, 275
and 390 µm for ½, 1, 2 and 3 oz. The 2 oz row gives 105 µm nominal final thickness and 225 µm advanced spacing.
These are different processes. The audit does not substitute them for JLCPCB limits.

**Plated slot limits in drill files.** The Gerber drill audit (`audit_gerber_fab_profile` and
`tools/fab_output_check.py`) checks straight plated slots against the optional minimum width
(`min_plated_slot_width`) and minimum length-to-width ratio (`min_plated_slot_length_ratio`) of the profile.
For a round-ended straight slot, width is the tool diameter and overall length is the centre-to-centre travel
plus that diameter. The audit compares these values before rounding.
For JLCPCB two-layer profiles (`2026-standard-2layer`, `jlcpcb_2l_standard`, `jlcpcb_2l_2oz`), both limits
are confirmed at 0.50 mm minimum width and ratio 2.0 from the
[ordering guide, section 4](https://jlcpcb.com/help/article/instructions-for-ordering) (which agrees with the
two-layer capability table). Equality passes. The supplier's
[design guidance of 21 July 2026](https://jlcpcb.com/blog/reliable-pcb-slot-holes-design) prefers a ratio of 2.5
and stays separate from the ordering minimum.
For JLCPCB multilayer profiles, the capability table lists 0.35 mm while the adjacent text and ordering guide
state 0.50 mm, so `min_plated_slot_width` is reported as conflicting and unassessed until confirmed, while
`min_plated_slot_length_ratio` stays confirmed at 2.0.
OSH Park profiles give no plated slot width or ratio limit and report both as missing.
The audit excludes round holes and known unplated slots, and reports unknown plating and unsupported compound
paths (multi-move or arc cuts between `M15` and `M16`/`M17`) as unassessed.
Only a confirmed, applicable breach changes the profile verdict when `--fab-profile` is selected. Without
`--fab-profile`, the verdict stays unchanged.

#### User-supplied fabrication limit files and `unchecked_limits`

Use `--fab-limits-file FILE.json` (in `hyperroute` and in `tools/fab_output_check.py`) to audit a
`.kicad_pcb` board or a Gerber package against your own fabrication limits. Do not combine
`--fab-limits-file` with `--fab-profile`.

The JSON file uses strict parsing (duplicate keys, unknown keys, missing units, and non-finite or
non-positive values fail with exit code 64). Set `"units"` to `"mm"` or `"um"` and place any subset of
the standard limit keys inside `"limits"`. Optional top-level keys are `"schema_version"` (`1`),
`"name"`, `"description"`, `"effective_date"`, `"copper_layers"`, `"outer_copper_oz"`, and
`"via_protection"` (an array of IPC-4761 type names: `"none"`, `"I"` to `"VII"`).

To check the minimum surface-pad width, put `"min_surface_pad_width"` in `"limits"`
and give the profile an `"effective_date"` in `YYYY-MM-DD` format. Use the date and
width from the same process specification. Omit the limit to disable the check.
The board audit uses the smaller local dimension of a supported surface pad.
The Gerber audit measures dark `SMDPad` flashes on the outer copper layers.
Rotation does not change the width. A pad below the limit gives
`below_min_surface_pad_width`. If the plots identify no such flashes, the audit
lists the limit in `unchecked_limits`.

```json
{
  "schema_version": 1,
  "name": "in-house-4l",
  "units": "mm",
  "copper_layers": 4,
  "limits": {
    "min_track_width": 0.12,
    "min_copper_spacing": 0.125,
    "min_via_drill": 0.20,
    "min_via_pad": 0.40
  }
}
```

Every fabrication audit report labels `profile.source` as `"user-supplied"` for `--fab-limits-file`
and `"built-in"` for built-in profiles, so user limits never display as a published vendor profile.
Every fabrication audit JSON and HTML report (both built-in and user-supplied) includes an explicit
sorted `unchecked_limits` list naming every standard geometric limit that the active profile omits,
leaves unconfirmed, or did not check (for example, `min_copper_to_vcut_edge`, unconfirmed
`via_protection`, or omitted plated slot limits). An omitted check sets `summary.all_limits_checked`
to `false` and never reads as a pass.

### Check manual copper and remove copper in a box

Use `--preroute hand.json` with a DSN input and an SES output. Give all dimensions in
micrometres. Use the DSN axes and the exact names of nets, layers and via padstacks in
the DSN. Use coordinates and widths that the session resolution can represent.
For example, this file connects two layers at a via.

```json
{
  "schema_version": 1,
  "paths": [
    {"net":"A", "layer":"F.Cu", "width_um":250, "points":[[2000,5000],[7000,5000]], "locked":true},
    {"net":"A", "layer":"B.Cu", "width_um":250, "points":[[7000,5000],[12000,5000]], "locked":true}
  ],
  "vias": [
    {"net":"A", "padstack":"Via[0-1]_600:300_um", "at":[7000,5000], "locked":true}
  ]
}
```

Supply both arrays. One array can be empty. Each path needs at least two different
consecutive points. Use a positive width that meets the rule floor and a via with a
known drill. Set `locked` to `true` on every item. HyperRoute checks the segments in
order, then the vias. If a check fails, it rejects the file before routing. For example,
`$.paths[1].points[2]` identifies the end of the second segment of the second path.
The lock applies to this run. The session contains the copper geometry.
With `--report`, an unreadable file gives `input.read`. Invalid copper or an unknown
box net gives `input.invalid`. The report contains `"ok": false` and identifies the
file or net. A command line error gives exit code 64.

To remove selected copper and route only net A, use
`hyperroute --input board.dsn --output board.ses --reroute-box A@1000,2000,9000,8000`.
Use finite limits with `X0 < X1` and `Y0 < Y1`. A segment must have both
ends strictly inside the box. A via must have its centre strictly inside. HyperRoute
keeps boundary points, crossing segments, locked copper and all other nets. The box
limits removal. A new route can go outside it. The report lists the removed pieces
under `removed_copper`. You can also supply `--preroute`. The checks include the
original board copper before removal.

Use direct incremental routing for both options. Do not use a routing plan, a session
as input, a native board as output, board repair, normalization, whole-net removal or
dangling copper removal. For a box, omit other net selection and plane options.
Version 1 of the plugin plan cannot store either option.
You cannot edit a protected net. Import the session in KiCad and run DRC.

## Project routing costs

Use `--router-profile FILE` to read a project JSON object.
Alternatively, put that object in the top-level `router_profile` field of a version 1 routing plan.
Use only one source. The router rejects unknown fields and duplicate JSON keys.

| Optional field | Range | Effect |
| --- | --- | --- |
| `via_weight` | 0.01 to 100 | Multiply the automatic via cost or the value of `--via-cost`. The default is 1. |
| `off_axis_penalty` | 0 to 100 | Add this fraction of the step cost for perpendicular travel. Add half for a 45 degree deviation. Zero disables this penalty. |
| `avoidance` | 1 to 100 per layer | Multiply planar costs on each named layer. The default is 1. |
| `directions` | One string per layer | Set the preferred axis to `H`, `V`, `45`, `135` or `ANY`. |

Use exact copper names from `F.Cu`, `In1.Cu` through `In30.Cu` and `B.Cu`.
The input stack must contain each named layer exactly once.
Use canonical names in the DSN. The router does not guess layer aliases.
In DSN coordinates, 45 degrees rises to the right. 135 degrees rises to the left.
Both directions along the axis have the same cost. `ANY` removes the axis preference.

Use `--layer-dir F.Cu=45` to override a saved direction.
The last assignment for each layer takes priority.
Without a profile penalty, explicit axes use the positive `--layer-direction-cost` or 1.
Other layers keep the usual alternating axes and the usual cost.
These costs permit departures from the preferred axis. They cannot relax clearance rules.

Use `--save-plan FILE` to store the effective profile with the project.
The GUI preset stores the profile path and the direction overrides.
The version 1 plugin plan cannot store these settings.

## Check teardrops before you apply them

Open **Local Board** and select **Teardrop Properties**. Select **Add**, **Update** or
**Remove**. Select **Zone** for a filled polygon, **Arc** for two circular arcs or
**Track** for two straight flanks. The canvas shows the old and new outlines.
**Cancel** discards the preview. **Apply** makes one edit. Use **Undo** to restore
the previous board, including its original spacing and line endings.

To limit the edit to the outer layers of one net, enter
`net_allowlist=VIN,layer_scope=outer_only` in **Settings**. The IPC plugin accepts
the same text in **Matching/Audit**. In a saved plan, set `teardrops` to `true`
and put the text or a JSON object in `teardrop_options` in the cleanup stage.

The project supplies the default geometry. Job settings take precedence over these
defaults. A pad or via can have its own settings. The filter for protected signals
stays active unless you set `allow_on_high_speed=yes`. Identify any additional
controlled-impedance classes with `impedance_classes` before you start.

The fit check can reduce one side first. Set `allow_asymmetric_fit=no` for equal
sides. Force mode tries more sizes. It keeps the original copper if no size passes
the clearance check. Zone creation sets `legacy_teardrops` so that KiCad keeps the
checked shape on refill. Remove leaves this board setting in place. Refill the
zones and run KiCad DRC on the output board before fabrication.

## Native stages in a saved plan

Use `hyperroute --save-plan plan.json` to write the default sequence. Pair routing and
length matching are off. Enable only the stages that you need. To save a canonical copy
without routing, use `hyperroute --plan plan.json --save-plan copy.json`.
Specify `--plan` only once. Run pair inspection, standalone length matching and
placement in separate commands.

### Protect power layers

Set the layer type to `power` in KiCad. Check the layer names after export.
The router protects inner power layers automatically. On some two-layer
boards, an outer power layer also carries signal tracks. The router keeps
that layer available and gives its name in the report under `notes`.

To protect outer power layers, select **Protect Outer Power Layers** in
the GUI, use `--protect-outer-power-layers`, or set
`"protect_outer_power_layers": true` at the top level of the routing plan.
A value of `false` in the plan does not cancel the command-line flag.

An input pour permits its own net on that layer. A teardrop or a net name
such as `GND_SENSE` gives no permission. A via can cross a protected plane
if it meets the clearance rules.

To permit one more net, use a pipeline plan such as this one.

```json
{
  "schema_version": 1,
  "power_layer_allowlist": ["DATA:In2.Cu"],
  "stages": [{"stage": "route"}, {"stage": "verify"}]
}
```

Use the exact net name and layer name. Use the session name if the layer has
a custom name. The last colon separates the names. A pattern or a class rule
cannot give permission. Use `--plan` to run the plan. The IPC plugin plan
format cannot store this list or the outer layer protection setting.

The router reports each skipped power layer and the number of nets without
permission in `notes`. Check the open nets before you apply a session.
A protected layer can remove the last available path.

### Set up the board and the session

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
- A pair net can have more than two pads, for example at a protection part or a connector with two
  rows. For such a pair, put the pads in order into `path` in its `pair_rules` entry:

  ```json
  {"name": "USB_D", "width_um": 200, "gap_um": 150,
   "path": [["U1-1", "U1-2"], ["D1-1", "D1-2"], ["J1-A6", "J1-A7"]]}
  ```

  Each entry has the pad of the P net and the pad of the N net, as `REF-PIN`. The first entry is the
  source and the last entry is the load. The pair goes through each entry in order. Then the usual
  router connects all other pads of the two nets, without the pair gap. The pair fails if one pad stays
  open. The plan refuses a pad that is not on the net.
- A board property can also give the two ends of a pair. Use it if you do not have a `path`. The
  name of the property is `hyperroute.diff_pair.NAME`, and the value is one text:

  ```text
  (hr_diff_pair (version 1) (name "USB_D") (net_p "USB_D_P") (net_n "USB_D_N")
    (source_p (ref "U1") (pad "1")) (source_n (ref "U1") (pad "2"))
    (load_p (ref "J1") (pad "A6")) (load_n (ref "J1") (pad "A7")))
  ```

  Optional entries are `preferred_width_um`, `preferred_gap_um`, `allowed_layers`, `reference_nets`,
  `skew_limit_um`, `skew_limit_ps`, `trunk_width_um`, `trunk_gap_um`, `breakout_width_um`,
  `max_breakout_um`, `max_leg_length_um`, `narrow_leg_layers` and `max_narrow_share`. The property
  cannot give pads between the two ends.
- To enforce a wider trunk width with bounded narrow breakouts near pads or vias, add trunk and
  breakout limits in `pair_rules` (or stage defaults in `diff_pairs` `params`):

  ```json
  {"name": "USB_D", "trunk_width_um": 250, "trunk_gap_um": 150,
   "breakout_width_um": 120, "max_breakout_mm": 2.0,
   "narrow_leg_layers": ["F.Cu"], "max_narrow_share": 0.15,
   "uncoupled_length_limit_mm": 2.5}
  ```

  `trunk_width_um` and `trunk_gap_um` set the coupled trunk width and gap. `breakout_width_um` sets
  the narrow leg width near pads or vias (when omitted, the minimum width floor applies).
  `max_breakout_mm` limits the path distance from a pad or a via to any point of a narrow leg.
  `max_leg_length_mm` limits the length of one contiguous narrow leg run. `narrow_leg_layers` lists
  the copper layers that permit narrow legs (`[]` forbids narrow legs on every layer).
  `max_narrow_share` (0 to 1) limits the narrow length as a fraction of each leg's routed copper
  length. `uncoupled_length_limit_mm` limits each uncoupled run.
- The KiCad rule `diff_pair_uncoupled` limits the total uncoupled length. The inspector subtracts
  the coupled length on the negative leg from the length of the longer leg. Two separate ends of
  1 mm each give a total of 2 mm. A run limit of 1 mm permits both ends. A total limit of 1.5 mm
  rejects the pair.

  The inspector gives the length and location of each run.
  It gives one result per applicable rule in `checks.diff_pair_uncoupled`. Each result
  gives the rule name, both leg lengths, the credit on the negative leg, the total and the limit.
  Only tracks on the same layer can get credit. The check excludes tune patterns and applies the
  gap limits. For arcs, the radius difference cannot exceed half the larger radius.

  An unknown rule scope gives `unassessed`. The pair stage restores both legs if a required check fails
  or if a required total is unassessed. The field `reason` gives the cause.
- If the router finds no path for a pair, the reason gives the obstacle nearest to the load, its place
  in the frame of the board file, and the grid of the search. It also says if the search used its full budget.
- A large board gets a coarse grid. If the search on this grid finds no path, the router searches in a window around the pads of
  the pair, with a margin of 5 mm, then 15 mm, then 45 mm. A smaller window has a finer grid. Each search has the same fixed budget.
  The reason of a failure gives the size and the grid of the last window.
- The `diff_pairs` stage keeps each pair that passes its own check. The order of `pair_rules` has
  no effect: if two pairs conflict, the pair with the first name stays. If a pair fails, the
  stage has `ok` false and `partial` true, `error` gives each reason, and the plan is incomplete.
  If the check removes a pair, the stage retries the other refused pairs once. It tries search
  failures first, then pairs removed by the check, in name order within each group.
  Each retry keeps all accepted pairs. A later route stage can connect the nets of a failed pair as usual nets.
- A pair can cross the fill of a zone, because KiCad fills the zone again. The output board keeps
  the old fill unless you request a refill. Fill all zones before you check DRC. The fill of a teardrop, the fill of a
  zone without an outline and a keepout stay obstacles.
- A shape of the pair tuner and of `length_match` can also enter the fill of a zone. The report names
  each zone that needs a new fill. The fill of a locked zone stays an obstacle. If a shape cuts a fill
  into two parts, the router refuses the shape. A small part between the turns of the shape, without a
  pad or a via, does not count. The router does not calculate the new fill, so check DRC after the refill.
- Put `length_match` after routing and before cleanup. Each entry in `groups` needs
  `name` and `net_patterns` (or `driver`). Use `target_mm` and `tolerance_mm` for length.
  For delay, set `time_matching` to true and use `target_ps` and `tolerance_ps`.
  Omit the target to match the longest or slowest member. Omit groups to use the
  project profiles and automatic DDR groups. An empty group or an unmet limit
  rejects the stage. The matcher cannot change a protected pair.
  To tune the path from one driver to each receiver on a net with branches, set
  `driver` (for example `"U1-1"`), optional `receivers` (omit to use all reachable
  non-series pads), and `max_diff_mm` or `max_diff_ps` (in `--length-group`, use
  `driver=...;receivers=...;max_diff=0.25mm` or `max_diff=1.5ps`). The matcher
  follows two-pad series parts, tunes only the segments exclusive to each short
  branch, leaves the trunk and other branches unchanged, and uses the physical
  stackup delay model of item 312 when the limit is a time.
- Set `via_reduce` in `cleanup_hygiene` to require the via reduction pass of the
  preceding route. Keep route cleanup on. The report rejects the request if the
  router skipped the pass. Only verification can follow teardrops.
- Set `refill_zones` in `verify` with `--pcb-in` to refill zones and check DRC with
  KiCad 10.0.9. The report records the KiCad version in `checker_versions` and uses
  the refilled copper for the open connection count. If the check fails, the stage
  tries to move unprotected tracks away from a divided pour or a new error. It tries at most
  two routes, each with at most 15 iterations and 2 million expansions. If repair fails, the
  stage restores the last board that passed a refill check. If no board passed, it keeps the
  board from before the repair and reports the failure. KiCad lists at most 499 open connections
  and 199 findings of one type, and it counts errors and warnings together. If a list is full, the count is not known, so the stage fails
  without a repair. Route more nets, or correct the findings of that type, before the refill.
  The limit for findings also applies to the input board, and only with `require_zero_drc`.
  The stage also fails if the project ignores the check `unconnected_items`, because KiCad then counts no open connection. Without `--pcb-in`,
  plan validation rejects `refill_zones`.

The input can have tracks, arcs and vias. The PCB and the DSN must have the same ones, so export the
DSN from the same board file. The plan compares the full length of each track. It refuses a gap, and a
different position, layer, track width, via size, drill or layer span. A track can have other division
points in the two files. A track position can differ by 10 µm, or by the clearance margin if this is
smaller. A difference of 1 µm is always permitted, because the DSN rounds positions. KiCad does not
write a track or a via without a net to the DSN, so the plan also refuses such copper: give it a net or
remove it. The input copper stays as it is: a stage that must change it fails and names the net. If the
input already connects a pair, the pair stage keeps that pair.
The pair stage uses only the copper layers that `--net-layers` permits for the two nets.
The search of the pairs has a fixed budget and does not stop at `--time-limit-s`. The job clock starts at the start of the job and counts the pair search against the remaining time of later stages. If the limit ends before the
stage connects the other pads of a pair, the pair fails and the reason names the limit.

You can use `--skip-net` with native stages. The rule for a skipped net is the same in a direct route and in each type of plan:

- A skipped net without a pour can stay open. The report counts it in `nets_skipped`, but not in the open connections.
- The job can then be complete, with exit code 0. A note gives the name and the number of open connections of each open skipped net.
- For a skipped net with a pour, the job counts all open connections. Exit code 2 indicates an incomplete job.
- Each pad away from the pour gets a via and, if necessary, a short track. The option `--plane-fanout-um 0` disables these vias.
- The board audit also counts open connections on skipped nets without a pour.

To verify a pour, supply `--pcb-in` and put KiCad 10.0.9 on the search path.
The router uses the polygons after KiCad refills a copy of the final board with the project rules.
This check does not change the output board. A plan can also use the refill from its last `verify` stage.
If the copper changes after that stage, the router discards the check.

The DSN gives the zone outline. A cutout or a thermal relief can break a connection inside that outline.
Two pours can also make a connection that the estimate misses.
Without a refill, only the pads, tracks and vias can give a verified connection.
A saved fill alone cannot prove that the zone rules are current.

The route, plan and audit JSON reports give one `pour_connections` entry for each skipped net with a pour.

| Field | Meaning |
| --- | --- |
| `net` | Name of the net. |
| `copper` | Connections without a pour. |
| `estimated` | Additional connections that the outline predicts. |
| `verified` | Additional connections that the refill verifies. |
| `refill_checked` | KiCad completed the refill check for this count. |

For example, three pads need two connections. If the fill connects only two pads, the pour makes one connection.
Only `copper` and `verified` contribute to `connections_routed`. The estimate cannot change the final verdict.

Do not combine native board stages with
generated planes, other CLI net filters, current sizing, a starting session,
normalization, fab escalation or separate board repairs. Use route stage patterns
to select nets. Do not combine explicit net protection with teardrops.

Without `--pcb-out`, `--checkpoint` can select an earlier session.
The final counts, audit and exit code apply to that session. The stage records still show each stage result.

Use `--checkpoint` with `--plan` or `--autoroute` and `--pcb-in`/`--pcb-out` to save a native plan checkpoint after each completed stage. HyperRoute writes the updated board atomically to `--pcb-out` and writes the version 1 state file atomically to `<pcb-out>.checkpoint.json`. The state file records the next stage index, the per-stage summary, the runner state, the canonical options and the SHA-256 digests of the checkpoint board and all inputs (`.dsn`, `.kicad_pcb`, `.kicad_pro`, `.kicad_dru`, plan JSON and companion inputs). If a stop occurs before or during a stage, the last completed stage checkpoint stays valid on disk.

Use `--resume FILE` with the same inputs and options to continue from the next uncompleted stage. Only non-routing flags such as `--threads`, `--checkpoint`, `--verbose`, `--cancel-file` and output report paths can differ. If any input file, companion file, checkpoint board or relevant option changed, HyperRoute stops with an error that names the change and does not modify output files. A resumed job produces the same board and session bytes as a job that did not stop.

The native board and session change together at each accepted stage. Native plans
always roll back a failed or regressive stage, even if `rollback_on_regression`
is false. A `diff_pairs` stage with one or more good pairs keeps those pairs. A rollback or a
failed pair makes the result incomplete. Set `fail_fast` to true to skip the remaining stages after it. Inspect the stage notes, errors and kept
metrics in the report. Check the imported copper before use.

In the plan report, a `diff_pairs` stage has a `pairs` list with `name`, `net_p`, `net_n`, `ok`,
`reason` and `length_by_width_layer` (each row gives `layer`, `width_um`, `leg_p_length_mm`,
`leg_n_length_mm`, `total_length_mm` and `narrow`). A stage that adds a violation has a `violations` list, also if the runner removed the stage.
Each entry has `type`, `net`, `other`, `layer`, `x_mm` and `y_mm`. The position uses the frame of the
DSN, as in the run report. The layer is `*.Cu` for a via or a hole.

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
Supply `--pcb-in` with the board that produced the DSN. The plugin preview supplies its staging copy.
Both the pipeline and plugin plans accept the same `pin_constraints` array. Omit it to keep the usual pin order.
The input plan field accepts plugin plans and native pipeline plans (with `kind` set to
`hyperroute_pipeline_plan` or omitted). The plugin uses the HyperRoute executable to validate native
plans. Set `HYPERROUTE` to its path if the plugin cannot find it.
Preview and replay each stage a copy of the selected document, preserving native stage options.
Preview shows the SHA-256 of that copy. Editing the input file affects the next request.
If the settings also specify pin constraints, the two lists must agree. The plugin replays the plan with
`--plan` and supplies the board for pin delay checks when available. Where collinear tracks overlap,
the audit uses the widest trace on each shared interval. Two distinct paths still count as a loop.

Read `pin_delay_layers` for the model on each copper layer and `pin_delay_warnings` for assumptions.
For a line of length L in mm the delay in ps is `L × sqrt(εeff) / 0.299792458`.

- On outer layers, `hammerstad_jensen_microstrip` uses the actual track width, copper thickness and dielectric
  height to the adjacent copper. See [Hammerstad and Jensen, including the thickness correction](https://qucs.sourceforge.net/tech/node75.html).
- On inner layers, `tem_stripline` uses εeff = εr for a uniform dielectric, as in
  [Steer, Transmission Lines, section 3.7](https://eng.libretexts.org/Bookshelves/Electrical_Engineering/Electronics/Microwave_and_RF_Design_II_-_Transmission_Lines_%28Steer%29/03%3A_Planar_Transmission_Lines/3.07%3A_Stripline).
  For mixed materials the audit estimates εr by weighting each ply by thickness across the two adjacent gaps.
- Each traversed via gap adds its copper-centre distance times the dielectric delay per mm.
  It includes half the foil at each end and uses the thickness-weighted εr of that gap.
  Unused barrel beyond a tap contributes no flight time.

The model assumes adjacent reference planes. It excludes package delay, solder mask, dispersion, reflections and
via loading. If the copper names or order differ, the stackup is missing, or any required thickness or εr is
unavailable, one warning applies to the whole audit. The audit then uses the original FR4 estimates
(εeff 3.25 outer, 4.2 inner and barrel) and equal spacing across 1.6 mm. Check those assumptions before accepting a delay.

## Arcs and chords

Some checks divide an arc into straight chords. The largest distance between the arc and a chord is
`r × (1 - cos(a / 2))`, where `r` is the radius and `a` is the angle of one chord.
HyperRoute selects the number of chords so that this error is at most 0.5 µm.
The limit is 4096 chords. A full circle with a radius of more than 1.7 m can thus have a larger error.

Each clearance check of a copper arc or a curved board edge uses the exact arc, or adds the actual error to the copper.
A check with chords can thus report a gap up to 1 µm too small, but not too large.
A gap that is less than 1 µm above the limit can fail the check. Increase the gap in this case.

KiCad and other tools write chords in the DSN file. HyperRoute cannot see the initial arc in that file.
The safety margin of 10 µm (`--clearance-margin-um`) includes this error. KiCad permits 5 µm.
But KiCad 10 writes a track arc as one straight line from its start to its end. The plugin and
`tools/kicad_roundtrip.py` write the chords of the true arc to the DSN. If you export the DSN in KiCad, give the board file
with `--pcb-in`, and HyperRoute then takes the true arc from this file. A job with only this DSN file uses the straight line.
A new track can then cross the true arc, so check DRC in KiCad.
KiCad replaces each unlocked track when it imports a session, so an unlocked arc becomes a line of chords. A locked arc stays.
HyperRoute also routes Altium and Allegro boards with chords. The same margin includes that error of 0.5 µm.

### Shapes of the board edge

All tools of HyperRoute read these shapes on `Edge.Cuts`, on the board and in a footprint: line, arc, circle, rectangle with a corner radius, polygon with arcs, and Bezier curve.
As in KiCad, the largest corner radius is half of the short side. Text, dimensions, tables, barcodes and images are not a board edge.

A tool that needs straight lines divides the arcs and the curves. This table gives the largest error.

| Tool | Largest error | Direction |
|---|---|---|
| Length tuner, pair router, pair tuner, teardrops | 0.5 µm | The tool adds the error to the edge clearance, so copper cannot use it. |
| `--arc-fillets` (Specctra `.ses` chords) | 0.5 µm | The router checks both the exact arc and its quantized session chords before it accepts a corner. Native `--pcb-out` writes exact `(arc ...)` tracks. |
| Placer | 1 µm | A chord is on the inner side of its arc. A part can be at most 1 µm too near to a round cutout or notch. |
| DSN export without `pcbnew` | 5 µm, as in KiCad | A chord is on the inner side of its arc. The router adds a margin of 10 µm (`--clearance-margin-um`). |
| Finding locations in the HTML report | 0.5 µm | This is only a picture. |
| `visual_report.py` | 5 µm for a curve. An arc has one chord for each 10 degrees or less. | This is only a picture. |
| `placement_eval.py` | 5 µm for a curve and for an arc in a rectangle or a polygon | It divides a single arc into 8 chords and a circle into 16. |

KiCad 10.0.9 also uses many short lines for the arcs of these shapes, at each angle of a footprint. In the tests, its outline was at most 5.5 µm from the outline of the DSN export.

KiCad writes a full circle as an arc with equal `start` and `end` points. The tools read this arc as a circle.

A tool cannot read each shape. For example, an old file can have an arc without a middle point, or the points of an arc can give no center. The tool then gives a message with the number of these shapes:

- `--plan`, `--place`, `--reuse-layout`, `--match-lengths` and `--add-teardrops` print it as a `warning:` line on the error output. The return code does not change.
- The report of `--plan-report` has it in the note of each stage that uses the board edge. The reports of the length tuner, the pair tools and the teardrops have it in their notes or warnings.
- `--preflight` gives a `preflight.outline` fault with the message.
- The JSON and HTML reports have the fields `outline_note` and `outline_warning`.
- The Python tools print `outline_shape_skipped` on the error output.

The placer can read an old arc that has a center and an angle, so `--place`, `--reuse-layout` and `--preflight` do not count it.
Correct the shape in KiCad before you use the result, because part of the board edge is missing.

## Move one bend with a topology lock

Use the C++ API in `include/kr/topology_lock.hpp` on a native KiCad board.
Start with a board that passes the project rules.
Select two straight segments of the same net, width and layer.
Give their UUIDs in path order. Set the target in micrometers in the KiCad coordinate system.

Use standard UUIDs with 36 characters. The operation treats uppercase and lowercase hexadecimal digits as equal.
It refuses duplicate UUIDs and ambiguous lock or geometry fields, even on fixed objects.

```cpp
kr::TopologyMove request{first_uuid, second_uuid, {10000, 10000}, clearance_um, protected_nets};
const auto result = kr::move_with_topology_lock(board_bytes, request);
```

Supply the largest applicable clearance for copper, holes and edges.
Include all nets with external protection, length or pair constraints in `protected_nets`.
Do not use this operation if the project has other constraints that the move can affect.
The API reads the board only. It does not read the project or custom rule files.

The bend must stay between the fixed ends on the axis with the larger distance.
For equal distances, use the X axis. Move the bend only along the other axis.
Each end must coincide with a pad center, a via center or a branch endpoint.
An interior contact, a rigid lock on either segment or a change of passage prevents the move.

The operation accepts circles, rectangles and ovals for pads.
It refuses groups, zones, generators, arcs, copper graphics and teardrops.

An empty `result.refusal` indicates success. Compare `result.before_um` and `result.after_um` for the minimum clearance.
On refusal, `result.board` contains the exact input bytes.

On success, save `result.board` to a new file. Open the file in KiCad. Run DRC with the project rules.
Use `kr::span_topology` on the saved board to compare the result with `result.before`.

## Shorten routes with a taut path

Pass `--taut-corridor` to shorten single-ended routes after exact verification. The option is off by default.

```bash
hyperroute --input board.dsn --output board.ses --taut-corridor --report route.json
```

For each eligible wire, HyperRoute computes a shorter taut path inside the free corridor between neighboring copper, pads, vias, keepouts and the board edge, reduced by the net's width, class clearance, DRU rules and safety margin.
Each vertex is rounded to session resolution before verification.
HyperRoute accepts a net's shortened copper only if physical connectivity (`route_tidy_connectivity_preserved`) and the exact clearance verifier (`verify_routes`) pass with zero violations. A rejected net restores its previous copper byte for byte.

HyperRoute leaves these nets and junctions unchanged:

- Length-matched and tuned nets (`tuned_nets`, `tuned_net_names`, tuned spans)
- Differential pair nets (DRU pairs and `_P`/`_N` or `+`/`-` pairs)
- Nets with a protected intent (`--protect-nets`, Kelvin, sense-tap, quiet-zone, soft keep-away, bus-guided, locked copper and teardrop junctions)

The JSON report writes a `taut_corridor` object with `nets_considered`, `nets_skipped_protected`, `nets_shortened`, `nets_rejected_verifier`, `nets_rejected_connectivity`, `wires_shortened`, `length_before_um`, `length_after_um`, `length_delta_um`, `length_reduction_pct`, `segments_before`, `segments_after`, `bends_before`, `bends_after`, `vias_before` and `vias_after`.

Because `--taut-corridor` emits free-angle straight segments, check round-trip behavior in your target editor and run KiCad DRC after import. On the 15 complete benchmark boards with KiCad 10.0.9, `--taut-corridor` reduced total track length by 3.44% (`20,526.900 mm` to `19,821.709 mm`), segments by 22.27% (`5,842` to `4,541`) and bends by 41.19% (`3,360` to `1,976`), with identical connections (`1,701 / 1,701`) and zero new DRC violations.

## Replace corners with arc fillets

Pass `--arc-fillets` to replace eligible corners on routed tracks with tangent circular arcs after verification. The option is off by default.

| Option | Default | Use |
|---|---|---|
| `--arc-fillets` | off | Replace eligible corners with checked tangent arcs. Write native `(arc ...)` tracks to `--pcb-out` and chords (error at most 0.5 µm) to `--output` `.ses`. |

```bash
hyperroute --input board.dsn --pcb-in board.kicad_pcb --output board.ses --pcb-out routed.kicad_pcb --arc-fillets --report route.json
```

For each eligible corner, HyperRoute tests a tangent circular arc at `1 nm` precision and checks:

- Exact arc clearance to foreign tracks, arcs, pads, vias, holes, keepouts, rule areas and the board edge, with the full safety margin.
- Every quantized Specctra `.ses` chord against the same rules, using the `0.5 µm` error bound (`arc_chord_count` / `arc_chord_error`) and the `.ses` clearance gate (`check_ses_clearance_preservation`).
- Physical connectivity of the net on both the exact arcs and the quantized session chords.
- Whole-board exact verification (`verify_routes`). If any check fails, HyperRoute restores the net's previous copper byte for byte.

HyperRoute leaves matched lengths, differential pairs and nets with a protected intent unchanged (`--protect-nets`, Kelvin, sense-tap, quiet-zone, soft keep-away, bus-guided, locked copper and teardrop junctions).

The JSON report writes an `arc_fillets` object with `nets_considered`, `nets_skipped_protected`, `nets_filleted`, `nets_rejected_verifier`, `nets_rejected_connectivity`, `nets_rejected_ses`, `corners_considered`, `corners_filleted`, `corners_rejected`, `tangent_paths`, `arcs_created`, `ses_chords_total`, `max_chord_error_um`, `length_before_um`, `length_after_um`, `length_delta_um`, `vias_before` and `vias_after`.

### Route two-pad nets through a pin field

Select **Topological CDT Routing** in **Post-Route Cleanup** or add
`--topological-cdt`. The option is off by default. Use `--pcb-in` and
`--pcb-out` to keep the native KiCad arcs. A Specctra session uses short
straight segments. Run KiCad DRC on the output you use.

The pass tries open connections and via detours first on each layer.
It can also shorten a complete planar connection. It needs a common
copper layer at both pads. The pass keeps protected nets, fixed copper
and guided nets. It requires verification. It skips a route with a
regional reroute box, a power plane plan, Kelvin or sense-tap rules,
bus corridors, escape lanes or QFN under-pad escape.

A group can contain up to eight nets with corresponding ends within
3 mm of the first net. On boards with more than 64 pads, the mesh uses
objects whose bounding boxes are within 2 mm of the group box. The final
check includes the full board. The pass examines up to 64 groups and tries up
to 16 meshes. It skips a mesh with more than 320 sites before edge
projections or 480 after them. Coordinates must be within 1 m of zero
on each axis. Each group has at most two more search rounds than lanes
and 16 relaxation passes. A full cut or a failed clearance check can
leave a connection open. Read the `topological-cdt` note for the number
of accepted nets, generated arcs and rejected cut traversals.

The arcs approximate a smooth change in curvature. The native format
stores a fixed radius on each arc. Do not use these joins where the
design requires exact continuous curvature.

### Route around round pads

Use `--tangent-paths` for a final pass on connected nets. The option is off by default.
It includes `--taut-corridor` and `--arc-fillets`.
It tries straight tangents and circular arcs around round pads on one layer at a time.
It keeps the pad and via positions, layer changes and the order of obstacles.
A wire with an interior contact or a reversal along its axis keeps the result of the earlier passes.
The router accepts a new path only if the native tracks and the session tracks both get shorter and pass the checks.
The `arc_fillets.tangent_paths` field counts the paths that pass all checks.
The `arcs_created` count includes obstacle arcs. The `corners_filleted` count excludes them.
Run KiCad DRC on the output that you use.

### Editor limits on arc tracks

- **KiCad push-and-shove router:** KiCad 10 stores native `(arc ...)` tracks and checks them with DRC, but its interactive push-and-shove router cannot shove or move an arc track as a normal straight segment. Keep `--arc-fillets` off if you plan to push or drag tracks interactively after routing, or turn it on only as a final pass.
- **Specctra `.ses` output:** The Specctra session format has no native arc track primitive. When you write `--output board.ses`, HyperRoute converts each arc to straight chords with at most `0.5 µm` sagitta error so KiCad can import the session cleanly. Use `--pcb-in` with `--pcb-out` when you want native KiCad `(arc ...)` tracks.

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

- HyperRoute connects `sense_pin` to a pad in `allowed_tap_pads`. A fixed track between
  two pads does not make both pads permitted targets.
  The router keeps a complete sense connection. It can extend a track or via
  that connects only to the sense pad. When you add a load, the router keeps
  the load track clear of the sense pad and the sense branch outside the tap area.
- Use `zone_name` in `quiet_keep_away` to select a zone by name. If you also specify
  `net`, the zone must match both filters. Other tracks on that net stay outside the rule.
- A hard rule checks the trace width and the via diameter separately.
  The router checks each layer that the via crosses. For a blind switch via,
  the adjacent layer rule starts at the two ends of the via. For a soft rule,
  the router adds a cost to paths that enter the specified area.
- The audit checks tracks, arcs, vias, pads and copper in the refilled zones.
  It reports `SenseTapViolation` if the first junction is too far from a permitted pad
  or touches a pad in `forbidden_shared_load_pads`. The limit is `tap_radius_um`.
  It reports `QuietZoneViolation` if the clearance is less than `min_clearance_um`.
- Each `decoupling_loops` entry gives the shortest copper path for the supply and return.
  The length includes the via barrels and the path around each hole in a plane.
  The audit compares this length with the direct distance between pads.

### Reserve the paths of a bypass capacitor first

Another net can take the only short path between a pin and its bypass capacitor.
Set `reserve_before_routing` to `true` in a `decoupling_loops` entry to try the two paths first.
The value is `false` by default, and the default route does not change.
The trial uses `max_loop_mm` (10 mm by default) and, if you set it, `max_detour_ratio`.

HyperRoute routes the board in the usual way. This result is the control.
If the loop meets its limits, no trial runs. If it does not, HyperRoute does these steps:

1. It connects the two supply pads and the two return pads with direct copper.
2. It holds this copper and routes all the other connections again.
3. It measures each loop again and compares the trial with the control.

HyperRoute keeps the trial only if the loop meets its limits and each compliant loop stays compliant.
A lost connection, a new violation or a change to locked copper rejects the trial.
Then the output is the control, byte for byte.
If `--widen-kept` changes the reserved copper, HyperRoute also rejects the trial.
The `bypass_trials` section of the report gives the outcome, the cause and the loop lengths.

Use the entry in a routing plan with `--plan`. It does not run with a native stage or a checkpoint.
For placement, use `--bypass-loops` with the same plan or with a file that has only
`schema_version` and `decoupling_loops`. Each legal placement gets its own trials.

```bash
hyperroute --pcb-in board.kicad_pcb --place missing --bypass-loops plan.json --pcb-out placed.kicad_pcb --place-report placement.json
```

HyperRoute measures the outline of each zone, but KiCad can leave gaps when it fills the zone.
For a board with zones, make one board without the trial and one board with the trial.
Then compare them after a refill. This tool is in the repository only:

```bash
python tools/bypass_refill.py --control control.kicad_pcb --trial trial.kicad_pcb --plan plan.json --router build/hyperroute --output chosen.kicad_pcb --report chosen.json
```

The tool copies the chosen board byte for byte. Refill the zones in KiCad before you use the board.
The loop length is a layout check. It does not give the impedance or the stability of the supply.

## Check differential pair names

To see the explicit pairs and the name matches, use the first command.
To compare both sources with KiCad 10.0.9, use the second command.

```bash
build/hyperroute --list-diff-pairs board.kicad_pcb
python3 tools/check_diff_pairs.py board.kicad_pcb --router build/hyperroute
```

Both commands write JSON to standard output. They do not change the project or rename a net.
The second command uses `kicad-cli` on private boards. It keeps the full sheet path of each net.
It checks two gaps against a minimum of 0.40 mm. Only the gap changes between the two tests.

The control pair must give a gap violation at 0.30 mm and none at 0.50 mm.
A separate width rule must give a violation on each track in both tests.
The tool checks the track identifiers and the net names. A failed control gives `unknown` and exit code 2.

| Field | Description |
|---|---|
| `net_p`, `net_n` | The two names. The `missing` list identifies an absent mate. The tool does not add it to the board. |
| `source` | `explicit` identifies a board property. `name` identifies a HyperRoute name match. `candidate` identifies an additional pair for the KiCad check. |
| `recognition` | `yes` means that KiCad reported the gap violation for both mates. `no` means that only the control and other recognized pairs gave gap violations. An incomplete pair gives `unknown`. |
| `difference` | `hyperroute_only` includes `USB_DP` and `USB_DM`. A name match such as `LANEP12` and `LANEN12` can give `kicad_only`. Other results are `none`, `missing_mate` and `unknown`. |
| `rule_scope` | The rule name, line number and result for each custom `diff_pair_gap` rule. An excluded pair can still have `recognition` equal to `yes`. |

The check looks for both mates on the same sheet. A lone `_DP` has two possible mates, `_DN` and `_DM`.
Each possibility gets a separate `candidate` row with `missing_mate` and `unknown` recognition.
Neither row specifies pair intent. If either mate exists, the check lists only the actual matches.
Explicit declarations stay in the report even if a declared mate is absent.

Each scope check uses the selector of one rule on the private F.Cu tracks with the same 0.40 mm minimum.
It does not reproduce project classes, areas, original geometry or the priority of other rules.
Use KiCad DRC on the original project to check the actual limits.
A difference alone gives exit code 0. If the tool reports an error, examine `errors` first.

## Whole-channel differential-pair audit

Use `--inspect-channel` to check a differential channel on a native `.kicad_pcb` board.
Put each channel in the `channels` array of a version 1 pipeline plan.
Specify the P and N pins for each leg in path order.
Use `series_components` for capacitors and common-mode chokes.
Use `mux_states` for the pin connections in each plug position.

```bash
hyperroute --input board.kicad_pcb --inspect-channel USB3_TX --plan plan.json --report channel.json
hyperroute --input board.kicad_pcb --inspect-channel all --plan plan.json --report all_channels.json
hyperroute --input board.kicad_pcb --inspect-channel channel-spec.json
```

Use only `--input`, `--plan` and `--report` with `--inspect-channel`.
Without `--plan`, give the path to a channel JSON file.
Without `--report`, the command sends JSON to standard output.
The command does not change the board.

For a board audit, use a separate command.
The JSON report includes `diff_channels`. The HTML report shows the results for each channel and plug position.

```bash
hyperroute --pcb-in board.kicad_pcb --audit-board --plan plan.json --audit-json audit.json --report-html audit.html
```

The channel report (`schema_version: 1`) gives these results for each state.

- The planar length difference, the difference with via barrels, the via counts and the total delay difference (`P - N`).
  The code `unmodeled_package_delay` identifies each component without package delay data.
- Each change of P/N polarity and the final polarity. Two changes restore the initial polarity.
- The length of each ESD or test pad stub. The default limit (`max_stub_mm`) is `1.5 mm`.
  The audit includes half the trace width in contact checks. A pad on the trunk has a stub length of `0 mm`.
  A disconnected pad fails the connectivity and stub checks. It has no measured stub length.
- The width compensation for uncoupled pad launches past `uncoupled_launch_limit_mm` (default `1.0 mm`).
- The reference plane coverage of each leg after zone refill.

The plugin plan format cannot store `channels`.

## Named xSignals

An xSignal is a path between two pins. The path can cross a resistor, capacitor, inductor, ferrite bead or common-mode choke.
A differential pair has two xSignals. Each path can have limits for length, delay and skew.

Give each path a different name. List the series parts in order from the source pin to the destination pin.
For example, save this definition in `xsignals.json`.

```json
{
  "schema_version": 1,
  "xsignals": [{
    "name": "CTRL",
    "start_pin": "U1-1",
    "end_pin": "U2-1",
    "series_components": [{"ref": "R1", "propagation_delay_ps": 1.5}],
    "budget": {"min_length_mm": 86, "max_length_mm": 90}
  }]
}
```

Use the first command to tune the path. Use the second command to check the result.

```bash
hyperroute --match-lengths board.kicad_pcb --xsignals xsignals.json --time-matching --output tuned.kicad_pcb --length-report tuned.json
hyperroute --pcb-in tuned.kicad_pcb --xsignals xsignals.json --audit-json audit.json --report-html audit.html
```

Use separate tuning passes for `--xsignals` and `--length-group`. The xSignal file must contain a path, group or discovery.
The tuner can add meanders on both sides of a series part. It checks clearance and keepouts.
The router, tuner and audit use the same delay model. The model uses microstrip data for outer layers and stripline data for inner layers.
Only the part of the via barrel between the two path layers contributes to the delay.
The total includes the specified package and component delays.

A routing plan accepts `xsignals`, `xsignal_groups` and `xsignal_discoveries`.
For automatic discovery, set `source_component` and `destination_component` in a discovery record.
Use `component_delays_ps` to specify the delay of each series part.
The report identifies ambiguous branches, missing delays and changes in polarity.
An ambiguous path stops the tuner before it changes the copper.

The audit reads the board properties `hyperroute.xsignal.<name>` and `hyperroute.xsignal_group.<name>`.
An explicit definition takes precedence over a discovered path or a board property with the same name.
A failed check gives exit code 3. An incomplete check gives exit code 2 if no check fails.

## Paths around a series protection switch

Use this check for a connector with a series protection switch, such as a USB-C data line.
The check opens the switch paths and finds each path that still connects an exposed pin to a protected pin.
It shows connectivity only. It does not show the trip time, the voltage limit or damage.

Add `protection_checks` to a version 1 pipeline plan. The check is off without this array.

```json
"protection_checks": [{
  "name": "USB-C data",
  "source": "Schematic page 3",
  "parts": [
    {"ref": "D1", "kind": "shunt", "source": "Clamp data sheet, table 1"},
    {"ref": "JP1", "kind": "series", "pairs": [["1", "2"]], "source": "Schematic page 4"}
  ],
  "states": [{
    "state": "plug_a",
    "exposed": ["J1.A6"],
    "protected": ["U1.24"],
    "switches": [{"ref": "SW1", "pairs": [["1", "15"]], "source": "Switch data sheet, table 2"}],
    "required": [["J1.A6", "U1.24"]]
  }]
}]
```

```bash
hyperroute --pcb-in board.kicad_pcb --audit-board --plan plan.json --audit-json audit.json --report-html audit.html
```

Refill the zones and save the board first. The command does not change the board.

1. Give one state for each plug position. Put the active connector contacts in `exposed`.
2. Put the pins behind the switch in `protected`. Use the form `REF.PIN`.
3. Give the pad pairs that each switch closes in normal operation. All pairs of a state open at the same time.
4. Give each connection of normal operation in `required`. The check needs a closed normal path before it can pass.
5. Put each other part on these nets in `parts`. Give a `source` for each part and switch.

The `kind` of a part gives its internal paths:

- `series`: the `pairs` are always closed if the part is fitted. Use it for resistors, closed jumpers and joined connector contacts.
- `shunt`: a clamp to ground or a supply. It gives no path. Use `pairs` only for pads that the package joins.
- `isolated`: the part has no internal path. Use it for an open solder jumper.

The check uses the physical copper. Net names do not join or separate copper, so it also finds net ties and shorts.
It reads the jumper data in KiCad footprints. A part with the DNP attribute has no internal path, but its copper stays.

Each result is `pass`, `fail` or `unassessed`. These conditions give `unassessed`:

- A fitted part without an entry is on a possible path. The report gives its reference.
- A switch has no `pairs`, or a pad in `pairs` is not on the board.
- A pin is not on the board, or two parts have the same reference.
- A zone on the path has no fill, or the exact shape of a copper object is not known.
- The normal connection did not pass, or `required` gives no connection for the exposed pin.

A connector or protected part without an entry gives a note. The check assumes no internal path between its pads.
The check gives no result for pins that you do not list.

The JSON section is `protection_checks`. The HTML section is **Protection Switch Checks**.
Each result gives the state, both pins, the reason and the path. In a path, `?>` shows a possible link.
The audit verdict gives the counts `protection_failures` and `protection_unassessed`. They do not change the exit code.

## Check where separate ground nets join

Use this check when a board has two or more separate ground nets, such as `GND`, `PGND`, `AGND` or `CHASSIS`.
The check reuses the physical copper contact graph and path search of the protection switch check.
A join is a net tie, a fitted part below a stated impedance (such as a 0 ohm resistor or a ferrite bead), a mounting hole that connects a shield, or a direct copper short.
A capacitor or an unfitted part does not count as a DC join.

Add `ground_joins` to a version 1 pipeline plan to enforce the permitted joins and their count.

```json
"ground_joins": {
  "ground_nets": ["GND", "PGND"],
  "max_join_impedance_ohm": 1.0,
  "permitted_joins": [
    {"net_a": "GND", "net_b": "PGND", "expected_count": 1, "allowed_parts": ["FB1"]}
  ]
}
```

```bash
hyperroute --pcb-in board.kicad_pcb --audit-board --plan plan.json --audit-json audit.json --report-html audit.html
```

Without `ground_joins` in the plan, `--audit-board` detects the ground nets automatically when the board has two or more ground nets.
It lists each detected join, its position, and the distance from each signal between two ground nets to the nearest join, and gives no pass or fail verdict (`informational`).
On a board with one ground net and no plan specification, the check is inactive (`not_applicable`).

The check runs for the base assembly and for each assembly variant on the board.
With a plan specification, each variant gets a status of `pass`, `fail` or `unassessed`:

- `ground_join.missing`: fewer permitted joins than `expected_count`.
- `ground_join.extra`: more joins than `expected_count`, an unpermitted part or kind, or a direct copper short.
- `ground_join.unassessed`: a declared ground net has no copper on the board, a declared part reference is duplicated, or a possible join lacks exact copper or fill data.

Optional `parts` entries can declare explicit part kinds (`resistor`, `ferrite`, `net_tie`, `mounting_hole`, `jumper`, `capacitor`, `isolated`), DC impedance (`impedance_ohm`), pad `pairs`, a shared `shield` name for mounting holes, and a `source`.

The JSON section is `ground_joins`. The HTML section is **Ground Net Joins**.
The audit verdict gives the counts `ground_join_failures` and `ground_join_unassessed`. They do not change the exit code.
The plugin plan format cannot store `ground_joins`.

The plugin plan format cannot store `protection_checks`.

## Track widths and clearances

Use `track_targets` in a `route` stage to set a minimum and a nominal value in micrometers.
Each rule needs a unique name. These targets apply only to the new tracks of this stage.

```json
{
  "schema_version": 1,
  "stages": [
    {"stage": "route", "params": {"track_targets": [
      {"name": "feed", "kind": "width", "class": "Power", "minimum_um": 250, "nominal_um": 500},
      {"name": "patch", "kind": "width", "class": "Power", "layer": "F.Cu", "area": "Supply", "minimum_um": 500, "nominal_um": 700},
      {"name": "quiet", "kind": "pair", "class": "Power", "other_class": "RF*", "minimum_um": 300, "nominal_um": 600},
      {"name": "socket", "kind": "part", "part": "J1", "minimum_um": 250, "nominal_um": 400},
      {"name": "outline", "kind": "edge", "minimum_um": 500, "nominal_um": 800}
    ]}}
  ]
}
```

- `width` selects a net class. The optional `layer` selects one copper layer by name.
  The optional `area` selects a named KiCad rule area. Use `--pcb-in` to supply the board with the rule area.
- `pair` sets the clearance between two net classes in both directions.
- `part` sets the clearance from tracks to the pads of other nets on the specified part.
- `edge` sets the clearance to the board edge and the cutouts.

Use `*` or `?` in class names, part references and area names for a pattern.
The stage rejects a selector that matches nothing.
The largest applicable minimum and the largest nominal width govern each interval.
Where rules overlap, each nominal value must meet the highest applicable minimum.
For example, the minimum width in `Supply` cannot exceed the nominal width of `feed`.
A part minimum also applies to a pair at the specified pads.
The order of the rules has no effect on the minimum.

The original track width, the rule floors and the electrical width remain lower limits.
The stage rejects a nominal value below the applicable minimum.
A class in `--no-neckdown-classes` must keep the nominal width.
The router adds its usual safety margins to clearance rules.
Do not use these targets with arc fillets, a fabrication tier that permits smaller dimensions or power width fallback.

Use `--plan-report` to read the results. A stage with a shortfall gives `width_reductions` and `shortfalls`.
Each entry gives the rule, net, layer, start and end points, length, minimum, nominal value and actual value.

The coordinates use the DSN axes in micrometers. A clearance entry also identifies the other object.
The actual gap is the smallest gap on that section. A bend starts a new straight section.
Check `rolled_back` before you use the results. The report describes the trial before a rollback.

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

### GPU data in the routing report

The `gpu` object of `--report` shows if a GPU did a part of the work. A standard build has no GPU code.
It gives `"status": "not_built"`, `"engine": "cpu"` and `"device": null`.

An experimental build with `KR_NATIVE_GPU=ON` can give these values of `status`:

| Status | Meaning |
|---|---|
| `active` | The router opened the GPU in `device`. |
| `cpu_selected` | `HR_GPU_ENGINE=cpu` selected the CPU. |
| `unavailable` | No GPU could be used. `reason` gives the cause for each engine. |
| `not_opened` | The router did not need the GPU. |
| `failed` | The GPU failed during the route and the CPU did the remaining work. `reason` gives the error. |

- `device` gives the name, the driver and the capability flags. A flag of `null` is not known.
- `workloads` gives the result class, the selected variant, the batches and the results that the router used.
- `variants` gives each variant that the router tried, its class test, its time in microseconds and the reason if it is not permitted.

The selected variant changes the time only. It must not change the route.
Set `HR_GPU_VARIANT` to force one variant. The [native GPU page](../experiments/native_gpu/README.md) gives the names and the flags.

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
| removed by the exact clearance verifier | A router bug was caught before it reached your board. | Please report it, with the DSN or [a small case](#make-a-small-case-for-a-defect-report). |

### Check a track or a via before you route

Use `hyperroute --input board.dsn --query-point "GND@5700,5000,F.Cu"` to check
a track centre at (5700, 5000) µm on F.Cu. Use DSN axes and names. The check
uses the net width. To check a through via at the same point and find other
sites within 1 mm, use `--query-via-sites "GND@5700,5000,1000"` instead.
The default grid pitch is 100 µm. Use `--grid-um` to change it.

Read the JSON on standard output. For both commands, `status` and `blockers`
describe the centre. A blocked centre can have legal sites nearby.
Each blocker gives its kind, reason, net, pad, name and layer where available.
Compare `distance_um` with `required_um` to see the clearance shortfall.
Copper contact has zero gap. A negative distance indicates a point outside the
outline or overlapping holes. Each entry in `sites` is a separate choice.
The list includes the disk boundary and runs in order of increasing Y, then X.
A zero radius checks the centre only.

Check warnings on standard error. The result uses the geometry and rules in
the DSN and the specified floors. A drill diameter of zero means that the DSN
does not give a known drill size. Check the finished board with KiCad DRC.
Neither command writes a session.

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
- **bare_board_obstacles**: when `scoped_core.bare_board_proven` is `true`, the router names a minimal set of static objects or rules that separate the two pad groups on the bare board. Each entry gives `id`, `class`, `layer`, `layer_name` and `detail`, plus `ref`, `net`, `x_um` and `y_um` when applicable. If you remove the named objects or relax the named rules, the bare-board search finds a path. Each object gets one of seven classes:
  - `same_part_pad`: another pad on the same part.
  - `other_part_pad`: a pad on a different part or fixed copper.
  - `keepout`: a keepout area, wire keepout, via keepout, mask keepout or copper graphic keepout.
  - `hole`: a board cutout, pad hole, NPTH hole or fixed-via drill.
  - `board_edge`: copper-to-edge clearance at the outer board outline.
  - `via_rule`: a via rule such as no via padstack, `forbid_via_in_pad`, a via-span limit or a custom DRU via rule.
  - `layer_limit`: a layer limit such as a net layer restriction, a no-track layer or a custom DRU layer rule.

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

### Make a small case for a defect report

Use `tools/reduce_case.py` when you cannot share the board. The tool is in the source repository, not in
the release archives. It needs Python 3 and the `hyperroute` binary. It does not need KiCad.

```bash
python3 tools/reduce_case.py my_board.kicad_pcb --router build/hyperroute --out case --names private-names.json
```

1. The tool routes the board and selects the first open connection. Use `--net` or `--pad` to select a different one.
   If the router stops with an error, the tool keeps the exit code and the `input.*` fault code of that error.
2. It replaces all names with generated names and makes sure that the failure stays.
3. It removes nets, parts, keepouts, planes, existing copper and layers while the same pad stays open for the same cause.
   If the failure permits it, a rectangle replaces the board outline.
4. It stops when no more objects can go, or after `--max-trials` trials. Then it shows the size before and after.

The folder `case` contains three files:

- `case.dsn` is the small board. It contains only generated names, numbers and DSN keywords.
- `case.json` gives the failure, the router command, the two sizes and the number of trials.
- `case.zip` contains the other two files.

**To send the case:**

1. Open `case.dsn` in a text editor and read it. The pads, positions and rules that remain are those of your board.
   Do not send the case if these are private.
2. Create an issue at <https://github.com/lfarrand/hyperroute/issues>.
3. Attach `case.zip` and give your operating system.
4. Keep `private-names.json`. It connects the generated names to your names. Do not attach it.

| Option | Default | Use |
|---|---|---|
| `--router PATH` | | The `hyperroute` binary. This option is necessary. |
| `--out DIR` | | A new or empty folder for the case. This option is necessary. |
| `--net NAME`, `--pad REF-PIN` | the first open connection | Select the open connection to keep. |
| `--max-trials N` | 500 | Stop after N trials. Each trial is one full route. |
| `--trial-timeout S` | 600 | Stop a trial after S seconds. The tool then keeps the objects of that trial. |
| `--jobs N`, `--threads N` | 4 jobs, and the processor threads divided by the jobs | Trials at the same time, and router threads for each trial. These do not change the case if no trial times out. |
| `--keep-pours` | off | For a `.kicad_pcb` file: keep the copper pours. |
| `--names FILE` | | Write the generated and original names to a private file outside `--out`. |

The input can also be a DSN file. From a `.kicad_pcb` file, the tool leaves out the tracks and vias that are on the board.
If the failure needs that copper, use a DSN file that contains it.
The tool gives the design rules of a `.kicad_pcb` project to the router.
Put other router options after `--`, for example `-- --grid-um 50`. The tool renames the nets and classes in
the width, clearance and `--skip-net` options. It refuses an option with a different name or a file path, because that could
show private data.

A large board can take many minutes, because the first trials route most of the board.
If the connection is open because many nets use the same area, most nets must stay and the case is large.
The case shows the same failure, but the other nets can take different paths than on your board.

## Where the time goes: `-v` and `--profile-searches`

`-v` ends with a table of the run's phases: wall time, A* expansions and searches each, and for
every negotiation pass how many batches it ran and what share of its work ran in batches of
several nets (the part extra threads can speed up). A line under the table counts the searches
that found no path, those that repeated a search already made, and the fallback searches the
router skipped because they could only fail (each phase's `repeats` in the report).
`--profile-searches N` lists the N searches
that expanded the most nodes, with their net and phase. Both are in the `--report` JSON too
(`phases`, `work`, `top_searches`). A long run is usually a few nets: the list names them.

To check failed strict searches, read `failed_strict_expansions` in each phase.
Try `--crowded-source` to start at the end with more obstacles. The report counts the
changes of direction in `crowded_source_reversals`. Use `--reachability-abort` to check
for a path after 100,000 forward expansions. Compare `reachability_checks` with
`reachability_aborts`. Only a proof that the ends cannot connect stops that search.

Use `--search-mem-mb N` to limit the active state of each A* window to N MiB.
The report gives the largest charge in `search_peak_bytes`. The fields `search_mem_caps`,
`search_mem_windows` and `search_mem_refusals` count searches that used fewer queue
entries, a smaller window or no allocation. A small limit can leave connections open.
Check the routed count and the KiCad report. Set N to zero to remove the limit.
The limit excludes the board, worker storage outside the window, profiles and output paths.
Use `--max-scratch-mb` to control the number of workers.

Each phase in `--report` has a `memory` object. `peak_working_set_bytes` is the highest
resident memory use since the process started. A later phase can show the same peak.
On Linux it can also be a little lower, because the page counts of the kernel are approximate.
The value is `null` if the operating system did not give it.
The other byte counts give the capacity of selected arrays when the phase ended.
Do not add these counts to the process peak.

In `connection_attempts`, each key is the number of attempts. The value is the number
of connections with that many attempts in the phase. For example, `{"1": 8, "3": 2}`
means that the router tried eight connections once and two connections three times each.
An empty object means that the phase made no attempts. `null` means that the phase does not
count attempts. The endgame, second chance and repair phases count them, and so do the
`--conflict-repair`, `--core-grow` and `--local-blocker-repair` phases.

**Review conflicts between passes.** Use a separate file for the record. Keep the two SHA-256
values from the original run with the board and its rules.

```
hyperroute --input board.dsn --output board.ses --conflict-replay conflicts.json
python3 tools/conflict_replay.py conflicts.json --board-sha256 BOARD --rules-sha256 RULES --html review.html --json changes.json
```

Replace `BOARD` and `RULES` with the expected `board_sha256` and `rules_sha256` values.
The first identifies the exact DSN bytes. The second includes the routing options and,
when negotiation starts, the grid fingerprint from wave replay. The reader rejects a mismatch.
Open the HTML file offline. Use the pass links to see new, persistent and cleared conflicts.
Each row gives a grid position, layer, net, track or via, and the number of other nets.
Only the session contains copper for import.

The recorder reserves space for 65,536 cells in total and 4,096 passes. The CLI reports
the reserved bytes on standard error. A complete empty pass has a count of zero.
A truncated or missing pass has an unknown count. The reader omits comparisons across a gap
and shows the next complete snapshot. A partial via with unknown owners can cause a gap.

Use one DSN route without a time limit. Plans, portfolios, automatic planes, power width fallback,
bus lane trials, fab tier retries, live view, stage hashes and wave replay cannot use this option.
If two nets claim one mask opening and the router needs another grid, capture stops with an error.

`--record-wave FILE` and `--replay-wave FILE` are for the developers of search kernels.
Negotiation routes the nets in waves. All searches of a wave read the same frozen maps.
The first command writes the maps, the searches and their results of one wave to a file.
The second command does the searches of the file again, without a full run, and compares the results:

```
hyperroute --input board.dsn --output board.ses --record-wave board.hrwave --wave-index 2
hyperroute --input board.dsn --output board.ses --replay-wave board.hrwave
```

Wave 1 is the full first pass. Subsequent passes have a maximum of four waves each when no soft
keep-away rule applies. Use the same DSN file and the same options for the two commands.
A replay checks this and refuses a file from another board. It checks `--output` but does not write it.
The file is the same for each thread count and operating system.
A wave cannot be recorded or replayed with `--no-wide-batch`, `--parallel-astar`, `--allow-partial-vias`,
`--portfolio`, `--search-contract index` or `straight`, gate loops or a routing plan.

The file contains the routes of the board. Do not publish a wave of a private board.

`--count-cost-first` is a measurement for the router's developers. It counts the legality tests
the search runs on each neighbouring cell, by kind, and how many of them would be skipped if the
search first asked whether the neighbour was already reached at no greater cost. It changes no
route. The counts are in `-v` and under `work.legality` in the report.

`--count-target-failures` and `--pin-order` are developer measurements from plan item 33.
`--count-target-failures` floods backwards from each failed search's target inside the same window
to count how many failures end within 1k, 10k and 100k cells (`work.target_failures` in `-v` and
the report), without changing any route. `--pin-order` selects the pad chaining order within a net
(`prim`, `farthest`, or `dsn`; default `prim`).

`--search-contract index` and `--search-contract straight` are for tests of the search (plan item 207).
**Do not use them to route a board: some boards lose connections, and the search does about two times
the work.** On the 29 benchmark boards, KiCad 10.0.9 counted 6,750 connections with `index` and 6,788
with `straight`, of 7,523. Without the option it counted 6,745. The
[record](../bench/sweeps/2026-12-23_item207-straight-loss/README.md) gives the result of each board.
With a rule, the path of each search is the path of least integer cost. It does not depend on the
order in which the search expands cells. The default is `off`.
In the report, `expansions` is then a charge that follows from the length of each path.
`work.contract_nodes` gives the number of expanded cells.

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
| `hole_to_hole` | `A.Net != B.Net` or `A.NetName != B.NetName` | `--hole-to-hole-other-net-um` (the strictest wins) |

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

### Share constraint sets between the two editors

Open **Constraint Matrix** and select **Constraint Sets**. Select **Start with a class**
for an initial physical set. Edit the JSON or use **Copy sets** and **Paste sets**.
The preview shows the effective value on the left and its source and template value on
the right. Blue bold text identifies a local value. Review **Changes** and select
**Apply**. Select **Reset to template** on a saved override to remove it in one step.
Use **Undo** or **Redo** for the complete edit. Save the board to keep the rule file.

This example gives all members of the Default class a minimum width of 150 um.
The class keeps its local nominal width of 225 um when the parent changes.

```json
{
  "schema_version": 1,
  "templates": [
    {"name":"Base","kind":"PCSet","parent":"","fields":{"MinWidthUm":150,"PreferredWidthUm":200}},
    {"name":"Lane","kind":"PCSet","parent":"Base","fields":{"MaxWidthUm":300}}
  ],
  "bindings": [
    {"scope":"NetClass","name":"Default","kind":"PCSet","template":"Lane","members":[],
     "fields":{"PreferredWidthUm":225}}
  ],
  "approvals": []
}
```

Choose one family for each template and its parent. Use numbers in the units in each
field name. Use a list of names for via padstacks and copper layers.

| Family | Fields |
|---|---|
| ECSet | `MinDelayPs`, `MaxDelayPs`, `RelativeDelayPs`, `MaxSkewPs`, `StaticPhasePs`, `StaticPhaseUm`, `DynamicPhasePs`, `DynamicPhaseUm`, `WindowUm`, `DiffImpedanceOhm`, `MaxViaCount`, `MaxStubUm`, `Topology` |
| PCSet | `MinWidthUm`, `PreferredWidthUm`, `MaxWidthUm`, `NeckWidthUm`, `NeckGapUm`, `MaxNeckUm`, `DiffWidthUm`, `DiffGapUm`, `ViaList`, `LayerList` |
| SCSet | `LineUm` (line to line), `PadUm` (line to pad), `ViaUm` (line to via), `PadToPadUm`, `CopperToEdgeUm`, `ShapeUm`, `PeerClass` with `ClassClearanceUm` |

Use board net names in `members` for a `Bus` or a `DiffPair`. Specify exactly two
nets for a pair. Use an empty list for a `NetClass` or an `XNet`. Use the same
members for each family of a target. The order from general to specific is class,
bus, pair and XNet. Correct each floor error before you apply an edit.

To discover XNets, put approved records in `approvals`. Use the exact reference,
library ID and value from the populated board. Check each pair against the component
data sheet. A third number in a pair gives the optional propagation delay in ps.
For example, use this record only if the board and approved component agree.

```json
{"ref":"RP1","library":"Pack","value":"model","kind":"resistor_pack",
 "channels":[["1","8"],["2","7"],["3","6"],["4","5"]]}
```

Use `series_resistor` (R), `resistor_pack` (R, RN, RP, RA), `ac_capacitor` (C, CA,
CN, CP), `common_mode_choke` (CMC, L, FL) or `ferrite` (FB, L, FL). Each pin must
occur once. All channels of a part must have distinct signal nets. The checker
refuses power nets, active devices, incomplete tables, branches and cycles. It
does not infer channels from pad positions. Review each refusal. Use the displayed
XNet name in the binding. Check the ordered nets, pins and SHA-256 for each
component. A changed table can change the path. Run KiCad DRC after export.
KiCad does not check fields marked `HyperRoute only`.

### Custom rules in a native job

A job with `--pcb-in` reads the `.kicad_dru` file next to the board. No stage applies all the rule types of KiCad 10.
Before placement, routing or an audit starts, HyperRoute compares each rule with one table of rule types and stages.

| Rule type | Placement | Routing | Audit |
|---|---|---|---|
| `clearance` | no | `min`, between tracks and in part for pads | `min`, for tracks, vias and pads, and in part for zones |
| `track_width` | no | `min`, `opt`, `max` | no |
| `via_diameter` | no | `min` | no |
| `hole_size` | no | `min` for routed via drills only | no |
| `disallow` | no | tracks and vias by kind | tracks, vias by kind and zones |
| `hole_clearance` | no | `min`, in full only at the holes of pads without a net | `min`, only with `--add-teardrops` |
| `hole_to_hole` | no | `min` for the full board, a rule area, or a comparison of two nets | no |
| `edge_clearance` | no | no | `min`, only with `--add-teardrops` |
| `diff_pair_gap` | no | only in the differential pair stage of a plan | as the target gap of a channel without `coupled_gap_um` in the plan. This is not a check of the gap |
| `diff_pair_uncoupled` | no | `max` in the differential pair stage | The pair inspector checks the total for each applicable rule. |
| `courtyard_clearance` | `min` | no | `min` |
| `physical_clearance` | `min`, in part: only between two courtyards, and between a courtyard and `Edge.Cuts` | no | `min`, in part, as for placement |
| Each other type of KiCad 10 | no | no | no |

Six rows need more information:

- For `courtyard_clearance` and `physical_clearance`, HyperRoute reads the conditions, the layers and the values that [Set the gap between the parts](#set-the-gap-between-the-parts) gives. If it cannot evaluate a condition or a layer clause for a pair of items, placement keeps the largest gap that is possible, and the audit gives `rule_not_evaluated`. The rule is then not `applied`.
- KiCad also compares pads, copper, holes and other drawings with a `physical_clearance` rule. Thus each such rule gives a warning, and `--stop-on-ignored-rule` stops the job. The exception is a rule with `severity ignore` that HyperRoute can read: it gives no warning and does not stop the job.
- Only `min` sets a copper clearance. For `hole_clearance` and `hole_to_hole`, HyperRoute still uses `opt` when `min` is absent and reports partial support.
- A clearance rule gives a warning if the board has a track, via or copper graphic without a net. Check these objects in KiCad.
- Routing stops on `assertion`, `zone_connection` and `fromTo()`. A thermal spoke count (`min_resolved_spokes`) is read but not enforced. The report names this limit.
- KiCad 10 refuses a rule file with `assign_component_class`. HyperRoute warns about the assignment and continues with the other rules unless strict checking is on.
- For `hole_to_hole`, see [Conditions that the native board path reads](#conditions-that-the-native-board-path-reads).
- A `disallow` rule for `blind_via` also stops buried vias in routing. A rule that names only `buried_via` has no effect there.
- The audit does not read the via type. A `disallow` rule for `blind_via`, `buried_via` or `micro_via` also gives findings for through vias. A rule for `through_via` also gives findings for the other types, if the board has them.

The router also reads the types `via_drill` (`min`) and `via_span`. KiCad does not have these types or the type `uncoupled_length`, and it refuses a rule file that contains one of them. A `note:` line names them.

The router in the `--place` loop compiles the rules after each move. With KiCad input, `--cross-format-report` also applies the rules when routing. Only the terminal gives the warnings for this command.
The cross-format input check still refuses routing and session export for an unknown enabled constraint (`ses.unsupported_constraint`).

HyperRoute stops with an error if the `.kicad_dru` file exists and cannot be read. An absent file is not an error.

The terminal gives a `warning:` line for each rule that no stage of the job applies in full. The line gives the rule, its line in the file and the reason:

```text
warning: rule 'hole_gap' (line 2): placement ignored physical_hole_clearance: it does not use this type
```

A `note:` line gives other information:

- the condition of a rule matches no net of the board. This rule is not an ignored rule;
- the `layer` clause of a rule selects no copper layer of the board, for example `inner` on a board with two layers, or `F.SilkS`. This rule is not an ignored rule;
- a `courtyard_clearance` rule applies to no two courtyards of the board, or it has no `min`. This rule is not an ignored rule;
- the rule types that KiCad 10 does not have;
- the rule types that concern silkscreen, text, mask, paste or assertions, with the number of rules. One line gives all these types;
- the rule types that concern only a stage that the job does not run.

KiCad accepts its own layer names and the names in the layer table of the board. It refuses a rule file with a different name.
The copper rule engine matches both names in a `layer` clause and in `A.Layer` and `B.Layer`. For example, `In1.Cu` and its board name `GND` select the same layer.
Layer clauses are case sensitive. Write `outer` or `inner` without quotes. An empty layer clause, `all`, `outer_layers`, `inner_layers` and `f.cu` do not select copper.
If no copper layer agrees with a name and KiCad also refuses the name, HyperRoute ignores that rule, gives a warning and applies the other rules.
A `courtyard_clearance` or `physical_clearance` rule with `severity ignore` permits a gap that an earlier rule refuses. HyperRoute gives a warning if it cannot read such a rule. It gives no line for a rule of a different type with `severity ignore`.

KiCad refuses a rule file if a rule has two `layer` clauses, or a `layer`, `condition` or `severity` clause without a text. HyperRoute gives a note. If a rule has two `layer` clauses, or a list in a clause, for example `(layer (F.Cu))`, HyperRoute also gives a warning, and the state of the rule is not `applied`.
If a rule has two `condition` or two `severity` clauses, KiCad uses the last one. The router and the copper checks use the first one, so a rule with different clauses gives a warning.
If a list is in place of the name of a rule, the job stops with an error.

The placement report, the routing report and the audit report contain the member `kicad_rules`.
It gives the state of each rule for each stage: `applied`, `applied_in_part` or `ignored`. The HTML audit report shows the same warnings.
A board without a rule does not have this member.

If the custom rule reader rejects a condition or a constraint, the board audit gives the rule name, the line
where the rule starts, the affected constraint types and the reason. Look for `unread custom rule` in the
text, `unread_custom_rules` in the JSON report and “Custom rules that the audit could not read” in the HTML report.
One rule can have several errors. It appears once and adds no DRC violation. The verdict is `incomplete`
(exit 2). If another check finds a violation, the verdict is `drc-failed` (exit 3) and the count includes only
the violations. A rule that the reader understands but the job does not use still has its usual warning or note.
Routing and changes to the board keep their checks.

Use `--stop-on-ignored-rule` to stop the job before its work if there is a warning. The default is off.
The option is for placement, routing and a board audit. Other jobs, such as `--cross-format-report` and `--dc-cases`, refuse it.
KiCad's DRC still checks each rule after the job.

### Conditions that the native board path reads

With `--pcb-in`, HyperRoute reads the `.kicad_dru` file itself. A condition can use these attributes of `A` and `B`:

| Attribute | Use |
|---|---|
| `NetClass`, `NetName`, `Type`, `Layer`, `Reference` | Compare with a text or with the same attribute of the other item. |
| `Net` | Compare only `A.Net` with `B.Net`. The result is the result of `A.NetName` and `B.NetName`. |

A pad without a net is different from each net, and it is equal to a different pad without a net. This is the KiCad result.
HyperRoute does not apply a custom clearance rule to a track, a via or a copper graphic without a net, and it gives no message. KiCad applies the rule (item 374).

A `clearance` or `hole_to_hole` rule can compare the nets of `A` and `B` with `A.Net != B.Net`, `A.NetName != B.NetName` or `==`.
Without a condition, a `hole_to_hole` rule applies to all nets.
With only `A.intersectsArea('Z')`, the grid router applies the rule if the copper of either via overlaps Z.
Contact at the edge alone does not count. The rule also applies to two vias on one net.
The distance is the gap between the drill walls.
The router tests the common drill layers before it applies `!` to an area condition.
For example, two through vias in Z on `F.Cu` do not match `!A.intersectsArea('Z')` on a four-layer board.

For a pad with a round drill, the area test uses the copper outline and its offset from the drill.
The router supports circular, oval, rectangular and rounded rectangular pads.
It reports partial support for an area rule if a pad has a slot, custom copper, a chamfer or a different shape on each layer.
It also reports partial support for trapezoidal pads.

For a `hole_to_hole` rule on the full board, HyperRoute applies the same-net distance to two holes of one net, and the larger different-net distance to the holes of two nets.
The condition can also have a type term that gives the same result for a via and a pad, such as `A.Net != B.Net && A.Type == 'Via'`.
A rule that compares two nets and also has a net name, a net class, an area or a term for only one type of hole has no effect on the route.
An example is `A.Net != B.Net && A.NetClass == 'HV'`. The job gives a warning. KiCad applies the rule, so run the KiCad DRC on the result.
The queries for `hole_clearance` do not compare two nets, so a `hole_clearance` rule with such a condition still gives a warning. KiCad applies the rule, so run the KiCad DRC on the result.

KiCad gives `A.Net` as a number. `A.Net == 'GND'` is thus never true in KiCad, and KiCad gives no message.
HyperRoute stops with an error for this use. Write `A.NetName == 'GND'`.

KiCad 10.0.9 also accepts each property of a board item in a condition, for example `Via_Type`, `Pad_Type`, `Width`, `Hole_Size_X`,
`Component_Class`, `Net_Class`, `Library_Link` and `Locked`. HyperRoute does not evaluate these properties. It stops with the message
`unrecognized attribute`, because a rule that it ignores could permit copper that KiCad refuses.

HyperRoute stops on a comparison with KiCad’s check layer `L`. For a track on the front, use `(layer F.Cu)`.
Use `A.Reference` for the footprint reference. KiCad 10 rejects `A.Footprint`.

The pair router uses the minimum hole size of the project (`min_through_hole_diameter`).
By default, the main router gives a warning if a net class value is below a board minimum.
The warning gives the class, the two values and the value that the router uses.

Use `--clamp-net-class-min` to apply the positive board minimums to new copper.
The router reads the `.kicad_pro` file next to the board for `--pcb-in`. Otherwise, it uses the project next to the DSN.
It increases low values for clearance, track width, via diameter and via drill.
If a larger drill needs more copper for the ring, the router also increases the via diameter.
The log and the `notes` list in `--report` give the old and new values in millimeters.
The option does not change the project file or the size of copper already on the board.

Use the same option when you resume a plan with `--resume`.

A pad without a net is an obstacle on each layer where KiCad gives it copper. A plated hole has copper on each layer.
Two rare types are not obstacles on the inner layers: an unplated hole with a copper ring that has `*In.Cu` or no layer list, and an SMD pad of the type `custom` with `*In.Cu` (item 374).
A pad with a layer list that names no copper layer, for example a paste aperture, is not an obstacle if it has no hole.

## Compare thermal edits in C++

All temperatures are simulated. The report gives the decision 39 warning
`simulation, not validated against a measurement`.
Each edit starts with the same base board. The edit changes only the thermal model
and, for copper weight and load, the coupled DC solution.
The edit does not change the board file, the routes or the loop verdict.

### Request an edit

Use the C++ interface in `kr/place_route_loop.hpp`.
This example uses a `kr::KiCadPcb` named `pcb` with a fitted part `U1`.
The base load is 1 W. The example assumes that the rectangle is inside the board.

```cpp
kr::PlaceRouteLoopOptions options;
auto& source = options.part_thermal_specs.emplace_back();
source.ref = "U1";
source.power_w = 1.0;
auto& thermal = options.thermal_dc_options;
thermal.thermal_edits = {
    {"four vias", kr::ThermalViaArray{"U1", 2, 2, 300, 600}},
    {"front fill", kr::ThermalCopperFill{"F.Cu", {1000, -5000, 5000, -1000}}},
    {"heavy front", kr::ThermalCopperWeight{"F.Cu", 2.0}},
    {"lower load", kr::ThermalPartLoad{"U1", 0.5}}
};
const auto result = kr::run_place_route_verify_loop(pcb, options);
const auto json = kr::format_place_route_loop_json(result);
```

Give each edit a unique name. Use the layer names from the stackup.

- For `ThermalViaArray`, specify the part, columns, rows, drill diameter and outer diameter.
  Use micrometres for both diameters. The solver puts one through via at the centre of each array cell under the part.
  The array must fit the footprint. The limit is 100000 vias per edit.
- For `ThermalCopperFill`, specify the layer and the rectangle `{x_min, y_min, x_max, y_max}` in micrometres.
  For the placement loop, reverse the sign of each KiCad Y coordinate before you order the limits.
- For `ThermalCopperWeight`, specify the layer and its new weight in ounces per square foot.
  One ounce per square foot gives 35 µm of copper.
- For `ThermalPartLoad`, specify the part and its new power in watts.
  Use an explicit base load of 0 W to include a probe.

The added vias and fill transfer heat only. They do not connect nets.
Check the clearances, electrical connections and fabrication limits separately.

For a `kr::ThermalDcBoard`, use `kr::solve_coupled_thermal_dc(board, thermal)` with the same options.
For heat paths alone, set `thermal.report_heat_paths = true` and omit the edits.
With both options off, the JSON has no `thermal_analysis` field.

### Read the report

Check the base result first. Use the tables only if `thermal_analysis.error` is `null`.
An analysis error clears both tables. The loop gives the data for its last thermal solve.

Each row of `thermal_analysis.paths` gives the heat that leaves one part's footprint.
The solver isolates that source. It excludes Joule heat and heat from other parts.
The paths show the first heat transfer across the footprint boundary.
They do not identify the final heat sink.

| Heat path | JSON field | What the field includes |
|---|---|---|
| Vias (`vias`) | `barrel_w` | Via barrels and plated holes, with lead and bore conductance if applicable |
| Lateral copper (`lateral_copper`) | `lateral_w` | Heat flow along the layer through copper and substrate |
| Laminate (`laminate`) | `laminate_w` | Heat flow between layers through the dielectric |
| Surface (`surface`) | `face_w` | Heat loss from the exposed faces under the part |
| Fixed contacts | `fixed_w` | Heat flow to fixed-temperature cells inside the footprint |

The five values in watts sum to `power_w` within the solver tolerance.
For a positive load, divide each value by `power_w` to get its share.
For a zero load, all five values are zero.

Each row of `thermal_analysis.scenarios` gives the edit name and a list of parts.
For each part, `avg_delta_c` and `max_delta_c` give the changes in mean and peak temperature rise in °C.
The solver subtracts the base rise from the new rise. A negative value means that the part is cooler.

## Tips

- **Big or dense boards:** set `--time-limit-s`. The clock starts at the start of the job and gives
  the remaining time to each phase (`power planes`, `setup`, `escape planning`, `static build`,
  `global route`, `negotiate`, `endgame`, `second chance`, `repair`, `cleanup`, via reduction,
  `smoothing`, `narrow-gap recovery`, `route tidy`, `widen kept`, retries, and multi-stage plan
  stages). Negotiation gets 70% of the remaining time when it starts, and settling the remaining
  conflicts gets the rest. The report writes each phase's duration (`phases[].seconds`) and the
  phase that reached the limit (`time_limit_phase`, `null` when not reached). The router always
  verifies and writes the best legal result with the standard exit codes. A run without
  `--time-limit-s` (or with `0`) does not poll the clock and stays byte-identical.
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
- **Clear paths.** Use `--post-smooth-recovery` to try open connections after pull-tight.
  The router tries a direct path first. It can also use a local gap or a via.
  Check `clear_path_recovery` in the `--report` file for new connections and search counts.

- **GND tracks.** Use `--gnd-conegotiate` to move a GND track that blocks a signal on the bottom layer.
  The router must connect the signal and keep all previous pad connections.
  Check `gnd_conegotiate` in the report for the number of trials and new connections.
  Both recovery options are off by default. You can use them independently or together.

- **BGA guides.** Use `--escape-lanes` to try directional exits. The default is off.
  A guide shows a preferred path for the first pass. The router can move the via if two paths conflict.
  Check `escape_lanes.regions` for `mixed_escape_rollback`. This code means that the router discarded the lane plan for that stage.
- **Local blockers.** Use `--local-blocker-repair U3-B15=ECP5_VREF` if the net `ECP5_VREF` blocks the exit from pad `U3-B15`.
  Repeat the option for each pad and blocker. The default is off.
  The router can replace paths that cross the area around the pad. Fixed copper stays in place.
  The router must connect all pads of each affected net and pass the clearance check.
  The `local_blocker_repair.pads` list in the JSON report gives the result for each pad in each route stage.
- **Joint repair.** The optional `--conflict-repair` pass tries routes for 5 to 20 nearby nets together.
  It runs after ordinary repair and cleanup. The default is off.
  The `conflict_repair` section of `--report` shows how many groups the solver tried (`zones`)
  and how many connections it added (`gained`). In a plan, these counters include each route stage that the plan keeps.
  A repeated repair counts again. A failure to find a route applies only to the candidates in that group.
- **UNSAT core window growth.** The optional `--core-grow` pass doubles the window of each bounded
  UNSAT core until a satisfiable route exists, the window limit is reached, or the bare board has no
  path. The default is off. A satisfiable assignment commits only when the exact clearance verifier
  reports zero violations and every moved net stays physically connected. The `core_grow` section of
  `--report` lists each window result (`sat`, `limit`, or `bare_board_no_path`), the smallest
  satisfiable window, the moved nets, solver conflicts, and A* expansions. On the 29-board KiCad
  `10.0.9` benchmark (`PC in use`), `--core-grow` recovered `+38` clean connections (`+1` demos,
  `+37` KRT) with `0` losses and `0` new DRC violations (`1,173` solver conflicts, `468,201,175` A*
  expansions). It stays opt-in while exclusive-PC benchmark records await an exclusive PC slot.
- **Pad access.** Use `--c10-pad-recovery` to try the open connections again after cleanup. The default is off.
  The router tries short off-grid tracks on one layer. Then it tries a legal via near the pad and a path on a different layer.
  It keeps all previous copper. If one pad on the net stays open or the clearance check fails, it removes all new copper for that net.
  `--no-cleanup` disables this pass.
  For each net that stays open, `unrouted_details[].reasons` in `--report` can give a line that starts with `pad access:`.
  `is closed` names a pad that no legal step or via can leave with the other copper in place, and the nets of the copper in the way.
  Move one of these nets or the pad to make a channel. The line does not prove that the board has no legal route.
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

Give each case a unique name. Use one net and one reference terminal per case.
Use strings for the pin numbers. Positive current enters the copper. Negative current leaves it.
The reference terminal is at 0 V and supplies the balance. Omit it from the terminal list.
Each terminal must occur once in the case and have a copper path to the reference on the solver grid.
This includes terminals with zero current. A grid can hide a small gap or miss a thin track.
Check connectivity in KiCad and repeat with a finer grid.

A footprint can have several fitted pads with the same reference, pin number and net (for example, a shield pin or a thermal ground array).
The solver treats all fitted pads with that reference, pin number and net as one terminal.
It connects them with an ideal zero-resistance link inside the part and calculates each pad's current share.
The same rule applies to the reference, load terminals, `v_min` pins, sense pins and return terminals.
Unfitted (`dnp`) pads do not join a fitted multi-pad terminal, and a multi-pad unfitted terminal is refused because no fitted part links its pads.
If pads with the same reference and pin number are on different nets, the command refuses the terminal and names each net.
When a case uses a multi-pad terminal, the JSON and HTML reports give `pad_count`, per-pad currents (`pads`) in canonical geometric order, and the ideal-link assumption (`multi_pad_terminal_assumption`).
A terminal with one pad writes the same JSON and HTML output as before.

The example shows the defaults for the two optional settings `grid_pitch_um` and `thresholds_a_mm`.
Use a positive pitch. The solver rounds the cell counts and reports the actual X and Y pitch.
It refuses grids above 250,000 cells per layer. Use two increasing, non-negative thresholds.
The area for each threshold includes the copper fraction of each cell above that limit, on all layers.
The solver multiplies the lateral current density in A/mm² by the local layer thickness in mm.
This map excludes vertical barrel current. [The via current section](#current-in-each-via-barrel) gives that current. The JSON gives each layer's thickness and its source.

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
The peaks and areas include inner layers. The maps show simulated temperatures.
The JSON field `assumptions.validation_comparison` gives the [reference boards](../bench/sweeps/2026-12-20_item155-thermal-validation/README.md)
and their signed errors in still air. A positive error means that the simulation gives a higher temperature than the reference.
The model gave a junction temperature 17.72 K below the measurement on the SO-8 1s0p board.
In the [still-air tests](../bench/sweeps/2026-12-25_item303-still-air/README.md), six of 18 errors exceeded 10% of the measured rise above ambient.
This comparison does not certify the temperature of a part on your board.

### Still-air cooling limits and refusals

In still air (`surface_loss` active with `air_speed_m_s == 0`), HyperRoute refuses two board classes by default ([item 303 diagnosis](../bench/sweeps/2026-12-27_item303-so8-pqfp-diagnosis/README.md)):

- **`still_air.non_exposed_leaded_package`.** The solver refuses a powered two-resistor package (`theta_jb` set) with no usable exposed thermal pad contact and two or more usable pad contacts on its mounting face.
  An exposed pad that has no active board cells (for example, over a board cutout) or zero area does not keep the package in scope.
  This model predicts junction temperatures below measurements on `SO-8 1s0p` (`-17.0%`), `SO-8 2s2p` (`-16.4%`), and non-exposed JEDEC controls (`-17.4%` to `-42.0%`).
  Exposed-pad packages with usable board contact, single-pad packages, and direct copper heat loads stay in scope.
- **`still_air.vertical_stacked_heat_sources`.** The solver refuses a vertical still-air board when two or more powered heat sources sit at non-overlapping vertical `Y` positions.
  The uniform Churchill-Chu face film does not model rising warm air between lower and upper rows (`0.0 K` predicted compared to `11.2 K` measured between `C` and `M` on Eveloy Stage 3).

Set `ThermalDcOptions::allow_out_of_scope_still_air = true` only for diagnostic or regression runs on excluded boards.
Reports record all excluded items under `assumptions.still_air_scope_exclusions`.
Fixed-film runs and forced-air runs (`air_speed_m_s > 0`) stay outside these still-air refusals.

### Check the load against a current limit

Add these fields to the `Transmit` case to check each device that supplies the full load.

```json
{
  "ambient_c": 60,
  "duration_s": 30,
  "current_limits": [
    {"ref": "U3", "kind": "regulator", "qualification": "min_guaranteed",
     "limit_a": 0.3, "min_temp_c": -40, "max_temp_c": 85, "continuous": true},
    {"ref": "F1", "kind": "fuse_hold", "qualification": "min_guaranteed",
     "limit_a": 0.5, "min_temp_c": 60, "max_temp_c": 70,
     "derating_permille": 750, "max_duration_s": 30}
  ]
}
```

Use the device reference and the guaranteed minimum from the data sheet.
The case specifies which devices supply the load. HyperRoute does not trace the supply path or divide demand between sources.
The check does not use the maximum current in the part cache or a current estimate from the router.

The check adds the magnitudes of all negative terminal currents. This sum includes the sense currents.
Positive currents and the reference current do not decrease demand.
Use whole microamperes for loads and limits. Give the values in amperes. The total demand and each limit must be below 1 MA.

For mutually exclusive loads, add the same `"exclusive_group": "mode"` to each applicable entry in `terminals`.
The check and the DC solver use the largest load in each group and zero current for the other members.
The first load in the group has priority for equal currents. The other groups and all ungrouped loads operate at the same time.
Use separate cases if the alternatives have different power losses or return currents.

- Set `ambient_c` in the case or at the top level. The case value has priority.
  Give the inclusive temperature range for the guarantee in `min_temp_c` and `max_temp_c`.
- For a fuse, give the hold factor for that range in thousandths. Use 1000 for full hold current.
  The permitted integer range is 0 to 1000. The default for a regulator is 1000.
- For a continuous guarantee, set `continuous` to `true`. For a time limit, give the case duration and the maximum guaranteed duration in seconds.
  HyperRoute does not calculate a fuse trip time.

The example has a demand of 0.35 A. The regulator margin is −0.05 A.
The fuse holds 0.5 × 0.750 = 0.375 A. Its margin is +0.025 A.

Each JSON row gives `demand_a`, the applicable `limit_a` and `margin_a` (limit minus demand).
Zero margin gives `pass`. A negative margin gives `fail`.
Missing guarantees, typical values, incomplete conditions and conditions outside the specified range give `unknown` with a reason and null limit and margin.
The check does not change the simulation exit code or route widths.

### Forced-air cooling limits

Forced-air cooling results are not validated. Do not use forced-air temperatures to certify a board or a part against a thermal limit.

In the [forced-air comparison](../bench/sweeps/2026-12-25_item304-forced-air/README.md) against published wind-tunnel measurements from Eveloy (2003) at 1, 2, 4 and 5 m/s, the laminar flat-plate model stays within 15% of the measured temperature rise only on the short SEMI G42-88 board at 1 and 2 m/s (`+0.22%` and `+6.43%`) and on the SO-8 boards at 2 and 5 m/s (`-11.55%` to `-2.74%`, which are below the measurements).
It exceeds 15% at 4 m/s on every PQFP-160 board (`+22.31%` to `+68.93%`) and at 2 m/s on the 233 mm Stage 1, Stage 2 and Stage 3 boards (`+16.29%` to `+24.41%`).

The forced-air model has these limits:

- It applies the laminar flat-plate equation from the board leading edge. It does not model turbulent transition, unheated starting length, or boundary layers on tall packages.
- It has no wake model behind a tall part. In Eveloy (2003), Table 3.5, upstream unpowered PQFP-160 parts cooled a downstream part by 3.0 K at 2 m/s and 4.0 K at 4 m/s through turbulent mixing.
- Package case nodes use the board-mean film coefficient at ambient air temperature, and case heat does not enter the streamwise air-warming sum.
- Every forced-air report carries the scope limits `"laminar flow over a flat board"`, `"no wake behind a tall part"` and `"simulation, not validated against a measurement"`.

Exit code 4 indicates a board, case or solver error. A failed simulation does not replace an earlier report.
For an unknown field, the reader suggests a name if only one field differs by one edit.
In this case, `--report` gives a JSON error with code `input.invalid`.
Exit code 64 indicates a command error. Exit code 1 indicates a report write error.

### Saved zone fill check

Before the solver starts, `--dc-cases` checks the saved zone fills of the case net and any active return net with exact integer geometry.

- **Old fill:** If a saved fill touches or overlaps a track, arc, via, pad, or zone fill of another net on the same layer, the command refuses the case (exit code 4). The error names the zone, the layer, and the conflicting object, and tells you to refill all zones in KiCad and save the board. Same-net copper, keepouts, net-tie pad groups, and other-net copper at clearance pass.
- **Missing fill:** A zone can correctly have no copper on one of its layers. If a non-keepout zone on the case net has no saved fill on a copper layer, the command writes a warning naming the zone and layer. If the solver then reports "no copper path", the error also names each unfilled zone and layer.
- **JSON output:** Every case includes a `zone_fill_check` object with `status` (`"ok"`, `"warning"`, or `"stale"`), `zones_checked`, `fills_checked`, `nets_checked`, `warnings`, `missing_fills`, `stale_fills`, and `limitation`.
- **Limit of the check:** The check detects only missing fills and saved fills that touch or overlap copper of another net. It cannot detect a fill that is too small, retracted, or missing copper after a removed obstacle, or a change to zone clearance or thermal settings. Refill all zones in KiCad after any board edit.

Other commands that calculate from saved zone fills also run or record this check:

- `--audit-board` (including `V_min` sign-off, hygiene pour-section checks, SI reference planes, antipad slivers, fabrication spacing, gate loops, protection checks, sense taps, power-stage pours, `--commutation-loops`, and `--insulation-domains`): writes `zone_fill_check` in `--audit-json` when the board has copper zones, refuses `V_min` sign-off cases with stale fills, and adds missing-fill details to `V_min` "no copper path" failures.
- `--inspect-diff-pair` and `--inspect-channel`: write `zone_fill_check` in JSON when the board has copper zones and add a warning if any saved fill is stale.
- `--preflight` already reports missing fills per layer. `--tune-diff-pair`, `--match-lengths`, `--add-teardrops`, and `--verify-against-input` do not compute electrical results from saved fills; refill zones in KiCad after any edit.

### Current in each via barrel

Each case has a `via_currents` list. The first entry is for the case net. A case with a return net has a second entry.
Each entry lists all vias of the net with the position, layers, drill, plating, resistance, current, limit and status.
The current maps show an outline for each via. A red outline shows a via above its limit.
The audit report lists the same entries under `via_currents` when it contains `V_min` cases.

The solver calculates the current between each pair of adjacent copper layers:

```text
I = (V_upper - V_lower) / R        R = rho(T) * L / A        A = pi * (d - t) * t
```

`V` is the node voltage on each layer, `L` is the distance between the layer centres, `d` is the drill diameter and `t` is the plating thickness.
`rho(T)` is the resistivity of copper (IEC 60028) at the solved temperature.
`interval_current_a` gives one current for each layer pair, from the top layer down. A positive current flows toward the bottom layer.
`current_a` is the largest of these values, without the sign.

The limit in amperes is:

```text
I_limit = 0.0470 * 0.85 * dT^0.44 * S^0.63 * min(1, sqrt(1600 / span))
```

`dT` is the permitted temperature rise in degrees Celsius. The default is 10. Set it with `delta_t_c` in the case.
`S` is `pi * d * t` in square mils. `span` is the barrel length in micrometers.
Set the plating with `via_wall_um`. The default is 25.
The source is the IPC-2152 universal chart (Figure 5-1) for a track in still air. HyperRoute uses a curve fit of that chart.
The factor 0.85 is for an internal conductor. The factor for the span decreases the limit for a barrel longer than 1.6 mm.
These two factors are assumptions of HyperRoute. IPC-2152 does not give them for a via.

Finding `dc.via_barrel_current` gives the net, position, current and limit of each via above its limit.
The status `unassessed` means that the solver has no barrel for the via, or that an input is outside the range of the chart.
The net does not pass if a via is above its limit or unassessed. The exit code does not change.
The limit includes only the plating. It does not include copper fill. The list does not include plated component holes.
Via heating and neck-down heating are not validated.
The [Brooks and Adam coupon comparison](../bench/sweeps/2026-12-25_item254-via-heating-coupons/README.md) covers currents from 4.75 A to 8.55 A across four points on one 2-layer FR-4 test board.
Those articles omit the measured via barrel wall thickness, the via pad diameter, the end-pad geometry, the trace coordinates, and the surface emissivity.
No published measured neck-down coupon with full geometry was found.
On those four coupons, the `dc.via_barrel_current` limit is 2.4 to 5.9 times below the measured currents and ignores cooling into the connected trace.
With 30 um nominal via plating and a trace-aligned grid, the coupled thermal and DC solver gives the measured hot-spot order on all four coupons, but its narrow-trace rises are 18% to 25% above the measurements, and 25 um plating reverses the order on the 27 mil coupons.
Do not use `dc.via_barrel_current` or the coupled solver as the only evidence for a power path, and do not extrapolate the 4.75 A to 8.55 A coupon comparison to higher currents or other stackups.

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

### Input pin voltage limits in each power state

A control pin can connect to a live rail before the local supply starts.
Add the optional `pin_voltage_states` object to a case to compare declared input voltages with the limits of the pin.
Use one list of checks for each of the states `startup`, `normal` and `shutdown`. You can omit a state.
The report does not check an omitted state. A check uses only the bounds of its own state.

```json
"pin_voltage_states": {
  "startup": [
    {
      "input": {"ref": "U1", "pin": "3", "min_uv": 3300000, "max_uv": 3300000},
      "supply": {"ref": "U1", "pin": "1", "min_uv": 0, "max_uv": 3000000},
      "reference": {"ref": "U1", "pin": "2"},
      "drive": {"path": "direct_strap", "source": {"ref": "J1", "pin": "3"}, "state": "active"},
      "maximum": {"uv": 6000000, "source": "Datasheet revision B, table 5"},
      "above_supply": {"uv": 300000, "source": "Datasheet revision B, table 5"}
    }
  ]
}
```

- Give all voltages as whole numbers of microvolts against the `reference` pad.
- `input` is the pin with the limit. `supply` is the local supply pin of that part.
- `maximum` is the fixed limit. `above_supply` is the permitted offset above the local supply. Give a `source` for each.
- `drive.path` is `direct_strap` or `pull_up`. The `source` pad of a strap must be on the net of the input.
- For a pull-up, `source` is a pad on the far net. Give the reference of the `resistor`.
  Use `"load": "included"` only if the input bounds include all current into and out of the pin net.
- `drive.state` is `active`, `inactive` or `unknown`. An inactive source is not at zero volts. Give its bounds.

The check uses the lower of the two limits. The verdict is one of these values:

- `pass`: the highest input is not above the limit at the lowest supply voltage.
- `possible_excess`: only part of the declared range is above the limit.
- `definite_excess`: the lowest input is above the limit at the highest supply voltage.
- `unassessed`: data is missing. The `unassessed_reasons` list gives each reason.

The input and supply bounds are independent, even if both pins share a net.
Thus a supply tolerance wider than `above_supply` gives `possible_excess` for an input that is strapped to its own supply.

`worst_margin_uv` is the limit at the lowest supply minus the highest input.
`best_margin_uv` is the limit at the highest supply minus the lowest input. A negative margin is an excess.
`limit_source` gives the source of the limit that sets `worst_margin_uv`. If both limits are equal, it is the fixed maximum.

The results are in the `pin_voltage_limits` object of `vmin_signoff` and in the `V_min sign-off` section of the HTML.
The field also starts the other checks of that section. `passed` is `false` unless each input check gives `pass`.
A missing pad, an incorrect drive path or a repeated input pin in one state stops the case with exit code 4.
The conditions are assumptions, not measurements. The check compares nets. It does not check that the copper is continuous.
It does not predict damage.

## Check the order of supply connections

Use this command to check the interval between events. The command does not change the board.

```text
hyperroute --pcb-in board.kicad_pcb --supply-order order.json --report order-out.json --report-html order.html
```

In this example, the supply at U1 pin 1 is off. The cable can apply 3.3 V to pin 3.
The latch keeps the drive active after cable removal. The first connection causes an excess voltage.

```json
{
  "schema_version": 1,
  "sources": {"local": false, "cable": false},
  "latches": {"hold": false},
  "state_limit": 4096,
  "events": [
    {"name": "plug", "connect": "cable", "requires": {"local": false}, "set": {"hold": true}},
    {"name": "unplug", "remove": "cable"}
  ],
  "profiles": [
    {"name": "cold", "when": {"hold": false}, "pin_voltage_states": {"startup": [{
      "input": {"ref":"U1", "pin":"3", "min_uv":0, "max_uv":0},
      "supply": {"ref":"U1", "pin":"1", "min_uv":0, "max_uv":0},
      "reference": {"ref":"U1", "pin":"2"},
      "drive": {"path":"direct_strap", "source":{"ref":"J1","pin":"3"}, "state":"inactive"},
      "maximum": {"uv":6000000, "source":"Table 5"},
      "above_supply": {"uv":300000, "source":"Table 5"}
    }]}},
    {"name": "live", "when": {"hold": true}, "pin_voltage_states": {"startup": [{
      "input": {"ref":"U1", "pin":"3", "min_uv":3300000, "max_uv":3300000},
      "supply": {"ref":"U1", "pin":"1", "min_uv":0, "max_uv":0},
      "reference": {"ref":"U1", "pin":"2"},
      "drive": {"path":"direct_strap", "source":{"ref":"J1","pin":"3"}, "state":"active"},
      "maximum": {"uv":6000000, "source":"Table 5"},
      "above_supply": {"uv":300000, "source":"Table 5"}
    }]}}
  ]
}
```

1. Give the initial Boolean values in `sources` and optional `latches`. Use up to 64 different names in total.
   A true source value means that the source is connected.
2. Give each event a unique name and one action. Use `connect` for a disconnected source or `remove` for a connected source.
   The program permits only the specified events. You can use an event again when its conditions apply.
3. Use `requires` for source and latch conditions before the event. All conditions must agree with the state.
   Use `set` to change latch values at the same time as the connection. Other latches keep their values.
   The program rejects other memory effects, such as hysteresis.
4. Give each profile a unique name. Use `when` for the source and latch values that select the profile.
   An absent name has no effect on the selection. Exactly one profile must apply to each reachable state.
5. Specify `pin_voltage_states` in each profile as above, `boot_straps` as below, or both. Include the bounds for disconnected sources.
   The program does not calculate voltages from the connection names.
6. For [protection checks](#paths-around-a-series-protection-switch), add `--plan plan.json`.
   Give each profile a `protection_state` that names a state in each protection check.
   The command uses only the protection checks from the plan.

The search starts at state 0. The `sequence` for each state gives a shortest path.
The order of events in the file decides ties. The `transitions` object gives the destination ID for each permitted event.
The field `first_bad_state` gives the first ID with a failed or unassessed check. If all checked states pass, the value is `null`.

The optional `state_limit` is an integer from 1 to 65536. The default is 4096, inclusive of the initial state.
If successors remain, `truncated` is true and both `complete` and `passed` are false.
`unexplored_states` counts distinct known successors without a check. Their IDs start at `checked_states`.
More states can exist beyond these successors.

Without `--report`, the command writes JSON to stdout. The command writes warnings to stderr.
Exit code 0 means that the command produced a report. Check `passed` for the result. Invalid model data gives exit code 4.

### Check boot straps at reset release

Add `boot_straps` to each applicable profile in the `--supply-order` file.
Give one entry for each pin, reset event and assembly variant.
Omit `variant` for the base assembly. For a named variant, keep the KiCad project next to the board.

Use the references and values of that variant. The variant applies only to this strap check.
Keep the separate `pin_voltage_states` checks for absolute maximum voltages.
Without these checks, the value of `pin_voltage_limits` is `null`.

This synthetic example has a pull-up from U1 pin 4 to the supply at U1 pin 1.
The external driver at J1 pin 4 stays at high impedance until after the sample.

```json
"boot_straps": [{
  "input": {"ref":"U1","pin":"4"}, "supply": {"ref":"U1","pin":"1"},
  "reference": {"ref":"U1","pin":"2"},
  "event":"reset release", "sample_us":[0,10], "required":"high",
  "source":"Example device, table 3", "vil_uv":800000, "vih_uv":2000000,
  "operating_uv":[3000000,3600000], "supply_uv":[3100000,3400000], "valid_from_us":-1,
  "leakage_na":[-500,1000], "internal":[],
  "pulls":[{"ref":"R1","ohm":[9000,11000]}],
  "drivers":[{"pad":{"ref":"J1","pin":"4"}, "initial":{"high_z":true},
              "change":{"event":"firmware","us":[11,12],"after":{"uv":[0,0],"ohm":[100,200]}}}]
}]
```

- Use integer units. Give the lower bound first in each pair.

- Give all times in microseconds relative to the local reset event at time zero.
  The supply profile specifies when this event applies. The search does not calculate delays between plug events.
  Include both ends of the device sample interval in `sample_us`.

- Give the actual supply bounds in `supply_uv` and the device limits in `operating_uv`.
  Give the latest time for a stable supply in `valid_from_us`. It must precede the sample.
  Use microvolts relative to the reference pin of the same device.

- Specify `high` or `low` in `required`. Give the device data source and the guaranteed thresholds over the full supply range.
  The maximum input must be at or below `vil_uv` for low. The minimum must be at or above `vih_uv` for high.

- Specify the total leakage in nanoamperes. A positive current leaves the strap net.
  Give the resistance bounds of each external pull in ohms. Include tolerance.
  The fitted resistor must have two numbered pins that connect the input to the local supply or reference.
  Its nominal value must agree with the bounds. The check skips parts that are not fitted.

- For an internal pull, use `"internal":[{"to":"reference","ohm":[30000,50000]}]` or use `"supply"` for a pull-up.
  Specify an empty list if the device has no internal pull.

- Specify each other fitted terminal on the input net in `drivers`. Give high impedance or a voltage source with series resistance.
  For one change, give the interval from the first possible change until the input is stable in `us`.
  The check uses `after` only if the change ends before the sample. Later firmware control cannot set the boot state.

The report gives `input_uv` of `[3089000,3405500]` for this example.
The entire interval is above VIH. A guaranteed opposite state gives `boot.wrong_level`.
Incomplete data, a late rail, a transition at either boundary or a voltage between limits gives `boot.indeterminate`.
Read `reason` and `evidence` in the state row. Either fault prevents a pass.

The check ignores pads without copper and nonplated holes. Copper pads with the same pin number must agree on the net.
The model assumes static linear paths and a settled input. It does not simulate capacitance, clamps or copper continuity.
It accepts up to 32 active paths, 1 to 10⁹ ohms per path, ±100 V, ±1 A and ±10⁹ microseconds.

## Check a cable between assemblies

Save the boards and their projects with KiCad 10.0.9. Give each board instance and module a different name.
Use the connector reference for the selected assembly and the pad number for each pin.
Use an empty variant name for the base assembly.

This example uses two instances of one board. The second instance uses variant A.
The module has one input. The rule prohibits a connection between the supply and ground.

```json
{
  "boards": {
    "left": {"pcb": "unit.kicad_pcb", "variant": "", "connectors": {
      "J1": {"1": {"role": "supply", "rail": "VCC"}, "2": {"role": "ground"}}}},
    "right": {"pcb": "unit.kicad_pcb", "variant": "A", "connectors": {
      "J1": {"1": {"role": "passive", "max_v": 3.6}, "2": {"role": "ground"}}}}
  },
  "modules": {"meter": {"IN": {"role": "input", "min_v": 0, "max_v": 5}}},
  "rails": {"VCC": 3.3},
  "wires": {
    "red": {"from": "left.J1.1", "to": "right.J1.1"},
    "black": {"from": "left.J1.2", "to": "right.J1.2"},
    "probe": {"from": "right.J1.1", "to": "meter.IN"}
  },
  "forbidden": {"isolation": {"from": "left.J1.1", "to": "right.J1.2"}}
}
```

Save the manifest as `harness.json`. Give board paths relative to the manifest.
Use unique keys in each object. Do not use a period in an identity.

Give each wire and each optional rule two terminal names.
Use explicit wires for connections inside a module. Use an empty `wires` object for separate assemblies.

```sh
python3 tools/cable_check.py harness.json --router build/hyperroute > cable.json
```

The check uses only the pins in the manifest. It reads the fit decision and the pad nets from the saved assembly.
The same net name connects pads only in one board instance. A pad without a net has no local connection.
The check does not verify physical copper continuity.

- Use `supply` with a rail name. Give the rail voltage in volts or use `null` for an unknown voltage.
  Different supply rails conflict, even at the same voltage. Each supply conflicts with `ground` (0 V).

- Use `min_v` and `max_v` for permitted voltages. The check compares each available limit with supply, ground and output voltages.

- For an `output`, give the maximum low voltage in `low_v` and the minimum high voltage in `high_v`.
  For an `input`, give the maximum permitted low voltage and the minimum permitted high voltage in the same fields.

- Use `passive` for a pin without a driver or logic thresholds. An omitted role gives `unknown`.
  Examine `terminals` for each `not_checked` list. A pass applies only to the available data.

Exit code 0 indicates no known conflict. Exit code 1 indicates a fault.
Exit code 2 indicates invalid data or a failed assembly check.

Each `absent_pin` identifies a missing, ambiguous or unfitted pin or a missing endpoint.
For a `forbidden_join`, `supply_conflict`, `voltage_limit` or `logic_level` fault, follow the `path` from the first terminal to the last.
Each step gives both terminals and the wire or local net. The check selects a shortest path in terminal name order.

## Assemble a cable in steps

Use the [cable manifest](#check-a-cable-between-assemblies) above.
Give each physical cable a different design name. Give each design revision a different revision code.

1. Save `[["black", "red"], ["probe"]]` as `steps.json`.
2. Run this command.

```sh
python3 tools/cable_assembly.py harness.json --router build/hyperroute --design Harness --revision A --steps steps.json --out harness.html
```

Each inner list specifies the new wires for one step. Include each wire exactly once.
Without `--steps`, the tool gives one step per wire in wire name order.

The tool checks the manifest and the selected assemblies again.
Exit code 2 indicates a cable fault, invalid data or a file error. Do not use an old diagram after an error.
Exit code 1 indicates an incomplete diagram. Each missing path has a row with two pin links and a disabled check box.
Exit code 0 indicates a path for each wire. The diagram does not specify physical wire lengths or clearances.

3. Open `harness.html` in a browser with JavaScript and local storage. No network connection is necessary.
4. Examine the data that the check could not verify.
5. Select a part to identify its wires. Select either pin link in a row to find that pin.
6. Connect the wires for the step. Put a check mark in each applicable row.
7. Select **Next** for the next group. Use **Back** to see an earlier step.

A dot indicates a joint at a shared pin. A gap at a crossing indicates separate wires.
A rail label identifies the supply at that pin. Equal labels alone do not indicate a connection.

The browser keeps the marks for each design, revision and wire in local storage.
Open the new file at the same location in the same browser.
A change to either terminal name or its checked pin data clears the mark for that wire.
A change to the revision starts a separate checklist. The file does not contain your marks.

Each check box saves only its own mark. Other tabs for the same file can still change marks on unchanged wires.
If a tab shows an old connection, the checklist disables its check box. Reload the file to see the new connection.
If the browser cannot save marks, the page shows a warning. Marks in that tab can disappear on reload.

## Calculate a harness cut list

Use the [cable check](#check-a-cable-between-assemblies) to make a new report after each change.
Use dimensions from the harness drawing and the end preparation instructions.
Do not measure the diagram on the checklist.

For this example, save the module and wire list as `harness.json`.

```json
{
  "modules": {"A": {"1": {}, "2": {}}, "B": {"1": {}}, "C": {"1": {}}},
  "wires": {
    "w1": {"from": "A.1", "to": "B.1"},
    "w2": {"from": "A.2", "to": "C.1"}
  }
}
```

Save the physical dimensions as `bundle.json`. Use integer millimetres (`mm`) or micrometres (`um`) throughout.
Use a positive length for each branch. Give all allowances, including zeros.
The end `source` identifies the instruction for both the strip and crimp allowances.
Give both references there if the instructions come from different documents.
The `loop_source` identifies the drawing for the service loop.

```json
{
  "units": "mm",
  "branches": {
    "trunk": {"from": "A", "to": "fork", "length": 100},
    "left": {"from": "fork", "to": "B", "length": 20},
    "right": {"from": "fork", "to": "C", "length": 30}
  },
  "ends": {
    "A.1": {"node": "A", "net": null, "part": "T1"},
    "A.2": {"node": "A", "net": null, "part": "T1"},
    "B.1": {"node": "B", "net": null, "part": "T2"},
    "C.1": {"node": "C", "net": null, "part": "T2"}
  },
  "wires": {
    "w1": [{
      "type": "Cu", "path": ["trunk", "left"], "loop": 0, "loop_source": "D1",
      "from": {"id": "A.1", "strip": 2, "crimp": 3, "source": "S1"},
      "to": {"id": "B.1", "strip": 4, "crimp": 1, "source": "S2"}
    }],
    "w2": [{
      "type": "Cu", "path": ["trunk", "right"], "loop": 0, "loop_source": "D1",
      "from": {"id": "A.2", "strip": 2, "crimp": 3, "source": "S1"},
      "to": {"id": "C.1", "strip": 4, "crimp": 1, "source": "S2"}
    }]
  }
}
```

Give each checked wire once. List its segments in order from the checked start pin to the checked end pin.
For each board pin, give the local net name from the report. Use `null` for a pad without a net or a module pin.
A path can use a branch in either direction. Keep the path continuous. Do not visit a node twice on one wire.

For an inline splice, add an entry such as `"S": {"node": "fork", "splice": "SP1"}` to `ends`.
End one segment at `S` and start the next at `S`. Give each segment its own type, path and allowances.
For a splice that joins several wires, use one module pin in the cable manifest.
Use that pin name as the splice ID in `ends`. The list counts each splice once and each terminal per conductor end.

```sh
python3 tools/cable_check.py harness.json --router build/hyperroute > cable.json
build/kr_harness_cut_list cable.json bundle.json json > cuts.json
build/kr_harness_cut_list cable.json bundle.json csv > cuts.csv
```

The cut length is the sum of the branch lengths, the service loop and the strip and crimp allowances at both ends.
The example gives 130 mm and 140 mm. Get 270 mm of Cu wire, two T1 terminals and two T2 terminals.
In the CSV file, `quantity` gives a length for each cut and stock row and a part count for each terminal and splice row.
A failed check, missing dimension or invalid path gives exit code 2 and no list. Discard any old output.

## Check an assembly variant

Update the board from the schematic in KiCad 10. Save the board and the project together.
The update puts the effective sheet and symbol overrides on each footprint.
The audit reads the saved instance path and the footprint UUID. It does not change the pads or copper.
The board must list the selected variant. If the project declares a variant list, it must also include that name.

Export the BOM for the same revision and variant. Use the default CSV separators.
For example, use these commands for variant A and revision C.

```sh
kicad-cli sch export bom --variant A --fields Reference,Value,Footprint,QUANTITY,DNP,MPN --labels Refs,Value,Footprint,Qty,DNP,MPN -o parts.csv unit.kicad_sch
hyperroute --pcb-in unit.kicad_pcb --assembly-variant A --assembly-bom parts.csv --bom-variant A --bom-revision C --audit-json parts.json --report-html parts.html
```

For the base assembly, omit `--variant` and `--assembly-variant`.
Use `--bom-variant ""` to check a base export. Use `--bom-revision ""` to check an empty revision.
For a list without a BOM comparison, use `--assembly-list` or `--assembly-variant NAME`.
If you use `--exclude-dnp` in KiCad, add `--bom-exclude-dnp` to the audit.
This filter changes both export sets. It does not change the fit decision.

Without the DNP filter, the audit needs the `DNP` column to check fit.
A blank cell means fit. If the column is absent, the result is `unassessed`.

Read `assembly_variant` in the JSON report or **Assembly parts** in the HTML report.
Each part gives the source of its fields and flags. An explicit `no` overrides the base attribute.
A manual part can appear in the BOM without a position row.

The check expands lists such as `R1,R3-R5`. It compares each reference, value, footprint and manufacturer part number (MPN).
Use the MPN field for the selected alternate. The check also accepts the field name `Manufacturer Part Number`.
For each footprint or override, a nonempty `MPN` takes precedence over `Manufacturer Part Number`.

The reports give SHA-256 digests of the input files.
The standard CSV does not identify its source revision or variant. Supply the export identities to check them.

The audit also checks optional `Revision`, `Variant` and `ExcludeDNP` columns on each row.
Use an empty variant for the base and `true` or `false` for the filter.
If an identity differs, the audit stops. Without these identities, the audit cannot detect a stale export with identical data.

## Manual assembly

1. Give each design a unique ID. Keep this ID for all revisions.
2. Put a different copy ID on each physical board. Do not use the same ID for a replacement board.
3. Make an audit for the selected variant. For the base assembly, replace `--assembly-variant A` with `--assembly-list`.
4. Make the checklist from the same board and audit. Repeat `--copy` for each board.

```sh
hyperroute --pcb-in unit.kicad_pcb --assembly-variant A --audit-json parts.json
python3 tools/assembly_checklist.py --pcb unit.kicad_pcb --audit-json parts.json --design unit --copy 01 --copy 02 --out assembly.html
```

Open the HTML file in a browser with JavaScript. No server or network is necessary.
Select the ID on the board. Select a reference or a footprint to see the part.
Use **Zoom to part** for a closer view.

The back view shows the board from the back. A red dot identifies pad 1 or, if absent, A1.
Dashed pads have no copper on the side of the footprint.
The angle is the KiCad footprint angle. Check the orientation before you mark the part.

The total excludes DNP parts. It includes a fitted part even if the BOM or position file excludes it.
The checklist uses the footprint UUID and instance path. It rejects missing UUIDs and duplicate identities.
Check the audit findings separately. The checklist does not verify the board or its parts.

The browser saves each change locally if it permits storage for local files.
Open the same file in the same browser and select the copy again to continue.
Use **Save JSON** for each copy before you change the file or browser.
If the browser blocks storage, save the JSON file before you close or reload the page.

After a board change, make a new audit and checklist. Keep the design and copy IDs.
Select the copy and use **Restore JSON** to read its backup.
The checklist rejects a backup for a different design, variant or copy.
Check each unmarked part again. Changes to the part, position, side or angle cancel its mark.
Changes to a pad angle, corner radius or copper layer also cancel the mark for that part.

## Check regulator feedback

Keep the project next to the board. Supply one JSON object for each regulator reference in the file.
Use the exact manufacturer part number (MPN) of each fitted regulator and resistor.
Give a source for all the fields in each object. Use guaranteed limits for the applicable conditions.

```sh
hyperroute --pcb-in unit.kicad_pcb --assembly-variant A --regulator-feedback regulator_feedback.json --audit-json audit.json
```

This example uses test parts. The source in `device` covers the MPN, pin roles and permitted equation.
The `point` object identifies the required sense point. Its pin must share the output net.
The `required_uv` limits apply to the complete output interval.

```json
{
  "U1": {
    "device": {"mpn":"REG-ADJ","out":"1","fb":"2","gnd":"3","equation":"divider","source":"DS 3"},
    "point": {"ref":"C1","pin":"A","source":"Plan A"},
    "required_uv": {"min":2928812,"max":3074849,"source":"Rail A"},
    "reference_uv": {"min":990000,"max":1010000,"source":"DS 4"},
    "bias_na": {"min":-100,"max":200,"source":"DS 5"},
    "upper": {"ref":"R1","mpn":"R20","source":"Plan B","ohm":{"min":19800,"max":20200,"source":"R20 1%"}},
    "lower": {"ref":"R2","mpn":"R10","source":"Plan C","ohm":{"min":9900,"max":10100,"source":"R10 1%"}}
  }
}
```

The upper resistor connects the sense point to FB. The lower resistor connects FB to the ground pin.
Only these two resistors can connect to FB. A positive bias current flows into FB.

The check uses `Vout = Vref × (1 + Rupper / Rlower) + Ibias × Rupper` in SI units.
It checks all 16 combinations of the limits. It rounds outward to whole microvolts.
The example gives 2,928,812 to 3,074,849 µV.

Use integers for all limits. The voltage range is 1 to 100,000,000 µV.
The bias range is −1,000,000 to 1,000,000 nA. The resistance range is 1 to 1,000,000 Ω.
The value of each fitted resistor must be in its interval.

For a fixed regulator, set `equation` to `fixed`. Use the sense pin for `fb`.
Replace `reference_uv`, `bias_na`, `upper` and `lower` with `"fixed_uv":{"min":3200000,"max":3400000,"source":"DS 2"}`.
Use the applicable limits from the data sheet. The sense pin must connect directly to the sense point.

For a separate zero-ohm link, add `"link":{"ref":"R1","mpn":"J0","source":"Plan D"}`.
Use `0`, `0R` or `0Ω` for its value. Only this link can connect to the separate sense net.

Read `regulator_feedback` in the JSON report. Each result gives the evidence, findings and output interval in microvolts.
An incorrect connection or a voltage outside the limits gives `fail`. An unsupported equation or a missing source cannot give `pass`.

The report gives the scope as `pad_nets_only`. The check ignores paste-only pads, mask-only pads and nonplated holes.
It counts copper pads with the same pin number and net as one pin.
It does not verify copper continuity, the physical position of a tap or the accuracy of a citation.

## Check pick-and-place coordinates

Export a CSV for the same board and assembly variant. Keep the project next to the board.
For a named variant, use the same name with KiCad `--variant` and HyperRoute `--assembly-variant`.

```sh
kicad-cli pcb export pos --format csv --units mm --use-drill-file-origin --bottom-negate-x --exclude-dnp -o unit.pos unit.kicad_pcb
hyperroute --pcb-in unit.kicad_pcb --position-csv unit.pos --position-profile mm,all,drill,negate,all,include,exclude --audit-json positions.json --report-html positions.html
```

Supply all seven fields of `--position-profile` in this order. Separate the fields with commas.

| Field | Values | KiCad export option |
|---|---|---|
| Units | `mm`, `in` | `--units` |
| Side | `all`, `front`, `back` | For `--side both`, use `all`. |
| Origin | `board`, `drill` | Use `board` for the page origin. Use `drill` for `--use-drill-file-origin`. |
| Bottom X | `normal`, `negate` | Use `negate` for `--bottom-negate-x`. |
| Footprint type | `all`, `smd` | Use `smd` for `--smd-only`. |
| Through-hole pads | `include`, `exclude` | Use `exclude` for `--exclude-fp-th`. |
| DNP parts | `include`, `exclude` | Use `exclude` for `--exclude-dnp`. |

The position check uses the assembly flags for the variant and its own DNP policy.
An explicit position exclusion always applies. A missing or unknown profile gives `unassessed`.
The audit never selects a transform from the errors. It does not change the board or routes.

Read `pick_and_place` in JSON or **Pick-and-place coordinates** in HTML.
The match count includes rows with a wrong package or position. Check the status and each error.
The exit code gives the separate verdict for the board.

Row 1 is the header. Row 0 means that no source row exists.
The object ID identifies the board footprint. An unknown reference gets a board ID without a location.

The package name omits the library prefix. The audit uses the footprint anchor independently of the pad centroid.
The signed error equals the CSV value in board coordinates minus the board value.
Board Y increases down. The rotation error uses the shortest angle in degrees.

Use fixed decimal notation with a maximum of nine decimal places.
The check reports larger precision or an absolute value of 10 million or more as `unassessed`.
For each decimal value, the limit is half a unit in the last printed place.
For example, six decimal places in inches give a limit of 0.0000127 mm. An error at the limit passes.

## Compare a supplier placement revision

Use `compare_supplier_placement` in `kr/supplier_placement.hpp` for an offline review.
First check the approved export against the board. Supply the `AssemblyVariantReport` for the
same board and variant. Put the original bytes of both lists in `SupplierPlacementOptions`.
Use a fitted list for each file. Omit DNP parts and parts excluded from the position file.

| Format | Input |
|---|---|
| `VariantCsv` | Use the variant export columns `variant,ref,value,mpn,footprint,x,y,angle,side`. Use `base` for the base assembly. An optional last column `dnp` takes `true` or `false`. |
| `Json` | Use an array of objects with the same field names. Use numbers for `x`, `y` and `angle`, a Boolean for `dnp` and strings for other fields. You can omit `variant`, `mpn` and `dnp`. Use `front` or `back` as in the variant CSV. |
| `KiCadCsv` | Use `Ref,Val,Package,PosX,PosY,Rot,Side` with `top` or `bottom`. |
| `KiCadPos` | Use the ASCII position file with its unit line, column names and end marker. Use CSV if a field contains spaces. |

Specify `Production` and the production file source. For a local `Transcription`, also give
the name of the person who transcribed the production list. A preview cannot supply this evidence.
The supplier digest covers the bytes you supply. Keep the original with any transcription.
Only files that supply an MPN can confirm that field.

Give each file a verified `PlacementFrame` with its source. Leave the frame absent if you cannot
verify its origin, units, axes or angle conventions. The board axes point right and down.
Supply the board coordinates of the file origin in nanometres. Set `y_up` for KiCad exports.
Set `negate_bottom_x` for a reflected bottom X. Set the clockwise flags for each face separately.
Angles in the files are in degrees. Use the documented supplier convention for each face.

For each fitted assembly object ID, supply a `PlacementOrientation` and its source.
In the board view of the mounted side, give the direction from the centre to pin 1 or the cathode
at zero approved rotation. Measure counterclockwise from positive X in millionths of a degree.
Give the correction to add to the supplier angle after frame conversion. Specify zero for no correction.
Use `Symmetric180` only if the part permits a half turn. Never infer the correction from the difference.

Read `format_supplier_placement_json` or `format_supplier_placement_csv`.
The signed offsets equal the supplier position minus the approved position in board coordinates.
The limits apply to each axis and the shortest angle. Set the angle limit below 90 degrees.
A missing frame or missing direction evidence gives `unknown`. A confirmed error gives `fail`.
A technical `pass` leaves sign-off pending until a reviewer approves the part.

To record a decision, copy the review binding into a `PlacementApproval`. Give the exact signed
offsets, reviewer and reason. Keep this record with the two files and run the check again.
An approval can explain only the specified pickup offset. The check blocks a stale approval after
a change to either file, the part, the variant, the transform or the limits. Keep the review records
under your control. Digests detect changes but do not authenticate the reviewer.

## Check mask and paste openings

Use one folder for the four KiCad 10.0.9 X2 plots. Keep the original board origin.
Use the default file extensions or the KiCad names that end in `-F_Mask.gbr`, `-B_Mask.gbr`, `-F_Paste.gbr` and `-B_Paste.gbr`.
To make a reference set and check the board, use these commands.

```sh
kicad-cli pcb export gerbers -l F.Mask,B.Mask,F.Paste,B.Paste -o plots/ unit.kicad_pcb
hyperroute --inspect-gerber plots/ --check-apertures unit.kicad_pcb > openings.json
```

To check an existing set, use only the second command.
The JSON gives one result per layer. Exit 0 means all four images agree.
Exit 2 means at least one layer is unknown. A difference on any known layer gives exit 3.

- `missing` gives an area that the board requires but the plot omits. `extra` gives the reverse difference.
- `box_um` gives the minimum X, minimum Y, maximum X and maximum Y in board coordinates. Y increases down the board.
- `area_um2` gives the area of one continuous difference. `sources` lists the pads or vias that touch it.
  Pad indices start at zero in each footprint. Via indices start at zero on the board. A separate extra opening can have no source.

KiCad plots use a grid of 0.001 µm at six decimals or 0.01 µm at five.
The check permits two grid steps plus 0.003 µm for independent coordinate and aperture rounding.
For each difference, it compares twice the area divided by the total perimeter with this limit. The perimeter includes holes.
This test can omit very thin differences. The Gerber reader uses chords with up to 0.2 µm error for circles.
Use the default aperture macros.

The check supports rectangular, circular, oval, round-rectangle, chamfered and trapezoidal pads.
Custom pads, different pad stacks by layer, mixed round and chamfered corners, a minimum mask web and non-pad artwork give `unknown` on the affected layer.
Missing or duplicate files, an unknown origin and unsupported plot commands also give `unknown`.
An incomplete macro or a primitive with zero area gives `unknown`. This includes a RoundRect macro with zero diameter corner circles.

## Inspect Gerber and Excellon files in a browser

1. Select the folder that contains the plots. You can also select a release folder, its `release-manifest.json` or one ZIP file.
2. Write the page outside the folder. Omit `--gerber-audit audit.json` if you have no fabrication report.

```sh
hyperroute --inspect-gerber plots/ --inspect-gerber-html layers.html --gerber-audit audit.json
```

3. Open the local HTML file in a browser. The page needs no server, network connection or external package.
4. Read the manifest. A red **PARTIAL** banner and exit code 1 identify missing geometry or rejected inputs.
5. Select the layers. Select **Bottom** to reverse the X axis. This control keeps the same layers and plot coordinates.
6. Drag the plot to move it. Use the wheel to change the scale. Press **F** to fit the plot.
7. Select an audit marker or its entry in the list. The page shows the location in millimeters.

The page shows mask openings. The cursor uses the plot origin and positive Y points up in both views.
The optional JSON file comes from `tools/fab_output_check.py --json`.
The page shows the pads of opens and shorts, unmatched test points, thin copper, hole limits and plated slot faults.
Check that the audit uses the same revision and origin. The page cannot verify that link.
The visual check cannot establish that the package is complete or that the board passes the audit.

Use explicit units and absolute coordinates. Use an absolute FS format for Gerber and G90 or ICI,OFF for drills.
The inspector rejects unsupported commands such as step and repeat and drill arcs.
The input limit is 256 entries, 240 bytes per path, 8 MiB per file and 32 MiB in total.
The ZIP limit is 16 MiB. Use stored or Deflate entries. Do not use encryption, nested archives or parent paths.
If the archive fails a check, the command writes no page. Read the error before you use an old page.
The plot reader has a shared limit of 1,000,000 work units for commands, geometry and aperture expansion.
The audit limit is 8 MiB and 20,000 markers.

## Write and check a release package

A release package is a folder with the fabrication files and `release-manifest.json`.
The manifest gives each file, its SHA-256 hash and its purpose. It also gives the board revision, the stackup, the assembly variant and the drill tools.
You need `kicad-cli` to write a package. You do not need it to check one.

```sh
python3 tools/fab_output_check.py --pcb unit.kicad_pcb --write-package release/ --variant A --hyperroute build/hyperroute
python3 tools/fab_output_check.py --package release/ --hyperroute build/hyperroute
```

The folder for `--write-package` must be new or empty. Omit `--variant` for the base assembly.
Use `--formats` to select the files:

| Format | Files | Default |
|---|---|---|
| `gerber` | Gerber layers and the Gerber job file | Always necessary |
| `excellon` | Drill files | Always necessary |
| `ipcd356` | IPC-D-356 netlist | Always necessary |
| `position` | Pick-and-place CSV without the DNP parts | Yes |
| `via-protection` | One Gerber file for each type of via protection | No |

### Lost intent

A file format can drop a feature of the board with no message. The tool looks for each special feature in the exported files.
If it does not find a feature, it lists the feature, writes no package and stops with exit code 4.
Tell the board house about each lost feature in a different document. Then accept the losses by name:

```sh
python3 tools/fab_output_check.py --pcb unit.kicad_pcb --write-package release/ --formats gerber,excellon,ipcd356,position,via-protection --accept-lost backdrill,microvia --hyperroute build/hyperroute
```

The manifest keeps the list of lost features and shows that you accepted them.

| Lost-intent code | Feature that no file has |
|---|---|
| `assembly_dnp`, `assembly_variant` | The parts to leave out, or the selected variant. Add the `position` format. |
| `assembly_variant_fields` | Part fields that the variant changes. The package has no bill of materials. |
| `backdrill` | A backdrill. KiCad 10.0.9 does not write the backdrill of a pad. |
| `castellated_edge`, `edge_connector`, `edge_plating` | A board edge property |
| `castellated_pad`, `press_fit_pad` | The type of a plated hole |
| `copper_finish`, `impedance_control` | A board property |
| `microvia` | The microvia type. The drill file gives it the same label as a blind or buried via. |
| `post_machining` | A counterbore or countersink. The drill file has a comment at most. |
| `stackup_color`, `stackup_material`, `stackup_thickness` | A value of a stackup layer |
| `via_capping`, `via_covering`, `via_filling`, `via_plugging` | A type of via protection. Add the `via-protection` format. |

The check of the dielectric constant and the loss tangent applies only to a board with impedance control.
The tool does not look for other features, such as text notes on a drawing layer.

### Exported board outline

Use `tools/fab_output_check.py --pcb` to check the Gerber profile against the board.
The profile must have one closed outer loop. Each cutout must be closed and fully inside that loop.
Edges must meet at their endpoints. Even a gap smaller than 1 um fails this check.

The tool compares the outer edge with the outer edge of `Edge.Cuts`. Each cutout must match a different
cutout on the board. The distance between the centre lines must be 1 um or less in both directions.
The check includes lines, arcs, circles, rectangles and polygons on the board and in footprints.
The tool stops if it cannot read a shape, for example a Bézier curve.

With `--write-package`, the tool puts the board edges in the version 2 manifest.
With `--package`, it uses those edges again. The checks of the job size, outline box and file hashes still apply.
A version 1 package or a Gerber folder alone has no board edges. The tool checks the profile itself
and sets `outline_reference_available` to false.

Read `outline_findings` in the report. For a package, see `connectivity.outline_findings`.
Each position is in um from the plot origin, with positive Y up. A missing file can have no position.

| Outline finding | Action |
|---|---|
| [`release.outline_gap`](https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md) | Close the gap in the outer loop. |
| [`release.outline_duplicate`](https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md) | Remove the repeated edge or the edge of zero length. |
| [`release.outline_open_cutout`](https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md) | Close the cutout. |
| [`release.outline_wrong_layer`](https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md) | Check that one file has the Profile function in the file and in the job. |
| [`release.outline_crossing`](https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md) | Keep the loops apart. Remove crossings and branches. |
| [`release.outline_containment`](https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md) | Keep one outer loop. Do not put one cutout inside another. |
| [`release.outline_mismatch`](https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md) | Compare the plot with the board edges, the job size and the manifest. |

### Package findings

| Package finding | Meaning |
|---|---|
| `release.manifest_missing`, `release.manifest_invalid` | The folder has no manifest, or the tool cannot use it. |
| `release.file_missing`, `release.file_changed`, `release.file_unlisted` | The files are not the files in the manifest. |
| `release.file_unreadable` | The tool cannot read the file. |
| `release.file_purpose_mismatch` | The file, the job file and the manifest do not give the same purpose. |
| `release.lost_intent` | The manifest has a lost feature that no person accepted. |
| `release.revision_mismatch` | A file is from a different revision or project. |
| `release.layer_count_mismatch` | The number of copper layers is different. |
| `release.drill_tool_mismatch`, `release.drill_hit_mismatch` | A drill diameter or position does not agree with the manifest or the netlist. |
| `release.outline_*` | See [Exported board outline](#exported-board-outline). |

| Exit code | Meaning |
|---|---|
| `0` | The check passed. With `--write-package`, the package is in the folder. |
| `1` | A program or a file is not available. |
| `2` | The connectivity check failed, withheld a pass because unassigned pins are ambiguous, the outline check failed, or copper in the Gerber files is narrower than the minimum track width. |
| `3` | `--strict-labels` found a label mismatch. |
| `4` | The formats lose board intent. There is no package. |
| `5` | A package finding is present. |
| `64` | The command line or an input file is not valid. |

### Unassigned pin findings

`tools/fab_output_check.py` keeps one identity for each unassigned (`N/C`) electrical pin in the IPC-D-356 netlist.
It does not count via records, unplated mechanical holes, duplicate observations of one pin at the same position, or repeated pad numbers on one non-truncated annotated component as extra pins.

| Connectivity finding | Meaning |
|---|---|
| `unassigned_pin_short` | One physical copper group joins two or more distinct unassigned (`N/C`) electrical pins. The `shorts` entry gives the group, both pins, their coordinates and the copper layers. |
| `unassigned_pin_ambiguous` | One physical copper group has two or more unassigned (`N/C`) records that the IPC-D-356 data cannot distinguish. The `unassigned_pin_ambiguities` entry gives the group, the pads, their coordinates, the copper layers and the reasons (`missing_ref`, `missing_pin_number`, `placeholder_ref` or `truncated_identifier`). The tool withholds a pass (`geometry_verdict` is `ambiguous` when no other fault exists) and returns exit code `2`. |

If `--gerber-dir` has a `release-manifest.json`, the tool does the same package check.

The connectivity check also measures the copper in the Gerber files. It rejects the files for these two findings:

- `fragile_sliver_connection`: a bridge between two copper regions is narrower than the minimum track width, or a narrow branch on a wider copper island is narrower than the minimum track width over a length that is more than its width.
- `below_min_track_width`: a complete copper island is too narrow, for example an isolated thin track.

The key `fragile_sliver_connections` in the JSON report holds the findings of both codes.
The limit comes from `--fab-profile`. Without this option, the tool uses the reference profile `2026-standard-multilayer`, with a limit of 90 um.
The tool rejects the files also if the supplier does not confirm the limit. This is different from `--audit-board`, which only lists such a finding.

The hashes find accidental changes. The manifest has no signature, so it cannot prove who made the package.

## Check panel clearance

Use the C++ interface in `include/kr/panel.hpp`. Get the dimensions from the panel supplier.
Use micrometres and the same origin as the KiCad board. Y increases down the page.

1. Set `PanelProfile::separation` to `PanelVScore`, `PanelTabs` or `PanelCuttingDisc`.
   For each V-score or cutting disc line, give the two ends of a horizontal or vertical line.
   For each tab, give the rectangle that the tab occupies.
   Use the minimum X and Y first. Set `copper_gap_um` and `part_gap_um` for the selected method.
   A gap extends all four sides of the rectangle or line. Both gaps must be positive for V-score or a cutting disc.
   The ceramic capacitor flex audit (item 334) reads the same break lines and separation method.
   It does not apply the direction rule to `PanelCuttingDisc`, because Murata states that the direction rule is not valid for a cutting disc.
2. Give the rectangles for the rails and adjacent boards. For each panel fiducial, give its centre
   and half the width of the square that must stay clear. Include all supplier margins.
   These locations are for the panel maker. A mark already on the board counts as copper.
3. Call `add_panel_keepouts(placer_board, profile)` once before placement.
   Call `add_panel_keepouts(board, profile)` once before routing. Both calls convert Y for you.
   The placer checks the body and pad bounds separately. The router applies its usual copper
   clearance to the reserved area on each layer.
4. Set `BoardAuditOptions::panel_profile` to the same profile. Call `audit_board` on the saved board
   after you fill the zones. Read `panel.conflicts` and `panel.unchecked` in the JSON report.
   The HTML report gives both lists under **Panel clearance**. Feature numbers start at zero.

Contact with a reserved area is a conflict. The audit uses the fabrication drawing of the part.
If the drawing is absent, it uses the courtyard on the side of the part.
If both are absent, check the part by hand. Also check each item in `unchecked`.
For an open outline, the audit checks the rectangle around all strokes and closed marks.
This rectangle can include empty space. Check the drawing before you move the part.
The audit checks the saved fill and uses an outer bound for curved tracks.
It does not change the board verdict. Without a profile, the report has no panel section.

## Build a panel

Use KiCad 10.0.9. Supply one or two standalone board designs in file format `20260206`.
The general data, layers and setup must agree.

Use a rectangle with square corners or four straight lines on `Edge.Cuts`.
The tool rejects rounded corners. Give all boards the same height.
The widths can differ.
The panel can have a maximum width and height of 1 m.

Use inline net names, unique UUIDs, straight tracks, ordinary vias and footprints with pads.
Use multiples of 90 degrees for footprint and pad angles.
Use round, oval, rectangular or rounded rectangular pads. Use round drills.
The tool accepts footprint lines and rectangles on the fabrication, courtyard and silk layers.

It rejects zones, board graphics outside the outline definition, groups, schematic paths and custom pads.
It also rejects adjacent project or rule files with the same base name.
Do not use this tool for a design that needs those files.

Get all dimensions from the shop. Use positive integer micrometers.
Include the tool tolerance in each gap. Include the risk of flex damage in the part gap.
The part check uses the footprint origin, pads, lines and rectangles.
Add any body overhang beyond these bounds to the part gap.

The two examples below use synthetic dimensions. Replace them with the shop data.
For a score, specify the full groove width. For tabs, specify the cutter diameter,
minimum bridge width, drill diameter and hole pitch. The fiducial and tool hole dimensions are diameters.

```json
{"method":"score","rail_um":8000,"fiducial_um":1000,"tool_hole_um":2000,
 "copper_gap_um":500,"part_gap_um":2500,"score_width_um":400}
```

```json
{"method":"tabs","rail_um":8000,"fiducial_um":1000,"tool_hole_um":2000,
 "copper_gap_um":500,"part_gap_um":2500,"cutter_um":2000,"tab_um":4000,
 "drill_um":500,"pitch_um":800}
```

Save one profile as `shop.json`. Give one file per copy from left to right.
Use a new output name.

```sh
python3 tools/panel_build.py --limits shop.json --output panel.kicad_pcb a.kicad_pcb b.kicad_pcb a.kicad_pcb
```

The tool gives each copy a separate prefix for nets and references, and new UUIDs.
It checks the inverse copy against the source. KiCad must report no violations or open connections
on each source and the panel. A change to a source during the check stops export.

Each side rail contains two front fiducials and one tool hole.
For scores, send the full height lines on `Dwgs.User` to the shop with the score instructions.
For tabs, examine the slots on `Edge.Cuts` and the nonplated drill file.
Each joint contains two tabs with three holes on each side of each tab.
Confirm the break process and the final dimensions with the shop.

## Check package spacing for an assembler

```sh
hyperroute --pcb-in unit.kicad_pcb --assembler-profile jlcpcb-smd --audit-json audit.json
```

The read-only board audit adds `assembly_placement.assembler_gaps` only when you name a profile.
It makes no change to placement, routing or the board verdict. The
[JLCPCB recommendations](https://jlcpcb.com/help/article/minimum-spacing-for-smd-components)
in version `2026-12-29.1` cover 55 pairs of 0201, 0402, 0603, 0805 and 1206 chips,
QFN, QFP, SOP/SOIC, SOT and BGA packages. The page gives one spacing for both directions.
The library also accepts separate side and end limits for each pair.

The audit uses the oriented rectangle enclosing the fabrication outline and copper lands.
This interpretation of the supplier's drawing awaits human confirmation (`source.confirmed=false`).
The report gives the page, date and measurement basis once for all pairs. It counts fitted pairs on
the same face and lists those within 2 mm in `near_pairs`. Compare `measured_nm` with `limit_nm`.
The distance is rounded once to the nearest nanometre. Equality passes.
An end gap runs along the chip's pad axis, a side gap across it. With no chip, the longer axis
of the rectangle defines the ends, with local X for a square. Mixed contacts and diagonal ties
use the stricter limit. The audit lists unsupported footprints and missing geometry in
`not_assessed` and counts recognized packages absent from this table in `unlisted_packages`.

A `decoupling_conflict` means the pair is below the spacing limit and the capacitor serves a
supply pin of that IC. Keep the pin proximity requirement when reviewing the gap.
The record gives the capacitor, pin and proximity limit. See the
[29-board sweep](../bench/sweeps/2026-12-29_item333-package-gap-29boards/README.md) for all counts.

## Check ceramic capacitors for flex stress

The read-only assembly placement audit checks each fitted two-pad SMD chip capacitor against the nearest break line, screw hole and connector (`capacitor-stress`, item 334).
**This check reports a stress risk, not a failure rate.**

- **Break lines and separation method.** When you supply a `PanelProfile` (item 268), the audit uses its V-score lines (`PanelVScore`), breakaway tabs (`PanelTabs`) or cutting disc lines (`PanelCuttingDisc`). Without a panel profile, the audit treats the outer board edge (`Edge.Cuts`) as a possible break line and emits a `note` only. It never fails a board verdict.
- **Direction rule and cutting disc.** Bending pulls across the two solder joints when the capacitor axis is perpendicular to the break line (`90 deg`). By default, the audit reports perpendicular parts (`>= 45 deg` from parallel) within `5.0 mm` (Knowles stress zone; perpendicular-only default selected by the 29-board Kill criterion). For `PanelCuttingDisc`, the audit does not apply the direction rule, because Murata states that it is not valid for a cutting disc.
- **Stress-relief slots and curved edges.** Interior cutouts on `Edge.Cuts` are not break lines. If a slot lies between a capacitor and a break line or edge, the audit measures only to the unblocked part of the line. Curved edges (`gr_arc`, `gr_circle`, `gr_curve`) use the local edge direction at the nearest point.
- **Exclusions.** Resistors, inductors, through-hole parts, polarized or electrolytic capacitors and DNP parts are excluded.
- **Sorting and options.** Findings sort near and perpendicular parts first. Configure the limits with `--cap-stress-mm N` (`0` disables the check), `--cap-stress-angle-deg N` (`0` includes all angles, default `45`) and `--cap-stress-min-size-mm N` (minimum body length in mm, default `0` for all sizes). Each finding records the edge and centre distances, angle, package size, limit and source.

## Check vertical tool access

Supply the board and its adjacent KiCad project. Select one side for each check.
Use `--assembly-variant NAME` for a named variant. The default is the base assembly.

```sh
hyperroute --pcb-in unit.kicad_pcb --tool-access tools.json --audit-json order.json --report-html order.html
```

This example of `tools.json` specifies two parts and a fixed post.

```json
{
  "side": "front",
  "parts": {
    "R1": {"outline_um":[9500,4500,10500,5500], "height_um":500,
           "pickup_um":[10000,5000], "radius_um":1600, "gap_um":100, "tip_um":500},
    "J1": {"outline_um":[11500,4500,12500,5500], "height_um":4000,
           "pickup_um":[12000,5000], "radius_um":1700, "gap_um":100, "tip_um":4000}
  },
  "obstacles": {"Post":{"outline_um":[20000,4000,21000,6000], "height_um":5000}},
  "before": [["R1","J1"]]
}
```

Use integer micrometers. Use board X and Y coordinates on both sides.
Specify each rectangular body as `[min_x,min_y,max_x,max_y]` and give its physical height above that face.
Supply the actual outline. The check does not use a courtyard, a camera view or a model to estimate dimensions.
The maximum absolute coordinate or dimension is 100000000 µm.

Give each fitted part on that side a unique reference and a body.
For a part already on the board, set `"fixed":true`. Use `obstacles` for other fixed bodies on that side.
For each part to install, give the pickup point `[x,y]`, tool radius, minimum gap and lowest tip height.
Height and radius must be positive. The minimum gap and tip height can be zero.
The check skips DNP parts and parts on the other side. BOM and position export filters do not change fit.

The tool moves along −Z for `front` and +Z for `back`.
The cylinder extends from the tip away from the board.
The larger of the radial and vertical gaps must equal or exceed the specified gap.
A negative value indicates overlap. In this example, the tool for R1 overlaps J1 by 100 µm.
Install R1 first. The tool for J1 can then pass above R1.

Use optional `before` pairs to specify a partial order. Link consecutive steps to specify a complete order.
Each pair must name two installation steps on the selected side.
Read `tool_access` in JSON or **Vertical tool access** in HTML.
The check replays each proposed order with all fixed bodies and each part already installed.
A cycle, a fixed obstruction or incomplete data prevents an order.
The result applies only to the specified dimensions and direction. The audit does not change the board.

## Track entry at a small passive part

Refill the zones in KiCad and save the board. Run `--audit-board` with `--pcb-in` and
`--audit-json` or `--report-html`. See `passive_entry` in JSON or **Small passive parts** in HTML.
Unequal copper can heat one pad faster than the other. The part can lift during reflow.
Check the current and thermal limits before you change a wide track.

The check selects fitted two-pad SMD parts with a reference of R, C, L or FB and digits.
It measures the longer side of the local F.Fab or B.Fab drawing. The default limit is
1.6 mm, inclusive. The default ratio limit is 1.5. These are screening values. The C++
process profile `BoardAuditOptions::passive_entry` sets `max_body_mm` and `max_ratio`.
This profile is independent of the fabrication limits. The check does not change copper
or the board verdict.

- One track centreline that leaves a pad counts as one entry. A track through the pad
  counts twice. The check uses the pad net and side. It uses chords for arcs.
- The check follows the track for 0.25 mm from the pad edge. It stops at the track end
  or at the first branch. This includes a junction inside a segment on the same net
  and layer. It compares the minimum widths and the maximum widths
  of the two runs. For equal counts it also compares the entry widths in ascending order.
- A ratio above the limit for width or count gives one finding for the part. One pad with
  no entry and one with an entry always give a finding. The width ratio is `null` when
  either pad has no track. Two empty pads alone do not give a finding.
  Use the connectivity check to find an open circuit.
- A difference in solid or thermal contact also gives a finding. The check uses saved
  fill polygons and the connection settings. It does not count thermal spokes.
- `missing_body` and `unsupported_pads` give the numbers of parts without a usable body
  drawing and with unsupported pads, respectively. If either pad has a chamfer or
  a chamfer ratio, the check skips the pair. A skipped part has no result.

## Pin-1 marks and polarity

Use `--audit-json` or `--report-html` with `--pcb-in`. The audit checks marks on both sides of the board.
A dot or a `1` identifies pin 1. A diode bar or a `K` identifies the cathode.
A pad number alone gives no polarity. The cathode can be on pad 1 or pad 2.

The `semantic_silkscreen.polarity_decisions` list gives the pad name, schematic pin function (`pinfunction`), net, polarity and reason.
The audit uses net polarity only for connector labels.
If the sources conflict or give no polarity, the result is `unassessed`.
This prevents a pass for this check and adds no DRC violation.
Check the symbol and footprint against the component data sheet.

## Finding order and finding pages

The board audit puts its findings in the order of their effect on the circuit. Read `finding_order` in `--audit-json`,
or the first section of `--report-html`. The review record has the same order.

Each finding code is in one of three groups: **the circuit cannot work**, **the circuit can be unreliable**, and
**quality or cost**. The report shows the number of findings of each group at the top. The tables below give the reason for
the group of each code. In a group, the codes are in the order of the table. Findings with one code are in the order
of their severity, and then of their distance from the limit.

A group does not change a severity, the verdict or the exit code. A finding in the last group can thus have the severity
`error`, and a finding in the first group can have no effect on the exit code. The groups come from the code only. The
program does not know your circuit, so read each finding before you act.

**Joined findings.** One row joins the findings that have one code on one object. The object is a pin, a part, a via, or a
pair of pads. Tracks and zones have no name, so for these the object is the net on one layer. The first finding of a row is
the worst one. `count` gives the number of findings, and the row has the facts of each of them.

**Findings without a position.** The verdict counts open connections and violations of the clearance rules. These two
counts are findings of the object `board`, without a position. Some checks give a failed result without a finding code.
`finding_order.without_code` gives the number of these results and the name of the check.

### Make a page of one finding

Give the number of the finding and the name of an SVG file. Repeat the option for more pages:

```bash
hyperroute --pcb-in board.kicad_pcb --audit-json audit.json --finding-page 1=first.svg --finding-page 12.3=other.svg
```

`12` is the first finding of row 12. `12.3` is the third finding of that row. A number is correct only for the same board,
options and program version, because a change can move the rows. If the report has no finding with this number, the exit
code is 64 and the program writes no file. `--finding-page` does not operate together with a route.

The page has two pictures. The left picture shows the board with a mark. The right picture shows the copper near the
finding with pad numbers, part references and a scale in mm. Red shows the finding. Orange shows the copper on the net of
the finding. Both pictures are a view from the front of the board, also for a part on the back. The page then gives the
measured value, the limit, and the name of the check. If the check does not give one of these, the page says so. A
finding on the solder mask or the silkscreen shows the copper of the same side.

The page uses only the finding and the board file. The same input files give the same bytes. The page has no script and no
link. If a finding has no position, the page says so and has no picture.

### The circuit cannot work

The board has this fault now: a connection, a part or a level that the circuit needs is absent or incorrect.

| Codes of this group | Reason |
| --- | --- |
| `unrouted_connection` | A pin has no copper to its net, so its signal or its supply is absent. |
| `pin.open_input` | The input has no defined level, or the part has no supply. |
| `protection_open_normal_path` | A connection that normal operation needs is open. |
| `preflight.pad-conflict` | The exposed pad has a connection that conflicts with the part specification. |
| `ground_join.missing` | A required connection between two separate ground nets is absent. |
| `open_leg`, `channel_open_leg`, `xsignal.open_path` | One net or xSignal path has no complete copper connection, so the link has no signal. |
| `polarity_crossing` | The two nets of the pair touch on one layer. This is a short circuit. |
| `copper_touching` | Copper objects that must be separate touch or overlap. |
| `power_stage.terminal_unconnected`, `power_stage.terminal_disconnected`, `power_stage.missing_zone`, `power_stage.unfilled_zone` | The copper that must supply a power pin is absent. |
| `backdrill_cuts_copper` | The backdrill removes a connection that the net needs. |
| `pincheck.wiring` | The pin map or the current path conflicts with the circuit. |
| `pin_voltage.definite_excess` | Each permitted input voltage is above the limit of the pin, so the part can fail at once. |
| `boot.wrong_level` | The pin selects the wrong boot state at reset release. |
| `passive_rating.voltage_exceeded`, `passive_rating.power_exceeded`, `passive_rating.current_exceeded` | The working voltage, power or current of a passive part is above its rated limit, so the part can fail. |
| `vmin.pin_undervoltage` | The supply at the pin is below the minimum of the part. |
| `channel_polarity_inversion`, `xsignal.polarity_swap` | P and N change places, so the receiver gets the opposite signal. |
| `referee.net_partition_changed`, `swap.not_permutation`, `swap.outside_contract`, `swap.crosses_groups`, `swap.role_changed`, `swap.channel_split`, `swap.channel_unequal`, `swap.shared_pin_moved`, `swap.pair_split`, `swap.polarity_reversed`, `swap.inverse_failed` | A pin is on an incorrect net, so the board is not the circuit of the schematic. |
| `referee.component_missing`, `referee.pad_missing` | A part or a pad of the circuit is absent. |
| `referee.footprint_mirrored`, `referee.pad_pose_mismatch` | The pads do not agree with the pins of the part, so the part cannot connect correctly. |
| `zone_missing` | The copper area of a net is absent. |
| `assembly.missing`, `position.missing` | The assembly files do not have the part, so nobody fits it. |
| `feedback.fail` | The feedback path or the output voltage does not meet the requirement. |
| `position.package`, `position.side` | The assembly files put an incorrect package or an incorrect side on the pads. |
| `interface_net_mismatch`, `impossible_drill_span`, `overlapping_drills`, `breakdown_v`, `pin_count_mismatch` | The HDI drill buildup, dielectric withstand voltage or BOM pin count prevents a working or manufacturable board. |
| `backpower.abs_max_exceeded`, `backpower.drive_low_short`, `boot.strap` | A back-powered pin exceeds its absolute maximum rating, drives into an active short or violates its reset boot-strap polarity. |

### The circuit can be unreliable

The circuit can operate, but production, heat, noise or time can stop it. A check without a result is also here if it looks for such a fault.

| Codes of this group | Reason |
| --- | --- |
| `rf.unswitched_antenna_tee`, `rf.open_stub_band_notch`, `rf.switch_connector_reversed` | The feed can send power to the wrong antenna or block the signal. |
| `rf.feedline_exceeds_coax_breakeven`, `rf.unqualified_cable_model`, `rf.near_ddr`, `rf.near_usb3`, `rf.near_inductor` | Loss or noise can reduce the radio range. The cable data can also be insufficient. |
| `insulation.clearance-low`, `insulation.creepage-low`, `insulation.inner-clearance-low` | The air gap or surface path between two voltage domains is too small, so a voltage peak or tracking can cross it. |
| `insulation.interlayer-clearance-low`, `insulation.dielectric-field-high` | The distance between copper layers is too small or the field exceeds the specified limit. |
| `protection_bypass_path` | A fault current has a path around the protection switch. |
| `ground_join.extra` | An extra or unpermitted connection joins two separate ground nets. |
| `drc_violation`, `copper_spacing_violation`, `clearance_violation` | Copper of two nets is too close, so a small production error makes a short circuit. |
| `via_to_copper`, `via_to_via`, `pth_to_copper_inner`, `pth_to_copper_outer`, `pth_to_hole`, `npth_to_copper` | Copper is too near a hole. A small drill error can make a short circuit or cut the copper. |
| `copper_to_board_edge`, `mounting_hole_clearance`, `hole-head-clear` | The edge tool, a screw or its head can touch the copper. |
| `solder_mask_hazard` | Solder can join two nets, because the solder mask between them is too narrow or absent. |
| `fragile_sliver_connection`, `below_min_track_width` | The copper is too narrow, so production can break the connection. |
| `below_min_pth_annular_ring`, `below_min_surface_pad_width`, `below_min_via_annular_ring`, `below_min_via_pad`, `below_min_via_drill`, `below_min_plated_slot_width`, `below_min_plated_slot_length_ratio`, `preflight.annular`, `min_drill`, `fab-rules.min-drill`, `fab-rules.max-drill-aspect` | The ring, the plating, the pad width or the slot geometry of the feature can be bad, so the connection can open later. |
| `supply.unsupported_memory` | An unsupported memory effect can change the result after an event. |
| `boot.indeterminate` | The pin has no guaranteed logic state during the sample. |
| `pincheck.wrong_mate` | The plug can make contact in an incorrect position. |
| `pincheck.order` | Ground can close too late or open too early. |
| `pincheck.capacitance` | The effective capacitance is outside the specified limits. |
| `pincheck.unassessed` | The check lacks valid input data. |
| `pin_voltage.possible_excess` | A part of the permitted input range is above the limit of the pin. |
| `passive_rating.voltage_margin`, `passive_rating.power_margin`, `passive_rating.current_margin` | A passive part operates within its absolute limit, but above the stated margin. |
| `MisplacedPin1Marker`, `MissingPin1Marker`, `HiddenPin1Marker`, `PolarityLabelMismatch` | A person can fit the part or the plug in the wrong direction. |
| `position.rotation`, `position.x`, `position.y`, `position.duplicate`, `position.extra`, `position.excluded` | The machine can put the part at an incorrect position or angle. |
| `assembly.fit`, `assembly.alternate`, `assembly.duplicate`, `assembly.extra`, `assembly.quantity` | The parts list and the board disagree, so an incorrect part can be on the board. |
| `converter-review.no-ceramic-input-capacitor`, `converter-review.input-capacitor-too-far` | The input current of the converter makes voltage peaks at its input pin. |
| `decoupling-review.net-uncoupled`, `net_uncoupled`, `decoupling-review.decoupling-too-far`, `decoupling_too_far` | The supply at the pin falls when the part switches quickly. |
| `copper_current`, `dc.via_barrel_current`, `dc.pth_barrel_current`, `vmin.power_track_ampacity`, `vmin.series_pour_neck`, `vmin.via_cluster_ampacity`, `series_track_neck`, `split_pour_bridge`, `pour_constriction`, `power_stage.neck_too_narrow`, `power_stage.transfer_via_shortfall`, `power_stage.load_via_exceeded`, `part_thermal` | The copper or the part becomes too hot, or the voltage loss is too large. |
| `vmin.kelvin_sense_resistance`, `SenseTapViolation`, `QuietZoneViolation`, `electrical-intent.kelvin-sense-tap` | The measured voltage or current has an error, so the regulation is not correct. |
| `GateLoopHazard`, `copper-overlap.capacitance-exceeded`, `electrical-intent.gate-return-loop`, `electrical-intent.commutation-loop`, `electrical-intent.power-stage-bridge`, `electrical-intent.thermal-dc-signoff` | The switch stage can have voltage peaks, incorrect switching or too much heat. |
| `channel_esd_pad_disconnected` | The protection part or the test pad has no effect. |
| `pad.ground_cut_missing`, `pad.ground_cut_oversized`, `pad.ground_cut_asymmetric` | The reference plane under a wide differential pad can change the impedance or cause common-mode noise. |
| `no_reference_copper`, `channel_reference_plane_gap`, `reference_copper_gap`, `plane_net_split`, `split_reference_plane`, `channel_split_reference_plane`, `plane_void`, `merged_plane_antipad_slot`, `si.return-via-proximity`, `missing_return_via`, `si.plane-edge-proximity`, `si.board-edge-proximity`, `si.foreign-region-crossing` | The return current has a long path or enters another functional area, so there is more noise and radiation. A foreign region crossing is a review point and not an error. |
| `impedance`, `impedance_step`, `termination`, `parallel_run`, `return_split`, `via_stub`, `uncoupled`, `skew`, `unassessed` | A signal can reach the receiver late or with too much distortion. An incomplete screen cannot exclude these risks. |
| `si.impedance-deviation`, `impedance_out_of_band`, `trunk_width_violation`, `breakout_length_exceeded`, `narrow_leg_layer_forbidden`, `narrow_leg_share_exceeded`, `uncoupled_run_exceeded`, `uncoupled_total_exceeded`, `uncompensated_uncoupled_launch`, `channel_esd_stub_exceeded`, `stub_length`, `stub_span` | The impedance changes along the signal, so there are reflections at high data rates. |
| `parallel-run.length-exceeded`, `parallel-run.coupling-exceeded`, `parallel-run.unassessed` | Two nets run together for too long or with high coupling, or the stackup data is absent for a coupling limit. |
| `emc.clock-plane-split`, `emc.return-path-discontinuity`, `emc.switching-loop-area`, `emc.harmonic-band-exposure`, `emc.edge-radiation-perimeter`, `emc.slot-antenna-resonance`, `emc.io-esd-distance`, `emc.crosstalk-coupling`, `emc.via-stub-resonance`, `emc.ground-join-risk`, `emc.unassessed` | Pre-compliance EMC geometry screening found a radiator, a distant ESD filter, an aggregated return-path hazard or missing clock or switching timing inputs. This screening does not replace chamber testing. |
| `channel_delay_skew_exceeded`, `channel_length_skew_exceeded`, `channel_barrel_skew_exceeded`, `delay_skew_exceeded`, `length_skew_exceeded`, `channel_via_asymmetry`, `unpermitted_via_transition`, `xsignal.ambiguous_branch`, `xsignal.length_out_of_range`, `xsignal.delay_out_of_range`, `xsignal.group_skew_exceeded`, `xsignal.intra_pair_skew_exceeded`, `xsignal.unassessed` | The signals do not arrive within their path, delay or skew budget, or the path cannot be measured cleanly. |
| `orphan_stub`, `dangling_via`, `pour_intrusion` | Copper has a free end or cuts a power area. The net can get noise or a longer return path. |
| `via_in_pad`, `via_in_pad_not_permitted`, `via_protection_dropped`, `solder-heat-near` | A solder joint can be bad, because solder or heat goes away from it. |
| `pdn.three_term_via_starved`, `pdn.three_term_non_through_plane`, `pdn.three_term_dc_current_exceeded`, `pdn.three_term_ir_drop_exceeded` | Check the ground paths, the line copper and the DC limits of the feedthrough capacitor. |
| `thermal.unnecessary_via_relief` | Thermal relief on a via that needs no solder increases thermal resistance. |
| `capacitor-stress` | Bending at a break line, a screw hole or a connector can crack a ceramic capacitor. This is a stress risk, not a failure rate. |
| `courtyard_overlap`, `referee.courtyard_overlap`, `cutout_collision`, `cutout_overlap`, `keepout_collision`, `keepout_overlap`, `footprint_keepout_collision`, `outside_board_outline`, `out_of_bounds`, `locked_part_moved`, `referee.locked_part_moved`, `placement_legality`, `missing_copper`, `connector.mating_face_blocked`, `referee.assembly_side_violation` | The part or block possibly does not fit on the board or in its product. |
| `via_diameter_too_small`, `via_drill_too_small`, `forbidden_drill_pair`, `forbidden_layer_jump`, `microvia_stack_depth`, `microvia_stack_forbidden`, `microvia_stagger`, `backdrill_forbidden`, `invalid_backdrill`, `invalid_span`, `invalid_rule`, `invalid_padstack` | The via does not obey the rules of the stackup, so its connection can be bad. |
| `rf_power.spiral_plane_inductance_collapse` | A solid plane under a spiral can decrease its inductance. |
| `power_stage.priority_order`, `zone_extra`, `layers_dropped`, `layers_changed`, `outline_changed`, `filled_area_drift`, `pad_contact_drift`, `connect_pads_changed`, `priority_changed`, `settings_changed`, `referee.zone_semantic_drift` | A copper area is not the area of the reference. A pin can have less copper than the design needs. |
| `referee.component_extra`, `referee.duplicate_reference`, `referee.pad_extra`, `referee.pad_layers`, `referee.pad_drill`, `referee.pad_plating`, `referee.pad_shape`, `referee.pad_size`, `referee.pad_corner_radius`, `referee.copper_layer_count`, `referee.outline_changed`, `referee.cutout_changed`, `referee.eco_invalid` | The board is different from its reference board, and the effect is not known. |
| `pin_voltage.drive_path_incomplete`, `pin_voltage.drive_state_unknown`, `pin_voltage.input_bounds_missing`, `pin_voltage.limit_missing`, `pin_voltage.limit_source_missing`, `pin_voltage.part_not_fitted`, `pin_voltage.pull_up_load_unknown`, `pin_voltage.reference_missing`, `pin_voltage.supply_bounds_missing`, `pin_voltage.supply_pin_missing`, `pin_voltage.unassessed`, `passive_rating.unknown`, `insulation.input-missing`, `insulation.not-measured`, `insulation.record-conflict`, `insulation.unqualified-coating`, `copper-overlap.stackup-missing`, `copper-overlap.not-measured`, `protection_unassessed`, `ground_join.unassessed` | The check has no result, so a voltage, protection or ground-join fault can stay on the board. |
| `thermal_contact.gap_blocked`, `thermal_contact.zero_overlap`, `thermal_contact.partial_overlap`, `thermal_contact.unconfirmed`, `thermal_contact.uncertain_geometry`, `thermal_contact.curve_extrapolated`, `thermal_contact.airflow_deferred`, `thermal_contact.lumped_chassis_limit`, `thermal_contact.invalid_parameter`, `thermal_contact.invalid_units`, `thermal_contact.missing_target`, `thermal_dc_solver` | The heat path is bad or not known, so a part can become too hot. |
| `assembly.unassessed`, `position.unassessed`, `pin.missing_number`, `swap.pad_ambiguous`, `swap.pad_missing`, `unsupported_custom_rule` | The check has no result, so an incorrect part, pin, position or connection can stay on the board. |
| `preflight.fuse-copper-damage` | The fault current can damage the copper before the fuse clears. |
| `preflight.footprint-process-limit` | The pad or via does not meet an assembly rule. |
| `preflight.unassessed` | The data do not establish the fault order or the pad result. |
| `feedback.unknown` | The data cannot show that the regulator supplies the correct voltage. |
| `preflight.unconnected-pin`, `preflight.parity`, `preflight.unmatched-netclass-pattern`, `preflight.unmatched-dru-selector`, `preflight.dsn-clearance-override`, `rule_coverage.shadowed-netclass-pattern`, `dru.fab_profile_layer_mismatch`, `dru.fab_profile_unknown`, `dru.fab_profile_unsupported_layers` | A rule or a net does not apply where the designer expects it, so the checks can miss a fault. |
| `input.fills`, `input.geometry`, `input.invalid`, `invalid_manifest`, `missing_data`, `input.locks`, `input.materials`, `input.nets`, `input.read`, `input.spans`, `input.units`, `preflight.outline`, `preflight.pad-count`, `preflight.rules`, `preflight.stack`, `verify.input`, `verdict.board_digest_mismatch`, `operation.failed`, `output.clearance_broken`, `output.write`, `ses.clearance_broken`, `ses.inspection_only`, `ses.invalid_identifier`, `ses.lossy_mapping`, `ses.parse_error`, `ses.stale_supplement`, `ses.unsupported_constraint`, `ses.unsupported_via`, `ses.import_parse_error`, `ses.import_dropped_section`, `ses.import_unsupported_wire`, `ses.import_unsupported_via`, `ses.import_unsupported_resolution`, `ses.import_invalid_identifier` | The program stopped or did not use a part of the input. The state of the board is not known. |
| `asymmetric_stackup`, `invalid_buildup`, `incomplete_stackup`, `incomplete_profile`, `invalid_via_geometry`, `vippo_cap`, `stagger_pitch`, `unknown_via_override`, `floor_depth_mm`, `power_w_per_mm2`, `missing_boundary`, `pad.identity`, `pad.layer`, `pad.layers`, `pad.shape`, `pad.thermal`, `pad.opening`, `edge`, `library` | HDI buildup, cavity, embedded passive, thermal boundary or fabrication padstack defects can cause lamination, assembly or field failures. |
| `assembly.solid_pad_unsolderable`, `backpower.bus_held_low`, `backpower.clamp`, `backpower.discharge_leak`, `backpower.reset_hold_prevented`, `backpower.unassessed`, `binding.unassessed`, `emc.esd_return_crosses_sensitive_ic`, `emc.shell_floating`, `emc.shell_rc_cap_overvoltage`, `emc.shell_single_tab`, `input.fuse`, `input.tvs`, `si.cmc_mode_conversion`, `si.cmc_third_harmonic`, `si.crosstalk_mv`, `si.esd_capacitance`, `si.esd_return_um`, `si.impedance_error_mohm`, `si.return_gap_um`, `si.skew_ps`, `si.snapback_latch`, `si.trio_impedance`, `si.trio_return`, `si.trio_skew`, `si.trio_spacing`, `si.usb4_redriver_last_before_port`, `si.usb4_retimer_limit`, `encrypted_pdf`, `invalid_pdf`, `pdf_limit_exceeded`, `truncated_pdf`, `unsupported_pdf` | Multi-domain back-powering, ESD shell grounding, high-speed channel/C-PHY reach, SI review rules, solderability, input protection rules or local datasheet PDF extraction found a reliability hazard or incomplete evidence. |
| `sleep.thermal_runaway`, `sleep.budget_exceeded`, `sleep.unassessed` | A diode can overheat, a rail draws too much sleep current or the check lacks data. |

### Quality or cost

The circuit does not need a change. The finding is about appearance, assembly, price or information.

| Codes of this group | Reason |
| --- | --- |
| `pin.open_output` | An output without a load does no damage. It can show a signal that the designer forgot. |
| `max_drill`, `fab-rules.max-drill`, `fab-rules.min-inside-radius`, `below_recommended_pth_annular_ring`, `below_recommended_pth_to_copper_outer`, `below_recommended_via_annular_ring`, `below_recommended_track_width`, `below_recommended_copper_spacing`, `below_recommended_mask_bridge`, `small_via_surcharge`, `filled_capped_via_required`, `via_protection_not_confirmed`, `via_protection_not_offered`, `via_protection_not_carried` | The supplier can ask for more money, more time or a different process, or the margin is below the recommended value. |
| `same_net_etch_sliver`, `acute_acid_trap`, `redundant_loop`, `soft_sliver_joint`, `awkward_pad_entry`, `long_off_grid_segment` | The copper is on one net and its connection is complete. The shape is not clean. |
| `silkscreen_hazard` | The text or a line on the board is not easy to read, or the supplier cuts it. |
| `hole-covered`, `tool.fixed`, `tool.before`, `tool.cycle`, `tool.unassessed` | The parts need a special order of assembly. |
| `courtyard_gap`, `edge_gap`, `rule_not_evaluated`, `referee.courtyard_deleted`, `referee.courtyard_shrunk`, `preflight.courtyard` | The space around a part is less than the rule or is not known. The parts do not touch. |
| `unmodeled_package_delay`, `xsignal.missing_component_delay` | This is information about missing package or series-component delay data. |
| `rule_coverage.unused-net-class`, `preflight.editor-lock` | The rule or the file has no effect on the copper. |
| `placement.part_rule_violation`, `placement.utilization_refuse`, `placement.utilization_warn`, `preflight.utilisation`, `floorplan`, `hard_fence_violation`, `overfull_hard_fence`, `contradictory_hard_fences`, `member_too_large_for_fence`, `fixed_part_fence_conflict`, `fence_outside_outline`, `unresolved_ref`, `ambiguous_ref`, `unresolved_group`, `unresolved_glob`, `unresolved_sheet`, `no_board_outline`, `invalid_channel_array` | The placer cannot obey an instruction of the floorplan. The circuit does not need the instruction. |
| `clearance_board_edge`, `clearance_foreign_pad`, `clearance_foreign_track`, `clearance_foreign_via`, `clearance_foreign_zone`, `clearance_graphic_copper`, `clearance_hole`, `clearance_keepout`, `too_short`, `filter_ratio`, `invalid_geometry`, `existing_teardrop`, `disabled` | The program did not add a teardrop. The connection is complete without it. |
| `board-probe.location`, `diff_pair`, `net_class`, `net_name`, `npth_pad`, `pth_pad`, `pad`, `via`, `tee`, `width_change`, `power`, `sense` | This is a name for an object or for a selector. It is not a fault. |
| `no_microvias` | The HDI lamination check ran on a board with no laser microvias; standard fabrication rules apply instead. |

## Troubleshooting

Start with the symptom. Work on a copy of the project. Keep the original board and rules.

- [Open connection](troubleshooting/open-connection.md)
- [Blocked pad entry](troubleshooting/blocked-pad-entry.md)
- [No route](troubleshooting/no-route.md)
- [More DRC errors](troubleshooting/more-drc-errors.md)
- [Rule not supported](troubleshooting/rule-not-supported.md)
- [Zone conflict](troubleshooting/zone-conflict.md)
- [Changed nets after import](troubleshooting/changed-nets-after-import.md)

If you have a code, select it in the [code table](#finding-and-refusal-codes).
The link gives the nearest symptom. Use the correction in the row for the specific check.
An audit finding alone does not mean that KiCad found a DRC error.

The first table of findings in the HTML report links to the advice in the report.
It works offline. When the command line prints a code on standard error, it includes the web address.
A spelling hint stays on one line. If its code appears only in JSON, use the code table.
The SVG page gives the path in the repository. The JSON fields stay the same.

## Finding and refusal codes

Find the name from the report in the first column. Use the reported net, layer,
location and limit to check the cause. After a change, refill the zones and run
the audit and KiCad DRC again. Check connectivity before you remove copper.
The table has the values of the `code`, `finding_code`, `rule_id`, `refusal_code`
and `error_code` fields. It also has the `kind` or `class` of a finding. A `reason`
or `status` field is an explanation and has no row.

| Code | Meaning | What the check measures | Usual correction |
| --- | --- | --- | --- |
| [`SenseTapViolation`](troubleshooting/open-connection.md) | The sense pin has no permitted connection to the load. | The first junction on the load copper, the distance to the permitted pad and the tap radius. | Connect the sense trace directly to a permitted pad. Keep it clear of the other load pads. |
| [`QuietZoneViolation`](troubleshooting/more-drc-errors.md) | Sense copper is too close to switch copper. | The edge clearance on the specified layers and the minimum clearance. | Move the sense trace or via outside the quiet zone. |
| [`pincheck.wiring`](troubleshooting/more-drc-errors.md) | The pin map or the current path conflicts with the circuit. | Physical pin names, fixed pairs or the diode voltage. | Check the pin numbers against the part drawing. |
| [`pincheck.wrong_mate`](troubleshooting/more-drc-errors.md) | The plug can make contact in an incorrect position. | Socket, orientation, offset and contact pairs. | Add a key or change the interface. |
| [`pincheck.order`](troubleshooting/more-drc-errors.md) | Ground can close too late or open too early. | The contact pair and its minimum margin at one tilt. | Increase the ground contact reach. |
| [`pincheck.capacitance`](troubleshooting/more-drc-errors.md) | The effective capacitance is outside the specified limits. | The bias curve or the crystal load calculation. | Check the part data and the circuit limits. |
| [`pincheck.unassessed`](troubleshooting/rule-not-supported.md) | The check lacks valid input data. | The affected pins or part and the missing data. | Supply the missing data before you use the result. |
| [`pin_voltage.definite_excess`](troubleshooting/more-drc-errors.md) | All of the declared input range is above the limit. | Lowest input against the limit at the highest local supply, in microvolts. | Change the drive path or the power sequence, or add protection to the input. |
| [`supply.unsupported_memory`](troubleshooting/rule-not-supported.md) | The model specifies an unsupported memory effect. | The event, latch or model field. | Use Boolean latches only if they fully describe the effect. |
| [`boot.wrong_level`](troubleshooting/more-drc-errors.md) | The boot state is incorrect. | The full input interval against VIL and VIH. | Correct the pulls or the drive at reset release. |
| [`boot.indeterminate`](troubleshooting/rule-not-supported.md) | The boot state is uncertain. | The sample interval, supply, fitted paths and voltage bounds. | Check the reason and supply the missing data or correct the circuit. |
| [`pin_voltage.possible_excess`](troubleshooting/more-drc-errors.md) | Part of the declared input range is above the limit. | Highest input against the limit at the lowest local supply, in microvolts. | Get tighter bounds for this state or reduce the input voltage. |
| [`pin_voltage.unassessed`](troubleshooting/rule-not-supported.md) | The check lacks data for a verdict. | Fields of the check. The message gives each reason. | Supply the data in the reasons and repeat the check. |
| [`pin_voltage.drive_path_incomplete`](troubleshooting/open-connection.md) | The path, its source or the pull-up resistor is missing. | The `drive` fields. | Specify the complete path to the input. |
| [`pin_voltage.drive_state_unknown`](troubleshooting/rule-not-supported.md) | The state of the source is unknown. | The `drive.state` field. | Find the state of the source for this power state. |
| [`pin_voltage.pull_up_load_unknown`](troubleshooting/rule-not-supported.md) | The load on a pull-up is unknown. | The `drive.load` field. | Calculate the input bounds with the load. Then set `load` to `included`. |
| [`pin_voltage.input_bounds_missing`](troubleshooting/rule-not-supported.md) | An input voltage bound is missing. | The `min_uv` and `max_uv` fields of `input`. | Supply both bounds, also for an inactive source. |
| [`pin_voltage.supply_pin_missing`](troubleshooting/rule-not-supported.md) | The local supply pin is missing. | The `supply` field. | Specify the supply pin of the part. |
| [`pin_voltage.supply_bounds_missing`](troubleshooting/rule-not-supported.md) | A local supply voltage bound is missing. | The `min_uv` and `max_uv` fields of `supply`. | Supply both bounds, also for a supply that is off. |
| [`pin_voltage.reference_missing`](troubleshooting/rule-not-supported.md) | The common reference pin is missing. | The `reference` field. | Specify the pad that is the reference for all voltages of the check. |
| [`pin_voltage.limit_missing`](troubleshooting/rule-not-supported.md) | One of the two limits is missing. | The `uv` fields of `maximum` and `above_supply`. | Get both limits from the data for the part. |
| [`pin_voltage.limit_source_missing`](troubleshooting/rule-not-supported.md) | A limit has no source. | The `source` fields of `maximum` and `above_supply`. | Name the document and table for each limit. |
| [`pin_voltage.part_not_fitted`](troubleshooting/rule-not-supported.md) | The input, supply, source or pull-up part is not fitted. | DNP flag of each part. | Check the assembly variant or specify the fitted path. |
| [`pin.open_input`](troubleshooting/open-connection.md) | An input pin or a power input pin of a fitted part has no connection. | Pin type and net of each pad: the pin is alone on its net or has no net, and has no no-connect mark. | Connect the pin. If the data sheet lets the pin stay open, add a no-connect mark in the schematic and update the board. |
| [`pin.open_output`](troubleshooting/open-connection.md) | A pin that can drive has no connection. This is a note. | Pin type and net of each pad, as for `pin.open_input`. | Make sure that the design does not use the pin. Then add a no-connect mark. |
| [`pin.missing_number`](troubleshooting/open-connection.md) | A typed copper pad has no pin number. | Pad number of each typed copper pad on a fitted part. | Add the pin number in the footprint or schematic and update the board. |
| [`protection_bypass_path`](troubleshooting/more-drc-errors.md) | A path around the protection switch stays closed. | Copper contacts and declared part paths with the switch paths open. | Remove the bypass, or route the connection only through the switch. |
| [`protection_open_normal_path`](troubleshooting/open-connection.md) | A required connection is open in normal operation. | Copper contacts and declared part paths with the switch paths closed. | Complete the route, or correct the pin map. |
| [`protection_unassessed`](troubleshooting/rule-not-supported.md) | The data cannot prove a pass or a failure. | Pin maps, part entries, zone fills and copper shapes on the possible path. | Supply the data in the reason. Then run the audit again. |
| [`preflight.fuse-copper-damage`](troubleshooting/more-drc-errors.md) | The copper fails first. | Fuse clearing and copper damage bands in A²s for the specified current and temperature ranges. | Check the limiting feature and the fuse curve. |
| [`preflight.pad-conflict`](troubleshooting/changed-nets-after-import.md) | The exposed pad has the wrong net or connection state. | Specified pad function and actual board net. | Check the part data before you change the connection. |
| [`preflight.footprint-process-limit`](troubleshooting/more-drc-errors.md) | A pad or via fails an assembly check. | Paste coverage, via fill and cap, escape clearance or mask dam width after registration. | Check the first assembly limit against the fabrication order. |
| [`preflight.unassessed`](troubleshooting/rule-not-supported.md) | The check cannot give a result. | Curve range, overlap, pad function or process data. | Supply the missing data. Use curves that cover the full fault range. |
| [`ground_join.missing`](troubleshooting/open-connection.md) | Fewer permitted joins than expected connect two separate ground nets. | Count of fitted permitted joins across each assembly variant against `expected_count`. | Fit or add the permitted join part or net tie between the two ground nets. |
| [`ground_join.extra`](troubleshooting/more-drc-errors.md) | An extra, unpermitted or direct-copper join connects two separate ground nets. | Detected joins, part kinds, impedance limits and copper contacts against `permitted_joins`. | Remove the extra join or copper short, or update `permitted_joins` in the plan. |
| [`ground_join.unassessed`](troubleshooting/rule-not-supported.md) | The check lacks complete data to verify the ground joins. | Declared ground nets, part references and certainty of copper contacts on possible joins. | Fix the missing ground net, duplicate reference or unknown copper shape and run the audit again. |
| [`position.unassessed`](troubleshooting/rule-not-supported.md) | The check lacks reliable data. | Profile, board identity, reference and CSV fields. | Supply all conventions and correct the source data. |
| [`position.missing`](troubleshooting/more-drc-errors.md) | An expected reference is absent. | Assembly list after all filters. | Check the variant and export filters. |
| [`position.extra`](troubleshooting/more-drc-errors.md) | The board lacks this reference. | CSV reference. | Check the board revision. |
| [`position.duplicate`](troubleshooting/more-drc-errors.md) | The file repeats a reference. | CSV row and reference. | Remove the duplicate row. |
| [`position.excluded`](troubleshooting/more-drc-errors.md) | The export contains an excluded part. | Position flag, DNP and profile filters. | Check the stated exclusion. |
| [`position.package`](troubleshooting/more-drc-errors.md) | The package differs. | Footprint name without the library prefix. | Check the part and variant. |
| [`position.side`](troubleshooting/more-drc-errors.md) | The board side differs. | Top or bottom copper layer. | Check the footprint side. |
| [`position.x`](troubleshooting/more-drc-errors.md) | The X error exceeds the limit. | Anchor X in mm. | Check units, origin and bottom X convention. |
| [`position.y`](troubleshooting/more-drc-errors.md) | The Y error exceeds the limit. | Anchor Y in mm. | Check units and origin. |
| [`position.rotation`](troubleshooting/more-drc-errors.md) | The angle error exceeds the limit. | Shortest angular difference in degrees. | Check the footprint rotation. |
| [`thermal_contact.unconfirmed`](troubleshooting/rule-not-supported.md) | A heatsink or chassis contact is not mechanically confirmed. | Contact `confirmed` flag in `ThermalContactSpec`. | Confirm the mechanical mount and set `confirmed` to `true`, or leave the contact at zero cooling credit. |
| [`thermal_contact.gap_blocked`](troubleshooting/more-drc-errors.md) | A heatsink or chassis contact is blocked or has an unfilled air gap. | Contact `blocked` flag, `gap_mm`, `gap_filled_by_tim`, and `tim_thickness_mm`. | Remove the gap obstruction or specify a confirmed TIM pad at least as thick as `gap_mm`. |
| [`thermal_contact.zero_overlap`](troubleshooting/more-drc-errors.md) | A heatsink or chassis contact has zero declared or in-board overlap area. | Declared `overlap_area_mm2` and geometric overlap with active board copper. | Specify a positive overlap area that intersects the target board face or component case. |
| [`thermal_contact.partial_overlap`](troubleshooting/more-drc-errors.md) | A contact covers only part of the component case or board region. | Ratio of declared overlap area to total package case or active board region area. | Verify the partial pad geometry; convection and radiation remain active only on the uncovered area. |
| [`thermal_contact.uncertain_geometry`](troubleshooting/rule-not-supported.md) | A contact has uncertain mounting geometry or extends past the target area. | Explicit `uncertain_geometry` flag and declared area against active board or case area. | Measure the actual pad footprint and confirm that the contact stays inside the board outline. |
| [`thermal_contact.curve_extrapolated`](troubleshooting/rule-not-supported.md) | A shared heatsink heat load lies outside the rated curve range. | Solved sink heat flow against the minimum and maximum rated power points `[Q_min, Q_max]`. | Supply rated `R_sa(Q)` data covering the operating power; the solver clamps `R_sa` to the nearest endpoint. |
| [`thermal_contact.lumped_chassis_limit`](troubleshooting/rule-not-supported.md) | A chassis sink uses one isothermal node without wall spreading gradients. | Sink kind set to `LumpedChassis`. | Treat the chassis temperature as a lumped estimate and verify enclosure wall gradients separately. |
| [`thermal_contact.invalid_units`](troubleshooting/rule-not-supported.md) | A sink or contact declares an unsupported unit string. | Unit declarations against `W`, `K/W` (`C/W`), `C`, `mm`, `W/(m*K)` (`W/mK`), and `mm2` (`mm^2`). | Convert all contact and heatsink inputs to the required SI and board units. |
| [`thermal_contact.invalid_parameter`](troubleshooting/rule-not-supported.md) | A sink or contact specifies an invalid numerical, layer, or identifier value. | Finite positive resistance, thickness, conductivity, area, strictly increasing curve power, outer layer, and unique IDs. | Correct the reported sink or contact parameter before running the thermal solver. |
| [`thermal_contact.airflow_deferred`](troubleshooting/rule-not-supported.md) | A heatsink specification requests non-zero forced airflow velocity. | Sink `airflow_m_per_s` against zero for natural-convection curves. | Set `airflow_m_per_s` to `0.0` for natural convection; forced-airflow curves are deferred to Plan Item 154. |
| [`thermal_contact.missing_target`](troubleshooting/rule-not-supported.md) | A contact references an unknown sink ID or a component without a case node. | Contact `sink_id` and `part_ref` against declared sinks and packages with `theta_jb` and `theta_jc`. | Define the referenced sink ID and supply both `theta_jb` and `theta_jc` for `CaseTop` contacts. |
| [`tool.before`](troubleshooting/more-drc-errors.md) | Install the target first. | Signed gap to the other part and the required gap in µm. | Install the target before the other part. |
| [`tool.fixed`](troubleshooting/more-drc-errors.md) | A fixed body blocks the tool. | Signed gap to the fixed body and the required gap in µm. | Check the tool dimensions and fixed body. |
| [`tool.cycle`](troubleshooting/more-drc-errors.md) | The order contains a cycle. | A closed sequence of constraints. | Check the specified order and tool radius. |
| [`tool.unassessed`](troubleshooting/rule-not-supported.md) | The check lacks reliable data. | Part identity, side, body dimensions and tool parameters. | Supply unique references and complete dimensions. |
| [`assembly.unassessed`](troubleshooting/rule-not-supported.md) | Evidence is missing or ambiguous. | Identity, fields, references and CSV structure. | Supply the missing data or correct the ambiguity. |
| [`feedback.fail`](troubleshooting/more-drc-errors.md) | The circuit or the voltage is incorrect. | Pins, nets and output limits. | Check the links and the divider values. |
| [`feedback.unknown`](troubleshooting/rule-not-supported.md) | The check has insufficient data or no applicable equation. | Part numbers, sources and limits. | Check the selected variant and the data sheet. |
| [`assembly.duplicate`](troubleshooting/more-drc-errors.md) | A reference occurs more than once. | All references after range expansion. | Remove the duplicate from the BOM. |
| [`assembly.quantity`](troubleshooting/more-drc-errors.md) | The quantity is incorrect. | Reference count for the row. | Correct the group or quantity. |
| [`assembly.missing`](troubleshooting/more-drc-errors.md) | A part is absent from the BOM. | Board references after the export filters. | Check the variant and export the BOM again. |
| [`assembly.extra`](troubleshooting/more-drc-errors.md) | The BOM has an unexpected part. | Unknown or excluded references. | Check the export filters and board revision. |
| [`assembly.alternate`](troubleshooting/more-drc-errors.md) | The part data differs. | Value, footprint and MPN for the reference. | Check the alternate part and update the board. |
| [`assembly.fit`](troubleshooting/more-drc-errors.md) | The DNP flags differ. | The DNP column and the effective fit state. | Check the variant overrides. |
| [`input.read`](troubleshooting/no-route.md) | HyperRoute could not read an input. | File access and the read result for the specified object. | Check the path, file and read permissions. |
| [`input.invalid`](troubleshooting/no-route.md) | HyperRoute read the input but could not use its contents. | The reader or input check rejected the data. | Use the message to correct the file format or data. |
| [`operation.failed`](troubleshooting/no-route.md) | A processing step failed. | The result of the specified operation or its internal check. | Read the message. Correct the cause and run the operation again. |
| [`output.clearance_broken`](troubleshooting/more-drc-errors.md) | Coordinate rounding or arc serialization in the output format breaks a required copper clearance. | Exact source clearance against exact serialized clearance for each foreign-net copper pair. | Increase the copper clearance margin or write a higher-precision format such as `.kicad_pcb` or Gerber `4.6`. |
| [`output.write`](troubleshooting/no-route.md) | HyperRoute could not write an output. | The write result for the specified path. | Check the directory, write permissions and free space. Check `completed_outputs` before you use earlier files. |
| [`verify.input`](troubleshooting/changed-nets-after-import.md) | The candidate board failed the input integrity check before `--pcb-out` write-back. | Component references, copper layers, rigid pad poses, pad shapes and drills, courtyards, locks, outline, cutouts, net partitions and multilayer zone signatures against the reference board and any `--eco-in` swaps. | Read the `referee.*` findings on standard error. Correct the placement, swap file, zone definitions or board data and run the command again. |
| [`swap.pad_missing`](troubleshooting/changed-nets-after-import.md) | The board does not have a pad of the contract. | The reference and pad number of each contract entry. | Correct the reference or the pad number in the contract. |
| [`swap.pad_ambiguous`](troubleshooting/changed-nets-after-import.md) | A contract pad does not identify one net. | Two footprints with the same reference, or pads with the same number and different nets. | Give each footprint its own reference and correct the pad nets. |
| [`swap.not_permutation`](troubleshooting/changed-nets-after-import.md) | The moves lose a net or put two nets on one pad. | Each pad must give one net and receive one net. | Add the missing move or remove the duplicate move. |
| [`swap.outside_contract`](troubleshooting/changed-nets-after-import.md) | A move uses a pad that the contract does not list. | Each pad in the permutation file. | Remove the move. Add the pad to a group only if the circuit permits the swap. |
| [`swap.crosses_groups`](troubleshooting/changed-nets-after-import.md) | A move goes from one group to a different group. | The group of the two pads. | Keep the move in one group. |
| [`swap.channel_split`](troubleshooting/changed-nets-after-import.md) | The terminals of a channel do not go to the same channel. | The destination of each terminal. | Move all terminals of the channel together. |
| [`swap.channel_unequal`](troubleshooting/changed-nets-after-import.md) | A move exchanges channels that the contract does not mark as equal. | The `equal` flag and `class` of the source and destination channels. | Swap only channels that have `equal` set to `true` and the same `class`. |
| [`swap.shared_pin_moved`](troubleshooting/changed-nets-after-import.md) | A move touches a shared pin declared fixed in the contract. | Each move against the `shared_pins` list of the channel group. | Remove the move and keep all shared enable and supply pins in place. |
| [`swap.pair_split`](troubleshooting/changed-nets-after-import.md) | The two pins of a differential pair do not go to the same pair. | The destination of the positive and negative pins. | Move the two pins together. |
| [`swap.role_changed`](troubleshooting/changed-nets-after-import.md) | A net goes to a terminal with a different role. | The role of each terminal before and after the move. | Move each net to the terminal with the same role. |
| [`swap.polarity_reversed`](troubleshooting/changed-nets-after-import.md) | The positive and negative nets of a pair change places. | The role of the two pins before and after the move. | Keep the polarity. Permit a reversal in the contract only if the device can correct it. |
| [`swap.inverse_failed`](troubleshooting/changed-nets-after-import.md) | The inverse does not restore the netlist. | The net of each pad after the moves and the inverse. | Do not use the permutation. Report the fault with the input files. |
| [`input.units`](troubleshooting/rule-not-supported.md) | The board units or coordinate precision are missing or invalid. | Unit declaration and positive finite resolution for the input format. | Specify a supported unit and valid resolution in the source export. |
| [`input.geometry`](troubleshooting/no-route.md) | The input contains unsupported, incomplete or out-of-range geometry. | Input version, required geometry streams, finite coordinates and supported primitive shapes. | Correct the reported object in the source tool and export the board again. |
| [`input.nets`](troubleshooting/changed-nets-after-import.md) | Net identities or pad net assignments are missing or unresolved. | Net table definitions and net references on pads and copper items. | Export a complete netlist or supply net identities before connectivity or routing. |
| [`input.spans`](troubleshooting/rule-not-supported.md) | Drill or via layer spans or plating data are missing or inconsistent. | Drill file presence, plating state, start and end layers, and hole size against pad diameter. | Supply complete drill spans and plating data, and ensure each pad exceeds its drill size. |
| [`input.locks`](troubleshooting/rule-not-supported.md) | The lock state of existing items is unknown or unsupported for routing. | Fixed or locked flags on components, tracks and vias. | Resolve unsupported lock records in the source board before routing. |
| [`input.fills`](troubleshooting/zone-conflict.md) | Actual copper pour fills are missing or unpoured. | Saved poured copper polygons for each non-keepout copper zone. | Refill all copper zones and save the board before connectivity or thermal checks. |
| [`input.materials`](troubleshooting/rule-not-supported.md) | Stackup dielectric or thermal material properties are missing or invalid. | Layer thicknesses and positive thermal conductivities required by thermal analysis. | Complete the stackup material thicknesses and thermal properties before thermal checks. |
| [`preflight.annular`](troubleshooting/more-drc-errors.md) | A plated hole has an invalid drill size or too little copper around it. | Positive drill diameter and ring width. A via must also meet the applicable minimum ring width. | Correct the drill size or increase the pad or via diameter. |
| [`preflight.courtyard`](troubleshooting/more-drc-errors.md) | A footprint has no courtyard on the component side. | Courtyard shapes on that side. | Add a closed courtyard on the correct layer. |
| [`preflight.editor-lock`](troubleshooting/no-route.md) | A KiCad editor lock file exists beside the board (`~<name>.kicad_pcb.lck`). | Presence of the lock file beside the `.kicad_pcb` path. | Close the board in KiCad and remove the lock file before writing. |
| [`preflight.outline`](troubleshooting/no-route.md) | The board outline gives a warning or has no usable area. | Outline warnings and board area after subtraction of cutouts. | Close the outline on `Edge.Cuts` and check the cutouts. |
| [`preflight.pad-count`](troubleshooting/changed-nets-after-import.md) | A footprint has no pads. | Number of pads in the footprint. | Check the footprint selection. Add the missing pads. |
| [`preflight.parity`](troubleshooting/changed-nets-after-import.md) | A net number occurs twice or a pad disagrees with the board net table. | Numeric net declarations and the net number and name on each assigned, numbered copper pad. | Remove duplicate declarations and correct the pad net assignments. |
| [`preflight.rules`](troubleshooting/rule-not-supported.md) | HyperRoute could not read a project or rule file, or a rule is invalid. | Errors when reading the project or compiling the custom rules. | Check the specified file and correct the rule in the message. |
| [`preflight.stack`](troubleshooting/rule-not-supported.md) | The copper layers or stackup are invalid. | An even count of at least two layers from `F.Cu` to `B.Cu`, matching stackup order and positive specified copper thicknesses. | Correct the layer list, order or thickness in Board Setup. |
| [`preflight.unconnected-pin`](troubleshooting/open-connection.md) | A numbered copper pad has no net. | The pad has no net name and no positive net number. | Check the pin in the schematic. Update the board if the pin needs a net. |
| [`preflight.utilisation`](troubleshooting/no-route.md) | The courtyards on one side need more area than the board has. | Sum of the footprint courtyard areas on that side against board area less cutouts. | Check the courtyard sizes. Move parts to the other side or increase the board area. |
| [`preflight.unmatched-dru-selector`](troubleshooting/rule-not-supported.md) | A selector in `.kicad_dru` matches no board net. | The check counts nets that match the specified name, class or differential pair before negation. | Check the selector and the full names of the proposed nets. |
| [`preflight.unmatched-netclass-pattern`](troubleshooting/rule-not-supported.md) | A pattern or assignment in `.kicad_pro` matches no board net. | The check compares the pattern or exact name with each board net. | Check the initial `/` and the sheet path against the proposed names. |
| [`preflight.dsn-clearance-override`](troubleshooting/rule-not-supported.md) | A footprint or pad has a local clearance override that a standard Specctra DSN cannot carry. | Local `(clearance ...)` value on each footprint and pad of the native `.kicad_pcb`. | Pass `--pcb-in` when you route a standard DSN, or export the DSN with `HR_PAD_V1` records. |
| [`rule_coverage.shadowed-netclass-pattern`](troubleshooting/rule-not-supported.md) | Earlier patterns match all nets of this pattern. | The check counts the nets that only the new pattern adds. | Check the earlier patterns before you remove a duplicate. |
| [`rule_coverage.unused-net-class`](troubleshooting/rule-not-supported.md) | No board net uses this class. | The check counts nets in each declared class except `Default`. | Check the class assignments and patterns in the project. |
| [`rf.unswitched_antenna_tee`](troubleshooting/more-drc-errors.md) | Two branches share one RF feed. | Check the junction degree and the power at each load. | Add an RF switch or a selector. |
| [`rf.open_stub_band_notch`](troubleshooting/more-drc-errors.md) | An open branch blocks part of the band. | Check the effective length and the frequency of the notch. | Disconnect the branch at the junction. |
| [`rf.switch_connector_reversed`](troubleshooting/more-drc-errors.md) | The plug disconnects the radio. | Compare the two pad nets with the connector drawing. | Connect the radio to the common contact. |
| [`rf.feedline_exceeds_coax_breakeven`](troubleshooting/more-drc-errors.md) | The trace loses more power than the jumper. | Compare the trace length with the break-even length. | Shorten the trace or use a coaxial jumper. |
| [`rf.unqualified_cable_model`](troubleshooting/more-drc-errors.md) | The cable data do not support this comparison. | Check the coefficients and frequency limits. | Supply valid loss data for this band. |
| [`rf.near_ddr`](troubleshooting/more-drc-errors.md) | The feed is near DDR circuits. | Check the DDR clearance area. | Move the feed away from the DDR circuits. |
| [`rf.near_usb3`](troubleshooting/more-drc-errors.md) | The feed is near a USB 3 port or line. | Check the USB 3 clearance area. | Move the feed away from the USB 3 circuit. |
| [`rf.near_inductor`](troubleshooting/more-drc-errors.md) | The feed is near an inductor. | Check the inductor clearance area. | Move the feed away from the inductor. |
| [`insulation.clearance-low`](troubleshooting/more-drc-errors.md) | Two voltage domains are too close through air. | Straight distance on one outer face in mm against `min_clearance_mm` of the record. | Move the copper apart, or correct the record if its value is wrong. |
| [`insulation.creepage-low`](troubleshooting/more-drc-errors.md) | The shortest surface path between two voltage domains is too short. | Shortest path along the outer board surface around qualifying slots, cutouts, unplated holes and board edges in mm against `min_creepage_mm` of the record. | Move the copper apart, add or widen an isolation slot to at least `min_slot_width_mm`, or correct the record if its value is wrong. |
| [`insulation.inner-clearance-low`](troubleshooting/more-drc-errors.md) | The inner-layer copper distance between two voltage domains is less than `min_inner_clearance_mm`. | Measured inner-layer distance against `min_inner_clearance_mm`. | Increase the inner-layer copper spacing between the two domains. |
| [`insulation.interlayer-clearance-low`](troubleshooting/more-drc-errors.md) | The 3D gap is too small. | Compare the measured distance with `min_interlayer_clearance_mm`. | Increase the gap between the features. |
| [`insulation.dielectric-field-high`](troubleshooting/more-drc-errors.md) | The peak voltage gives a field above the specified limit. | Compare the field with `max_dielectric_field_kv_per_mm`. | Check the peak voltage and the dielectric thickness. |
| [`insulation.input-missing`](troubleshooting/rule-not-supported.md) | The check lacks an input for this pair, so the result is unknown. | Record fields, hardware envelopes, potentials, `min_slot_width_mm` when an opening affects the surface path, and net patterns. | Supply the missing value, or correct the net pattern. |
| [`insulation.record-conflict`](troubleshooting/rule-not-supported.md) | Two records for one pair disagree or a net is in two domains, so the result is unknown. | Each field of the records except `supplied_by`, and the nets of each domain. | Find the correct record and remove the other one, or put the net in one domain. |
| [`insulation.not-measured`](troubleshooting/rule-not-supported.md) | The check cannot measure some copper or the board surface, so the result is unknown. | Copper without a measured shape, inner-layer or intermediate copper, or board surface geometry that the model does not cover against `min_clearance_mm` and `min_creepage_mm`. | Fill the zones and save the board. Supply the board outline and thickness, move the copper that the reason names, or measure the path with an independent tool. |
| [`insulation.unqualified-coating`](troubleshooting/rule-not-supported.md) | A record requests a reduced distance without a qualified coating construction or qualifying document. | Construction record (`outer_surface`, `inner_layer`, `coating_type`, `qualifying_document`) against `reduced_clearance_mm` and `reduced_creepage_mm`. | Supply a qualified coating construction and its qualifying document, or remove the reduced distance and meet the unreduced value. |
| [`copper-overlap.capacitance-exceeded`](troubleshooting/more-drc-errors.md) | The parallel-plate capacitance estimate between two nets on different layers exceeds the configured limit. | Unshielded cross-layer overlap area, stackup dielectric thickness and `epsilon_r` against `max_capacitance_pf` in pF. | Remove or cut back overlapping copper under the switching node or across the isolation barrier, move the trace to a different layer, or add an intermediate driven shield. |
| [`copper-overlap.stackup-missing`](troubleshooting/rule-not-supported.md) | The stackup lacks dielectric thickness or `epsilon_r` between overlapping layers, so the capacitance estimate is unknown. | Stackup copper layer order, dielectric plies, `thickness` and `epsilon_r` (>= 1.0) between each overlapping layer pair. | Enter the physical stackup thicknesses and `epsilon_r` values in Board Setup and save the board. |
| [`copper-overlap.not-measured`](troubleshooting/rule-not-supported.md) | Some copper on the net pair cannot be measured, or a declared net is absent from the board, so the capacitance estimate is unknown. | Presence of both nets on the board, saved zone fills on every copper layer of each zone, and supported pad, track, arc and via shapes. | Fill all zones and save the board, or correct the net name in the overlap specification. |
| [`net_name`](troubleshooting/rule-not-supported.md) | The selector specifies a net name. | The check compares the pattern with full board net names. | Check the sheet path and the net name. |
| [`net_class`](troubleshooting/rule-not-supported.md) | The selector specifies a net class. | The check compares the pattern with the classes of each board net. | Check the class name and the nets in that class. |
| [`diff_pair`](troubleshooting/rule-not-supported.md) | The selector specifies a differential pair. | The check compares the pattern with the pair name and the names of its two nets. | Check the pair name and the names of both nets. |
| [`orphan_stub`](troubleshooting/open-connection.md) | A track has a free end. | Length of the segment with the unconnected end. | Connect the end to its target or remove the unused segment. |
| [`redundant_loop`](troubleshooting/more-drc-errors.md) | A segment closes a loop on one net. | Length of the segment that closes the loop. | Check the current path. Remove the segment if the loop is unnecessary. |
| [`acute_acid_trap`](troubleshooting/more-drc-errors.md) | Two tracks form a sharp copper corner. | Angle at the junction in degrees against the minimum. | Change the approach angle or move the junction. |
| [`soft_sliver_joint`](troubleshooting/more-drc-errors.md) | A segment is very short or its end misses the centre line of another track. | Segment length or distance to the centre line against the applicable limit. | Remove the short segment or align the end with the centre line. |
| [`dangling_via`](troubleshooting/open-connection.md) | A via connects fewer than two layers. | Number of layers with a copper connection. | Connect the missing track or remove the unused via. |
| [`long_off_grid_segment`](troubleshooting/more-drc-errors.md) | A long track misses the grid or its direction is not a multiple of 45°. | End point offset from the grid or angular error in degrees. | Align the ends with the grid or change the track direction. |
| [`awkward_pad_entry`](troubleshooting/blocked-pad-entry.md) | A track enters an SMD pad at an angle or near a corner. | Angle from the pad axis and position of the entry point. | Route the track towards the pad centre along a pad axis. |
| [`HiddenPin1Marker`](troubleshooting/more-drc-errors.md) | The body or a solder pad hides the mark. | Mark position against the body and exposed pads. | Move the mark outside the body and clear of the pads. |
| [`MissingPin1Marker`](troubleshooting/more-drc-errors.md) | The part has no orientation mark. | Marks on the assembly side near the part. | Add a visible mark for pin 1 or the specified terminal. |
| [`MisplacedPin1Marker`](troubleshooting/more-drc-errors.md) | The mark does not identify the correct pin. | Distance from the mark to the target and other pins. | Move the mark closer to the correct pin. |
| [`PolarityLabelMismatch`](troubleshooting/more-drc-errors.md) | A connector label is incorrect or ambiguous. | Terminal polarity and the difference in distance to two pads on different nets (0.5 mm limit). | Check the nets and move the label to the correct terminal. |
| [`mounting_hole_clearance`](troubleshooting/more-drc-errors.md) | Copper is too close to a mounting hole. | Gap from the hole edge to the copper against the minimum. | Move the copper or increase the zone exclusion around the hole. |
| [`solder_mask_hazard`](troubleshooting/more-drc-errors.md) | An opening can expose other copper or the strip of mask between openings is too narrow. | Opening clearance or width of the mask strip against the minimum. | Adjust the openings or increase the copper spacing. |
| [`silkscreen_hazard`](troubleshooting/more-drc-errors.md) | A silkscreen mark or text is too close to a pad, under a part body, too small, too thin, or uses too many reading directions. | Gap to a pad, text height, line width, position against part bodies, or reading directions per side against the limits. | Move the mark or text away from pads and bodies, increase the text size or line width, or align the text to one or two reading directions. |
| [`pour_intrusion`](troubleshooting/zone-conflict.md) | A track, arc or via on another net enters a power or ground pour. | Length of the centerline inside the pour. A via or an overlap at the track edge alone gives zero length. | Move the copper clear of the pour. Refill the zone and check the return path. |
| [`plane_void`](troubleshooting/zone-conflict.md) | A track crosses a gap in its reference plane. | Length of the gap outside antipads against the minimum gap length. | Route over continuous reference copper or restore the fill. |
| [`pad.ground_cut_missing`](troubleshooting/zone-conflict.md) | A wide differential pad has reference copper under it. | Compare the pad width, trace width and dielectric height. | Check a pad-size cutout with a 3D solver before a board change. |
| [`pad.ground_cut_oversized`](troubleshooting/zone-conflict.md) | The plane cutout extends too far past the pads. | Compare the overhang with 0.20 mm. | Check a smaller cutout with a 3D solver. |
| [`pad.ground_cut_asymmetric`](troubleshooting/zone-conflict.md) | The cutout center differs from the pad or pair center. | Check the X and Y offsets. | Align the centers and check the return path. |
| [`plane_net_split`](troubleshooting/zone-conflict.md) | The reference net changes along a track. | Net names on each side and length of the gap, which can be zero. | Keep the track above one continuous reference net. |
| [`no_reference_copper`](troubleshooting/zone-conflict.md) | The selected reference layer has no filled reference polygon. | Reference layer and length of the affected segment. | Check the reference layer assignment and refill its zones. |
| [`net_uncoupled`](troubleshooting/open-connection.md) | An IC supply pin has no decoupling capacitor to ground. | Count of recognised capacitors on the supply net. | Check the capacitor connections and part data. Add a capacitor if necessary. |
| [`decoupling_too_far`](troubleshooting/more-drc-errors.md) | The nearest capacitor is too far from the supply pin. | Straight-line distance or routed length against the limit for the pin. | Move the capacitor closer or shorten the route. |
| [`min_drill`](troubleshooting/more-drc-errors.md) | A hole is too small. | Diameter or shorter slot dimension against the minimum. | Select a larger drill and check the annular ring. |
| [`max_drill`](troubleshooting/more-drc-errors.md) | A hole is too large. | Diameter or longer slot dimension against the maximum. | Check the fit and select a supported drill or fabrication process. |
| [`decoupling-review.net-uncoupled`](troubleshooting/open-connection.md) | Rule ID for `net_uncoupled`. | Capacitor count on the net. | Check for a capacitor from supply to ground. |
| [`decoupling-review.decoupling-too-far`](troubleshooting/more-drc-errors.md) | Rule ID for `decoupling_too_far`. | Pin to capacitor distance. | Shorten the path to the capacitor. |
| [`fab-rules.min-drill`](troubleshooting/more-drc-errors.md) | Rule ID for `min_drill`. | Smallest hole dimension. | Increase the drill size within the pad limits. |
| [`fab-rules.max-drill`](troubleshooting/more-drc-errors.md) | Rule ID for `max_drill`. | Largest hole dimension. | Check the required hole size with the fabricator. |
| [`fab-rules.max-drill-aspect`](troubleshooting/more-drc-errors.md) | A hole is too deep for its diameter. | Drill depth divided by the finished diameter against the maximum ratio. For a slot, use the smaller dimension. | Increase the drill diameter or reduce the drill span. Check the annular ring. |
| [`fab-rules.min-inside-radius`](troubleshooting/more-drc-errors.md) | An inside corner of the board outline or a cutout is too sharp. | Inside radius in mm against the minimum. | Increase the radius to suit the cutter. Check the fit with the mating part. |
| [`board-probe.location`](troubleshooting/more-drc-errors.md) | A coordinate probe checks for a linked board object on one layer. | Distance in mm from the probe point to the matched object, or an explicit unavailable reason when off-board or absent. | Keep the probe inside the closed board outline and on a valid layer. |
| [`impedance`](troubleshooting/more-drc-errors.md) | The trace impedance is outside the specified range. | Impedance, target and tolerance in ohms. | Check the trace width and the stack. |
| [`impedance_step`](troubleshooting/more-drc-errors.md) | The impedance or the reference foil changes along a path. | Impedance on both sides and the signed reflection coefficient. | Check the change in width, layer or reference. |
| [`termination`](troubleshooting/more-drc-errors.md) | The load reflects too much of the signal. | Line impedance, load resistance and signed reflection coefficient. | Check the load and the termination. |
| [`parallel_run`](troubleshooting/more-drc-errors.md) | An aggressor runs beside a signal for too long. | Length, gap and an upper bound for matched near-end coupling. | Increase the gap or decrease the common length. |
| [`return_split`](troubleshooting/more-drc-errors.md) | The reference fill has a gap below or above a trace. | Length without a return path. | Check the reference net and refill the zone. |
| [`via_stub`](troubleshooting/more-drc-errors.md) | A via stub can resonate within the signal band. | Resonant frequency and edge knee frequency. | Check the via span and the edge time. |
| [`uncoupled`](troubleshooting/more-drc-errors.md) | The pair separates for too long. | Length outside the specified gap. | Route the pair together. |
| [`skew`](troubleshooting/more-drc-errors.md) | The flight times of the two traces differ too much. | Difference in picoseconds. | Check the trace lengths and the stack. |
| [`unassessed`](troubleshooting/more-drc-errors.md) | The screen cannot assess the path. | The reason for the missing result. | Check the copper, stack, reference, load and edge time. |
| [`si.impedance-deviation`](troubleshooting/more-drc-errors.md) | A controlled-impedance track deviates from its target impedance. | Calculated impedance in ohm against the target and tolerance. | Adjust the track width, spacing or stackup layer. |
| [`si.return-via-proximity`](troubleshooting/more-drc-errors.md) | A signal layer transition has no return via within the distance limit. | Distance in mm to the nearest return via on the matching reference net. | Add a return via near the signal transition. |
| [`si.plane-edge-proximity`](troubleshooting/more-drc-errors.md) | A fast signal runs near the edge of its reference copper or beside a slot in it. | Track length below the limit and minimum edge distance in mm and multiples of dielectric height `H` against the limit (default `3 H`; Sierra Circuits 2020 also advises `3 W` of reference plane on each side). | Move the fast track farther inside the reference plane, or extend the reference fill. |
| [`si.board-edge-proximity`](troubleshooting/more-drc-errors.md) | A fast signal runs near the board edge or a board cutout on `Edge.Cuts`. | Track length below the limit and minimum edge distance in mm and multiples of dielectric height `H` against the limit (default `3 H`). | Move the fast track away from the board edge or cutout. |
| [`si.foreign-region-crossing`](troubleshooting/more-drc-errors.md) | A signal runs inside an inferred functional region of a different kind without a pin in that region. This crossing is a review point and not an error. | Track length in mm inside the foreign region polygon. | Review the return current path. If the circuit is sensitive to noise, route the track outside the foreign region. |
| [`parallel-run.length-exceeded`](troubleshooting/more-drc-errors.md) | Two nets run in parallel for more than a declared class or plan length limit. | Total unshielded parallel length in mm within the rule gap, across segments, arcs and adjacent layers without a plane between them. | Increase the gap between the two nets, shorten the parallel run or add a reference plane between the layers. |
| [`parallel-run.coupling-exceeded`](troubleshooting/more-drc-errors.md) | Estimated backward coupling between two nets exceeds the declared plan limit. | Saturated backward coupling coefficient `Kb = 0.25 * (kC + kL)` from the 2D quasi-TEM electrostatic model against the limit. | Increase the gap, move the traces closer to a reference plane or place a reference plane between adjacent layers. |
| [`parallel-run.unassessed`](troubleshooting/rule-not-supported.md) | The check cannot evaluate a declared backward-coupling limit. | Stackup dielectric thickness, permittivity, copper thickness and reference plane presence. | Add complete stackup data and reference plane fills to the board, then run the audit again. |
| [`emc.clock-plane-split`](troubleshooting/zone-conflict.md) | A clock or fast signal track crosses a reference-plane split, plane void or area without reference copper. | Split crossing length in mm against a zero-split target. | Route the clock or fast signal over an unbroken reference plane, or close the plane split. |
| [`emc.return-path-discontinuity`](troubleshooting/more-drc-errors.md) | A signal layer transition lacks a nearby reference return via in the unified EMC screening model. | Distance in mm from the signal via to the nearest reference return via against the limit. | Place a reference return via beside the signal layer transition. |
| [`emc.switching-loop-area`](troubleshooting/more-drc-errors.md) | A switching commutation loop or gate-drive loop has large copper area or crosses a plane slot. | Planar copper loop area in mm^2 against the screening limit (default 25 mm^2). | Move the ceramic input capacitor next to the switching stage and close the loop on an unbroken return plane. |
| [`emc.harmonic-band-exposure`](troubleshooting/more-drc-errors.md) | Fundamental and odd harmonics of a clock or switching regulator up to `f_knee = 0.5 / t_r` fall inside active FCC Part 15, CISPR 32 or CISPR 25 bands. | Knee frequency `f_knee` in MHz and odd harmonic count mapped to active profile bands. | Control layout radiators on the source net, slow edge rates if permitted and verify harmonic peaks in the lab. |
| [`emc.edge-radiation-perimeter`](troubleshooting/more-drc-errors.md) | A clock or fast signal runs near `Edge.Cuts` or a reference-plane edge without ground edge stitching vias at `<= lambda / 20`. | Maximum stitching-via gap in mm against `lambda / 20`, or edge distance in multiples of dielectric height `H`. | Move the fast track inward from the board edge or add perimeter ground stitching vias spaced at `<= lambda / 20`. |
| [`emc.slot-antenna-resonance`](troubleshooting/zone-conflict.md) | A plane slot or merged antipad slot forms a half-wave slot radiator near active regulatory bands. | Slot length in mm and estimated half-wave resonant frequency in MHz with explicit permittivity uncertainty. | Restore plane web copper by increasing via pitch or removing the slot under fast tracks. |
| [`emc.io-esd-distance`](troubleshooting/more-drc-errors.md) | An external I/O connector lacks ESD or common-mode filtering near its pins, or the protection return via is too far away. | Copper path distance in mm from the connector pin to the TVS, common-mode choke or ferrite bead (default limit 10 mm) and return distance (default 5 mm). | Place the TVS, common-mode choke or ferrite bead within 10 mm of the connector pins with a local ground or chassis return via. |
| [`emc.crosstalk-coupling`](troubleshooting/more-drc-errors.md) | A parallel-run length or backward-coupling failure can couple noise onto nearby nets or external cables. | Measured parallel length in mm or saturated backward coupling `Kb` against the declared limit. | Increase track spacing or place a reference plane between adjacent signal layers. |
| [`emc.via-stub-resonance`](troubleshooting/more-drc-errors.md) | An unused via stub exceeds its length limit and adds a quarter-wave resonant stub. | Residual via stub length in mm and estimated quarter-wave frequency in GHz. | Backdrill the unused via stub or route on a layer near the far side of the board. |
| [`emc.ground-join-risk`](troubleshooting/more-drc-errors.md) | Separate ground domains have a missing or extra join that can drive common-mode voltage across cables. | Detected join count against the declared ground-join contract. | Restore the single controlled star join between the separate ground domains. |
| [`emc.unassessed`](troubleshooting/rule-not-supported.md) | Missing clock frequency or rise time prevents bounding a harmonic or wavelength radiation formula. | Required input names (`frequency_mhz`, `rise_time_ns`) that are absent for a clock or switching net. | Supply `frequency_mhz` and `rise_time_ns` in `--emc-config` and run the audit again. |
| [`electrical-intent.power-stage-bridge`](troubleshooting/more-drc-errors.md) | A power-stage copper bridge contract is verified, violated or unassessed. | Bridge copper width in mm against the contract minimum, or the missing assumptions. | Supply operating current loads and keep bridge copper at or above the minimum width. |
| [`electrical-intent.gate-return-loop`](troubleshooting/more-drc-errors.md) | A gate-drive and switching-return loop contract is verified, violated or unassessed. | Routed gate-return length in mm against the contract limit, or the missing assumptions. | Shorten the gate-return path and keep the return copper close to the gate track. |
| [`electrical-intent.kelvin-sense-tap`](troubleshooting/more-drc-errors.md) | A Kelvin sense-tap contract is verified, violated or unassessed. | Distance in mm from the sense copper to the target tap pad, or the missing assumptions. | Tap the sense net directly at the target pad outside the high-current path. |
| [`electrical-intent.commutation-loop`](troubleshooting/more-drc-errors.md) | A switching commutation-loop inductance contract is verified, violated or unassessed. | Calibrated partial inductance in nH against the limit, or the missing assumptions. | Run calibrated partial-inductance checks and shorten the switching loop. |
| [`electrical-intent.thermal-dc-signoff`](troubleshooting/more-drc-errors.md) | Thermal temperature rise and DC IR-drop sign-off is verified, violated or unassessed. | Temperature rise in C and IR drop in mV against limits, or the missing assumptions. | Supply stackup data, DC loads and cooling boundary data, then run the thermal-DC check. |
| [`converter-review.input-capacitor-too-far`](troubleshooting/more-drc-errors.md) | A step-down converter has no ceramic capacitor near its input pin. The nearest ceramic capacitor, or the nearest one of a kind that is not known, is too far. | Path along the copper in mm against the limit. Without a copper path, the message gives the distance in a straight line. | Put a ceramic capacitor near the input pin and the return pin, on the same side. If the datasheet gives a different distance, set it with `--converter-input-cap-mm` or `input_cap_max_mm`. |
| [`converter-review.no-ceramic-input-capacitor`](troubleshooting/open-connection.md) | The input of a step-down converter has only electrolytic capacitors or no capacitor. | Path along the copper in mm to the nearest electrolytic capacitor against the limit, or no measurement without a capacitor. | Read the datasheet of the converter. Add a ceramic capacitor near the input pin and the return pin. |
| [`pth_pad`](troubleshooting/more-drc-errors.md) | The drill finding identifies a plated through-hole pad. | Pad drill dimensions. | Check the pad drill and plating allowance. |
| [`npth_pad`](troubleshooting/more-drc-errors.md) | The drill finding identifies a non-plated hole. | Mechanical hole dimensions. | Check the hole against the mechanical drawing. |
| [`via`](troubleshooting/more-drc-errors.md) | The drill check or teardrop operation identifies a via. | Drill size or teardrop geometry at the via. | Use the reported limit or skip reason to adjust the via or track. |
| [`tee`](troubleshooting/blocked-pad-entry.md) | A branch ends on a track. | The space on each side of the branch. | Check the trunk length and the clearance. |
| [`width_change`](troubleshooting/blocked-pad-entry.md) | A narrow track meets a wider track. | Width ratio and available length. | Check the width ratio and the clearance. |
| [`pad`](troubleshooting/blocked-pad-entry.md) | The teardrop operation identifies a pad. | Geometry at the track and pad junction. | Check the skip reason before you change the entry track. |
| [`disabled`](troubleshooting/rule-not-supported.md) | Teardrops are off for this target. | The target option only. | Enable this target if it needs teardrops. |
| [`filter_ratio`](troubleshooting/blocked-pad-entry.md) | The track is too wide for the teardrop base. | Track width relative to the anchor and available base width. | Check the width settings or keep the original joint. |
| [`too_short`](troubleshooting/blocked-pad-entry.md) | The teardrop has insufficient length. | Requested length and available straight track. | Extend the straight approach or check the length setting. |
| [`existing_teardrop`](troubleshooting/blocked-pad-entry.md) | The anchor already has a teardrop. | Presence of a teardrop at this joint. | Inspect the existing teardrop. Keep only one. |
| [`invalid_geometry`](troubleshooting/more-drc-errors.md) | The proposed teardrop has invalid geometry. | Shape of the generated polygon. | Check the anchor size and track direction. |
| [`unsupported_custom_rule`](troubleshooting/rule-not-supported.md) | The check cannot evaluate a custom rule safely. | Rule support before the clearance decision. | Check the rule in KiCad and leave the joint unchanged until verified. |
| [`clearance_foreign_pad`](troubleshooting/blocked-pad-entry.md) | A teardrop is too close to another net’s pad or the pad shape is unsupported. | Gap to the pad. For an unsupported shape, zero is a precaution. | Check the pad shape in KiCad or move the track. |
| [`clearance_foreign_track`](troubleshooting/more-drc-errors.md) | A teardrop is too close to a track on another net. | Gap to the straight or curved track. | Move the track or reduce the teardrop size. |
| [`clearance_foreign_via`](troubleshooting/more-drc-errors.md) | A teardrop is too close to a via on another net. | Gap to the via copper. | Move the via or reduce the teardrop size. |
| [`clearance_foreign_zone`](troubleshooting/zone-conflict.md) | A teardrop is too close to a zone on another net. | Gap to the filled zone. | Adjust the zone boundary or reduce the teardrop size. |
| [`clearance_hole`](troubleshooting/blocked-pad-entry.md) | A teardrop is too close to a drilled hole. | Gap to the hole edge. | Move the approach track away from the hole. |
| [`clearance_keepout`](troubleshooting/blocked-pad-entry.md) | A teardrop conflicts with a keepout. | Gap to the restricted area. | Keep the teardrop outside the area and its required clearance. |
| [`clearance_board_edge`](troubleshooting/more-drc-errors.md) | A teardrop is too close to the board edge. | Gap to the outline. | Move the joint away from the edge. |
| [`clearance_graphic_copper`](troubleshooting/more-drc-errors.md) | A teardrop is too close to a copper graphic. | Gap to the graphic. | Move the graphic or reduce the teardrop size. |
| [`invalid_rule`](troubleshooting/rule-not-supported.md) | A via rule has an invalid value. | Drill, diameter, span, stack, stagger or stub limits. | Correct the value or range in the reported rule. |
| [`invalid_padstack`](troubleshooting/rule-not-supported.md) | A routed via refers to an unknown padstack. | Padstack index against the board definitions. | Restore the correct via definition and route again. |
| [`invalid_span`](troubleshooting/rule-not-supported.md) | The via type and layer pair are incompatible. | Start and end layers against the copper stack and via type. | Select a valid layer pair for the via. |
| [`forbidden_layer_jump`](troubleshooting/rule-not-supported.md) | A microvia crosses too many dielectric layers. | Layer steps against the maximum span. | Use a permitted span or change the via type. |
| [`forbidden_drill_pair`](troubleshooting/rule-not-supported.md) | No permitted drill pair matches the via. | Via type and layer pair against the allowed combinations. | Select a drill pair that the fabricator supports. |
| [`via_diameter_too_small`](troubleshooting/more-drc-errors.md) | The via copper diameter is too small. | Diameter against the drill pair minimum. | Increase the via diameter and check clearance. |
| [`via_drill_too_small`](troubleshooting/more-drc-errors.md) | The via hole is too small for this drill pair. | Drill diameter against the pair minimum. | Increase the drill and check the annular ring. |
| [`via_in_pad`](troubleshooting/blocked-pad-entry.md) | A via in a pad fails the pad rules. | Via location and pad type against the permitted use. | Move the via outside the pad or use an approved process. |
| [`microvia_stack_forbidden`](troubleshooting/rule-not-supported.md) | The rules prohibit this microvia stack. | Alignment and spans of the microvias. | Stagger the microvias within the fabrication rules. |
| [`microvia_stagger`](troubleshooting/more-drc-errors.md) | Two microvias are too close. | Centre distance against the minimum stagger. | Increase the centre distance. |
| [`microvia_stack_depth`](troubleshooting/more-drc-errors.md) | A stack contains too many microvias. | Number in the stack against the depth limit. | Reduce the stack depth or stagger the transitions. |
| [`invalid_backdrill`](troubleshooting/rule-not-supported.md) | The backdrill span is invalid. | Entry and stop layers against the physical barrel. | Specify both layers and retain the required barrel. |
| [`backdrill_forbidden`](troubleshooting/rule-not-supported.md) | The rules prohibit backdrilling here. | Backdrill request against the applicable permission. | Select a permitted via construction. |
| [`backdrill_cuts_copper`](troubleshooting/more-drc-errors.md) | The backdrill removes a required connection. | Layers with copper contacts against the remaining barrel. | Stop before the first required contact. |
| [`stub_span`](troubleshooting/more-drc-errors.md) | Too many unused via layers remain. | Longer unused barrel span against the layer limit. | Change the span or use a permitted backdrill. |
| [`stub_length`](troubleshooting/more-drc-errors.md) | The unused via barrel is too long. | Unused layer steps times dielectric thickness against the length limit. | Shorten the stub and check the stack data. |
| [`invalid_channel_array`](troubleshooting/rule-not-supported.md) | The placer cannot use the specified channel array. | Member references, role count, locks, permitted sides and rotations. | Check the reported part or role. Correct the array definition or select a permitted pose. |
| [`no_board_outline`](troubleshooting/no-route.md) | No usable outline is available for placement. | Presence of a board boundary. | Close the outline on Edge.Cuts and check the import. |
| [`outside_board_outline`](troubleshooting/more-drc-errors.md) | A footprint extends beyond the board. | Placement geometry against the outline. | Move the footprint inside the outline. |
| [`footprint_keepout_collision`](troubleshooting/more-drc-errors.md) | A footprint enters a placement keepout. | Footprint overlap with the restricted area. | Move the footprint clear of the keepout. |
| [`courtyard_overlap`](troubleshooting/more-drc-errors.md) | Two component courtyards conflict. | Overlap of the courtyard shapes with the applicable margins. A gap rule of the board can set the severity. | Separate the components and check the footprints. |
| [`cutout_overlap`](troubleshooting/more-drc-errors.md) | A floorplan block fence overlaps a board cutout. | Block fence polygon against each internal board cutout. | Move or reshape the block fence clear of the cutout. |
| [`keepout_overlap`](troubleshooting/more-drc-errors.md) | A floorplan block fence overlaps a placement keepout. | Block fence polygon against each placement keepout zone. | Move or reshape the block fence clear of the keepout. |
| [`courtyard_gap`](troubleshooting/more-drc-errors.md) | The gap between two courtyards is too small. The courtyards do not overlap. | Distance between the courtyards against `--place-gap-um` and the `courtyard_clearance` and `physical_clearance` rules. | Move one of the parts or change the rule. |
| [`edge_gap`](troubleshooting/more-drc-errors.md) | The gap between a courtyard and the board edge or a cutout is too small. | Distance between the courtyard and `Edge.Cuts` against the `physical_clearance` rules. | Move the part or change the rule. |
| [`rule_not_evaluated`](troubleshooting/rule-not-supported.md) | HyperRoute cannot evaluate a gap rule. This is not a pass. | The condition and the value of the rule. | Use KiCad to check the rule, or use a condition that the guide lists. |
| [`out_of_bounds`](troubleshooting/more-drc-errors.md) | The placer found a part outside the usable board area. | Part geometry against the outline and margin. | Move the part inside the usable area. |
| [`cutout_collision`](troubleshooting/more-drc-errors.md) | A part crosses a cutout. | Part geometry against the cutout boundary. | Move the part clear of the cutout. |
| [`keepout_collision`](troubleshooting/more-drc-errors.md) | A part enters a board or component keepout. | Overlap with the keepout. | Move the part or correct its orientation. |
| [`hard_fence_violation`](troubleshooting/more-drc-errors.md) | Placement violates a mandatory block constraint. | Containment, exclusion or minimum distance between blocks. | Correct the block membership or position. |
| [`locked_part_moved`](troubleshooting/more-drc-errors.md) | A fixed or locked part has moved. | Position, angle and board side against the reference. | Restore the original placement. |
| [`clearance_violation`](troubleshooting/more-drc-errors.md) | Pads on different nets are too close. | Gap between pad edges against the larger net clearance. | Increase the distance between the pads. |
| [`missing_copper`](troubleshooting/open-connection.md) | A movable connector has no copper pads. | Copper pad count for the specified edge rule. | Correct the footprint or set the connector edge to `none`. |
| [`connector.mating_face_blocked`](troubleshooting/more-drc-errors.md) | An edge connector has no free path from its mating face to the outside of the board. | Opening width ahead of the mating face against the connector body width plus plug clearance (2.0 mm by default). | Move the connector to an open edge, turn its mating face outward, or make the recess opening wider. |
| [`unresolved_ref`](troubleshooting/rule-not-supported.md) | A floorplan reference matches no part. | Exact reference lookup. | Correct the reference designator. |
| [`ambiguous_ref`](troubleshooting/rule-not-supported.md) | A floorplan reference matches more than one part and is not applied. | Count of parts with that reference and list of conflicting UUIDs. | Select the part by its footprint UUID in the floorplan file. |
| [`unresolved_glob`](troubleshooting/rule-not-supported.md) | A reference pattern matches no part. | Number of matching references. | Correct the pattern. |
| [`unresolved_sheet`](troubleshooting/rule-not-supported.md) | A sheet selector matches no part. | Number of parts on the named sheet. | Check the sheet name and membership. |
| [`unresolved_group`](troubleshooting/rule-not-supported.md) | A group selector matches no part. | Number of parts in the named group. | Check the group name and membership. |
| [`fence_outside_outline`](troubleshooting/no-route.md) | A hard fence lies outside the board bounds. | Overlap of the fence and board bounding boxes. | Move the fence inside the board. |
| [`member_too_large_for_fence`](troubleshooting/no-route.md) | A part cannot fit inside its fence. | Courtyard dimensions at the allowed rotations. | Enlarge the fence or change the assigned part. |
| [`overfull_hard_fence`](troubleshooting/no-route.md) | The assigned parts need more area than the fence provides. | Total courtyard area against fence area. | Enlarge the fence or assign fewer parts. |
| [`fixed_part_fence_conflict`](troubleshooting/no-route.md) | A fixed part conflicts with a fence. | Member containment or intrusion by a non-member. | Adjust the fence or correct the membership. |
| [`contradictory_hard_fences`](troubleshooting/no-route.md) | Two mandatory block constraints cannot both hold. | Shared members, exclusive areas or maximum possible separation. | Reconcile the fences, assignments and distance limits. |
| [`zone_missing`](troubleshooting/zone-conflict.md) | An expected copper zone is missing on the candidate board. | Copper zones per net and their matched outlines and copper layers against the reference board. | Restore the missing zone definition before write-back or conversion. |
| [`zone_extra`](troubleshooting/zone-conflict.md) | An unexpected copper zone appeared on the candidate board. | Unmatched copper zones on the candidate board when extra zones are not permitted. | Remove the unexpected zone or use a flow that permits added power pours. |
| [`layers_dropped`](troubleshooting/zone-conflict.md) | A copper zone lost one or more declared copper layers. | Expanded copper layer set of the candidate zone against the reference zone. | Keep all copper layers from the reference zone declaration or wildcard. |
| [`layers_changed`](troubleshooting/zone-conflict.md) | A copper zone added one or more unexpected copper layers. | Expanded copper layer set of the candidate zone against the reference zone. | Restore the copper layer declaration of the reference zone. |
| [`priority_changed`](troubleshooting/zone-conflict.md) | A copper zone changed its fill priority. | Zone priority value on the candidate board against the reference board. | Restore the original zone priority order. |
| [`connect_pads_changed`](troubleshooting/zone-conflict.md) | A copper zone changed its pad connection mode or zone clearance. | Pad connection mode and zone clearance against the reference zone within tolerance. | Restore the original pad connection mode and zone clearance. |
| [`settings_changed`](troubleshooting/zone-conflict.md) | A copper zone changed its fill or thermal relief settings. | Minimum copper thickness, thermal relief gap, thermal bridge width and island removal mode against the reference zone. | Restore the fill and thermal relief parameters of the reference zone. |
| [`outline_changed`](troubleshooting/zone-conflict.md) | A copper zone outline polygon changed. | Canonical outline polygon digest of the candidate zone against the reference zone. | Restore the original zone boundary points. |
| [`filled_area_drift`](troubleshooting/zone-conflict.md) | The refilled copper area of a zone changed beyond tolerance on a layer. | Poured polygon copper area per layer against the reference fill area within the absolute and relative limits. | Refill the zones in KiCad and check for new tracks, vias or cutouts that block the pour. |
| [`pad_contact_drift`](troubleshooting/zone-conflict.md) | The set of pads contacted by a filled copper zone changed on a layer. | Same-net copper pads touching the poured zone polygons on each layer within contact tolerance. | Refill the zones and remove copper obstacles that isolate the pad from the pour. |
| [`referee.copper_layer_count`](troubleshooting/changed-nets-after-import.md) | The copper layers differ from the reference board. | Names, order and number of the copper layers. | Use the layer stack of the reference board. |
| [`referee.component_missing`](troubleshooting/changed-nets-after-import.md) | A component of the reference board is absent. | Footprint references of the two boards. | Restore the footprint or select the correct reference board. |
| [`referee.component_extra`](troubleshooting/changed-nets-after-import.md) | The candidate board has a component that the reference board does not have. | Footprint references of the two boards. | Remove the footprint or select the correct reference board. |
| [`referee.duplicate_reference`](troubleshooting/changed-nets-after-import.md) | Two footprints on one board have the same reference. | Number of footprints for each reference. | Give each footprint its own reference. |
| [`referee.pad_missing`](troubleshooting/changed-nets-after-import.md) | A footprint has fewer pads with this number than the reference board. | Number of pads for each pad number. | Restore the footprint from the reference board. |
| [`referee.pad_extra`](troubleshooting/changed-nets-after-import.md) | A footprint has more pads with this number than the reference board. | Number of pads for each pad number. | Restore the footprint from the reference board. |
| [`referee.footprint_mirrored`](troubleshooting/changed-nets-after-import.md) | A footprint is a mirror image of the original. | Fit of the pads or the courtyard to a rotation and a move, with and without a reflection. | Restore the footprint. Use the KiCad flip command to change its side. |
| [`referee.pad_pose_mismatch`](troubleshooting/changed-nets-after-import.md) | The pads moved in relation to each other. | Largest pad error after the best rotation and move, with a limit of 2 µm. | Restore the pad positions of the footprint. |
| [`referee.pad_shape`](troubleshooting/changed-nets-after-import.md) | A pad has a different shape. | KiCad pad shape. | Restore the pad shape. |
| [`referee.pad_size`](troubleshooting/changed-nets-after-import.md) | A pad has a different size or orientation. | Pad width, height and angle, with a limit of 2 µm for each dimension. | Restore the pad size and angle. |
| [`referee.pad_corner_radius`](troubleshooting/changed-nets-after-import.md) | The corners of a pad changed. | Corner ratio, corner radius and chamfer ratio. | Restore the corner settings of the pad. |
| [`referee.pad_drill`](troubleshooting/changed-nets-after-import.md) | The hole of a pad changed. | Drill shape, size, angle and offset. | Restore the drill settings of the pad. |
| [`referee.pad_plating`](troubleshooting/changed-nets-after-import.md) | The type of a pad changed. | KiCad pad type: surface mount, plated hole, non-plated hole or connector. | Restore the pad type. |
| [`referee.pad_layers`](troubleshooting/changed-nets-after-import.md) | A pad is on different copper layers. | Copper layers of the pad, with a permitted side change included. | Restore the copper layers of the pad. |
| [`referee.courtyard_deleted`](troubleshooting/changed-nets-after-import.md) | A footprint has no courtyard on a side that had one. | Courtyard polygons on the front and the back. | Restore the courtyard. |
| [`referee.courtyard_shrunk`](troubleshooting/changed-nets-after-import.md) | A courtyard does not cover its original area. | Courtyard area and the largest distance outside the new courtyard. | Restore the courtyard. |
| [`referee.courtyard_overlap`](troubleshooting/more-drc-errors.md) | The courtyards of two components overlap on the candidate board. | Overlap area on each side. Contact without overlap is permitted. | Move one of the components. |
| [`referee.locked_part_moved`](troubleshooting/changed-nets-after-import.md) | A locked or fixed component moved. | Position change with a limit of 10 µm, angle change with a limit of 0.05°, and board side. | Put the component back, or unlock it on the reference board. |
| [`referee.assembly_side_violation`](troubleshooting/more-drc-errors.md) | A component is on the back, but its assembly is permitted on the front only. | Board side against the assembly side property. | Move the component to the front or correct the property. |
| [`referee.outline_changed`](troubleshooting/changed-nets-after-import.md) | The outer edge of the board changed or is not closed. | Difference in area and the largest edge distance on `Edge.Cuts`. | Restore the board outline. |
| [`referee.cutout_changed`](troubleshooting/changed-nets-after-import.md) | A board cutout changed. | Difference in area and the largest edge distance of the cutouts. | Restore the cutout. |
| [`referee.net_partition_changed`](troubleshooting/changed-nets-after-import.md) | The pads are not on the same nets as before. | Groups of connected pads and the pads without a net, after the permitted ECO swaps. | Restore the nets, or give the ECO file of the permitted swap with `--eco-in`. |
| [`referee.eco_invalid`](troubleshooting/changed-nets-after-import.md) | The ECO file does not agree with the reference board. | Component and pad names, old nets, duplicate entries and net balance. | Make the ECO file again from the reference board. |
| [`referee.zone_semantic_drift`](troubleshooting/zone-conflict.md) | A copper zone changed. | Layers, priority, pad connection, settings, outline and filled copper. The `kind` field gives the specific change. | Find the `kind` in this table and restore that property. |
| [`below_min_pth_annular_ring`](troubleshooting/more-drc-errors.md) | A component plated through-hole annular ring is below the fabrication profile limit. | Smallest copper width around the hole against the profile minimum. In a board file, the check includes the shape, the rotation and the offset of the hole. | Enlarge the pad diameter or reduce the finished drill diameter. |
| [`below_recommended_pth_annular_ring`](troubleshooting/more-drc-errors.md) | A component plated through-hole annular ring is below the recommended margin for the selected copper weight and process. | Smallest copper width around the hole against the recommended process margin. | Enlarge the pad diameter if you want the recommended margin. |
| [`below_recommended_pth_to_copper_outer`](troubleshooting/more-drc-errors.md) | The gap from a component hole to outer copper is below the recommendation. | Gap from the hole wall to copper of another net. | Move the other copper away from the hole. |
| [`below_recommended_via_annular_ring`](troubleshooting/more-drc-errors.md) | The via ring is below the recommendation. | Half the difference between the via diameter and the drill diameter. | Use a larger via pad if the board rules permit it. |
| [`below_recommended_track_width`](troubleshooting/more-drc-errors.md) | The track is narrower than the recommendation. | Track or arc width. | Increase the width where space permits. |
| [`below_recommended_copper_spacing`](troubleshooting/more-drc-errors.md) | The copper gap is below the recommendation. | Distance between copper on different nets. | Increase the gap where space permits. |
| [`below_recommended_mask_bridge`](troubleshooting/more-drc-errors.md) | The mask strip is narrower than the recommendation. | Gap between the edges of the mask openings. | Check the mask expansion and pad spacing. |
| [`below_min_surface_pad_width`](troubleshooting/more-drc-errors.md) | A surface pad width is below the dated fabrication profile limit. | Minimum width of the surface pad on both axes after rotation against the profile minimum. | Enlarge the pad width or select a process with a smaller minimum. |
| [`below_min_track_width`](troubleshooting/more-drc-errors.md) | A track segment or a track arc is narrower than the fabrication profile limit. | Width of each segment and arc in the board file against the profile minimum. The check does not measure copper in zones, teardrops or pad necks. | Make the track wider, or select a profile that permits the width. |
| [`below_min_via_annular_ring`](troubleshooting/more-drc-errors.md) | The copper ring of a via is below the fabrication profile limit. | Half of the difference between the via diameter and the drill diameter, against the profile minimum. | Enlarge the via or decrease its drill diameter. |
| [`copper_to_board_edge`](troubleshooting/more-drc-errors.md) | Copper is too close to the edge of the board or of a cut-out. | Distance from tracks, arcs, vias, pads and filled zones to the `Edge.Cuts` curves, against the limit for a routed edge. Castellated pads are not compared. | Move the copper away from the edge. Then refill the zones. |
| [`below_min_via_drill`](troubleshooting/more-drc-errors.md) | A via finished drill diameter is below the fabrication profile hard minimum. | Finished via drill diameter against the profile hard minimum. | Increase the via drill diameter or select a tighter fabrication capability profile. |
| [`below_min_via_pad`](troubleshooting/more-drc-errors.md) | A via copper pad diameter is below the fabrication profile hard minimum. | Outer via pad diameter against the profile hard minimum. | Increase the via pad diameter or select a tighter fabrication capability profile. |
| [`below_min_plated_slot_width`](troubleshooting/more-drc-errors.md) | A straight plated slot in a drill file is narrower than the fabrication profile minimum width. | Tool diameter of each straight plated slot against the profile minimum width before rounding. | Enlarge the slot width, or select a process that supports the slot width. |
| [`below_min_plated_slot_length_ratio`](troubleshooting/more-drc-errors.md) | A straight plated slot in a drill file has an overall length below the fabrication profile minimum length-to-width ratio. | Overall length (centre-to-centre travel plus tool diameter) divided by tool diameter against the profile minimum ratio before rounding. | Increase the slot travel so the overall length meets the minimum ratio for the selected process. |
| [`copper_touching`](troubleshooting/more-drc-errors.md) | Copper objects that must be separate touch or overlap. | The distance between the copper edges is zero. | Separate the objects and check the net connections. |
| [`copper_spacing_violation`](troubleshooting/more-drc-errors.md) | Two different-net copper features are closer than the fabrication profile minimum spacing. | Edge-to-edge gap between dark copper features of a Gerber package, or between tracks, arcs, vias, pads and filled zones of a board file, against the profile minimum spacing. | Increase the trace or pour clearance between the two nets. |
| [`filled_capped_via_required`](troubleshooting/blocked-pad-entry.md) | A via sits inside a soldered SMD pad or overlaps a paste aperture and needs an epoxy-filled and capped process. | Overlap between the via hole or pad and soldered SMD pads or paste apertures. | Tent and move the via outside the SMD pad and paste aperture, or order a filled and capped via process. |
| [`via_in_pad_not_permitted`](troubleshooting/blocked-pad-entry.md) | A via in a soldered pad is not filled and capped, or the profile does not offer such a via. | Overlap of the via and a soldered pad, the IPC-4761 type of the via and the types that the profile offers. | Move the via out of the pad. Alternatively, set the via to filled and capped and select a profile that offers type VII. |
| [`via_protection_not_confirmed`](troubleshooting/blocked-pad-entry.md) | No dated source confirms that the supplier offers the protection type of these vias. | IPC-4761 type of each via against a profile list that is not confirmed. | Ask the supplier if it offers the type, or select a profile with a confirmed list. |
| [`via_protection_not_offered`](troubleshooting/blocked-pad-entry.md) | The fabrication profile does not offer the protection type of a via. | IPC-4761 type of the via against the types that the profile offers. | Change the tenting, covering, plugging, capping or filling of the via, or select another profile. |
| [`via_protection_dropped`](troubleshooting/blocked-pad-entry.md) | The output board does not have the protection type of an input via. | Type of each input via against the output via at the same net, place and layers. | Set the type again on the via that replaces it. |
| [`via_protection_not_carried`](troubleshooting/blocked-pad-entry.md) | A session file has no field for the protection type of a via. | Vias of the `--pcb-in` board whose type differs from the board default. | Write the board with `--pcb-out`, or set the type again after the import. |
| [`fragile_sliver_connection`](troubleshooting/more-drc-errors.md) | Two copper regions join only through a bridge narrower than the minimum track width and open under half-width erosion. | Widest surviving copper path across the bottleneck against the profile minimum track width. | Widen the connecting track or pour neck above the minimum track width. |
| [`pth_to_hole`](troubleshooting/more-drc-errors.md) | A component plated through-hole wall is too close to an adjacent drill hole wall. | Wall-to-wall distance between the component PTH drill and the neighbouring hole against the profile minimum. | Increase the hole-to-hole spacing between the component pin and the nearby drill. |
| [`small_via_surcharge`](troubleshooting/more-drc-errors.md) | The profile estimates an extra charge for a via. | Via drill and pad diameter against the thresholds in the profile. | Confirm the price with the supplier before you change the via. |
| [`via_to_via`](troubleshooting/more-drc-errors.md) | Two via drill walls are closer than the fabrication profile minimum via-to-via clearance. | Wall-to-wall distance between the two via drills against the profile minimum. | Increase the centre-to-centre spacing between the two vias. |
| [`pth_to_copper_outer`](troubleshooting/more-drc-errors.md) | Copper on an outer layer is too close to a component plated through-hole. | Distance from the hole wall to copper of a different net against the profile minimum. | Move the copper away from the hole. Then refill the zones. |
| [`pth_to_copper_inner`](troubleshooting/more-drc-errors.md) | Copper on an inner layer is too close to a component plated through-hole. | Distance from the hole wall to copper of a different net against the profile minimum. | Increase the zone clearance or move the track. Then refill the zones. |
| [`npth_to_copper`](troubleshooting/more-drc-errors.md) | Copper is too close to a non-plated hole. | Distance from the hole wall to all copper on each layer against the profile minimum. | Increase the clearance around the hole. Then refill the zones. |
| [`via_to_copper`](troubleshooting/more-drc-errors.md) | Copper is too close to the drill of a via. | Distance from the via hole wall to copper of a different net against the profile minimum. | Move the via or the copper, or decrease the drill diameter if the profile permits it. |
| [`placement.utilization_warn`](troubleshooting/no-route.md) | Courtyard area on one board side reached the warning limit. | Sum of part courtyard areas divided by net board area on each side against 62%. | Move parts to the opposite side, use smaller packages or enlarge the board. |
| [`placement.utilization_refuse`](troubleshooting/no-route.md) | Courtyard area on one board side reached the refusal limit or the board area is invalid. | Sum of part courtyard areas divided by net board area on each side against 95%. | Reduce part area, split parts across sides, enlarge the board or correct the outline. |
| [`placement.part_rule_violation`](troubleshooting/more-drc-errors.md) | A part violates a per-part floorplan rule. | Position against `fixed_point`, edge margin against `board_edge`, or pin distance against `attach_to_pin` and `max_distance_mm`. | Move the part to satisfy the rule or adjust the floorplan limit. |
| [`dru.fab_profile_layer_mismatch`](troubleshooting/rule-not-supported.md) | The selected fabrication profile expects a different copper layer count. | Profile expected copper layer count against the board copper layer count. | Select a profile that matches the board layer count or update the stackup. |
| [`dru.fab_profile_unknown`](troubleshooting/rule-not-supported.md) | The requested fabrication profile name does not exist. | Profile name lookup in the built-in fabrication profile table. | Pass a supported profile name such as `jlcpcb_2l_standard`, `jlcpcb_4l_standard`, `2026-standard-2layer` or `2026-standard-multilayer`. |
| [`dru.fab_profile_unsupported_layers`](troubleshooting/rule-not-supported.md) | The board copper layer count has no default fabrication profile. | Board copper layer count against the supported default profiles (2, 4, 6 or 8 layers). | Specify a valid copper layer count or supply an explicit custom rule file. |
| [`verdict.board_digest_mismatch`](troubleshooting/changed-nets-after-import.md) | The current board file differs from the digest stored in the verdict report. | Lowercase SHA-256 digest of the current board bytes against the expected verdict digest. | Run the audit or routing plan again on the modified board before sign-off. |
| [`merged_plane_antipad_slot`](troubleshooting/zone-conflict.md) | Multi-hole antipad clearances merge into a long slot or narrow copper web in a reference plane, and an adjacent-layer signal trace crosses the slot. | Merged antipad slot length against 1.50 mm and inter-hole copper web width against 0.15 mm on refilled plane polygons (or via, PTH and NPTH antipad unions), plus adjacent-layer trace crossings. | Increase via or hole pitch to restore a continuous reference-plane web, or move the adjacent-layer trace away from the slot. |
| [`same_net_etch_sliver`](troubleshooting/more-drc-errors.md) | Non-incident copper features on the same net and layer leave a narrow unbridged air gap that can trap photoresist or short a delay meander. | Non-overlapping same-net edge-to-edge gap (`0.5 um < gap < 90.0 um`) between tracks, routed arcs, vias and pads where no same-net copper or filled pour bridges the gap. | Increase the spacing between the same-net features to at least 0.09 mm, or overlap them cleanly. |
| [`power_stage.missing_zone`](troubleshooting/zone-conflict.md) | A declared power-stage zone is absent from the board. | Presence of each zone family member and linked parallel zone in the PCB. | Synthesize or restore the missing zone and refill copper before sign-off. |
| [`power_stage.unfilled_zone`](troubleshooting/zone-conflict.md) | A power-stage zone has no saved copper fill on a required layer. | Saved non-island filled polygons for each required layer of the zone. | Refill zones in KiCad and save the board before running the audit. |
| [`power_stage.terminal_unconnected`](troubleshooting/open-connection.md) | A required terminal pad does not touch the refilled copper polygon. | Overlap between the pad copper shape and the refilled zone polygon on allowed layers. | Expand the zone outline or clear nearby obstacles so copper reaches the pad. |
| [`power_stage.terminal_disconnected`](troubleshooting/open-connection.md) | Required terminal pads sit in separate copper islands. | Single-component connectivity between all required pads in the refilled polygon. | Widen the bridge corridor or move obstacles that split the pour. |
| [`rf_power.spiral_plane_inductance_collapse`](troubleshooting/zone-conflict.md) | A ground or supply plane covers the spiral. | The plane covers the full footprint. The reference spiral lost about 93% of its inductance. | Check the plane opening and the return paths. Verify the installed inductance. |
| [`power_stage.neck_too_narrow`](troubleshooting/zone-conflict.md) | The surviving copper neck between required terminals is narrower than `min_neck_um`. | Exact widest-path inscribed copper width between each terminal pair after refill. | Move obstacles or increase clearance margin so the neck meets `min_neck_um`. |
| [`power_stage.priority_order`](troubleshooting/zone-conflict.md) | Zone priorities violate the declared nesting order (`SW > VIN/VOUT > GND`). | Zone priority values across members that share a copper layer. | Set higher priority on `SW`, intermediate priority on `VIN` and `VOUT`, and lower priority on `GND`. |
| [`power_stage.load_via_exceeded`](troubleshooting/more-drc-errors.md) | A power-stage net uses more load-current vias than `max_load_vias` permits. | Total via count on the net against `max_load_vias`. | Keep the bridge on one layer so the net stays within `max_load_vias`. |
| [`power_stage.transfer_via_shortfall`](troubleshooting/more-drc-errors.md) | The parallel output transfer cluster has fewer vias than required at the anchor pad. | Same-net vias spanning source and parallel layers near the anchor pad against the IPC-2152 count. | Add clearance around the inductor pad so the full transfer via cluster fits. |
| [`power`](troubleshooting/more-drc-errors.md) | A pin, track or parallel via cluster is part of a loaded power-delivery branch in `V_min` sign-off. | Topological core membership between the source reference and power loads, with solved current above `sense_current_threshold_a`. | Size the power track or via cluster for its solved current and voltage drop. |
| [`sense`](troubleshooting/more-drc-errors.md) | A pin, track or via cluster belongs to a zero- or microamp-load high-impedance sense, feedback or bias branch. | Topological leaf pruning or solved branch current at or below `sense_current_threshold_a`. | Exempt from full-rail ampacity checks; keep Kelvin-sense leg resistance within `max_sense_mohm`. |
| [`dc.via_barrel_current`](troubleshooting/more-drc-errors.md) | The solved current in a via barrel is above its limit. | Largest current between adjacent copper layers against the IPC-2152 limit for the drill, plating, barrel length and permitted rise. | Add vias near the via with the largest current, use a larger drill or thicker plating, or decrease the current. |
| [`dc.pth_barrel_current`](troubleshooting/more-drc-errors.md) | The solved current in a plated through-hole component barrel is above its limit. | Largest current between adjacent copper layers in the PTH barrel against the IPC-2152 limit. | Add parallel PTH pins or vias, use a larger drill or thicker plating, or decrease the current. |
| [`split_pour_bridge`](troubleshooting/zone-conflict.md) | A thin series power track bridges two separate same-net copper pour islands under load. | Bridge track width against half of the smaller pour span, IPC-2152 ampacity and series voltage drop across the split pours. | Merge the split pours, widen the bridge pour or add parallel stitching vias across a lower-resistance layer. |
| [`series_track_neck`](troubleshooting/more-drc-errors.md) | A series power-delivery track outside a pour exceeds its ampacity limit or drops excessive voltage. | Solved track current against IPC-2152 ampacity and track voltage drop against `25 mV` or `2%` of `v_source_min`. | Widen the series power track, shorten the run or replace the neck with a copper pour. |
| [`pour_constriction`](troubleshooting/zone-conflict.md) | A single copper pour narrows internally below the IPC-2152 width needed for the total load current. | Min-cut equivalent copper neck width across the pour between source and load pads against the required IPC-2152 width. | Widen the pinched pour corridor or move clearances and cutouts that narrow the pour. |
| [`ses.clearance_broken`](troubleshooting/more-drc-errors.md) | Session coordinate rounding or arc chording breaks a required copper clearance. | Exact source clearance against quantized session clearance for each foreign-net pair. | Increase the session resolution, increase the copper margin, or write native `.kicad_pcb`. |
| [`ses.inspection_only`](troubleshooting/rule-not-supported.md) | The input has data for inspection only. | Facts that routing must have against the supplied facts. | Supply the missing data in the supplement file. |
| [`ses.stale_supplement`](troubleshooting/changed-nets-after-import.md) | The supplement does not agree with the input files. | SHA-256 digest of each file against the digest in the supplement. | Make the supplement again from the current files. |
| [`ses.unsupported_constraint`](troubleshooting/rule-not-supported.md) | The design uses a rule that the router cannot obey. | Enabled constraints against the supported rule types. | Remove the constraint or change it to a supported rule. |
| [`ses.lossy_mapping`](troubleshooting/changed-nets-after-import.md) | A session file cannot identify each layer, net and pad correctly. | Supplied facts, layers, resolution, unresolved pins and duplicate names. | Correct the pins or names that the reason gives. |
| [`ses.invalid_identifier`](troubleshooting/changed-nets-after-import.md) | A layer, net or via padstack name is empty or contains a quotation mark, or a via diameter is not valid. | Each name that the session must contain, and the via diameter. | Change the name or correct the padstack in the source design. |
| [`ses.unsupported_via`](troubleshooting/rule-not-supported.md) | A session file cannot contain this via. | Padstack index and backdrill layers. | Use a defined via without a backdrill. |
| [`ses.import_parse_error`](troubleshooting/rule-not-supported.md) | The session file has invalid syntax or lacks a required header or section. | Root `(session ...)`, `(base_design ...)`, `(routes ...)`, and `(network_out ...)` structure. | Make the session file again from a valid routing run. |
| [`ses.import_dropped_section`](troubleshooting/rule-not-supported.md) | The target tool import drops a session section such as `(placement ...)`, `(was_is ...)`, `(keepout ...)`, or `(class ...)`. | Top-level, `(routes ...)`, `(parser ...)`, `(library_out ...)`, and `(network_out ...)` sections against the accepted list of the target tool. | Remove the unsupported section, or apply placement, pin swaps, and rules in the target tool directly. |
| [`ses.import_unsupported_wire`](troubleshooting/rule-not-supported.md) | A wire uses a primitive or extension outside the accepted list of the target tool, such as `(arc ...)`, `(curve ...)`, `(polygon ...)`, `(teardrop ...)`, or `(polyline_path ...)` on Altium. | Wire geometry keywords, width, coordinate pairs, and wire extensions. | Replace the unsupported wire with straight `(path ...)` segments and remove unsupported wire extensions. |
| [`ses.import_unsupported_via`](troubleshooting/rule-not-supported.md) | A via or padstack uses a shape, span, extension, or undeclared reference outside the accepted list of the target tool. | Padstack circular shapes, offsets, uniform diameters, layer count, span contiguity, `(attach off)`, and declared padstack names. | Use centered circular multi-layer padstacks declared in `(library_out ...)` and remove backdrill or microvia extensions. |
| [`ses.import_unsupported_resolution`](troubleshooting/rule-not-supported.md) | The `(resolution ...)` unit or scale value is outside the accepted list of the target tool. | Unit name and positive finite scale number. | Use `um`, `mm`, `mil`, or `inch` (or `cm` for Allegro) with a finite positive scale value. |
| [`ses.import_invalid_identifier`](troubleshooting/rule-not-supported.md) | A session, base design, layer, net, or padstack name breaks the identifier rules of the target tool. | ASCII characters, Altium layer names, Allegro uppercase ETCH subclass names, and forbidden delimiters. | Rename the layer, net, or padstack in the source design before you export and route the board. |
| [`ses.parse_error`](troubleshooting/no-route.md) | The program could not read the session that it wrote. | Result of the second read of the session text. | Keep the input and the reason, and report a program error. |
| [`vmin.pin_undervoltage`](troubleshooting/more-drc-errors.md) | The voltage at a power pin is below its minimum. | Lowest source voltage less the supply drop and the return drop, against the pin minimum. | Decrease the resistance of the supply and return paths. |
| [`vmin.kelvin_sense_resistance`](troubleshooting/more-drc-errors.md) | A Kelvin sense connection has too much resistance. | Copper resistance between the reference pad and the sense pin against the limit. | Make the sense trace shorter or wider. |
| [`vmin.power_track_ampacity`](troubleshooting/more-drc-errors.md) | A power track carries too much current. | Track current against the IPC-2152 limit. | Make the track wider, add parallel copper or decrease the current. |
| [`vmin.series_pour_neck`](troubleshooting/zone-conflict.md) | A narrow length of copper carries the current of a power pour. | Neck width, current and voltage drop against the adjacent pours or the necessary width. | Make the neck wider or join the pours with more copper. |
| [`vmin.via_cluster_ampacity`](troubleshooting/more-drc-errors.md) | A group of parallel vias carries too much current. | Total current and largest via current against the group limit and the single via limit. | Add parallel vias or increase the drill diameter. |
| [`open_leg`](troubleshooting/open-connection.md) | One net of a differential pair has no complete path. | Copper connection from the source pad to the load pad. | Complete the connection of the named net. |
| [`polarity_crossing`](troubleshooting/more-drc-errors.md) | The two nets of a pair cross on one layer. | Intersection of the P and N centre lines. | Route the nets again without the crossing. |
| [`length_skew_exceeded`](troubleshooting/more-drc-errors.md) | The length difference of a pair exceeds its budget. | P length less N length against the limit in mm. | Tune the shorter net near the source of the difference. |
| [`delay_skew_exceeded`](troubleshooting/more-drc-errors.md) | The delay difference of a pair exceeds its budget. | P delay less N delay against the limit in ps. | Tune the faster net and check the stackup data. |
| [`uncoupled_run_exceeded`](troubleshooting/more-drc-errors.md) | One net of a pair runs too far without the other net. | Length of the uncoupled run against the limit. | Move the two nets together again. |
| [`uncoupled_total_exceeded`](troubleshooting/more-drc-errors.md) | The total uncoupled length exceeds the KiCad limit. | Both leg lengths, the credit on the negative leg and the total against the rule limit. | Decrease the length of the separate runs. Check the gap and the bend radii. |
| [`trunk_width_violation`](troubleshooting/more-drc-errors.md) | A track of a differential pair is narrower than the required trunk or breakout width. | Track width against `trunk_width_um` or `breakout_width_um`. | Widen the track to the trunk width or permit a narrow breakout at the pad or via. |
| [`breakout_length_exceeded`](troubleshooting/more-drc-errors.md) | A narrow breakout or narrow leg run of a pair is too long or too far from a pad or via. | Path distance from the nearest pad or via against `max_breakout_mm`, or run length against `max_leg_length_mm`. | Widen the pair to its trunk width closer to the pad or via. |
| [`narrow_leg_layer_forbidden`](troubleshooting/more-drc-errors.md) | A differential pair uses a narrow leg on a copper layer that does not permit narrow legs. | Layer of each track narrower than `trunk_width_um` against `narrow_leg_layers`. | Route that layer at full trunk width or permit the layer in `narrow_leg_layers`. |
| [`narrow_leg_share_exceeded`](troubleshooting/more-drc-errors.md) | Too much of a pair leg uses narrow tracks instead of the trunk width. | Narrow track length divided by total leg length against `max_narrow_share`. | Shorten the narrow breakouts so more of the pair uses the trunk width. |
| [`impedance_out_of_band`](troubleshooting/more-drc-errors.md) | Part of a pair is outside the target impedance range. | Calculated differential impedance against the lower and upper limits. | Correct the track width, the pair gap or the stackup data. |
| [`reference_copper_gap`](troubleshooting/zone-conflict.md) | A pair crosses an area without reference copper. | Length of the gap in the filled reference copper below or above the track. | Fill the gap or move the pair. |
| [`split_reference_plane`](troubleshooting/zone-conflict.md) | A pair crosses a split between two reference zones. | Reference zones at the two sides of the crossing. | Route on one continuous reference zone. |
| [`missing_return_via`](troubleshooting/more-drc-errors.md) | A layer change of a pair has no adjacent return via. | Distance from the signal via to a via that connects the reference layers. | Add a return via near the layer change. |
| [`unpermitted_via_transition`](troubleshooting/rule-not-supported.md) | A pair changes between layers that its rules do not permit. | Layers of the via against the permitted transitions. | Use a permitted pair of layers. |
| [`channel_open_leg`](troubleshooting/open-connection.md) | One part of a differential channel is not complete. | Copper connection of each leg of the channel. | Complete the connection of the named leg. |
| [`channel_length_skew_exceeded`](troubleshooting/more-drc-errors.md) | The length difference of the full channel exceeds its budget. | Sum of the signed track length differences against the limit in mm. | Tune the shorter net. |
| [`channel_barrel_skew_exceeded`](troubleshooting/more-drc-errors.md) | The length difference of the channel exceeds its budget when the via barrels are included. | Sum of the signed track and via barrel length differences against the limit in mm. | Use the same via layers for P and N, or tune the shorter net. |
| [`channel_delay_skew_exceeded`](troubleshooting/more-drc-errors.md) | The delay difference of the full channel exceeds its budget. | Sum of the signed delay differences against the limit in ps. | Tune the faster net and supply the package delays. |
| [`channel_via_asymmetry`](troubleshooting/more-drc-errors.md) | The two nets of a channel have different numbers of vias. | P via count less N via count against the permitted difference. | Use the same number of vias on each net. |
| [`channel_polarity_inversion`](troubleshooting/more-drc-errors.md) | P and N change places in a channel. | Net and pin identity at each leg and component. | Correct the pin connections, or permit the inversion in the channel file. |
| [`channel_esd_pad_disconnected`](troubleshooting/open-connection.md) | An ESD or test pad has no connection to its channel net. | Copper connection from the pad to the main path. | Connect the pad. |
| [`channel_esd_stub_exceeded`](troubleshooting/more-drc-errors.md) | The branch to an ESD pad or test pad, or a dangling branch, is too long. | Branch length against `max_stub_mm`. | Route the net through the pad or remove the branch. |
| [`channel_reference_plane_gap`](troubleshooting/zone-conflict.md) | A channel crosses an area without reference copper. | Length of the gap in the filled reference copper. | Refill the zones, fill the gap or move the channel. |
| [`channel_split_reference_plane`](troubleshooting/zone-conflict.md) | A channel crosses a split between two reference zones. | Reference zones at the two sides of the crossing. | Route on one continuous reference zone. |
| [`uncompensated_uncoupled_launch`](troubleshooting/more-drc-errors.md) | The two nets run apart at a component without a width correction. | Length of the uncoupled run against its limit, and its impedance or width. | Make the run shorter or use the recommended width. |
| [`unmodeled_package_delay`](troubleshooting/rule-not-supported.md) | The channel has no package delay for a component. This is information and not a failure. | Package delay values for the P and N pins. | Supply the package delays from the component data. |
| [`xsignal.open_path`](troubleshooting/open-connection.md) | A named xSignal has no continuous copper path from its start pin to its end pin. | Copper continuity across the nets and series components of the xSignal. | Complete the missing track, via or series passive connection. |
| [`xsignal.polarity_swap`](troubleshooting/more-drc-errors.md) | A differential xSignal pair swaps positive and negative polarity across a series component. | Net polarity suffixes at the start and end pins of the pair. | Correct the pin wiring at the series component or choke. |
| [`xsignal.ambiguous_branch`](troubleshooting/more-drc-errors.md) | Multiple series paths or a copper loop exist between the start pin and end pin of an xSignal. | Simple paths in the copper and series-passive graph between the start and end pins. | Remove the extra branch or declare the intended series components. |
| [`xsignal.length_out_of_range`](troubleshooting/more-drc-errors.md) | The total 3D Z-stack length of an xSignal is below its minimum or above its maximum. | Sum of planar copper, traversed via barrels and die length in mm against the budget. | Add meanders to a short path or shorten a long path. |
| [`xsignal.delay_out_of_range`](troubleshooting/more-drc-errors.md) | The total 3D Z-stack propagation delay of an xSignal is below its minimum or above its maximum. | Sum of layer-specific trace delay, traversed via barrel delay, series component delay and package delay in ps. | Add meanders to a fast path or shorten a slow path. |
| [`xsignal.group_skew_exceeded`](troubleshooting/more-drc-errors.md) | The spread across a matched xSignal group exceeds its length or delay tolerance. | Difference between the longest and shortest group members against the group tolerance. | Tune the shorter xSignals in the group across available series segments. |
| [`xsignal.intra_pair_skew_exceeded`](troubleshooting/more-drc-errors.md) | The skew between the positive and negative xSignals of a differential pair exceeds its limit. | Absolute difference between the P and N xSignals in mm or ps. | Tune the shorter leg across segments on either side of its series passive. |
| [`xsignal.missing_component_delay`](troubleshooting/rule-not-supported.md) | A series component on an xSignal has no declared propagation delay. This is a warning. | Declared `propagation_delay_ps` on each series component. | Supply `propagation_delay_ps` for the series component in the xSignal spec or discovery map. |
| [`xsignal.unassessed`](troubleshooting/rule-not-supported.md) | The audit cannot identify a pin, series part, group member or differential pair. | Presence of the declared start pin, end pin and series components on the board. | Check the component references and pad numbers in the xSignal file. |
| [`GateLoopHazard`](troubleshooting/more-drc-errors.md) | A gate drive path and its return path do not obey the loop limits. | Loop area, separation, layers and distance to the return vias. | Route the return next to the gate path and add return vias at the two ends. |
| [`solder-heat-near`](troubleshooting/more-drc-errors.md) | A small surface mount part is too close to a pad with a large thermal mass. | Distance between the pad edges against the limit. | Move the small part away from the large pad. |
| [`hole-covered`](troubleshooting/more-drc-errors.md) | A module covers a mounting hole. This is an assembly note and not a failure. | Module courtyard or body against the hole and its margin. | Install the screw before the module, or move the module. |
| [`hole-head-clear`](troubleshooting/more-drc-errors.md) | Copper or a via is in the area of a screw head. | Distance from the hole centre to the edge of the copper against the screw head clearance. | Move the copper or the via, or use a smaller screw head. |
| [`pdn.three_term_via_starved`](troubleshooting/more-drc-errors.md) | A ground path has too few vias or too much inductance. | Via counts and stub lengths on each side. | Put a ground via at each ground pad. |
| [`pdn.three_term_non_through_plane`](troubleshooting/more-drc-errors.md) | Copper connects the two line pads around the capacitor. | A continuous trace or plane connects the pads. | Check the current limit before you cut the bypass. |
| [`pdn.three_term_dc_current_exceeded`](troubleshooting/more-drc-errors.md) | The series current exceeds the rating. | Load current and part rating. | Select a part with a higher current rating. |
| [`pdn.three_term_ir_drop_exceeded`](troubleshooting/more-drc-errors.md) | The series voltage drop exceeds the limit. | Load current and resistance of both arms. | Reduce the series resistance. |
| [`capacitor-stress`](troubleshooting/more-drc-errors.md) | A two-pad chip capacitor is near a break line, a screw hole or a connector. This is a stress risk, not a failure rate. | Edge and centre distance, angle from parallel, package size, limit and source. | Move the capacitor away from the stress feature, turn it parallel to the line (not valid for a cutting disc), or add a stress-relief slot. |
| [`floorplan`](troubleshooting/no-route.md) | The parts of a floorplan block cannot obey its constraints, or the last placement breaks a hard rule. | Result of the floorplan check before the first round and of the rule check after the last round. | Correct the block or the rule that the report names, or move the part. |
| [`placement_legality`](troubleshooting/more-drc-errors.md) | The placement violates a rule. | Placement checks of the placer and of the KiCad board. | Correct the part or the constraint that the detail gives. |
| [`unrouted_connection`](troubleshooting/open-connection.md) | One or more connections are open after the last round. | Number of open connections. | Examine the open connections, then change the placement or permit more rounds. |
| [`drc_violation`](troubleshooting/more-drc-errors.md) | The routed copper violates a clearance rule. | Number of violations from the exact clearance check. | Find the violations with KiCad DRC and correct the copper or the rule. |
| [`copper_current`](troubleshooting/more-drc-errors.md) | The copper of a net cannot carry its design current. | Smallest current limit against the design current, or temperature rise against the limit. | Make the copper wider or add parallel vias. |
| [`part_thermal`](troubleshooting/more-drc-errors.md) | The simulated temperature of a part exceeds its limit. | Part temperature against the derated limit. | Add copper or cooling, or move the part away from heat sources. |
| [`thermal_dc_solver`](troubleshooting/rule-not-supported.md) | The thermal and current calculation did not finish. | Result of the solver. | Correct the input data that the detail gives. |
| [`passive_rating.voltage_exceeded`](troubleshooting/more-drc-errors.md) | The working DC voltage across a capacitor is above its rated voltage. | Ratio of working voltage across the pads to cached `rated_voltage_v` against `1.0`. | Select a capacitor with a higher rated voltage or decrease the rail difference. |
| [`passive_rating.voltage_margin`](troubleshooting/more-drc-errors.md) | The working DC voltage across a capacitor is above the permitted margin fraction. | Ratio of working voltage to cached `rated_voltage_v` against `1 / margin`. | Select a capacitor with a higher voltage rating, or set `--passive-cap-margin` to match your design rule. |
| [`passive_rating.power_exceeded`](troubleshooting/more-drc-errors.md) | The operating power of a resistor is above its rated power. | Ratio of operating power (`I^2 * R`, `V^2 / R` or `PowerDissipation`) to cached `max_power_w` against `1.0`. | Select a resistor with a higher power rating or reduce the current. |
| [`passive_rating.power_margin`](troubleshooting/more-drc-errors.md) | The operating power of a resistor is above the permitted margin fraction. | Ratio of operating power to cached `max_power_w` against `1 / margin`. | Select a resistor with a higher power rating, or set `--passive-res-margin` to match your design rule. |
| [`passive_rating.current_exceeded`](troubleshooting/more-drc-errors.md) | The operating current of an inductor is above its lowest qualified current rating. | Ratio of operating current to the lowest qualified value among `max_current_a`, `rms_current_a` and `saturation_current_a` against `1.0`. | Select an inductor with a higher current rating or reduce the load current. |
| [`passive_rating.current_margin`](troubleshooting/more-drc-errors.md) | The operating current of an inductor is above the permitted margin fraction. | Ratio of operating current to the lowest qualified current rating against `1 / margin`. | Select an inductor with a higher current rating, or set `--passive-ind-margin` to match your design rule. |
| [`passive_rating.unknown`](troubleshooting/rule-not-supported.md) | A fitted passive part lacks a qualified rating, rail voltage or operating current. | Presence of qualified cached ratings and known rail voltages or currents. | Add qualified ratings to the part cache and declare rail voltages or currents in `--plan` or `--currents-file`. |
| [`invalid_manifest`](troubleshooting/rule-not-supported.md) | A multi-board assembly manifest has an unsupported version, unknown field, duplicate identifier or invalid mate geometry. | Manifest schema version, board references, connector mate rows and rigid-loop constraints. | Correct the multi-board manifest fields and board references, then run the audit again. |
| [`missing_data`](troubleshooting/rule-not-supported.md) | A required field, board file or connector datum is absent from a multi-board assembly input. | Presence of each required key in the multi-board manifest and referenced board files. | Supply the missing field or referenced board data before you rely on the assembly check. |
| [`interface_net_mismatch`](troubleshooting/more-drc-errors.md) | Stacked or meeting HDI via interfaces join two different nets at the same coordinate. | Copper coordinates and net names of upper and lower vias across an HDI press interface. | Separate the vias or reconcile their net assignments before lamination. |
| [`impossible_drill_span`](troubleshooting/rule-not-supported.md) | A drill span cannot be manufactured by any lamination step in the HDI buildup graph. | Via start and end layers against the available drill pairs in each lamination press. | Adjust the via span or update the HDI buildup sequence to include that drill pair. |
| [`overlapping_drills`](troubleshooting/more-drc-errors.md) | Two drills share overlapping layer spans at the same location. | Layer-span bitmasks of concentric drills across the HDI press steps. | Remove the redundant drill or assign non-overlapping lamination spans. |
| [`asymmetric_stackup`](troubleshooting/more-drc-errors.md) | Opposite plies in the HDI stackup are not symmetric in thickness or material. | Mirrored copper and dielectric thicknesses across the board centerline. | Balance opposing ply thicknesses and materials to prevent warpage. |
| [`invalid_buildup`](troubleshooting/rule-not-supported.md) | The HDI buildup description produces no valid lamination press steps. | Buildup step sequence, core definition and outer copper layer count. | Provide a valid symmetric buildup graph matching the board's copper layers. |
| [`incomplete_stackup`](troubleshooting/rule-not-supported.md) | The board or HDI process omits required copper or dielectric ply data. | Presence of stackup plies matching all copper layers and buildup steps. | Supply complete copper and dielectric ply thicknesses in the stackup and HDI process. |
| [`incomplete_profile`](troubleshooting/rule-not-supported.md) | The HDI fabrication profile omits required microvia, stagger or thermal qualification limits. | Positive limits for cap thickness, stagger pitch, reflows and thermal cycles. | Complete all required numeric fields in the HDI capability profile. |
| [`invalid_via_geometry`](troubleshooting/more-drc-errors.md) | An HDI via has non-finite coordinates or invalid pad or drill dimensions. | Via coordinates, pad diameter and finished or drilled diameter. | Fix the invalid via coordinates or dimensions in the board file. |
| [`vippo_cap`](troubleshooting/blocked-pad-entry.md) | A via-in-pad plated-over structure lacks sufficient copper cap thickness or fill data. | Declared cap thickness against the profile's `min_cap_um` for VIPPO vias. | Specify filled-and-capped plating meeting `min_cap_um` or move the via out of the pad. |
| [`stagger_pitch`](troubleshooting/more-drc-errors.md) | Staggered microvia centers are closer than the HDI profile's minimum stagger pitch. | Center-to-center distance between staggered microvias against `min_stagger_um`. | Increase the center spacing between staggered microvias to at least `min_stagger_um`. |
| [`unknown_via_override`](troubleshooting/rule-not-supported.md) | An HDI process override references a via index outside the board's via table. | Override via indices against `pcb.vias.size()`. | Remove or update stale via override indices after editing the board. |
| [`no_microvias`](troubleshooting/rule-not-supported.md) | An HDI audit ran on a board containing no laser microvias. | Count of microvias across the board's drill list. | Confirm the board uses microvias or use the standard fabrication audit instead. |
| [`floor_depth_mm`](troubleshooting/more-drc-errors.md) | A milled board cavity depth disagrees with the stackup thickness down to its target floor layer. | Declared cavity depth in mm against cumulative stackup ply height to `floor_layer`. | Correct the cavity depth or target floor layer to match the stackup. |
| [`power_w_per_mm2`](troubleshooting/more-drc-errors.md) | An embedded resistive film exceeds its maximum permitted power density. | Film dissipation divided by area in W/mm^2 against `max_w_per_mm2`. | Enlarge the embedded resistor area or reduce dissipated power. |
| [`breakdown_v`](troubleshooting/more-drc-errors.md) | Applied working or hi-pot voltage meets or exceeds the IMS dielectric breakdown voltage. | Applied voltage against dielectric thickness times breakdown strength. | Increase dielectric thickness, select higher-strength insulation or lower test voltage. |
| [`missing_boundary`](troubleshooting/rule-not-supported.md) | A cavity, coin or IMS thermal balance check lacks its required thermal boundary condition. | Presence of the boundary condition record in the construction audit input. | Supply the boundary temperature or heat-transfer coefficient before relying on the check. |
| [`pad.identity`](troubleshooting/rule-not-supported.md) | A fabrication padstack entry has an invalid identifier or non-finite anchor coordinate. | Padstack name syntax and coordinate finiteness. | Give the padstack a valid identifier and finite coordinates. |
| [`pad.layer`](troubleshooting/rule-not-supported.md) | A fabrication padstack places a land on an out-of-range layer or marks an outer land as removable. | Land layer index, hole presence and `remove_if_unconnected` flag. | Move the land to a valid copper layer and keep outer lands permanent. |
| [`pad.layers`](troubleshooting/rule-not-supported.md) | A fabrication padstack omits required lands or disagrees with the library's copper layer count. | Padstack land count against `copper_z.size()`. | Define lands for the required outer or full-stack layers. |
| [`pad.shape`](troubleshooting/more-drc-errors.md) | A fabrication padstack land has an invalid polygon or non-positive dimensions. | Land outline geometry and positive width/height/radius values. | Repair the padstack land dimensions or polygon outline. |
| [`pad.thermal`](troubleshooting/more-drc-errors.md) | A fabrication padstack thermal relief uses an unsupported spoke count, width or angle. | Thermal relief spoke angle and geometry fields. | Use supported 0, 45 or 90 degree thermal spokes with positive dimensions. |
| [`pad.opening`](troubleshooting/more-drc-errors.md) | A fabrication padstack solder-mask or paste opening contains a self-intersecting or invalid polygon. | Mask and paste opening polygons for simplicity and validity. | Replace the malformed mask or paste opening with a simple closed polygon. |
| [`edge`](troubleshooting/more-drc-errors.md) | An edge-plating or board-edge fabrication padstack specification violates geometry or clearance rules. | Edge-plating span, wrap-around continuity and cutout clearances. | Correct the edge-plating span or move conflicting features clear of the board edge. |
| [`library`](troubleshooting/rule-not-supported.md) | A fabrication padstack library has an invalid name, empty definitions or invalid copper stack heights. | Library identifier, pad/edge count and monotonic `copper_z` heights. | Provide a valid library name, stack heights and at least one padstack or edge definition. |
| [`pin_count_mismatch`](troubleshooting/more-drc-errors.md) | The part's observed pin count disagrees with the pin table extracted from its local datasheet PDF. | `observed_pin_count` on the BOM component against extracted datasheet pin rows. | Verify the schematic symbol, footprint pin count and matched datasheet revision. |
| [`assembly.solid_pad_unsolderable`](troubleshooting/more-drc-errors.md) | A heavy solid pad connection prevents reliable solder liquidus during rework or wave soldering. | Plated barrel conductance and thermal dwell against the solderability threshold. | Add thermal reliefs or increase soldering preheat and dwell allowance. |
| [`thermal.unnecessary_via_relief`](troubleshooting/more-drc-errors.md) | The spokes on a via restrict heat flow. | The increase in thermal resistance in K/W relative to a solid connection. | Check that the via needs no solder. Use a solid connection if the design permits it. |
| [`backpower.abs_max_exceeded`](troubleshooting/more-drc-errors.md) | A pin is back-powered above its absolute maximum voltage while its rail is off. | Off-rail clamp and network node voltage against rated absolute maximum. | Add isolation, a series resistor or a sequenced level translator. |
| [`backpower.bus_held_low`](troubleshooting/more-drc-errors.md) | An unpowered device clamps an active shared bus low through its ESD diode. | Pull-up current and clamp voltage of unpowered bus devices. | Use partial-power-down tolerant I/O or a bus isolation switch. |
| [`backpower.clamp`](troubleshooting/more-drc-errors.md) | A cross-domain signal engages an internal input clamp diode between power domains. | Driver voltage domain against receiver clamp threshold and supply state. | Insert a dual-supply level shifter or power-gate the signal. |
| [`backpower.discharge_leak`](troubleshooting/more-drc-errors.md) | Leakage into an unpowered rail prevents complete rail discharge. | Residual discharge current and voltage on the unpowered supply domain. | Add a bleed path or isolate the driving signal during power-down. |
| [`backpower.drive_low_short`](troubleshooting/more-drc-errors.md) | An active low output fights a powered rail or pull-up during a power-state transition. | Output sink current and bus drive state across power-sequence phases. | Tri-state or gate the driver before changing the partner rail. |
| [`backpower.reset_hold_prevented`](troubleshooting/more-drc-errors.md) | Residual rail voltage exceeds the power-on-reset release threshold. | Unpowered rail voltage margin against the device POR threshold. | Isolate back-power sources or add an active rail discharge switch. |
| [`backpower.unassessed`](troubleshooting/rule-not-supported.md) | Back-power analysis lacked required pin ratings or power-domain network data. | Completeness of pin clamp metadata and rail definitions. | Supply rated pin limits and power-domain definitions before relying on the check. |
| [`sleep.budget_exceeded`](troubleshooting/more-drc-errors.md) | The rail draws more steady current than its sleep budget permits. | Sum of branch currents in microamperes for one variant and sleep state. | Reduce the current in the largest branch. |
| [`sleep.thermal_runaway`](troubleshooting/more-drc-errors.md) | The diode has no equilibrium within its rating or the local loop gain reaches one. | Reverse bias, junction temperature, reverse current slope and thermal resistance. | Reduce reverse bias or improve cooling. |
| [`sleep.unassessed`](troubleshooting/rule-not-supported.md) | The sleep check lacks valid data. | Fitted parts, pin states, curves, thermal limits and rail budget. | Supply the data that the finding identifies. |
| [`binding.unassessed`](troubleshooting/rule-not-supported.md) | Firmware-to-hardware pin binding could not be verified from the indexed project files. | Presence of matching MCU pinout and firmware target definitions. | Index the target MCU pin table and firmware configuration files. |
| [`boot.strap`](troubleshooting/more-drc-errors.md) | A hardware boot-strap pin has a conflicting pull or drive polarity at reset release. | Effective pull impedance and strap polarity at the MCU pin. | Correct the pull resistor or isolate the conflicting peripheral during reset. |
| [`emc.esd_return_crosses_sensitive_ic`](troubleshooting/more-drc-errors.md) | An ESD discharge return path routes beneath or across a sensitive IC keepout region. | Sheet return current path between the connector ESD entry and chassis return. | Relocate the ESD clamp and return vias to keep discharge currents at the board edge. |
| [`emc.shell_floating`](troubleshooting/more-drc-errors.md) | A shielded connector shell has no low-impedance return path to reference ground or chassis. | Shell pin connectivity and return impedance. | Bond the connector shell to chassis ground or a qualified RC termination network. |
| [`emc.shell_rc_cap_overvoltage`](troubleshooting/more-drc-errors.md) | Residual ESD voltage across a connector shell RC termination capacitor exceeds its voltage rating. | Peak transient voltage on the shell capacitor against `rating_v`. | Use a higher-voltage safety-rated capacitor or direct low-inductance chassis tabs. |
| [`emc.shell_single_tab`](troubleshooting/more-drc-errors.md) | A shielded connector shell relies on only one ground return tab, increasing return inductance. | Count of bonded shell return tabs around the connector body. | Connect all symmetric shell tabs to the return plane with low-inductance vias. |
| [`input.fuse`](troubleshooting/more-drc-errors.md) | Mains or power input protection rule check flagged missing or misordered upstream fuse placement. | Series placement order and clearance of the input fuse on the power entry net. | Place the input fuse first at the power entry connector before downstream components. |
| [`input.tvs`](troubleshooting/more-drc-errors.md) | Power or I/O input protection rule check flagged missing or misordered TVS placement. | Placement order of the TVS clamp relative to the entry connector and protected IC. | Place the TVS clamp directly at the connector entry on the routed signal path. |
| [`si.cmc_mode_conversion`](troubleshooting/more-drc-errors.md) | Common-mode choke mode conversion exceeds the high-speed channel limit. | Worst-case differential-to-common-mode conversion in dB against `max_conversion_db`. | Select a choke with lower mode conversion or remove the choke if not required. |
| [`si.cmc_third_harmonic`](troubleshooting/more-drc-errors.md) | Common-mode choke attenuation at the third harmonic exceeds the channel insertion-loss budget. | Differential insertion loss at the third harmonic against `max_loss_db`. | Select a higher-bandwidth common-mode choke suited to the link rate. |
| [`si.esd_capacitance`](troubleshooting/more-drc-errors.md) | ESD protection diode capacitance exceeds the channel ceiling for the link speed. | Diode junction capacitance curve against `ceiling_pf`. | Replace the ESD device with a lower-capacitance ultra-low-Cj array. |
| [`si.snapback_latch`](troubleshooting/more-drc-errors.md) | ESD diode snapback holding voltage is at or below the protected rail maximum voltage, risking latch-up. | `hold_min_v` of the snapback diode against `rail_max_v`. | Choose an ESD diode whose minimum holding voltage stays safely above the rail maximum. |
| [`si.trio_impedance`](troubleshooting/more-drc-errors.md) | A MIPI C-PHY 3-wire trio deviates from the target coupled impedance band. | Computed coupled trio impedance against the 100 ohm +/- 10 ohm target. | Adjust trio trace width, spacing or stackup dielectric height. |
| [`si.trio_return`](troubleshooting/zone-conflict.md) | A MIPI C-PHY 3-wire trio lacks a continuous reference plane along its route. | Reference plane continuity beneath all three trio conductors. | Route the trio over an unbroken reference plane or add return vias at layer changes. |
| [`si.trio_skew`](troubleshooting/more-drc-errors.md) | Intra-trio skew across a MIPI C-PHY 3-wire group exceeds the 2 ps limit. | Flight-time skew across the A, B and C conductors of the trio. | Length-match all three conductors of the trio closely along the route. |
| [`si.trio_spacing`](troubleshooting/more-drc-errors.md) | MIPI C-PHY intra-trio or inter-trio spacing violates minimum width-ratio rules. | Intra-trio gap (`>= 2.5 W`) and inter-trio gap (`>= 5 W`). | Widen the spacing between trio conductors and neighbouring trios. |
| [`si.usb4_redriver_last_before_port`](troubleshooting/more-drc-errors.md) | A USB4 channel places a redriver as the final active element before the receptacle where a retimer is required. | Active channel topology order before the USB4 port. | Replace the port-side redriver with a compliant USB4 retimer. |
| [`si.usb4_retimer_limit`](troubleshooting/more-drc-errors.md) | A USB4 channel cascades more than the allowed maximum of two retimers. | Count of recovered retimer hops along the USB4 channel. | Reduce the number of cascaded retimers to two or fewer. |
| [`si.crosstalk_mv`](troubleshooting/more-drc-errors.md) | Specialist SI review flagged coupled crosstalk voltage exceeding the configured mV limit. | Measured or simulated victim crosstalk amplitude in mV against the review rule ceiling. | Increase spacing between aggressor and victim traces or shorten the parallel run. |
| [`si.esd_return_um`](troubleshooting/more-drc-errors.md) | Specialist SI review flagged an ESD clamp ground-return path longer than the configured um ceiling. | Ground-return path distance in um from the ESD device pad to reference copper. | Place dedicated ground return vias directly beside the ESD clamp ground pad. |
| [`si.impedance_error_mohm`](troubleshooting/more-drc-errors.md) | Specialist SI review flagged trace impedance deviation exceeding the configured milliohm limit. | Absolute impedance error in milliohms against the target single-ended or differential impedance. | Adjust trace width, differential gap or reference stackup height. |
| [`si.return_gap_um`](troubleshooting/zone-conflict.md) | Specialist SI review flagged a reference-plane gap beneath a signal exceeding the configured um ceiling. | Reference-plane discontinuity gap in um beneath the signal path. | Close the plane split or reroute the signal over unbroken reference copper. |
| [`si.skew_ps`](troubleshooting/more-drc-errors.md) | Specialist SI review flagged intra-pair or bus skew exceeding the configured picosecond limit. | Measured flight-time skew in ps against the specialist review limit. | Add length-matching meanders or balance via transitions between matched legs. |
| [`encrypted_pdf`](troubleshooting/rule-not-supported.md) | A local datasheet PDF is encrypted and cannot be parsed offline by the native reader. | PDF encryption dictionary presence during datasheet RAG indexing. | Supply an unencrypted datasheet PDF in the local datasheets folder. |
| [`invalid_pdf`](troubleshooting/rule-not-supported.md) | A local datasheet file is not a valid PDF document and was skipped without inventing rows. | PDF header, xref table and object stream structure. | Replace the corrupted file with a valid datasheet PDF. |
| [`pdf_limit_exceeded`](troubleshooting/rule-not-supported.md) | A local datasheet PDF exceeds the bounded page or file-size safety limit. | File byte count and page count against `Limits`. | Provide a trimmed or bounded datasheet PDF within the configured limits. |
| [`truncated_pdf`](troubleshooting/rule-not-supported.md) | A local datasheet PDF starts with `%PDF-` but lacks a terminating `%%EOF` marker. | Presence of the trailing `%%EOF` marker in the PDF stream. | Re-download the complete datasheet PDF. |
| [`unsupported_pdf`](troubleshooting/rule-not-supported.md) | A local datasheet PDF uses an unsupported stream filter or encoding and fails closed. | PDF stream compression and CMap feature support. | Convert or provide a standard Flate-compressed text PDF datasheet. |

Some reports give a message without a code. For `impedance_deviations`,
compare the calculated impedance with the target and tolerance. Check the
stackup and track dimensions. For `return_via_findings`, check the reference
nets on both sides of the transition. If they match, check the distance to
a via that connects both planes. Do not join different nets.

## Checking a result yourself

```bash
python3 tools/kicad_roundtrip.py run my_board.kicad_pcb out/ build/hyperroute
```

This strips a copy of the board, routes it, imports the result and runs `kicad-cli pcb drc`. It
prints a JSON summary with the number of new DRC violations, which should always be 0. Your
board file is never modified.

### Compare hardware interfaces

Keep the project, board, schematic and all sheets together for each revision.
Use KiCad 10.0.9 and a HyperRoute executable. Give a new directory for each report.

For two revisions, give the baseline board first.

```bash
python3 tools/interface_diff.py old/unit.kicad_pcb new/unit.kicad_pcb --router build/hyperroute --out revisions
```

For two assembly variants, give one board and the two names in order.

```bash
python3 tools/interface_diff.py unit.kicad_pcb --variants A B --router build/hyperroute --out variants
```

The tool works on temporary copies. It uses the KiCad netlist for the schematic and the HyperRoute assembly list for each variant.
The assembly list applies the DNP flag and the field values of each variant to the base assembly.
An explicit DNP gives `dnp`. A part without a DNP flag in a valid assembly list has the KiCad default state `fitted`.
An absent or ambiguous assembly entry gives `unknown`.

The tool uses the saved reference and pin number as the key.
It includes all numbered pins except those of the support parts.
It identifies support parts by the prefixes `R`, `RN`, `C`, `L`, `FB`, `JP` and `SJ` before a digit.
Each pin includes the support parts on its net, with their values, nets and population.
This includes common pull-ups, pull-downs, series resistors and boot straps.

| File | Contents |
|---|---|
| `interface.json` | SHA-256 for each input file, title block revision, board silkscreen text, parity results and both sides of each pin. |
| `interface.md` | Counts and pin details for the firmware engineer. A question mark identifies missing data. |
| `findings.csv` | All rows except `unchanged`. The reviewer completes the last three fields. |

The status `changed` identifies a difference, an added pin or a removed pin.
The status `unchanged` requires complete data on both sides.
A missing sheet, failed parity check, missing netlist or invalid variant gives `not_checked` for all rows.
Incomplete pin data or unknown population gives `not_checked` for the applicable rows.
The file hashes can change even when the board revision stays the same.
A pin match does not prove firmware compatibility or electrical function.

### Write a review record

A review record joins the results of one routed board for the person who must approve it.
It is one JSON file and one HTML page. `kicad_roundtrip.py run` leaves its files in one folder.
Give the run file of that folder and the same router program:

```bash
python3 tools/kicad_roundtrip.py run my_board.kicad_pcb out/ build/hyperroute
python3 tools/review_record.py out/my_board.run.json --router build/hyperroute
```

To compare design rules against a baseline project (plan item 398), pass `--baseline-project` with
a baseline `.kicad_pro` file or a baseline `NAME.run.json` file. Use `--baseline-custom-rules` to
supply a separate baseline `.kicad_dru` file, `--baseline-audit-json` to supply a pre-computed
baseline audit JSON, and `--rule-approvals` to bind human-authored reasons and approvals to exact
change and input hashes:

```bash
python3 tools/review_record.py out/my_board.run.json --router build/hyperroute \
    --baseline-project base/my_board.kicad_pro --rule-approvals approvals.json
```

The comparison is separate from the DRC difference and from disclosed fabrication tier checks. Zero
new DRC violations do not prove compliance with the baseline rules. Formatting-only edits give no
rule change. A deleted or unreadable baseline file stops the tool with an error, and a malformed
custom rule sets `rule_changes.status` to `incomplete` with `all_clear` set to `false`. Approval of
the board alone does not approve any specific rule change. The tool never grants approval or
rewrites a rule.

Use `--compare-zone-fill-drc` to check the saved fill and two refills (items 414 and 448).
The tool copies the board, project and custom rules to a temporary directory.
The source files do not change. KiCad compares the saved fill with the first refill for
`stale_fill_detected`, `saved_only` and `refilled_only`.

The second check needs the KiCad 10.0.9 Python module (`pcbnew`).
KiCad opens a copy of the first result and refills the zones once more with the same rules.
The review compares the copper on each layer and net, teardrops, pad contacts, pad groups and DRC results.
A stable result means that the two refills agree. Both can have the same DRC errors.
If the check is incomplete, read the reason before you approve the board.

The tool writes `out/my_board.review.json` and `out/my_board.review.html`. Use `--json` and `--html`
to select other names. The tool runs the board audit (`--audit-board`) on the routed board. For an audit
with more options, such as `--plan` or `--net-bounds`, make the audit file first. Then use
`--audit-json audit.json` in place of `--router`.

The tool stops with an error if a file changed after the run, if the router program is not that of
the run, or if the audit file is of another board. In these cases, route the board again.

If a schematic is next to the board, `kicad_roundtrip.py run` copies it with its sheets into `out/my_board.schematic/`.
For an external sheet, add `--erc-sheet-root DIR` after the router name. Select the folder that contains the external sheets.
The tool checks each path after it resolves symbolic links. It refuses a file outside the project folder and the specified folder.
It gives each sheet a local name in the copy and changes the references in that copy only. The record gives the hashes of the copies.
The tool then runs KiCad's electrical rules check (ERC) on this copy. The record joins the ERC errors for open pins with the
findings of the board audit. If the ERC cannot run, or if a sheet is absent, the record gives the reason. This is not a pass.
KiCad gives no error when it cannot load a sheet below the first one. The tool thus runs the ERC on each sheet file, with not more than four
KiCad programs at one time. If KiCad refuses a sheet, the ERC has the status `not run`, and the reason gives the name of the sheet.

After the ERC, the tool compares a copy of the routed board with the schematic from the run.
The record keeps the schematic limitation in `not_shown` until KiCad completes the parity check.

The same files give the same bytes. Two runs with the same board, router and options also give the
same record. The record has no date, no duration and no local path.

**The program never completes the reviewer's fields.** Write your name, the date, your decision and
your comments in the `reviewer` block of the JSON file, or on a printed page. The tool does not
replace a JSON file in which a person completed one of these fields. It can replace the HTML page.

#### Review individual targets across revisions

1. Write a record with a catalog of targets for revision A.

   ```bash
   python3 tools/review_record.py A/demo.run.json --router build/hyperroute --review-anchors
   ```

2. Create a separate file `notes.json`. Use the [sidecar schema](../tools/review_record.schema.json) at `#/$defs/review_notes`.
   Copy the complete `review_anchors.revision` object from `A/demo.review.json` into `revision` in place of `{}` below.
   For a component, pad or net, copy one item from `review_anchors.objects` into `anchor`.
   For a point, use the document name from `review_anchors.document` and board coordinates in millimeters.

   ```json
   {
     "schema": "hyperroute-review-notes",
     "schema_version": 1,
     "revision": {},
     "notes": [{
       "anchor": {"kind": "point", "view": "pcb", "document": "demo.routed.kicad_pcb",
                  "x_mm": 12, "y_mm": 9.5, "layer": "F.Cu"},
       "note": "Check the gap at the connector.",
       "disposition": "Open"
     }]
   }
   ```

   Give each anchor a note, a human disposition or both. The layer is optional.
   The revision contains the SHA-256 values for the routed board, each schematic sheet, the project and the custom rules.
   It also identifies the active rules and the review coverage. A missing project or rules file gives `null`.

3. Compare the notes with revision B. Keep the two records in separate folders.

   ```bash
   python3 tools/review_record.py B/demo.run.json --router build/hyperroute \
       --review-notes notes.json --baseline-review A/demo.review.json
   ```

Without `--baseline-review`, the notes must match the current revision. Otherwise, they must match the specified baseline.
The tool stops with `revision_changed` if the revision on the notes is incorrect.
For an explicit comparison, `revision_changed` and `changed_inputs` show the differences between revisions.
The tool only reads the sidecar. It never transfers a decision to the approval fields for the board.

The JSON record keeps the original notes in `review_anchors.history`. The `results` array has the same order.
The HTML page shows each state, prior decision and reason. Review each target with `stale: true` again.

| State | Meaning |
|---|---|
| `current` | The target, its connections, the rules and the review coverage agree. |
| `moved` | The position or orientation changed. |
| `changed_underneath` | A change invalidated the decision. For example, `renamed` identifies a change to the reference. |
| `orphaned` | The target is missing or a net split. There is no new target. |
| `ambiguous` | More than one target matches. The note is orphaned and has no new target. |

The tool first checks the UUID in the same document and schematic instance.
If the UUID is absent or different, the reference, local geometry and pin connections must identify one target.
A net must keep its name and a common pin if it had pins.
A board change invalidates a point because the point has no object identity.
A change to the wires on a sheet can invalidate all symbol decisions on that sheet.

#### Review record fields

The [schema](../tools/review_record.schema.json) gives the type of each field. The fields are:

| Field | Meaning |
|---|---|
| `schema`, `schema_version` | The name and version of the record format. |
| `board` | The name of the board, from the file name. |
| `versions.hyperroute` | The version of HyperRoute that made the audit. |
| `review_anchors` | Optional catalog, revision, original notes and results for each target. |
| `versions.router_sha256` | The SHA-256 of the router program. Two builds of one version have different values. |
| `versions.kicad` | The version of KiCad that made the DRC reports. |
| `files.source_board` | The board that you gave to `kicad_roundtrip.py`. |
| `files.input_board` | The copy that was routed. It has no tracks and no vias. It has zones only with `--keep-pours`. |
| `files.project`, `files.custom_rules` | The `.kicad_pro` and `.kicad_dru` files beside the copy, or null. |
| `files.session` | The Specctra session from the router. |
| `files.output_board` | The routed board. Each entry in `files` has a `name` and a `sha256`. |
| `options.router` | The router options of the run. A file path is cut to its file name. |
| `options.files` | The name and SHA-256 of each file that an option names. |
| `options.zones_filled_for_input_drc`, `options.zones_filled_for_output_drc` | True if KiCad filled the zones before that DRC. |
| `rules.used_by_router` | The limits that the harness read from the project and gave to the router. |
| `rules.net_classes` | Each net class: its number of nets, clearance, track width, via diameter and via drill. |
| `rules.board_limits` | Each limit of the project. `router_option` is null if the router did not receive the limit. |
| `rules.custom_rules` | Each custom rule and its constraints. `ignored` is true if its severity is ignore. |
| `rules.not_supported` | Custom rules that the router did not apply, or applied as a different limit. KiCad still checks them. |
| `rules.without_effect` | Patterns and selectors that agree with no net, and other possible errors in the rules. |
| `rule_changes` | Comparison of baseline and candidate design rules (plan item 398), or null when no baseline was given. |
| `schematic_parity` | KiCad result (`passed`, `failed` or `not_checked`), counts by type, net conflicts and the reason for an incomplete check. |
| `rule_changes.status`, `rule_changes.all_clear`, `rule_changes.formatting_only` | `unchanged`, `changed` or `incomplete`. `all_clear` is true only when `status` is `unchanged` with no stale approval. |
| `rule_changes.baseline`, `rule_changes.candidate` | Hash-identified snapshot files (`present` or `absent`), audit source, and item 187/351/374 diagnostics. |
| `rule_changes.changes` | Additions, removals, changes and order changes across board minima, net classes, assignments, patterns, ordered custom rules, DRC severities and exclusions, with old/new values, sources, scope status, proven/possible nets, effective limit changes and hash-bound approval status. |
| `rule_changes.affected_nets` | Per-net summary of baseline/candidate classes, proven effective limit changes, status and reasons. |
| `rule_changes.approval_summary`, `rule_changes.stale_approvals` | Approval counts (`board_approval_covers_rule_changes` is always false) and unmatched stale approvals. |
| `zone_fill_drc` | Saved-fill versus refilled-zone KiCad DRC comparison (plan item 414), or null when `--compare-zone-fill-drc` was not set. |
| `zone_fill_drc.status`, `zone_fill_drc.stale_fill_detected` | `complete`, `no_zones`, or `not run`. `stale_fill_detected` is true when saved-fill DRC and refilled-zone DRC disagree. |
| `zone_fill_drc.saved_only`, `zone_fill_drc.refilled_only` | Violations present only in the saved fill and violations introduced only after KiCad refills zones. |
| `zone_fill_drc.stability` | The second check gives `stable`, `changed` or `incomplete`. The field is null if the first DRC comparison did not run. |
| `stability.pass_1`, `stability.pass_2` | Each pass gives the counts for copper unions, teardrops, pad groups, pad contacts, violations and open connections. A null value means that the pass did not finish. |
| `stability.first_difference` | The first change gives the layer, net, object and coordinates in nanometers. For a DRC change, the tool uses the location data that KiCad supplies. |
| `result.router_exit`, `result.timed_out` | The exit code of the router, and if the time limit stopped it. |
| `result.router_connections`, `result.router_connected` | The counts in the router report. Null if there is no report. |
| `result.kicad_connections`, `result.kicad_connected`, `result.kicad_open` | The counts of KiCad's connectivity, without pads off the board. |
| `result.kicad_off_board` | The connections left out because they end at a pad off the board. |
| `result.nets` | The number of nets with each status. |
| `result.off_board_pads`, `result.router_notes` | The pads off the board, and the notes of the router. |
| `nets` | One row for each net that has a pad. |
| `nets[].status` | `connected`, `open`, `one pad` (nothing to connect) or `not checked`. |
| `nets[].kicad_open`, `nets[].router_missing` | The open connections in KiCad's DRC, and in the router report. Either one makes the net `open`. |
| `nets[].tracks`, `nets[].track_mm`, `nets[].vias`, `nets[].layers`, `nets[].pads` | The copper and the pads of the net. |
| `nets[].reasons` | Why the router left the net open. |
| `drc.input`, `drc.output` | The violations before and after the route, with a count for each type. |
| `drc.new`, `drc.removed`, `drc.unchanged` | The difference between the two reports. A violation is the same if its type and its items are the same. |
| `drc.input.types_at_limit`, `drc.output.types_at_limit` | Types for which KiCad possibly cut its list. |
| `drc.severities`, `drc.checks_off` | The severities in the reports, and the checks that the project sets to ignore. |
| `finding_order` | The `finding_order` of the audit file: the count of each group, the rows with all joined findings, and the checks without a code. Null if the audit file does not have it. See [Finding order and finding pages](#finding-order-and-finding-pages). |
| `open_pins.erc.status`, `open_pins.erc.reason` | `complete`, or `not run` with the reason. |
| `open_pins.erc.kicad`, `open_pins.erc.sheets` | The version of KiCad that made the ERC, and the name and SHA-256 of each sheet. |
| `open_pins.erc.messages`, `open_pins.erc.types` | The number of ERC errors and warnings, and a count for each type. Excluded messages do not count. |
| `open_pins.erc.checks_off` | The checks for open pins that the project sets to ignore. |
| `open_pins.pins` | One row for each pin that the board audit or the ERC names, with the inputs first. |
| `open_pins.pins[].board` | The code of the board audit, or null if only the ERC names the pin. |
| `open_pins.pins[].erc` | The ERC messages of the types `pin_not_connected` and `pin_not_driven` for this pin. |
| `stackup.copper_layers` | The copper layers from top to bottom. |
| `stackup.impedance_inputs` | For each layer, if the board file has the data for an impedance formula. |
| `audit.source` | `router of this run`, or `file` for `--audit-json`. |
| `audit.verdict`, `audit.reasons` | The verdict of the audit and its reasons. `complete-clean` can have findings. |
| `audit.unverified_pad_shapes` | True if the audit could not check the exact shape of a pad. |
| `audit.sections` | One row for each audit. |
| `audit.sections[].finding_count`, `audit.sections[].findings` | The findings. `list` names the list in the audit file. |
| `audit.sections[].not_checked` | The parts of the audit that did not finish. Zero findings do not mean a pass if this list has a value. |
| `audit.sections[].facts` | The single values of the audit, such as counts and limits. |
| `audit.sections[].other_lists` | The length of each other list in the audit file. |
| `audit.sections[].data` | The full audit, if the tool has no summary for it. `finding_count` is then null. |
| `not_shown` | What the record does not show, such as impedance and thermal behaviour. Read this list first. |
| `reviewer` | `name`, `date`, `decision` and `comments`. Always empty from the program. |

KiCad stops its DRC list at 499 open connections, at 499 clearance violations and at 199 violations
of each other type. When a list is that long, the record names the type in `types_at_limit`.
If the list of open connections is that long, each net that is not in the list is `not checked`.
The counts in `result` come from KiCad's connectivity and have no limit.

A net with a pad off the board is `open`, because KiCad lists its connection. The counts in `result` do not
include that connection. A board can thus have all its counted connections and still have open nets.

The audit has its own clearance check. Its verdict can thus be `drc-failed` when KiCad finds no new violation.
The number in `audit.reasons` is from the audit, and the numbers in `drc` are from KiCad. Examine both.

The page shows at most 100 findings in each table. The JSON file has all of them.

### Repeat a benchmark record

Each new benchmark record stores the portable command, the SHA-256 hash of each input file,
the KiCad version, the session SHA-256 hash, and the result for each net. Repeat a record from
a clean checkout with one command:

```bash
python3 tools/bench_history.py repeat --series pc --router build/hyperroute
python3 tools/bench_history.py repeat PATH/TO/RECORD.json --router build/hyperroute --boards ecc83-pp pic_programmer
```

The command verifies the KiCad version and every source input hash before it routes a board.
It then runs the recorded command, verifies the exported `.dsn` hash, compares each `.ses`
session byte by byte, and compares the per-net results. It exits with code 1 and names each
mismatched board. Pass `--allow-legacy` for count-only verification of older records that
predate item 283.

### Make before and after pictures for a pull request

Use the manual workflow `.github/workflows/route-pictures.yml` when a pull request changes a route.
In GitHub, open **Actions**, select **route-pictures**, and click **Run workflow**.

- Set `pr_number` to the pull request number, and keep `base_ref` as `main` (or name another base branch).
- Leave `pr_number` empty and set `base_ref` and `head_ref` to compare two branches or commits directly.
- If both `pr_number` and `head_ref` are empty, the workflow compares `base_ref` with the commit that started the run.

The workflow uses `contents: read` only. It creates no branch, pushes no image, and never runs on `pull_request_target`.
It computes the merge base, builds `hyperroute` for the merge base and for the head commit, and prepares each of the five small demo boards of `kicad-roundtrip` (`ecc83-pp`, `complex_hierarchy`, `pic_programmer`, `StickHub`, `interf_u`) once with KiCad 10.0.9.
It routes the same exported DSN with both binaries.
For each board whose Specctra session differs, it imports both sessions, runs KiCad DRC, and runs `tools/visual_report.py`.
If a build, a route, an import, or a comparison fails, the workflow exits with an error and names the board.

Download the `route-pictures` artifact from the workflow run and open `index.html` offline in a browser.
The artifact holds only local files and no scripts or web links:

| File | Contents |
|---|---|
| `index.html` | Offline summary page. Links to each changed board, names every unchanged board, and lists the two commits and the SHA-256 hashes of every input and session. |
| `index.json` | Machine-readable record of the commits, KiCad version, elapsed time, changed and unchanged boards, and all input and session SHA-256 hashes. |
| `summary.md` | Markdown table shown in the GitHub step summary. |
| `<board>.diff.html` | Offline before and after copper diff page from `tools/visual_report.py` with a provenance panel that gives both commits and the input and session SHA-256 hashes. Written only when the board session differs. |
| `<board>.diff.json` | JSON summary for the changed board, including the final HTML SHA-256 and provenance block. |

You can run the same comparison locally against two built `hyperroute` binaries:

```bash
python3 tools/route_pictures.py compare \
  --base-router build-base/hyperroute --head-router build-head/hyperroute \
  --base-commit BASE_SHA --head-commit HEAD_SHA \
  --out route-pictures-out
```

Pass `--head-arg=--via-cost --head-arg=200` to test changed-route output with one binary.
On WSL2 Ubuntu with KiCad 10.0.9 at `6bd19235` (PC in use, no speed claims), the five small demos took 19.36 s with the same commit on both sides (0 changed, 5 unchanged) and 95.47 s with `--via-cost 200` on head (4 changed, 1 unchanged).
The GitHub Actions `workflow_dispatch` run time will be filed after the workflow merges to `main`.

### Check foreign copper in a power pour

Run a read-only audit on the saved board.

```bash
hyperroute --pcb-in stage.kicad_pcb --audit-json audit.json --report-html audit.html
```

Read `hygiene.pours` in the JSON file or **Power pours** in the HTML report.
The audit selects power and ground nets, layers of type power and nets with a declared current.
Each row identifies the zone by index (from zero), net and copper layer.

The audit uses the saved fill on that layer. It checks each island and excludes the holes.
If the layer has no saved fill, the audit uses the zone outline.
It excludes cutouts, higher-priority zones on other nets and rule areas that prohibit copper pours.
The outline cannot predict the clearance gaps that KiCad will make.
Refill the zones in KiCad and save the board before the final check.

- `intrusions` counts each foreign track, arc or via once per zone layer.
  A via counts only on layers in its span. A clearance gap alone does not count.
- `length_inside_um` gives the total length of track and arc centerlines inside the pour.
  A via or a track edge alone adds no length.
- `cut` means that a centerline crosses from boundary to boundary.
  This flag alone does not prove that the net is open. Check the return path.

For a net with two pads, add `--net-current VCC:2A` to specify the current.
For more pads, specify the source and load in `--currents-file`.

```json
{"connections":[{"net":"VCC","current_a":2,"from":"J1-1","to":"U1-3"}]}
```

Each `cross_sections` entry gives the estimated minimum copper section in mm² for that path.
The DC solver uses the same grid, zone geometry and parallel paths for both cases.
It subtracts foreign copper from the selected zone layer in the second case. It uses chords for arcs.
The model does not restore clearance gaps in a saved fill or simulate a KiCad refill.

For a cut, the cell size is at most one third of the narrowest track or arc width at a cut.
A small width on a large board can exceed the cell limit.
Zero means that the grid has no connected path. If a value is null, read `error`.
An empty list means that the net has no specified current.

### Explain a detour or via in the desktop editor

1. Open the routed board. In the 2D view, select a straight track or a via
   on a connected two-pad net. Select **Explain my detour** or **Explain my via**
   in the inspector. The test uses the full path between the two pads.
2. Read **Route explanation**. **Single lift passed** means that removal of
   that one object or constraint let the direct path pass on a private copy.
   **Intersection only** means that the test did not prove a cause. The
   result applies only to the path and layer in the test. A fixed obstacle
   on that span can still permit a different route. Incompatible pad layers
   can require a via. **Removable via** requires a verified replacement.
3. Select **Cancel search** to stop the trial. **SearchLimitReached** means
   that the trial used all 20,000 A* expansions. **Inconclusive** means that
   the selection or the input did not permit a test. Neither result proves
   that all other paths are blocked.
4. If **Review copper swap** is available, open the matching single root
   sheet and select the button. Supply the project limits, SPICE decks,
   heat loads and pair data for the normal copper review. Select **Check on CPU**.
   Inspect both sets of copper before you select **Accept**. **Reject** leaves
   the board unchanged. One **Undo** restores the original bytes. Use the
   editor **Redo** command to restore the accepted board.

The search can move up to three other two-pad nets. It keeps locked copper
and parts in place. It skips nets with arcs or special via construction.
The cost includes all affected tracks and adds 2 mm per via. Only a lower
cost can pass. The check needs KiCad 10.0.9 on PATH. Any violation or open
connection on the proposed board prevents a preview. The search uses local
files only. It does not save the board.

### Check long detours

Use `--report route.json` to inspect `detours.connections`.
A flag means that the track exceeds three times the pad-centre distance or uses more than two vias.
Use `--detour-ratio` and `--detour-vias` to change these limits.
A missing path has no length or via count. A zero pad-centre distance gives no ratio.

Add `--detour-retry` to try shorter paths on complete nets after verification.
A flagged path must lose length or vias. No measured path can get longer, gain a via or lose its connection.
A shorter path can still have a flag. Check the imported board with KiCad.

### Check the return path at a signal via

Use a native board with a copper stackup and saved zone fills. For example, run
`hyperroute --pcb-in board.kicad_pcb --return-via-mm 1 --return-cap-mhz 10 --return-cap-max-ohm 10 --audit-json audit.json --report-html audit.html`.
This command reads the existing copper. It does not route the board or fill zones.

Read `signal_integrity.reference_transitions` in the JSON report or **Reference transitions**
in the HTML report. The audit checks consecutive signal layers in stack order at each connected
group of vias or plated pins. It omits a change that uses the same continuous reference island.
The two reference fields give the layer and net on each side.

- `pass` means the nearest accepted return is at or below the distance limit (default 2.5 mm),
  and any stitching capacitor meets the reactance limit.
- `fail` means no accepted return is within the distance limit, no connected return exists,
  or every connected stitching capacitor has reactance above the impedance limit.
  A missing distance is `null`. It does not mean zero.
- `unknown` means the stackup is incomplete, a probe found no reference fill on one side,
  the probes found more than one possible reference, the frequency or impedance limit is not
  positive and finite, or a candidate stitching capacitor has no parseable capacitance value.
  Read the reason. Check the layer order, saved fills and capacitor values. If there are several
  possible planes or islands, examine each return path.

The advisory uses exact circular arc and circle geometry for contact between a via, a track,
a pad and a pour. It checks the barrel group centre and the tracks at the transition.
It starts at the nearest point on a straight segment or arc. It follows the track
in both directions to the end or the probe limit, whichever comes first.
The limit is the barrel diameter plus 0.25 mm, with a minimum of 0.5 mm.
On an arc, the distance follows the curve. A nearby fill beside the track does
not establish the reference.

For one reference net, the distance is to the nearest via or plated pin that connects
both islands. For different nets, the audit checks two-pad parts with a C reference
followed by digits and excludes parts marked DNP. Each pad must reach its reference
island directly or through copper on the pad layer and a connected group of barrels.
The audit reads the capacitor value in Farads (`capacitance_f`) and calculates the
capacitive reactance `|X_C| = 1 / (2 * pi * f * C)` (`impedance_ohm`) at `--return-cap-mhz`
(`frequency_hz`, default `10` MHz). It accepts a stitching capacitor only when
`|X_C| <= --return-cap-max-ohm` (`max_impedance_ohm`, default `10` ohm). A connected
stitching capacitor with no parseable value (missing, empty, `DNP`, `C`, `CAP`) gives
status `unknown` when no valid low-impedance capacitor already satisfies the distance limit.
Check parasitic inductance, assembly and board-level impedance separately.

These results are advisory. The existing via-only check uses its own limit and can still
flag a change between different nets when a capacitor connects them. The advisory does
not change the routing score, board verdict or exit code.

### Review copper density and layer symmetry

Refill the copper zones in KiCad. Save the board. Then run the audit.

```bash
hyperroute --pcb-in board.kicad_pcb --audit-board --audit-json audit.json --report-html audit.html
```

Use the maps as a review aid only. They do not predict board warp.
The audit adds no copper. Density flags do not change the verdict or the exit code.

For limits, add `--density-profile limits.json` to this command.
Use values that apply to your process and stackup. The example gives **test values only**.
No supplier has confirmed these values. The audit does not take limits from `--fab-profile`.

```json
{
  "schema_version": 1,
  "min_fraction": 0.1,
  "max_fraction": 0.5,
  "max_pair_delta": 0.2,
  "max_dielectric_delta_um": 50
}
```

Supply at least one limit. Omit limits that you do not know.
The audit accepts a value equal to a limit. Without a profile, it gives measurements only.

- `min_fraction` and `max_fraction` apply to each cell. Use fractions from 0 to 1.
- `max_pair_delta` limits the absolute difference between opposite layers and between cells at the same position.
  For example, 0.2 means 20 percentage points.
- `max_dielectric_delta_um` limits the absolute difference between opposite dielectric gaps in micrometres.
  Add the thicknesses of all plies between two adjacent copper layers to get one gap.
  A centre gap has no opposite gap. If the stackup is missing or incomplete, check `stackup_issue`.
  The audit can still compare copper layers in board order, from the outside to the centre.

In `copper_density`, the first cell starts at the minimum X and Y of the board outline.
Each cell is 5 mm square. Read cells from left to right, then from top to bottom.
`board_mm2` gives the board area in each cell. A cutout removes board area.
A cell with no board area has a null result. The layer total is the total copper area divided by the total board area.
The maps show C for a cell outside its limits and P for a difference outside the pair limit.

The audit estimates area with horizontal strips up to 5 µm high. It uses chords for arcs.
It counts tracks, pads, via lands and saved zone fills once where they overlap.
Drills remove copper from the affected layers. They do not change the board area.
Check values near a limit against the fabrication files.

Read `copper_density.rings` for each plated pad and via on each copper layer.
The record gives the position, net, UUID, drill dimensions, barrel state, ring status and cause.
A ring can have status `keep`, `remove`, `outside_span` or `unknown`.
A blind via has no barrel outside its span. A removed ring leaves the drill and plated barrel in its span.
The audit does not add barrel wall area to the planar copper area.

Compare `fraction` with `all_rings_fraction` on each layer. The second value includes all rings in the drill spans.
Both values exclude the same holes. The audit counts copper only once where shapes overlap.

The value `excluded_mm2` estimates the copper loss for one removed ring inside the board edges.
The audit excludes holes and copper that remains under the ring. A null value means that no area comparison applies.
Do not add these areas to calculate the change in density.

For an optional ring, a track or arc must reach the barrel. A zone must touch the land after refill.
If the saved zone flags disagree with the contact, the audit reports `unknown` and gives no density.
The same limit applies to a missing fill, a stale fill, an unknown span or an unsupported padstack.
The audit does not change the board or the obstacles in the router.

If a copper zone lacks a saved fill on any of its layers, the report gives no density.
This also applies to an empty zone with no saved fill polygons.
The audit cannot confirm the date of a saved fill. After routing or a repair, refill the zones and save again.
Open contours, copper graphics, custom pads, some layer-specific pad and via shapes, and grids above 250000 layer cells
can also prevent measurement. Read `issue` for the cause.

### Check fast signals near edges and foreign region crossings

Use a native board with a copper stackup and saved zone fills:

```bash
hyperroute --pcb-in board.kicad_pcb --audit-json audit.json --report-html audit.html
```

Set `--plane-edge-h N` or `--board-edge-h N` to change the distance limit in multiples
of dielectric height `H` above the reference plane (default `3`; set `0` to turn off
the check). Both options start the read-only board audit.

Read `signal_boundaries` in `--audit-json` or **Fast signals near edges and foreign
region crossings** in `--report-html`:

- **Plane edge (`si.plane-edge-proximity`).** For each fast net (clock, high-speed or
  differential pair), the audit measures the distance from the track edge to the
  boundary of its reference copper, including interior slots. It ignores internal
  keyhole bridges and the net's own touching via antipads. It reports the length below
  the limit in mm and in units of `H`, the minimum distance in mm, `H` and track widths
  `W`, and the cited limit source (TI SCAA082A / SZZA009; Sierra Circuits 2020 also
  advises `3 W` of reference plane on each side). If the stackup omits dielectric
  height `H`, the check reports `not_run` or `partial` and does not guess a value.
- **Board edge (`si.board-edge-proximity`).** For each fast net, the audit measures the
  distance from the track edge to `Edge.Cuts` (outer outline and cutouts) against the
  limit in units of `H` above the nearest adjacent reference plane.
- **Foreign region crossing (`si.foreign-region-crossing`).** The audit reads explicit
  designer regions (`floorplan`, `kicad_group` or schematic `sheet`) of concrete kind
  (`power`, `digital` or `analog_rf`) and builds each region's convex footprint hull.
  Tier-4 netlist-clustered regions are excluded by default until plan item 301 raises
  their agreement with designer groups. For each signal net, the audit measures the
  track length inside a region of a different kind and skips any net that has a pin in
  that region. Each crossing is a review point and not an error.

None of these checks adds a routing rule or changes the board verdict or exit code.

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

### Check passive part ratings

Check the voltage ratio of each capacitor, the power ratio of each resistor with a known current or power, and the current ratio of each inductor against cached part ratings:

```bash
hyperroute --pcb-in board.kicad_pcb --part-data parts.json --plan plan.json --passive-ratings --audit-json audit.json --report-html audit.html
```

Read `passive_ratings` in `--audit-json` or **Passive part ratings** in `--report-html`.

- **Margins.** A margin factor `M` (`>= 1.0`) requires `working / rated <= 1 / M`. Set the margin for each class with `--passive-cap-margin`, `--passive-res-margin` and `--passive-ind-margin`, or with top-level `passive_margins` in `--plan`. The default factor of `2.0` for each class is an assumption of HyperRoute with no published source.
- **Rail voltages.** Supply rail voltages in `--plan` under `rail_voltages`, for example `{"+3V3": {"voltage_v": 3.3, "source": "U1 LDO"}, "-12V": {"voltage_v": -12.0, "source": "inverting stage"}, "GND": {"voltage_v": 0, "source": "reference"}}`. HyperRoute also uses rail voltages from regulator analysis. If a rail voltage comes from a net name, the report sets `inferred_from_net_name` to `true` and adds an explicit note for that net.
- **Part ratings and DC bias.** Supply qualified ratings (`rated_voltage_v`, `max_power_w`, `max_current_a`, `rms_current_a`, `saturation_current_a`) in the local JSON cache (`--part-data`). Typical-only values are not accepted as maximum limits. When a capacitor record includes `dc_bias_capacitance` with a source and qualification, the report interpolates the effective capacitance at the working DC voltage and never extrapolates outside the measured range.
- **Unknown and unfitted parts.** A missing rating, an unqualified rating, an unknown rail voltage or an unknown current gives `unknown` (`passive_rating.unknown`) and never a pass. The report gives the total `unknown_count`. An unfitted part (`dnp` on the footprint or in `--assembly-variant`) gives `not_fitted` and no finding.

### Report supply rail PDN impedance

Calculate the lumped-element impedance `|Z(f)|` of each supply rail at each IC supply pin from the placed decoupling capacitors, their tracks and vias, the regulator model and the power/ground plane pair:

```bash
hyperroute --pcb-in board.kicad_pcb --part-data parts.json --pdn-impedance --pdn-target +3V3=3.3:0.05:0.5 --audit-json audit.json --report-html audit.html
```

Read `pdn_impedance` in `--audit-json` or **Supply Rail PDN Impedance** in `--report-html`.

For a four-pad NFM or X2Y capacitor, set the footprint property `HR_Feedthrough`.
Use the JSON fields in `tests/fixtures/feedthrough.kicad_pcb` on C1.
Give the resistance and inductance of **one** arm.
Give the stub inductance per mm at `reference_width_mm`.
Use `shared_h` for the common return inductance.
Read `pdn_impedance.feedthroughs` for the 50 Ω insertion loss and the two-terminal baseline from 10 to 1000 MHz.
If data are missing, the audit gives a reason and excludes the part from the shunt model.

- **Network model.** For each rail and supply pin, HyperRoute combines the VRM (`R_vrm`, `L_vrm`), overlapping power/ground plane pair capacitance and spreading inductance, each fitted capacitor (`C_eff`, `ESR`, `ESL`), and the track and via inductance of its connection. When `--part-data` holds a qualified Item 342 `dc_bias_capacitance` curve and the rail voltage is known, `C_eff` uses the interpolated DC-bias value; cached `esl_h` and `dc_resistance_ohm` override the default package assumptions (KYOCERA AVX `0.60` to `1.25 nH` package table and Sierra Circuits via-pair loop equation).
- **Sweep range and peaks.** The frequency sweep starts at `1 kHz` and stops at the quarter-wave plane lumped limit (half of the first cavity mode `c0 / (2 * L_max * sqrt(er))`). The report lists each series resonance and parallel anti-resonance peak with its cause from branch susceptance decomposition (`capacitor_series_resonance`, `parallel_cap_antiresonance`, `vrm_bulk_resonance`, `cap_plane_antiresonance`).
- **Target impedance.** HyperRoute computes `Z_target = voltage * ripple / step` only when you explicitly supply all three inputs via `--pdn-target NET=V:RIPPLE:STEP` or `pdn_rails` in `--plan`.
- **Model limits and kill criterion (item 343).** The model excludes IC package parasitics, on-die capacitance and inductance, and distributed plane cavity modes above the stated quarter-wave limit. No published measured board with a complete stackup, part list and VNA impedance dataset was available for hardware correlation, so the output stays a relative comparison between placements or capacitor populations with no pass or fail verdict (`relative_comparison_only: true`, `verdict: "informational"`).

These findings do not change the routed copper or the exit code.

### Check a plane pair and a load step

Use `--pdn-cavity NET=LOAD:VRM[:FMAX_MHZ[:RISE_NS:HOLD_NS:VMIN:VMAX]]` for one rail.
Specify the load and regulator pads as `Reference.Pin`.
Supply the nominal voltage, ripple fraction, current step and regulator model in the plan.

```json
{
  "schema_version": 1,
  "pdn_rails": [
    {"net": "+3V3", "voltage_v": 3.3, "ripple_fraction": 0.05,
     "current_step_a": 2, "vrm_r_ohm": 0.01, "vrm_l_nh": 5}
  ],
  "stages": [{"id": "verify", "stage": "verify"}]
}
```

```bash
hyperroute --pcb-in rail.kicad_pcb --plan plan.json --pdn-cavity +3V3=U1.1:U2.1:1500:10:50:3.135:3.465 --audit-json rail.json --report-html rail.html
```

This example applies a 2 A pulse at U1.1. The regulator connects at U2.1.
The pulse rises in 10 ns, stays at 2 A for 50 ns and falls in 10 ns.
The voltage limits are 3.135 V and 3.465 V.
Use the values for your circuit. The files in `tests/fixtures/pdn_cavity` contain this example.

Read `pdn_cavity` in the JSON report or **PDN cavity and load step** in the HTML report.
The audit makes no change to the copper or the verdict.
Use the results for comparisons. The model has no bench calibration.

- **AC.** The sweep starts at DC. The upper limit is 1 GHz unless you specify a value in MHz.
  Z11 gives the voltage at the load per ampere at the load. Z21 gives the voltage at the regulator plane contact per ampere at the load.
  The JSON report gives real and imaginary parts in ohms. The HTML report gives magnitudes.
  The report counts samples where the magnitude of Z11 exceeds the target.
  At each local maximum, it names the largest plane voltage term and the capacitor with the largest branch current.
  Without capacitors, it names the regulator. A narrow peak can occur between samples.
- **Step.** The native SPICE solver uses the extracted rail, an ideal return, the regulator and the fitted capacitors.
  It uses DC copper resistance and the PEX approximation for pours. The AC modes do not enter this separate transient model.
  The AC upper limit applies only to the frequency sweep.
  For the pulse, PEX uses the larger of 1 GHz and the reciprocal of the rise time.
  This rule keeps the circuit constant when you change the sweep. It does not establish the physical accuracy of the mesh.
  The JSON report includes the deck. Its initial sample interval is one thousandth of the rise time.
  The solver halves the interval until the waveform and both peaks agree on successive grids.
  A negative margin indicates a voltage outside the specified limits.
- **Time to settle.** The observation interval after the fall is ten times the sum of rise and hold times.
  The time to settle starts at the end of the fall.
  The voltage must stay within the limits from the final return to the end of the simulation.
  This period must include at least the last half of the observation interval and last at least one pulse duration.
  The two finest grids must agree on the return time to within two sample intervals.
  Otherwise, the report gives a null time, the status `unconfirmed` and a reason.
  A time in the report applies only to this observation interval.
- **Limits.** Use adjacent, filled supply and return planes. Specify both copper thicknesses and each dielectric thickness, Dk and Df.
  The model uses the plane pair from the lumped audit. The mesh has up to 16 cells per axis.
  A narrow slot or bridge can disappear. The model omits package and die parasitics.
  The AC calculation accepts up to 32 capacitors. The pulse solver accepts up to 127 unknowns.
  It stops at 12 refinements, 3 million samples per grid or 2 billion matrix entries per grid.
  If the voltage does not converge, the report gives no pulse margins.
  If the report says `unassessed`, read the reason for that calculation.
  Both calculations need explicit regulator resistance and inductance. Without pulse data, only the AC calculation can give results.

### Check insulation between voltage domains

Supply your insulation records in a UTF-8 JSON file beside the board. Use `--insulation-domains` with `--pcb-in`.
For a check after routing, add the same options to the DSN command.

```bash
hyperroute --pcb-in converter.kicad_pcb --insulation-domains insulation.json --audit-json audit.json --report-html audit.html
```

HyperRoute does not certify a board. It compares copper distances with the values that you supply.
It supplies no value and contains no table from a standard. Get each distance from the standard that applies to your product.

The values in this example are synthetic. Do not use them for a design.

```json
{
  "schema_version": 1,
  "domains": {
    "PRIMARY": ["HV+", "HV-"],
    "SECONDARY": ["GND", "+3V*"]
  },
  "pairs": [
    {
      "between": ["PRIMARY", "SECONDARY"],
      "working_voltage_v": 50,
      "peak_voltage_v": 80,
      "insulation_type": "basic",
      "pollution_degree": 2,
      "material_group": "IIIa",
      "standard": "EXAMPLE-STANDARD",
      "edition": "EXAMPLE-EDITION",
      "supplied_by": "Example Engineer",
      "min_clearance_mm": 2,
      "min_creepage_mm": 3
    }
  ]
}
```

Name two or more domains. Give each domain its nets as exact names or as patterns with `*` and `?`.
Names are case-sensitive. If a net is in two domains, the result is unknown for each pair with one of those domains.
Give one record for each pair of domains. A pair without a record is unknown.

| Field | Value |
| --- | --- |
| `between` | The names of two different domains. The order has no effect. |
| `working_voltage_v` | The working voltage in V. |
| `peak_voltage_v` | The peak voltage in V. It must not be less than the working voltage. |
| `insulation_type` | `functional`, `basic`, `supplementary`, `double` or `reinforced`. |
| `pollution_degree` | 1, 2, 3 or 4. |
| `material_group` | `I`, `II`, `IIIa` or `IIIb`. |
| `standard` and `edition` | The document that gives the distances, and its edition. |
| `supplied_by` | The person or team that supplied the record. |
| `min_clearance_mm` | The minimum distance through air, in mm. |
| `min_creepage_mm` | The minimum distance along the surface, in mm. |
| `min_slot_width_mm` | Optional unless a slot, cutout or unplated hole lies between the two domains. A slot or unplated hole narrower than this width gives no creepage credit and is bridged straight across. |
| `min_inner_clearance_mm` | Optional. The minimum copper distance on inner layers, in mm. Checked separately from outer-surface distances. |
| `min_interlayer_clearance_mm` | Optional. Give the minimum 3D distance between copper features on separate layers in mm. |
| `max_dielectric_field_kv_per_mm` | Optional. Give the maximum field through the stack in kV/mm. |
| `reduced_clearance_mm` | Optional. A reduced air distance in mm, less than `min_clearance_mm`. Applies only with a qualified coating construction and a qualifying document. |
| `reduced_creepage_mm` | Optional. A reduced surface distance in mm, less than `min_creepage_mm`. Applies only with a qualified coating construction and a qualifying document. |
| `construction` | Optional. A board-level or pair-level construction object with `outer_surface`, `inner_layer`, `coating_type` and `qualifying_document`. |

A pass needs all the fields except `min_slot_width_mm`, which is required only when a slot, cutout or unplated hole affects whether the creepage path passes. If you do not know a value, omit the field or use `null`.
The result for that pair is then unknown.

The audit gives one independent result for clearance and one for creepage for each pair of declared domains.

| Result | Clearance | Creepage |
| --- | --- | --- |
| Pass | All inputs are present and the lower limit of all paths meets the requirement. | All inputs are present, the surface model covers the board, no inner-layer or intermediate copper shortens the path below the limit, and the shortest surface path meets the requirement. |
| Fail | A measured air distance on `F.Cu` or `B.Cu` is less than `min_clearance_mm`. | The shortest surface path along `F.Cu`, `B.Cu` and board or opening edges is less than `min_creepage_mm`. |
| Unknown | An input is missing, two records disagree, some copper is not measured, or only the lower limit is less than the requirement. | The same causes apply, or the surface model does not cover the board geometry (for example a missing outline, open `Edge.Cuts`, missing board thickness for opposite faces, overlapping openings, a mixed-width cutout, or a narrow outer-edge notch). |

The air distance is the shortest straight distance between the copper of the two domains on one outer face.
The surface distance is the shortest path along the outer board surface (`F.Cu` and `B.Cu`), going around qualifying `Edge.Cuts` slots, cutouts and unplated holes (`>= min_slot_width_mm`), and wrapping over the board edge or opening walls using the board thickness when copper is on opposite faces.
A slot or unplated hole narrower than `min_slot_width_mm` gives no creepage credit: the surface path bridges straight across it.
A slot can increase creepage without increasing air clearance, so the two checks stay separate.
Every failure records its witness path points in `--audit-json` and draws the path on the board picture in `--report-html`.
The lower limit is the shortest path in plan view over all copper layers. The path can go through all other copper at no cost.
Other copper is the copper of the other domains, of nets without a domain and of objects without a net.
For example, `HV` and `LV` are 10 mm apart, and a third domain has copper from 2 mm to 8 mm between them.
The lower limit for `HV / LV` is then 4 mm. If the requirement is 8 mm, the result is unknown, and the reason names the third domain.
Ordinary solder mask and unqualified coatings also get no credit.

#### Isolation slots

If only creepage fails, the audit checks up to six alternatives for that pair.
It needs a known `min_slot_width_mm` and measured air and surface distances.
The slot crosses the line between the ends of the shortest surface path at a right angle.
The centers are at the midpoint, one third and two thirds of the line.
At each position, the distance between the round ends' centers is one or two times the required creepage.

The slot width is the larger of `min_slot_width_mm` and twice `--min-inside-radius-mm`.
The second value is the assumed cutter diameter (default 0.5 mm) for an unplated slot.
The audit uses the larger applicable copper clearance from the fabrication profile and the project rules.
The minimum material between the slot and an edge or hole is at least the cutter radius.
The profile and project limits for hole separation can increase this value.

In the audit JSON, `insulation.pairs[].isolation_slots.proposals` gives each alternative in mm.
`start_mm` and `end_mm` give the centers of the round ends in KiCad board coordinates.
Each proposal gives the original and new creepage, the gain, the air distance, the margins and the gaps.
A null `hole_gap_mm` means that the board has no other hole or cutout.
`rejections` gives the reasons for rejection. The audit changes no board file or verdict.

Check the cutter diameter with the manufacturer.
Review each alternative separately.
Check the items in `not_checked`, including board strength, flex fatigue and heat transfer.
After a board change, refill all zones in KiCad.
Do the audit again for all pairs.

#### Construction record and coating credit

Record the board construction at the top level of the JSON file or inside a pair record:

```json
"construction": {
  "outer_surface": "coated",
  "inner_layer": "laminate",
  "coating_type": "qualified_type1",
  "qualifying_document": "QUAL-REPORT-2026-01"
}
```

| Construction field | Permitted values |
| --- | --- |
| `outer_surface` | `uncoated`, `solder_mask`, `coated`, `potted` or `moulded`. |
| `inner_layer` | `none`, `laminate`, `cemented` or `potted`. |
| `coating_type` | `none`, `ordinary_solder_mask`, `unqualified_coating`, `qualified_type1`, `qualified_type2` or `qualified_coating`. |
| `qualifying_document` | Non-empty text that names the document that qualifies the coating construction. Use `null` if none exists. |

Ordinary solder mask and `F.Mask` or `B.Mask` layers never reduce a required distance.
A reduced distance applies only when all of these conditions are true:

- The construction record names `coated`, `potted` or `moulded` for `outer_surface`.
- The construction record names `inner_layer`.
- The construction record names `qualified_type1`, `qualified_type2` or `qualified_coating` for `coating_type`.
- The construction record gives a non-empty `qualifying_document`.
- The user supplies `reduced_clearance_mm` or `reduced_creepage_mm` in the pair record.

If a pair asks for a reduced distance without a qualified construction or qualifying document, the audit refuses credit. It reports `insulation.unqualified-coating` and uses the unreduced distance.
Each reduced distance in the JSON, HTML and text reports names its `qualifying_document`.

The audit reports inner-layer copper distances (`In*.Cu`) separately from outer-surface distances (`F.Cu` and `B.Cu`).
When a record gives `min_inner_clearance_mm`, the audit checks same-layer inner copper against it and reports `insulation.inner-clearance-low` if an inner layer is below the limit.
Outer coating credit never reduces `min_inner_clearance_mm`.

Set either inter-layer limit to start the Z check. Supply a positive value for each limit that you use.
Supply the thickness of each copper foil and each core and prepreg ply in the board stackup.
A missing thickness gives `unknown` even if the file gives the total board thickness.
The check uses the filled copper in zones. Refill the zones before the audit.

The check measures Z from the top of the front copper towards the back.
It uses the facing surfaces of the foils. It uses the first and last surviving lands for a via.
The native reader removes the layers in the backdrill span, including both ends.
Same-layer checks cover features that share a copper layer.
The Z check uses the shortest distance in the board plane and the Z gap to calculate the 3D distance.
It divides `peak_voltage_v` by the Z gap in um to get kV/mm. This limit applies even with a lateral offset.
The check uses the field limit that you supply. It does not predict breakdown or local field concentrations.

The audit lists each failure in `checks`. If all measurements pass, it gives the closest pair.
Read `layer_a`, `layer_b`, `dz_um`, `dist_3d_um`, `overlap_area_mm2`, `field_kv_per_mm` and
`witness_xyz` in the check reasons. The two XYZ points use um. Air and surface checks keep their own results.


If two records for one pair disagree, the report prints the two records and the fields that differ.
It does not select a value. A different `supplied_by` alone is not a conflict.

The check measures copper lines, rectangles, polygons and arcs on the board and in
footprints. It uses the rotation and corner geometry of chamfered and trapezoidal
pads. A drawing without a net can shorten the path between two domains.

The check cannot measure these objects. Each one prevents a pass for every pair, because a path can go through it:

- Zones without a saved fill on each of their copper layers, or with a fill that is not complete. Fill the zones and save the board before the check.
- Pads and vias with a custom pad stack, some custom pads and pads with invalid corner geometry.
- Tracks, arcs, vias, pads and holes without a valid position, size, drill or width.
- Copper on a net number that the board does not name.
- Text, unsupported graphics, barcodes, dimensions and images on a copper layer.
- Plating on the board edge.

The check uses only the metal parts that you specify in the hardware list.
It does not use the thickness of the insulation between layers.

Read `insulation` in the audit JSON or **Insulation requirements** in the HTML report.
The report prints each record with each finding. A failed pair gives the verdict `drc-failed` and exit code 3.
An unknown pair gives the verdict `incomplete` and exit code 2. This differs from `--net-bounds`, which does not change the verdict.

The reader rejects unknown or duplicate keys and impossible values with exit code 64.
A file that the program cannot open gives exit code 1. Without `--insulation-domains`, the reports omit this section.

#### Check surface distance during a direct route

Use `--route-surface` for an experimental direct route with two or more voltage domains.
Supply the native board that gave the DSN file.
Keep a readable `.kicad_pro` file beside each input. The two project files must be identical.
The router refuses a DSN track width below the project minimum (`min_track_width`).
It also checks this minimum on each candidate, the session and the native output.
Set `min_slot_width_mm` at or above the project minimum groove width.
Assign each net to exactly one domain. A domain can contain several nets.
Supply a complete record for each pair of domains. Give the full air and surface distances
and `min_slot_width_mm`. If the board has inner copper layers, also give
`min_inner_clearance_mm` for each pair.

```bash
hyperroute --input test.dsn --output test.ses --pcb-in test.kicad_pcb --insulation-domains domains.json --route-surface --report test.route.json
```

Use the same copper layers, in the same order, in both files.
Use round or rectangular SMD pads on `F.Cu` or `B.Cu`.
Give the board thickness for paths between opposite faces.
The router checks a through via on both faces and on each inner layer.
It does not support partial vias or backdrilling in this mode.
An inner track cannot use the extra surface distance around a slot.
If the insulation audit cannot measure a required path, the router rejects the candidate.
Use the same polygon outline and polygon cutouts in both files.
Do not use existing tracks, vias, zones, hardware envelopes, coating reductions, plans or checkpoints.
The router uses one worker and checks the full track width.
It skips the escape planner, track smoothing and repair that joins separate path fragments.
A failed check leaves the connection open. The router does not search for a detour around a failed surface path.

The file command `tools/kicad_roundtrip.py run` supplies the native board when you specify `--route-surface`.
It checks that the project and custom rule files agree with the originals.
It omits only the clearance value that represents creepage.
The router keeps each explicit clearance floor.
It applies the largest air clearance and custom clearance minimum to all nets.
Each custom creepage minimum must fit within every pair's full surface requirement.
The experiment refuses other custom constraints.

The report gives `surface_queries` for the segments and vias submitted for checking.
The count includes the route, the rounded session and the native output.
The router checks the shapes together against all domains, including intermediate copper.
`surface_rejections` counts rejected candidate paths. To count recovered connections,
compare connected pad pairs with a run that uses creepage as a clearance.
A failed final check stops output. An audit without this option does not change routing.

#### Surface distance comparison with KiCad 10.0.9

`tools/creepage_kicad_compare.py` and `tests/python/test_creepage_kicad_compare.py` compare HyperRoute's surface distance check against live KiCad 10.0.9 DRC (`kicad-cli pcb drc`).
Each fixture uses matching `.kicad_dru` creepage rules, `.kicad_pro` `min_groove_width`, and `--insulation-domains` records.
Each fixture runs in two versions: `10 um` inside the analytical limit (known violation) and `10 um` outside the limit (pass).
The staggered multi-slot fixture also runs against the `5.0 mm` creepage rule from KiCad issue 24523 (25 runs total).
HyperRoute produces byte-identical `--audit-json` output at `--threads 1` and `--threads 4` on every run.
Zero known violations pass in HyperRoute.

| Fixture | Analytical path (mm) | Limit inside / outside (mm) | HyperRoute (in / out) | KiCad 10.0.9 (in / out) | Cause of difference |
| --- | ---: | ---: | --- | --- | --- |
| Flat surface (`F.Cu`) | 8.0000 | 8.0100 / 7.9900 | fail (8.0000) / pass | fail (8.0000) / pass | Both tools agree within 1 um. |
| Rectangular `Edge.Cuts` slot end (2.0 mm wide, `>= 1.0 mm`) | 10.4853 | 10.4953 / 10.4753 | fail (10.4853) / pass | fail (10.4853) / pass | Both tools agree within 1 um. |
| Oval NPTH slot end (`2.0 x 8.0 mm`, `>= 1.0 mm`) | 10.0961 | 10.1061 / 10.0861 | fail (10.0961) / pass | fail (10.0961) / pass | Both tools agree within 1 um. |
| Narrow `Edge.Cuts` slot (`0.8 mm < 1.0 mm` minimum width) | 8.0000 | 8.0100 / 7.9900 | fail (8.0000) / pass | **pass** / pass | KiCad 10.0.9 ignores `min_groove_width` unless hidden `EnableCreepageSlot` is set (`m_minGrooveWidth` stays `0`). KiCad measures `10.1723 mm` around the narrow slot and misses the violation. |
| Narrow oval NPTH slot (`0.8 x 8.0 mm < 1.0 mm` minimum width) | 8.0000 | 8.0100 / 7.9900 | fail (8.0000) / pass | **pass** / pass | Same cause. KiCad 10.0.9 measures `10.0361 mm` around the narrow slot and misses the violation. |
| Circular NPTH hole (`4.0 mm` diameter, `>= 1.0 mm`) | 8.2570 | 8.2670 / 8.2470 | fail (8.2570) / pass | fail (8.2570) / pass | Both tools agree within 1 um. |
| Narrow circular NPTH hole (`0.8 mm < 1.0 mm`, `0.4 mm` pads) | 2.6000 | 2.6100 / 2.5900 | fail (2.6000) / pass | **pass** / pass | Same cause. KiCad 10.0.9 routes around the narrow hole instead of bridging across it and misses the violation. |
| Board-edge wrap-around, opposite faces aligned (`1.6 mm` thick) | 5.6000 | 5.6100 / 5.5900 | fail (5.6000) / pass | **pass** / pass | KiCad 10.0.9 checks creepage one copper layer at a time in 2D and does not check paths across the board edge between `F.Cu` and `B.Cu`. |
| Board-edge wrap-around, opposite faces offset `6.0 mm` (`1.6 mm` thick) | 6.8819 | 6.8919 / 6.8719 | fail (6.8819) / pass | **pass** / pass | Same cause (per-layer 2D creepage check only in KiCad 10.0.9). |
| Unplated hole-wall wrap-around between `F.Cu` and `B.Cu` (`1.6 mm` thick) | 7.6000 | 7.6100 / 7.5900 | fail (7.6000) / pass | **pass** / pass | Same cause (per-layer 2D creepage check only in KiCad 10.0.9). |
| Wide concave `Edge.Cuts` notch (`4.0 mm` wide, `>= 1.0 mm`) | 11.2111 | 11.2211 / 11.2011 | fail (11.2111) / pass | fail (11.2111) / pass | Both tools agree within 1 um. |
| Staggered multi-NPTH slots (KiCad issue 24523 pattern, `5.0 mm` rule and `±10 um`) | 2.9985 | 5.0000; 3.0085 / 2.9885 | fail (2.9985) / pass | fail (2.9985) / pass | Both tools catch the `3.0 mm` winding path against the `5.0 mm` rule and agree within `1 um`. KiCad issue 24523 affected a `10.99.0` development build and is not present in KiCad 10.0.9. |

#### Conductive hardware and package bodies

Add a `hardware` list beside `domains` and `pairs`. Give each envelope a unique name.
Use the exact footprint reference. For a conductive package body, set the KiCad footprint property `ConductiveHardware` to `yes`.
The list can also identify a body without this property.

This example shows two synthetic records for the domains above.

```json
[
  {"name":"Washer","reference":"MH1","hole":1,"layer":"F.Cu",
   "outline":{"diameter_mm":6},"potential":"SECONDARY","position_tolerance_mm":0.25},
  {"name":"Heat sink","reference":"Q1","layer":"B.Cu",
   "outline":{"width_mm":12,"height_mm":8},"potential":"PRIMARY","position_tolerance_mm":0.1}
]
```

- For each mounting hole, specify `hole`. Count only mounting holes in pad order, from 1 for each footprint.
  The audit uses the assembly rules. These include unplated holes with a drill diameter of 2 mm or more.
  The envelope center is the hole center.

- For a body, omit `hole`. The envelope center is the footprint origin.

- Specify one face per envelope. Use separate records for metal on both faces.
  A rectangle turns with the footprint. The check adds the position tolerance in all directions to the circle or rectangle.
  Use zero for a fixed position.

- For `potential`, give a domain name. A domain with only hardware can have an empty net list.
  If you omit the potential or use `null`, the audit checks the conductor against both sides of each pair.
  It cannot select a limit for this conductor.

The JSON report lists the envelopes in `insulation.hardware` and the problems in `insulation.hardware_unknown`.
The HTML report lists them under **Insulation requirements**.

An unknown potential, a missing envelope or an incomplete envelope prevents a pass for all pairs. A measured failure still gives `fail`.

The model uses the projection on the board face. It does not calculate the distance above the board.

### Limit copper overlap capacitance

Supply net roles and per-pair capacitance limits in a UTF-8 JSON file with `--copper-overlap`, or inside a routing plan under the top-level `"copper_overlap"` key. Use `--copper-overlap` with `--pcb-in`.

```bash
hyperroute --pcb-in converter.kicad_pcb --copper-overlap overlap.json --audit-json audit.json --report-html audit.html
```

The values in this example are synthetic. Do not use them for a design.

```json
{
  "schema_version": 1,
  "nets": {
    "HS_GATE": "switching",
    "SW": "driven_shield",
    "GND": "quiet"
  },
  "pairs": [
    {
      "between": ["HS_GATE", "GND"],
      "max_capacitance_pf": 5.0
    }
  ]
}
```

| Field | Value |
| --- | --- |
| `nets` | Optional object that maps exact net names to one of three roles: `switching`, `quiet` or `driven_shield`. |
| `pairs` | Optional list of net-pair limits. Each item has `between` (two different exact net names; order has no effect) and `max_capacitance_pf` (a positive number in pF). |

Specify at least one entry in `nets` or `pairs`. The audit exempts every net marked `switching` and every net in `pairs` from ground/power reference-plane coverage demands, so added ground copper never gives a better board objective score.

#### Formula and limits

For each pair of distinct copper layers $(L_a, L_b)$, HyperRoute computes the unshielded vertical overlap area $A_{a,b}$ between the copper of the two nets (tracks, arcs, pads, vias and filled zones, minus plated drill holes and minus any copper on intermediate layers between $L_a$ and $L_b$). It then estimates the parallel-plate capacitance from the physical stackup:

$$C_{\text{est}} = \sum_{L_a \neq L_b} \frac{\varepsilon_0 \cdot A_{a,b}}{\sum_{k} (d_k / \varepsilon_{r,k})}$$

where $\varepsilon_0 = 8.8541878128 \times 10^{-12}\ \text{F/m} = 8.8541878128 \times 10^{-3}\ \text{pF/mm}$, and $d_k$ and $\varepsilon_{r,k}$ are the thickness and relative permittivity of every dielectric ply between $L_a$ and $L_b$ in the KiCad stackup.

Every reported capacitance figure is a **parallel-plate estimate** only. It has these limits:

- It does not include fringing fields, same-layer edge-to-edge coupling, via-barrel-to-plane capacitance, package capacitance or solder-mask capacitance. For narrow tracks ($w \lesssim d$), fringing fields can add substantial capacitance above this estimate.
- For non-adjacent layers, the dielectric sum uses the declared dielectric plies and omits intermediate copper-thickness resin press-out. It assumes copper on an intermediate layer (such as a `driven_shield`) intercepts vertical parallel-plate field lines over the covered area.
- It uses the frequency-independent $\varepsilon_r$ values from the KiCad stackup without dispersion or glass-weave variation.
- If the stackup omits thickness or $\varepsilon_r$ (or has $\varepsilon_r < 1$) on any dielectric ply between overlapping layers, HyperRoute never guesses FR-4 defaults. It reports `unknown` with code `copper-overlap.stackup-missing`.
- If a net in a pair is absent from the board or has an unfilled copper zone or unsupported copper geometry, HyperRoute reports `unknown` with code `copper-overlap.not-measured` unless the already-measured copper alone exceeds `max_capacitance_pf`.

Read `copper_overlap` in the audit JSON or **Copper Overlap Capacitance Estimate** in the HTML report. A pair above its limit gives verdict `drc-failed` and exit code 3. An unknown pair gives verdict `incomplete` and exit code 2. Without `--copper-overlap` (and without `copper_overlap` in the plan), the reports omit this section and default behavior does not change.

## Plane antipad slots and same-net etching slivers

The whole-board audit (`--audit-board`, `--audit-json`, `--report-html`) runs two physical copper checks on native `.kicad_pcb` files. Both checks are read-only and deterministic.

| Finding code | What it checks | Default limit |
| --- | --- | --- |
| `merged_plane_antipad_slot` | Multi-hole merged antipad slots in reference planes (`filled_polygon` cutouts when refilled, or exact via, PTH and NPTH antipad unions when fills are absent) that adjacent-layer signal, differential-pair, clock or switching-loop traces cross. | Slot length `> 1.5 mm` or inter-hole copper web `< 0.15 mm` |
| `same_net_etch_sliver` | Non-overlapping air gaps between non-incident same-net tracks, routed arcs, vias and pads on the same copper layer where no other same-net copper bridges the gap. | `0 < gap < 0.09 mm` (`90 um`) |

Read `antipad_sliver_audit` in the audit JSON or **Plane Antipad Slots & Same-Net Etching Slivers** in the HTML report. Each finding gives exact coordinates in mm, slot or gap dimensions in mm and um, the copper layer, and the crossed net names. These findings do not change routed copper or exit codes.

## Switching commutation-loop geometry

The whole-board audit (`--audit-board`, `--audit-json`, `--report-html`) runs a read-only switching commutation-loop geometry audit on native `.kicad_pcb` files.
Pass `--commutation-loops FILE` with a UTF-8 JSON array or `{"loops": [...]}` object to audit declared loops alongside topology-inferred buck, boost, and half-bridge loops.

- **Copper geometry and loop area:** the audit traces the minimum-impedance closed AC current path across routed tracks, routed arcs, refilled pours, vias, and the nearest continuous return plane (`KiCadStackup::dielectrics_between`). It reports planar loop area (`mm²`), vertical loop flux area (`length_mm * h_mm`), copper path lengths, via transitions in the pulsed forward and return paths, and return-plane slot crossings linked to item 191 antipad slots and plane voids.
- **No inductance figure (plan item 307):** HyperRoute does not report partial inductance or overshoot voltage in this audit. Calibration of the item 196 closed-form estimate against **PyPEEC 5.8.0** (Mozilla Public License Version 2.0, `100 MHz`, cross-checked with FastHenry 3.0.1) on six loop fixtures (`bench/sweeps/2026-12-25_item307-partial-inductance/README.md`) exceeded the 30% kill limit:

| Fixture | `h` (mm) | Planar area (mm²) | Item 196 (nH) | PyPEEC full loop (nH) | Error vs full | PyPEEC pure PCB (nH) | Error vs pure PCB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `loop_small_4l` | 0.210 | 18.0 | 0.9031 | 1.5577 | −42.03% | 0.7454 | +21.15% |
| `loop_medium_4l` | 0.210 | 84.0 | 2.3454 | 3.3027 | −28.99% | 2.4333 | −3.61% |
| `loop_large_4l` | 0.210 | 220.0 | 3.9702 | 5.3161 | −25.32% | 4.4450 | −10.68% |
| `loop_small_2l` | 1.540 | 18.0 | 4.4809 | 4.3374 | +3.31% | 2.8301 | +58.33% |
| `loop_medium_2l` | 1.540 | 84.0 | 10.0613 | 9.6286 | +4.49% | 7.7277 | +30.20% |
| `loop_large_2l` | 1.540 | 220.0 | 16.2656 | 16.1436 | +0.76% | 14.1936 | +14.60% |

Because the error exceeds 30% under both references, the audit reports loop geometry and area only. Use an external field solver if you need loop inductance or ringing values. These findings do not change routed copper or exit codes.

### Input capacitor of a step-down converter

For each step-down converter in this audit, HyperRoute looks for a ceramic capacitor near the input pin. The result is `input_capacitor` in each loop of the audit JSON. The HTML report has a table and a drawing of each measured loop on the board.

- **Step-down stage.** A finding or a pass needs evidence of a step-down stage. If the evidence is not sufficient, the result is `not_known` with the reason. In a step-down stage, the inductor is the only path from the switching net to an output. The result is `not_checked` in these conditions:
  - The inductor connects the switching net to the supply net (step-up stage) or to a ground net (inverting stage).
  - The anode of a diode is on the switching net.
  - An output pin (`OUT`, `VOUT`, `PVOUT`, `VO`) is on a supply net, or on a net with a capacitor to the return net, that the inductor does not have. This shows a step-up stage with a filter in its input. If the net has no such evidence, or if one part connects it to the net of the inductor (a sense net), the result is `not_known`.
- **Capacitor on the switching net.** A capacitor from the switching net to a net with an inductor or a diode gives `not_known`, and `reason` names it. This can be the coupling capacitor of a SEPIC or Ćuk stage. A bootstrap capacitor, the capacitor of an RC snubber, and a capacitor to the supply net, to a ground net or across the inductor do not change the result.
- **Other parts on the switching net.** A transistor or a different part of an unknown function gives `not_known`. A stage with two external transistors can be a step-down stage or a step-up stage, thus it also gives `not_known`. Declare its loop to request the check.
- **Input pin.** The function of the pin selects the input (`PVIN`, `VIN`, `IN`). The name of the net does not. If the board has no pin functions, the supply net must be the only possible input of the part. If not, the result is `not_known`.
- **More than one input pin.** A number connects an input pin to its stage: `PVIN2` is the input of `SW2`. Each stage has its own result. If the input pins of one stage are on different nets, the result is `not_known`. If they are on one net, each pin must have a near ceramic capacitor for a `pass`. If only some of them have one, the result is `not_known`, and `reason` names the pad.
- **External diode.** A diode is in the loop when its cathode is on the switching net, its anode is on the return net and its type is a rectifier. The pin functions or the pad names `K` and `A` must show the polarity. The value must show the type, for example `Schottky`, `SS34` or `1N5819`. A TVS diode, a Zener diode or an LED is not in the loop. If the type or the polarity is not known, or if two rectifiers are possible, no diode is in the loop and the result is `not_known`. `low_switch_evidence` names each diode and gives the reason.
- **Kind of the capacitor.** A dielectric code such as `X7R` or `C0G` in the value shows a ceramic capacitor. A polarized footprint, the pins `+` and `-`, or a word such as `tantalum` shows an electrolytic one. A tantalum or polymer capacitor is in the electrolytic group. A chip footprint or a capacitance value alone is not evidence, thus the kind is `not_known`.
- **Distance.** The distance is the planar length of the copper path between the pad centers. It does not include the height of a via. The message gives the layer changes and a capacitor on the other side of the board. If more than one path is possible, the audit uses the path with the lowest impedance. A narrow path can be shorter. Thus the distance can be longer than the shortest path, but never shorter.
- **Capacitor array.** The check does not examine the capacitors in a part with more than two nets. If such a part is near and no other capacitor is sufficient, the result is `not_known`, and `reason` names the part.

| `state` | Meaning |
|---|---|
| `pass` | A ceramic capacitor is within the limit. |
| `warning` | No ceramic capacitor is within the limit. The result has a finding code. |
| `not_known` | The evidence is not sufficient. `reason` gives the cause, for example a near capacitor of an unknown kind. This is not a pass. |
| `not_checked` | The evidence shows that the stage is not a step-down stage, or the option is `0`. `reason` gives the cause. |

The default limit of 5 mm is a choice of HyperRoute, and each message says so. Manufacturers say "as close as possible" and usually give no distance. For example, Texas Instruments SLYT614, page 11, step 1, says: "Place the input capacitor as close to the IC as allowed by manufacturing rules." Change the limit for all converters with `--converter-input-cap-mm N`. For one converter, declare its loop in `--commutation-loops FILE` with `input_cap_max_mm` and `input_cap_rule`, the sentence that the finding shows:

```json
[{"input_cap_ref": "C1", "high_switch_ref": "U1", "supply_net": "VIN", "return_net": "GND",
  "topology": "buck_monolithic", "input_cap_max_mm": 3, "input_cap_rule": "Datasheet of U1, layout section."}]
```

The tests of this check on real boards are limited. Only one of the 29 test boards has a step-down stage with pin functions, thus these boards do not show that the check has no wrong findings.

A finding is a warning and not a DRC fault. Some datasheets accept an electrolytic input capacitor. Read the datasheet before you change the board.

## Power-stage polygon bridges and nested zone families

Use `--power-stage-pours` or top-level `zone_families` in `--plan` to synthesize
priority-nested power-stage pours for switching stages.
Each family binds required terminal pads, allowed layers, `connect_pads` mode
(`yes`, `thermal`, or `thru_hole_only`), explicit priority nesting
(`SW` priority 4, `VIN` and `VOUT` priority 3, multilayer `GND` priority 0),
optional `max_load_vias` limits, and linked parallel output zones fed by a
deterministic IPC-2152 multi-via cluster at the inductor pad.
After zone refill, the audit measures surviving copper neck width between required
terminals against `min_neck_um` and rolls back to the pre-pour board on failure.
Default routes do not change when `--power-stage-pours` is off and `zone_families` is empty.

## Variable-width and dual-side high-current copper corridors

Use `--wide-corridors` or top-level `wide_corridors` rules in `--plan` to synthesize
general obstacle-avoiding variable-width copper strips across `F.Cu`, `B.Cu`, or
`both` sides (Plan Item 1105).

- **Multi-radius width-preferring pathfinder:** Precomputes an 8-level clearance ladder
  from `target_width_mm` down to a mandatory `min_width_mm` floor (automatically raised
  to the IPC-2152 electrical width floor whenever `target_current_a > 0`), runs
  deterministic width-preferring Dijkstra across single or dual sides with configurable
  `side_transition_cost`, and simplifies each rasterized strip into clearance-checked
  KiCad zones. Multiple rules run sequentially so later corridors avoid earlier ones,
  retrying up to `max_passes` (default `4`) putting pinched nets first.
- **Phase-optimized `3 × 3` overlap via stitching:** On dual-side (`"side": "both"`)
  corridors, every same-net `F.Cu ∩ B.Cu` overlap patch evaluates all 9 sub-pitch
  `(px/3, py/3)` grid phase offsets (`px, py in {0, 1, 2}`) to maximize legal stitching
  via count while honoring `via_in_pad=false` by default, drill spacing, keepouts, and
  foreign copper across all inner and outer layers.
- **Placement corridor reservation & IPC-2152 sign-off:** `PlacerOptions::wide_corridors`
  adds opt-in unobstructed single-side and dual-side corridor capacity scoring during
  placement without changing default placement when empty. Any corridor that cannot meet
  its declared IPC-2152 minimum neck width (`wide_corridor.neck_below_ampacity`) or
  required transfer-via count (`wide_corridor.transfer_via_shortfall`) is explicitly
  refused and reported under `wide_corridors` in `--report` JSON — HyperRoute never
  silently narrows below an electrical current floor. Default routes remain byte-identical
  when `--wide-corridors` is off and `wide_corridors` is empty.

## Rated heatsinks and explicit chassis contacts

HyperRoute supports opt-in case-top (`CaseTop`) and outer-face board (`BoardRegion`) contacts
linked to shared heatsinks or lumped chassis nodes (`include/kr/thermal_contacts.hpp`).
All reported temperatures are simulation results and are not validated against hardware measurements.

### Contact rules

- Supply each contact with `confirmed = true` to enable cooling credit. An unconfirmed contact,
  blocked contact, unfilled air gap (`gap_mm > 0` without a thick enough TIM pad), or zero overlap
  earns `0 W` of cooling credit and masks no surface area.
- Specify the interface path with direct thermal resistance (`K/W`), TIM parameters (`mm`,
  `W/(m*K)`, `mm2`), or both in series.
- Specify each heatsink with either a constant `R_sa` (`K/W`) or a strictly increasing natural-convection
  curve `[(power_w, r_sa_k_per_w), ...]` and an explicit ambient or enclosure temperature (`C`).
  Forced-airflow curves are deferred to Plan Item 154.
- Active contacts mask the covered area fraction so convection and radiation are counted at most once.
- Removing `thermal_contacts` or passing an empty configuration restores the base model bit-for-bit.

### Documented assembly fixtures

The test suite (`tests/test_thermal_contacts.cpp`) and factory helpers provide two clean-room
assembly fixtures built from published primary-source datasheet parameters:

1. **Shared TO-220 natural-convection heatsink (`make_documented_dual_to220_sink_config`)**:
   two TO-220 power devices (`Q1`, `Q2`, `R_jc = 1.4 K/W`, `R_jb = 20.0 K/W`, `100 mm2` tab face)
   mounted through Henkel Bergquist Sil-Pad 900S (`t = 0.229 mm`, `k = 1.6 W/(m*K)`,
   `R_tim = 1.43125 K/W`) to a Boyd/Aavid 529802B02500G natural-convection extruded heatsink curve
   (`[(1 W, 5.2 K/W), (5 W, 4.4 K/W), (10 W, 3.8 K/W), (20 W, 3.2 K/W)]` at `25 C` ambient).
2. **Board-to-chassis pad (`make_documented_chassis_contact_config`)**:
   a bottom-layer copper contact through Henkel Bergquist Gap Pad TGP 1500 (`t = 1.0 mm`,
   `k = 1.5 W/(m*K)`) to a lumped aluminum enclosure node (`R_sa = 2.5 K/W`, `enclosure_c = 40 C`),
   which emits `thermal_contact.lumped_chassis_limit` to state the isothermal wall assumption.

## Gate-drive and switching-return loops

Use `gate_loops` in a routing plan. Specify the driver output in `drive_net` and the
return in `return_net`. Use the switching node (for example, `SW`) for the high side.
Use the ground return for the low side. For a series resistor, also specify
`series_resistor_ref` and the net from the resistor to the gate in `gate_net`.
The plugin plan format cannot store these constraints.

The router routes the return first. It tries to keep the drive within
`max_separation_um`. Set `same_layer_only` to request one signal layer that the
drive pads can use. If the corridor blocks a connection, the router can relax the
corridor and then the layer restriction. Check the audit after you refill the zones.

Read `signal_integrity.check_gate_loops`, `gate_loops` and `gate_loop_hazards` in
the JSON report or **Gate-Drive and Switching-Return Loops** in the HTML report.
For a `GateLoopHazard`, check the loop area (`loop_area_mm2`) and maximum separation
(`max_separation_mm`). The audit uses a pour only between contacts on the return path.
If the drive changes layers, check `driver_return_via_mm` and `fet_return_via_mm`.
A return via must connect the applicable layers at each end.

## Parallel runs and backward coupling

The board audit (`--audit-board`, `--audit-json`, `--report-html`) measures parallel
runs between every pair of nets on the same layer and on adjacent signal layers.
The measurement includes straight segments, diagonal tracks and arcs. The total does
not change when a track is divided into shorter segments. For adjacent signal layers,
the report states whether a filled reference plane sits between the two layers
(`reference_plane_between`). Overlaps with a reference plane between them stay in the
shielded total and do not trigger length or coupling findings.

Without user limits, `parallel_runs.status` is `list_only`. The report lists each net
pair by layer, gap, height above the reference plane and estimated backward coupling,
with no findings and no change to the board verdict.

To set net-class limits from the command line, pass `--max-parallel`:

```bash
hyperroute --pcb-in board.kicad_pcb --audit-board \
  --max-parallel "CLK:0.2=5,0.4=12,0.8=25,1.2=40" \
  --audit-json audit.json --report-html audit.html
```

Each `--max-parallel` entry gives one net class (or `*` for all classes) and up to
four `GAP=LENGTH` pairs in mm, as in Allegro `Max Parallel` rules. You can also place
a `parallel_runs` object in a routing plan (`--plan`):

```json
"parallel_runs": {
  "aggressors": ["CLK*"],
  "victims": ["ADC_*"],
  "permitted_groups": [{"name": "spi_bus", "net_patterns": ["SPI_*"]}],
  "class_rules": [
    {"net_class": "CLK", "limits": [{"max_gap_mm": 0.2, "max_length_mm": 5.0}]}
  ],
  "max_length_mm": 10.0,
  "max_gap_mm": 0.5,
  "max_backward_coupling": 0.05,
  "exempt_diff_pairs": true,
  "exempt_length_groups": true
}
```

By default, the two sides of a differential pair and two nets in the same length
group are exempt (`exempt: true`) and produce no error.

When the board has a complete stackup and a filled reference plane, the audit
estimates the saturated near-end crosstalk coefficient `Kb = 0.25 * (kC + kL)` with
a 2D quasi-TEM electrostatic Method of Moments model (dielectric-slab image series
for microstrip; parallel-plate conformal Green's function for stripline and broadside
dual-stripline). The estimate is an upper bound for matched lossless lines whose
parallel length reaches or exceeds the saturation length `v * tr / 2`. It assumes
infinite reference planes and ignores solder mask and nearby shielding tracks.
Without a stackup or reference plane, `Kb` is `null`. If you declare
`max_backward_coupling` on a board without a stackup, the check emits
`parallel-run.unassessed` and never gives a pass.

## Inspect an EAGLE board

Use `hyperroute --input board.brd --cross-format-report eagle.json` for a local EAGLE XML board.
Read `route_refusals` before you request a session. Supply missing rules in the source board.
See [EAGLE XML boards](CROSS_FORMAT.md#eagle-xml-boards) for the required parameters and limits.

## Return a routed session to Altium Designer and Cadence Allegro

HyperRoute reads native Altium Designer (`.PrjPcb` and `.PcbDoc`) and Cadence Allegro (`.brd` with optional Extracta `.txt` supplement) boards and writes a Specctra session (`.ses`).
Before you import a `.ses` file into Altium Designer or Cadence Allegro, run the target compatibility check:

```bash
hyperroute --input routed.ses --check-ses-target altium --report altium_compat.json
hyperroute --input routed.ses --check-ses-target allegro --report allegro_compat.json
```

The command reads the session file, checks every section, padstack, wire, via, unit, and identifier against the documented accepted list of the target tool, and writes a JSON report.
Exit code `0` means that the check found no unsupported feature (`"compatible": true`).
Exit code `3` means that the target import drops, alters, or rejects one or more features (`"compatible": false`).
Read each entry in `issues` for the code (`ses.import_*`), disposition (`dropped`, `altered`, or `rejected`), feature name, line number, object, and reason.

### Verification status

**Live import verification in licensed Altium Designer and Cadence Allegro has not been run yet.**
The report always sets `"live_vendor_verified": false` until a user completes and files a live import and native DRC check in each licensed tool.
If a live import drops routed copper or changes a net assignment, stop and file the evidence so the project can open a native writer item.

### Documented vendor import paths and primary sources

- **Altium Designer** (Altium Designer Technical Documentation, *Ensuring PCB Readiness for Specctra-compatible Routers* and *Specctra Design* Import/Export pages on `altium.com/documentation`):
  - Export from the PCB editor: **File > Export > Specctra Design** (`*.dsn`), or add a **Specctra Design PCB** output in an `.OutJob` file.
  - Import into the active PCB editor document: **File > Import > Specctra Design** (or **Specctra Route** `*.rte` through the **File > Import** dialog with the default Specctra extension enabled).
  - **File extension note:** Official Altium Designer documentation names Specctra Design (`*.dsn`) and Specctra Route (`*.rte`) files. Verify whether your Altium Designer release accepts `.ses` directly in the import dialog or requires a `.rte` route file.
- **Cadence Allegro / OrCAD PCB Editor** (Cadence *SPECCTRA Design Language Reference* and Allegro PCB Editor `specctra_in` command reference):
  - Export: **File > Export > Router** (or Allegro router interface export) to write the `.dsn` file.
  - Import: **File > Import > Router** (or **File > Import > SPECCTRA** in earlier releases), or run `specctra_in` in the Allegro command console.
  - Ensure `PADPATH` and `PSMPATH` resolve every via padstack name that `(library_out ...)` and `(network_out ...)` reference.

### Accepted and rejected Specctra session features

| Session feature | Altium Designer (`altium`) | Cadence Allegro (`allegro`) | Finding code when violated |
| --- | --- | --- | --- |
| `(session <name> ...)` and `(base_design <name>)` | Accepted (required, valid ASCII names) | Accepted (required, valid ASCII names) | `ses.import_parse_error`, `ses.import_invalid_identifier` |
| `(routes (resolution <unit> <value>))` | Accepted: `um`, `mm`, `mil`, `inch` with positive finite scale; rejects `cm` | Accepted: `um`, `mm`, `cm`, `mil`, `inch` with positive finite scale | `ses.import_unsupported_resolution` |
| `(parser ...)` metadata | Accepted: `host_cad`, `host_version`, `string_quote "`, `space_in_quoted_tokens`, `case_sensitive`, `constant` | Accepted: same standard parser metadata | `ses.import_dropped_section`, `ses.import_invalid_identifier` |
| `(placement ...)` component moves | Dropped (open PCB placement stays unchanged) | Dropped without separate placement back-annotation | `ses.import_dropped_section` |
| `(was_is ...)` pin and gate swaps | Dropped (no schematic back-annotation) | Dropped without separate schematic ECO / `.wi` back-annotation | `ses.import_dropped_section` |
| Extra sections (`keepout`, `class`, `rule`, `plane`, `supply_pin`, `teardrop`) | Dropped | Dropped | `ses.import_dropped_section` |
| `(library_out (padstack ...))` shapes | Accepted: centered uniform circular shapes across 2 or more contiguous copper layers (through or blind), `(attach off)` | Accepted: centered uniform circular shapes across 2 or more copper layers, `(attach off)`, matching `PADPATH` names | `ses.import_unsupported_via` |
| Buried-only vias, skip-layer spans, single-layer padstacks, non-circular/offset/non-uniform padstacks, `(microvia ...)`, `(backdrill ...)`, wildcard layers (`signal`, `power`, `pcb`) | Rejected or altered | Rejected or altered (buried-only padstacks are accepted on Allegro when defined in `PADPATH`) | `ses.import_unsupported_via` |
| `(wire (path <layer> <width> x1 y1 ...))` | Accepted | Accepted | `ses.import_unsupported_wire` |
| `(wire (polyline_path ...))` and `(type ...)` wire qualifiers | Dropped / rejected | Accepted (`type` must be `normal`, `route`, `fix`, `protect`, or `shove_fixed`) | `ses.import_unsupported_wire` |
| Curved or area wires (`arc`, `curve`, `qarc`, `polygon`, `rect`, `circle`, `window`) and wire extensions (`teardrop`, `clearance_class`, `attr`) | Dropped or altered | Dropped or altered | `ses.import_unsupported_wire` |
| `(via <padstack> x y)` | Accepted only when `<padstack>` is declared in `(library_out ...)` with no extra via extensions | Accepted only when `<padstack>` is declared in `(library_out ...)` with no extra via extensions | `ses.import_unsupported_via` |
| Copper layer names | Must use Altium names: `TopLayer`, `BottomLayer`, `MidLayer1`..`MidLayer30`, `InternalPlane1`..`InternalPlane16` | Must use uppercase ASCII ETCH names (`[A-Z][A-Z0-9_-]*`, 1 to 31 characters) | `ses.import_invalid_identifier` |
| Net and padstack identifiers | ASCII without whitespace, quotes, parentheses, backslashes, or wildcards (padstack names also forbid `/`; net names also forbid `:`, `[`, `]`) | Same as Altium, and net names must not contain `/` | `ses.import_invalid_identifier` |

### Procedure for Altium Designer

1. Keep an unmodified copy of the source `.PrjPcb` and `.PcbDoc` files.
2. Route the board and write the session file:
   ```bash
   hyperroute --input board.PrjPcb --cross-format-report out/altium.json --output out/altium.ses
   ```
3. Run the Altium session compatibility check and confirm exit code `0`:
   ```bash
   hyperroute --input out/altium.ses --check-ses-target altium --report out/altium_compat.json
   ```
   Do not continue if exit code is not `0`. Resolve each reported issue first.
4. Open the original unrouted `.PcbDoc` in Altium Designer. Confirm that the Specctra feature is enabled in your installation.
5. Select **File > Import > Specctra Design** (or the Specctra Route `.rte` import entry in **File > Import**). Select `out/altium.ses` (or the `.rte` copy if your Altium release filters strictly on `.rte`).
6. Confirm that all component positions stay unchanged and that every copper layer matches the layer stackup.
7. Repour all polygon pours (**Tools > Polygon Pours > Repour All**).
8. Run **Tools > Design Rule Check** with all project rules enabled, and verify:
   - zero new clearance, width, annular ring, or hole DRC violations;
   - zero unrouted nets compared with `out/altium.json`;
   - zero changed net assignments on any pad or track.
9. Save the DRC report, the Altium Designer version string, and the input/output hashes to file live verification evidence for Plan Item 313.

### Procedure for Cadence Allegro / OrCAD PCB Editor

1. Keep an unmodified copy of the source `.brd` file and optional Extracta `.txt` supplement.
2. Route the board and write the session file:
   ```bash
   hyperroute --input board.brd --input-supplement board.extracta.txt --cross-format-report out/allegro.json --output out/allegro.ses
   ```
3. Run the Allegro session compatibility check and confirm exit code `0`:
   ```bash
   hyperroute --input out/allegro.ses --check-ses-target allegro --report out/allegro_compat.json
   ```
   Do not continue if exit code is not `0`. Resolve each reported issue first.
4. Open the original matching `.brd` database in Cadence Allegro or OrCAD PCB Editor. Confirm that `PADPATH` and `PSMPATH` contain every via padstack name listed in `out/allegro.ses`.
5. Run **File > Import > Router** (or enter `specctra_in` in the command console) and select `out/allegro.ses`.
6. Inspect the Allegro import log for unresolved padstacks, skipped wires, or dropped sections.
7. Update all dynamic copper shapes (**Display > Status > Update to Smooth**).
8. Run **Tools > Update DRC** and **Tools > Quick Reports > Netlist / Unconnected Pins Report**, and verify:
   - zero new Constraint Manager spacing, physical, or via-span DRC violations;
   - zero unexpected unconnected pins compared with `out/allegro.json`;
   - zero changed net names or component placements.
9. Save the Allegro version string, `specctra_in` log, DRC report, and input/output hashes to file live verification evidence for Plan Item 313.

## Find text collisions on drawings

Run one check for the schematic and one for the board.

```sh
hyperroute --text-collisions root.kicad_sch --report sheets.json
hyperroute --text-collisions board.kicad_pcb --report assembly.json
```

The check does not move text. Omit `--report` to print the JSON. Exit code 0 means
all drawings passed. Exit code 3 means at least one collision or an incomplete check.
Read `drawings[].scope` for the full sheet path or fabrication layer. Check
`unavailable` before you use a result. Each entry in `collisions` gives the
`first` object in blue and the `second` in orange. Save the decoded `svg` string
as a local SVG file to see the pair. An object without a UUID has an `@` byte offset.

On a sheet, the check compares visible text with other text and symbol strokes.
Each instance uses its own unit and reference. On a board, the check compares a
reference with its footprint outline and other text on the same fabrication layer.
It checks outline strokes, so a reference inside a body can be clear. It does not
use pads as a substitute for missing fabrication graphics.

The check uses printable ASCII strokes from the KiCad default font. It reports
missing sizes, unsupported fonts, italic text, markup and unresolved text
variables as unavailable. It resolves `${REFERENCE}` and `%R` on footprints.
It uses the default schematic drawing settings. Check custom project settings
against the KiCad plot. Curves use short straight segments.

## Inspect an EasyEDA Standard board offline

HyperRoute reads local EasyEDA Standard PCB JSON documents (`head.docType == "3"`) without an online service (Plan Item 493).

```bash
hyperroute --input board_easyeda_std.json --cross-format-report out/easyeda.json
```

- **Document check before conversion.** HyperRoute rejects EasyEDA Pro archives (`.epro`), EasyEDA Pro JSON, EasyEDA schematic documents (`docType` `"1"`, `"2"`, `"5"`), and footprint libraries (`docType` `"4"`, `"6"`).
- **Zero network access.** HyperRoute resolves only local embedded `LIB` packages, `10 mil` (`254.0 um`) coordinates, copper layers (`1`, `21..52`, `2`, `10`, `11`), pads, slots, tracks, arcs, vias, copper pours, and plane cutouts. If a component references a remote library without local geometry, HyperRoute keeps the part in the report as unresolved and makes zero network requests.
- **Inspection-only until rules and geometry are complete.** When design rules (`DRCRULE`) are missing or contain unsupported constraints, or when unknown shapes or unresolved remote parts exist, HyperRoute permits inspection and refuses routing and `.ses` output (`ses.inspection_only` or `ses.unsupported_constraint`).

## Create and edit KiCad schematics with board sync

HyperRoute can create deterministic KiCad 10 `.kicad_sch` files from JSON, apply repeatable lossless edits to existing schematics, and synchronize changes between `.kicad_sch` and `.kicad_pcb` (plan item 400).

### Create a schematic project

Write a `schema_version = 1` JSON specification with `project_name`, `root_sheet`, and optional `child_sheets` and `lib_symbols`. Each sheet accepts `symbols`, `wires`, `buses`, `bus_entries`, `junctions`, `no_connects`, `labels`, `global_labels`, `hierarchical_labels`, and `sub_sheets` with hierarchical sheet pins. Built-in library definitions cover `Device:R`, `Device:C`, `Device:L`, `Device:D`, `Connector_Generic:Conn_01x02`, `Connector_Generic:Conn_01x04`, `power:PWR_FLAG`, and `power:<RAIL>`.

```sh
hyperroute --sch-create spec.json --sch-out out_dir --report create.json
```

All generated UUIDs use deterministic RFC-4122 UUIDv5 keys. Repeated runs with the same specification produce byte-identical `.kicad_sch` files.

### Edit existing schematics

Use `--sch-edit` with `--sch-in` to add, update, or remove symbols, wires, junctions, buses, bus entries, no-connect flags, labels, or hierarchical sheets. Use `rename_nets` to rename matching local labels, global labels, hierarchical labels, and sheet pins in place.

```sh
hyperroute --sch-in out_dir/filter.kicad_sch --sch-edit edit.json --sch-out edited_dir --report edit.json
```

HyperRoute patches only the changed S-expression byte spans. Untouched UUIDs, coordinates, and formatting stay unchanged byte for byte.

### Synchronize schematics and boards

Forward sync extracts the hierarchical schematic netlist and updates `--pcb-in` into `--pcb-out`:

```sh
hyperroute --sch-in edited_dir/filter.kicad_sch --pcb-in board.kicad_pcb \
  --sch-sync forward --pcb-out synced.kicad_pcb --report sync.json
```

Forward sync updates footprint references, values, footprint metadata, pad-to-net assignments, and renamed net names on existing tracks, arcs, vias, and zones. Existing footprint placement and copper coordinates stay unchanged. New components are placed at deterministic collision-free coordinates.

Backward sync reads footprint reference, value, footprint, and renamed net changes from `--pcb-in` and patches the schematic files in place (or into `--sch-out`):

```sh
hyperroute --sch-in root.kicad_sch --pcb-in board.kicad_pcb \
  --sch-sync backward --sch-out back_dir --report sync_back.json
```

Both sync directions write a `schema_version = 1` JSON report listing `added_nets`, `removed_nets`, `renamed_nets`, `modified_nets`, `added_footprints`, `removed_footprints`, `modified_footprints`, `preserved_footprints`, `preserved_copper_items`, and `copper_nets_updated`.

## Inductor and probe checks

Use the offline C++ functions in `kr/inductor_stray_field_audit.hpp`.

- `screen_inductor_pickup` calculates `V = -M dI/dt`. Supply the slope in A/s.
  Use the signed `L_H[victim][source]` in henries from a PyPEEC cutout if available.
  Otherwise the check uses the loop 1 mm from the part in [Near Field Notes 36](https://nearfieldnotes.com/notes/inductor-types-2/).
  The ten reference builds apply only to that test.
- `audit_spiral_plane` checks the spiral footprint in micrometres against one ground or supply plane below it.
  Check each plane separately. A partial overlap gives no estimate.
  Use `audit_spiral` with measured inductances for the actual loss.
- `audit_bead` needs qualified complex impedances at zero bias and at the applied DC current.
  Use the same frequencies for both sets. Above 20% of the thermal rating, missing data cause a warning.
  The thermal rating gives no saturation limit. The check reports the largest impedance loss and the
  peak gain across the downstream capacitor and its series resistance. Gain above 3 dB sets the peak warning.

### Import a probe scan

Pass the local text to `import_nearfield_scan` with the field bundle, plane ID and grid key.
Put the JSON record on one line. Follow it with the CSV header and samples.
Replace the example revision with the board SHA-256 from the field bundle.

```text
{"revision":"example","axis":"Z","height_mm":2,"aperture_mm":2,"rbw_hz":9000,"frequency_hz":1000000,"floor":0.1,"x_mm":0,"y_mm":-2,"angle_deg":90,"calibrated":true}
x_mm,y_mm,i,q
0,0,0,0.1
2,0,-3,4
```

The reader rotates each point counterclockwise. It then adds the JSON offsets in slice coordinates.
Use the stationary Bz plane at the same height and frequency. The aperture is the probe diameter.
The reader averages cell magnitudes inside the aperture on the grid.
Use microteslas for calibrated I/Q samples and the noise floor. For raw samples, use the same units
for the floor and samples. Set `calibrated` to `false` for raw samples.
Use `x_mm,y_mm,magnitude` for magnitude data. Raw or magnitude data give **relative localization only**.
Only calibrated I/Q data above the floor give a residual. It is the measured magnitude minus the
simulated magnitude. The comparison gives no phase error.

## SPICE simulation

Use one analysis per deck. Put one card on each line. Start a comment with `*`.
Save this example as `filter.cir`.

```text
* RC filter
Vin in 0 DC 1 AC 1
R1 in out 1k
C1 out 0 100n
.ac dec 100 1 1meg
.probe out
.assert bandwidth out 1584 1600
.end
```

```sh
hyperroute --spice filter.cir --report filter.json --report-html filter.html
hyperroute --spice bench.cir --spice-schematic root.kicad_sch --spice-pex board.spice --report board.json
```

The first command solves the filter. The second command adds the sources and probes in `bench.cir` to the schematic.
Omit `--spice-pex` for the ideal schematic. Use the same schematic revision as the board.

The solver connects each extracted port to its `RefDes.Pin`. Use these names for probes on an extracted net.
For example, use `.probe r2.1 r4.1` for two far ends.
The solver rejects unknown ports and partial net matches. Without a schematic, connect deck elements directly to the port names.

Use the reference prefix for the model. The schematic supplies the value and the pins in pin number order.
The solver skips DNP parts. A connector with prefix `J` supplies terminals only.

Use distinct names after conversion to lowercase. Use `0` or `GND` for ground.
Use SI values or a suffix from `t g meg k m u n p f`. The suffix `m` means milli.

| Card | Function |
| --- | --- |
| `R1 p n R`, `L1 p n L`, `C1 p n C` | Use a positive resistance, inductance or capacitance. |
| `K1 L1 L2 k` | Couple two previous inductors. The first terminal of each coil has the dot. |
| `E1 p n cp cn gain`, `G1 p n cp cn gm` | Multiply the control voltage by the gain or transconductance. The output is voltage or current, respectively. |
| `V1 p n DC 0 AC 1 WHITE 3n` | Give the bias, AC amplitude and independent white noise in V per square root Hz. Each field is optional. |
| `I1 p n PULSE(0 1 1n 1n 1n 5n 10n)` | Set the initial and high levels, delay, rise time, fall time, pulse width and period. Both source types accept pulses. Current flows from p to n. |
| `.op`, `.dc V1 0 5 .1` | Solve the bias point or sweep an independent source. Use a signed step. |
| `.ac dec 100 1 1meg` | Use points per decade. Use `lin` for a total point count. Frequencies are in Hz. |
| `.tran 1p 1n` | Specify the step and stop time in seconds. Start at the bias point. |
| `.noise v(out) V1 lin 101 10 10k` | Specify the only probe here. Use a source with a nonzero AC amplitude. Include resistor noise at 27 °C and explicit source noise. |

Use `.probe node ...` for each other analysis. Use `.assert metric node min max` for inclusive limits.
Use a unit AC input for gain. Use the open loop return ratio for phase margin.

- `dc_voltage` gives the last voltage in volts.
- `gain` and `phase_deg` give the first magnitude and phase.
  `bandwidth` gives the first downward half-power frequency relative to that magnitude.
  `phase_margin` adds 180 degrees to the unwrapped phase where the gain first decreases to unity.
- `final_voltage` gives the last sample. `overshoot` and `undershoot` measure the excess beyond the two end levels.
  `crosstalk_peak` gives the largest absolute change from the initial voltage.
  `settling_time` gives the first time after the last excursion outside 2% of the full step about the final sample.
  Select a stop time after the response becomes stable.
- `spot_noise` gives the first spectral amplitude. `rms_noise` gives the square root of the trapezoidal integral of the power density.

The JSON report gives an axis and pairs of real and imaginary values. The HTML report contains offline SVG plots.
Both reports give the limits, results, solver options, input hashes and convergence data.
Exit code 4 indicates a failed limit, missing model, unavailable metric or solver error.
A failed limit retains the reports. A solver error sends the diagnostic to standard error.

The native solver uses dense matrices with at most 1024 unknowns.
Request up to 4000000 transient points or 100000 points for other sweeps.
The solver permits up to 8000000 probe samples across the ordinary analyses.
It uses backward Euler with a fixed step and a shorter last step if necessary.
Use a step smaller than the shortest input transition and circuit time constant.
The solver runs in a fixed order for all thread counts.

Use `--spice-engine ngspice` for an independent calculation with ngspice on PATH.
Both engines accept the same linear models. They exclude external libraries and control commands.
The external solver uses first-order Gear with adaptive steps. It uses KLU for the linear analyses above except for noise.
For noise it uses SPARSE because ngspice 42 rejects KLU for this analysis.

Set `KR_TEST_NGSPICE=1` to include the external comparison in the `[spice_sim]` tests.

### Optional Xyce reference

Install a trusted serial `Xyce` executable on PATH. Use
`hyperroute --spice filter.cir --spice-engine xyce --report filter.json`.
This option accepts one `.op`, `.dc`, `.ac` or `.tran` analysis with the linear models,
schematic and PEX connections, probes and limits above. Use one line for each pulse.
The adapter rejects WHITE noise, IBIS, tuning, other analyses and user control commands.
If Xyce is missing or fails, the command returns 4. The default engine remains `native`.

The adapter writes a new deck with numeric identifiers in a private directory.
It uses the serial CLI only. It needs no external simulator library at build time.
The child processes run with a Linux system call filter (x86-64 or arm64, Linux 5.9 or later),
the macOS sandbox or a Windows AppContainer without network capabilities.
On Windows, install the executable and its dependencies where packaged apps can read them.

The report gives the executable version, arguments, input and generated deck hashes,
accepted points, rejected steps and convergence failures. Check `comparisons` for
native and ngspice results. An absent ngspice executable gives `unavailable`.
A failed reference gives `failed`. For matching static and frequency grids, the
report gives the RMS and peak voltage differences at each probe. Different grids
give `different_grid`. Transient comparisons use all accepted samples, with limits
of 1 mV RMS and 5 mV peak. They require the exact start and stop times.
The comparison verdicts are separate from the probe assertions.
Set `KR_TEST_XYCE=1` to run the four reference circuits with the installed solver.

### Waveform measurements and model checks

Use `--spice-max-points N` to bound the axis in both reports. The default is 200000.
The solver calculates metrics and checks limits on the original samples.
Compare `convergence.accepted_points` with `convergence.reported_points`.
When the axis exceeds N, the solver divides the sample indices into equal bins
(the bin sizes can differ by one). It keeps the first minimum and last maximum
in each bin for each trace. Complex plots keep magnitude and phase extrema.
All probes share the selected rows in time order. Allow two rows per real probe
or four per complex probe, plus two to keep both endpoints. The solver rejects
a limit that cannot hold one bin. A limit of two is the minimum for any deck.

Use `kr::SpiceWaveform` with real or complex samples and a strictly monotone axis.
Keep both arrays alive. Set the third argument to true for logarithmic frequency.
`at(x)` interpolates real and imaginary parts separately. `crossing(level, edge)`
finds the first rise, fall or either in sample order. A plateau counts once on entry.
Scalar tests use signed real values or complex magnitude. The half-power drop is
10 log10(2) dB. The solver interpolates gain in dB, unwraps phase before it
calculates margin and integrates noise power over frequency in Hz.
`ripple` is the peak-to-peak voltage. The settling band uses an absolute tolerance
in the library. The deck metric uses 2% of the step.

```text
hyperroute --spice filter.cir --spice-tune R1,E24,1k,2k,bandwidth,out,1k --spice-max-points 1000
hyperroute --lint-spice-model vendor.lib
```

Give `--spice-tune` the reference, series, minimum, maximum, metric, probe and target,
separated by commas. Select an R, C or uncoupled L and E12, E24 or E96. Use SI units
with the usual deck suffixes. Include 1 to 256 candidates in the range 1e-18 to 1e15.
The selected solver tries each value in ascending order. It skips unavailable metrics,
such as corners outside the sweep. A solver failure stops the search.
The smallest absolute error wins. The lower value wins a tie. The reports show
the choice and the limits for that run. The deck stays unchanged.

Use `--lint-spice-model FILE` alone before you import a local library. It reads the
file without executing it. It checks for HTML, protected or binary content, missing
device models, missing subcircuits, unresolved parameters in braces and values such
as `1Adc` (attoamperes). Write `DC 1` for one ampere. This check does not certify
vendor syntax or make a device available to the linear solver. Supply each model explicitly.

A successful check writes `FILE.source.json` with the SHA-256 of the exact bytes.
Supply the optional string fields `url`, `license` and `fetched_at` in that JSON object
before the check. Unknown fields of origin have a null value. A different SHA-256
in an existing record stops the check. Check the source before you accept a new revision.

### Local IBIS buffers

Use `--spice-ibis` with a local file and the native transient solver.
Use the board network from `--extract-pex`. Do not add the package to that network.
Connect the buffers directly to the port names in the deck.
The schematic reader still requires its own model for each component other than a connector.
Run this example in `bench/sweeps/2026-12-26_item480-ibis`.

```sh
hyperroute --spice pair.cir --spice-pex line.spice --spice-ibis pair.ibs --report pair.json
```

Specify one card for each buffer in the deck.

```text
.ibis U1.1 Pair 1 Driver typ 1n 3n 10n
.ibis U2.2 Pair 2 Receiver typ
.tran 2p 9n
.probe U1.1 U2.2 die:U2.2
```

The first five fields give the PEX port, component, package pin, model and corner.
Use `typ`, `min` or `max`. The pin must agree with the port suffix and the model in `[Pin]`.
The solver converts names to lowercase. Use letters, digits, periods, underscores, plus signs and minus signs.

For an output, add the delay, high pulse width and period in seconds. The example uses nanoseconds.
The output starts low. The high pulse width excludes both transitions.

Use the port name for the terminal voltage. Use `die:RefDes.Pin` for the die voltage.
The JSON and HTML reports give the file SHA-256 digest and the pin map with each corner.

The reader accepts a subset of IBIS 3.2, 4.0 to 4.2, 5.0 and 5.1.
Use one direct model per pin and three columns for typical, minimum and maximum data.
The solver uses the selected `[Voltage Range]` and `C_comp`.
Each specified pin value replaces the package value for that parameter. Use `NA` for a package default.
The package has a shunt capacitor at the terminal and series resistance and inductance to the die.

- An input needs a ground clamp or a power clamp.
- An output needs `[Pullup]`, `[Pulldown]` and both `[Ramp]` ratios.
  The only supported polarity is `Non-Inverting`.
  The solver uses the supply voltage divided by each ramp slope for the transition time.
  It changes the weights of the two currents linearly. This approximation omits fixture compensation.
- The solver adds clamp currents at both logic levels. Each I/V table must cover zero to the supply voltage.
  The solver stops if a solution exceeds a table range or fails the convergence check.
- The reader rejects unsupported sections, external code and missing data for the selected corner.
  It does not use an ideal source in place of a buffer.

### Optional ngspice analyses

Use `hyperroute --spice test.cir --spice-engine ngspice --report result.json`.
Use one of the three examples below for `test.cir`. Omit `.assert`.
Each example uses SPARSE. HyperRoute first checks only the requested analysis on a separate circuit.

**S parameters.** Specify two ports in numerical order. Give each port a different signal node, ground and a positive reference impedance in ohms.
Use at least three points for a linear sweep. For a decade sweep, put the last frequency on the sample grid.

```text
Rseries a b 50
.port 1 a 0 50
.port 2 b 0 50
.sp lin 3 1k 2k Hz
```

The solver adds the port sources. The report lists the ports in order.
The first index of each S parameter identifies the response port. The second index identifies the source port.

**Poles and zeros.** Specify the input pair first and the output pair second.
Select voltage (`vol`) or current (`cur`) for the input. Select poles (`pol`), zeros (`zer`) or both (`pz`).
Give the circuit a DC path to ground.

```text
Rbias a 0 1meg
R1 a b 1k
C1 b 0 1u
.pz a 0 b 0 vol pz rad/s
```

Each root has one complex sample in rad/s. The axis gives the solution number.
The input and output pairs have no added termination. A request that returns no roots fails.

**Small-signal distortion.** Specify the fundamental frequencies in Hz on a decade grid.
Give the drive source, the peak amplitude in volts or amperes, and the harmonic order (2 or 3).
Use `.probe` for the output nodes. Specify the diode saturation current in amperes and the emission coefficient.

```text
V1 a 0 DC .6
R1 a b 1k
D1 b 0 dm
.model dm D(IS=1e-14 N=1)
.probe b
.disto dec 2 1k 10k Hz V1 10m 2
```

Only `.disto` accepts this diode model. The drive has zero phase.
The report gives the harmonic voltage at each fundamental frequency. The voltage has no normalization to the fundamental.

The JSON samples give the real part first and the imaginary part second.
The status is `converged` for a complete result. A zero value is a valid sample.
If the separate check fails, the status is `unavailable`. If the circuit analysis fails, the status is `failed`.
Both errors give exit code 4, `passed: false`, empty sample lists and a diagnostic on standard error.

## Post-layout parasitic extraction (PEX) to SPICE subcircuits

Use `--extract-pex FILE` to extract post-layout parasitic resistance (`R`),
self and mutual partial inductance (`L` and `K`), and self and mutual
capacitance (`C` and `CC`) from a native `.kicad_pcb` board into a deterministic
SPICE `.subckt` file (plan item 403). The operation is read-only and does not
change routed copper.

```bash
hyperroute --pcb-in board.kicad_pcb --extract-pex board_pex.spice \
  --pex-fmax-mhz 1000 --report board_pex.json
```

### Options

| Option | Default | Effect |
| --- | --- | --- |
| `--extract-pex FILE` | | Write the deterministic SPICE `.subckt` file to `FILE` (`.spice` or `.cir`). Write the JSON manifest to `--report FILE` or stdout. |
| `--pex-fmax-mhz N` | `1000` | Set the maximum frequency in MHz for `<= lambda / 20` mesh partitioning and skin-effect AC resistance. |
| `--pex-nets LIST` | all non-reference nets | Restrict extraction to matching net names or globs (comma-separated, repeatable, or `@FILE`). |
| `--pex-reduce-r-ohm N` | `0` (off) | Enable opt-in passive RC reduction that shorts internal series resistors below `N` ohm while conserving total capacitance. |
| `--pex-reduce-tau-ps N` | `0` (off) | Enable opt-in passive RC reduction that collapses internal RC nodes with time constant below `N` ps while conserving total capacitance. |
| `--pex-no-coupling` | off | Omit mutual inductance (`K`) and mutual coupling capacitance (`CC`). |

### Solvers and model assumptions

- **Transmission lines (microstrip, stripline and coupled pairs):** HyperRoute
  extracts per-unit-length Maxwell capacitance (`C`) and quasi-TEM inductance
  (`L = mu0 * eps0 * C_air^-1`) with a 2D electrostatic Method of Moments (MoM)
  solver using Chebyshev corner panels and exact analytical panel log-kernel
  integration. Long tracks, arcs and pours are partitioned into sub-segments of
  at most `lambda / 20` at `--pex-fmax-mhz`.
- **Plated vias through plane antipads:** HyperRoute computes via-to-plane
  capacitance with a direct 2D axisymmetric `(r, z)` finite-volume Laplace
  solver over the physical barrel, capture pads and plane antipads, and computes
  barrel self and mutual partial inductance with finite-length Grover formulas.
- **Resistance:** Each segment and via barrel uses annealed copper conductivity
  (`5.8e7 S/m`) and includes DC plus frequency-dependent skin-effect resistance
  at `--pex-fmax-mhz`.
- **SPICE ports and floating-node safety:** Every pad maps to an explicit
  `RefDes.Pin` port on the `.subckt` header (wrapped with `+` continuations).
  Disconnected copper islands that reach no port are pruned and counted in the
  JSON manifest so `ngspice` loads the subcircuit with zero floating-node errors.
- **Opt-in passive RC reduction:** Full unreduced extraction is the default.
  When `--pex-reduce-r-ohm` or `--pex-reduce-tau-ps` is positive, HyperRoute
  keeps all external ports and coupled inductors intact, collapses only
  qualifying internal nodes, and conserves total ground and coupling capacitance.
  The JSON manifest records `r_before`, `r_after`, `c_before`, `c_after`,
  `cc_before`, `cc_after`, `total_c_before_pf`, and `total_c_after_pf`.

## Query a local KiCad project and verify claims

`tools/design_query_mcp.py` inspects a local KiCad project folder (`.kicad_pcb`,
companion `.kicad_sch`, `.kicad_pro`, `.kicad_dru`, and optional DRC, ERC, audit,
or review JSON files). It makes zero network calls and writes nothing into the
project folder.

```bash
python3 tools/design_query_mcp.py --project my_board/ read_schematic --ref U1
python3 tools/design_query_mcp.py --project my_board/ read_pcb --net GND
python3 tools/design_query_mcp.py --project my_board/ query_design --path kicad_pcb zone --depth 2
python3 tools/design_query_mcp.py --project my_board/ get_checks --audit-json out/my_board.audit.json
python3 tools/design_query_mcp.py --project my_board/ verify_claims --claims claims.json --strict
python3 tools/design_query_mcp.py --project my_board/ board_summary_md --raw
```

The CLI has six deterministic read-only operations.

1. `read_schematic`: exports the live netlist with `kicad-cli sch export netlist`
   in a private temporary copy so KiCad never modifies the project folder. Returns
   a bounded overview, one component's pins and connected peers (`--ref`), or one
   net's pins with functions and types (`--net`). Resolves unambiguous hierarchical
   leaf net names and returns nearest-name hints on a miss. Reports `unavailable`
   with the exact reason if schematics, sub-sheets, or `kicad-cli` are missing.
2. `read_pcb`: reports exact board outline dimensions across multi-polygon outlines
   and cutouts, physical copper layers, stackup data, focused `--ref` or `--net`
   copper summaries (pads, vias with drill and layer span, tracks, arcs, routed
   length), and saved zone fill status with explicit stale-fill and unfilled-layer
   warnings.
3. `query_design`: selects S-expression nodes by root path (for example
   `kicad_pcb zone`) with depth `0` to `5` and a deterministic opaque pagination
   cursor. Rejects file paths outside the project folder.
4. `get_checks`: reads stored DRC, ERC, audit, and review JSON files and reports
   explicit `ran`, `drc_ran`, `erc_ran`, `audit_ran`, `checks_off` (waived rules),
   and `unchecked_limits`. Never reports an unrun or failed stage as a pass.
5. `verify_claims`: checks up to 50 asserted claims (`part`, `net`,
   `schematic_connection`, `pcb_pad`, `pcb_via`, `pcb_layer`, `pcb_pour`, and
   `finding_id`) and classifies each claim as `confirmed`, `refuted`, or `unknown`
   with exact object evidence. Pass `--strict` on the CLI to exit with code `2`
   when any claim is `refuted` or `unknown`.
6. `board_summary_md`: writes a deterministic Markdown summary with exact outline
   dimensions, stackup table, layer count, footprint count, zone warnings, and
   SHA-256 digests of all input files.

Every JSON response echoes exact SHA-256 digests of the input files (`input_files`
and `input_manifest_sha256`), marks every truncated or unavailable response
explicitly, and escapes untrusted board text.

The [item 409 comparison](../bench/sweeps/2026-12-26_item409-agent-accuracy/README.md) led to removal of the stdio MCP server.
For scripts that used `serve-mcp` or `serve`, call one CLI operation per process.
Read the JSON result from standard output. The `board_summary_md --raw` option gives Markdown.

## Unified EMC pre-compliance screening

`--audit-board` runs read-only EMC pre-compliance geometry screening (plan item 406)
and writes the `emc_audit` section into `--audit-json` and `--report-html`. Use
`--emc-profile`, `--emc-config`, `--emc-json` and `--emc-html` to select a regulatory
profile, supply clock and switching parameters, and write standalone deterministic
JSON and offline HTML reports (with zero external scripts or network URLs).

```bash
hyperroute --pcb-in board.kicad_pcb --emc-profile cispr32_b --emc-config emc_config.json \
           --emc-json emc_report.json --emc-html emc_report.html
```

Supported profiles for `--emc-profile`:

- `fcc_part15_b` (default): FCC Part 15 Class B (conducted 0.15-30 MHz, radiated 30 MHz-40 GHz at 3 m).
- `fcc_part15_a`: FCC Part 15 Class A (conducted 0.15-30 MHz, radiated 30 MHz-40 GHz at 10 m).
- `cispr32_b`: CISPR 32 Class B (conducted 0.15-30 MHz, radiated 30 MHz-6 GHz).
- `cispr32_a`: CISPR 32 Class A (conducted 0.15-30 MHz, radiated 30 MHz-6 GHz).
- `cispr25`: CISPR 25 automotive bands (conducted 0.15-30 MHz, radiated 30-2500 MHz at 1 m ALSE).

The audit aggregates findings from items 140 (return-path vias and plane splits),
191 (merged antipad slots), 193 (gate-drive loops), 196 (switching commutation loops),
338 (parallel runs), 340 (via stubs), 341 (fast signals near plane or board edges)
and 344 (separate ground joins) into one severity-ranked EMC risk model. It also adds:

- Clock and switching-regulator fundamental plus odd harmonic frequency estimation up
  to `f_knee = 0.5 / t_r`, mapped to the active regulatory bands.
- Board-edge perimeter radiation and edge stitching via spacing (`<= lambda / 20`)
  plus half-wave plane-slot antenna resonance estimation.
- External I/O connector filtering and ESD protection proximity (TVS, common-mode
  choke or ferrite bead distance from connector pins and local ground return).
- An ordered pre-compliance lab test plan (near-field H/E scans, cable current clamp,
  LISN conducted sweep and radiated chamber sweep).

**Limits and kill criterion.** This audit is pre-compliance geometry screening only
(`chamber_compliance_claim: false`). It states explicit analytical uncertainty bounds
(`+/- 10 to 15 dB` equivalent field uncertainty; excludes enclosure shielding, attached
cable harnesses, IC drive impedance and chamber calibration) and never replaces
accredited chamber testing. EMC findings never change `BoardVerdict` or the CLI exit
code. If a clock or switching net lacks `frequency_mhz` or `rise_time_ns`, the check
reports `emc.unassessed` and names the missing input rather than inventing a pass.
