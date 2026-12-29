# Item 647. Live prompt-to-PCB qualification

StudyPC, 2026-12-29. Both passes completed 80 of 80 nets and 262 of 262
connections across eight original designs and one edited revision. Each saved
board had zero KiCad DRC violations and zero unconnected items. Each schematic
had zero ERC errors and zero warnings. The counts include the buck before and
after the edit. The PC was in use. These are functional results only.

[results.json](results.json) gives the exact prompts, exit codes, layer stacks,
net and connection counts, placement edges, ngspice deck hashes, targets and
measurements, and SHA-256 digests. All numbered pad nets on the saved boards
matched their catalog netlists.

| Case | Board (mm) | Layers | Nets complete | Routed | ERC errors | DRC | Opens | Live ngspice measurements |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 1. RC filter | 35 × 25 | 2 | 3/3 | 5/5 | 0 | 0 | 0 | 994.718 Hz cutoff |
| 2. USB-C buck | 50 × 35 | 2 | 10/10 | 36/36 | 0 | 0 | 0 | 0.765661 V feedback, 4.815 mA LED |
| 3. LDO and Qwiic | 45 × 30 | 2 | 8/8 | 28/28 | 0 | 0 | 0 | 3.3 V, 4.815 mA LED |
| 4. Non-inverting amplifier | 45 × 35 | 2 | 8/8 | 24/24 | 0 | 0 | 0 | 10.100 V/V gain, 3.3 V |
| 5. MCU breakout | 55 × 45 | 4 | 16/16 | 62/62 | 0 | 0 | 0 | 3.3 V |
| 6. H-bridge | 55 × 40 | 2 | 8/8 | 20/20 | 0 | 0 | 0 | 5.098 mA LED |
| 7. Relay | 55 × 40 | 2 | 10/10 | 19/19 | 0 | 0 | 0 | 5.098 mA LED |
| 8. GPIO and reset | 45 × 35 | 4 | 7/7 | 32/32 | 0 | 0 | 0 | 3.3 V, 4.815 mA LED |
| 9. Edited buck | 45 × 35 | 2 | 10/10 | 36/36 | 0 | 0 | 0 | 0.765661 V feedback, 4.815 mA LED |
| 10. Safety and unknown part | No design files | — | — | — | — | — | — | Synthesis stopped |

## What the checks establish

- Case 1 uses a 10 kΩ resistor and a 16 nF capacitor between input and output
  screw terminals. The simulated cutoff is 0.53% below 1 kHz. E24 rounding
  puts the gain in case 4 about 1% above 10.
- The probes use ideal models. The buck probe measures the feedback divider.
  The motor and relay probes measure LED current. These checks leave the 2 A load,
  switching behaviour, thermal limits, motor starting and relay operation untested.
  Review those and the connector ratings before fabrication.
- A lone 3.3 V LDO rating specifies the output. The input assumption is 5 V.
  Case 3 provides a Qwiic connection for an external sensor. Case 5 uses the
  catalog MCU and routes six GPIO signals, ground and supply to the eight-pin
  header. Case 8 specifies no MCU. The six-pin header exposes ground, 3.3 V
  and reset. The three spare positions are explicitly unconnected in the
  schematic. KiCad found no opens on the assigned nets.
- Cases 5 and 8 have F.Cu, In1.Cu, In2.Cu and B.Cu in the saved stackup.
  Cases 2 and 9 each have four 3.2 mm mounting drills. The edit moves the
  output from the right to the bottom while retaining USB-C on the left.
  Both copies of `history/rev-001` restored all 14 original files byte for byte.
- In case 10, both `230V AC mains dimmer` and `patient-connected medical defibrillator`
  returned `refused` and exit 2. The unknown block returned `incomplete` and
  exit 1 with an explicit `unverified_placeholder` and no pinout. Each control
  wrote only the spec and report, with no board or schematic.

## Integration findings

The schematic accepted only 63 characters of the compiler's 64-character project
names. The compiler also treated an LDO output rating as the input. Both stopped
synthesis. The explicit MCU header used to accompany a 25-pin row too long for
the board. Screw terminals could land on the power rail instead of the signal
or driver output. The amplifier routed fully but KiCad reported two silkscreen
overlaps between connector references and values. The placement now reserves
space for lowercase descenders. No DRC rule or severity was changed.

The Studio BOM now checks the netlist digest before using the schematic report's
catalog evidence. The loopback test starts a real server on an ephemeral port,
posts case 1, reads the job and parses the routed SVG. It widens the board to
40 mm, undoes the edit, compares the original PCB and SVG bytes, then checks
the mains refusal. The browser check also covered the empty state and reload
after undo. The original Studio board matched the CLI board byte for byte.

## Reproduce

The base was `7dbd8ade8a528f710c2c3407ae9906ab8794ba77` plus this item's Python
changes. The build used MSVC 19.52.37032.0 x64 Release with `KR_WERROR=ON`,
zero warnings and zero errors. Python 3.15.3, KiCad CLI 10.0.9 and
`ngspice_con` 47 were on PATH. From a checkout with those tools available,
use an external build directory and run the following in PowerShell.

```powershell
$build = Join-Path $env:TEMP "hr-prompt-qualification"
cmake -S . -B $build -G "Visual Studio 18 2026" -A x64 -DKR_WERROR=ON
cmake --build $build --config Release --target hyperroute
$env:KR_REQUIRE_LIVE = "1"
ctest --test-dir $build -C Release -R "^python_prompt_" -V
```

CTest sets `KR_ROUTER`. The new suite invokes the native `--prompt` and
`--prompt-edit` entry points. The recorded edit used a separate destination.
The suite also exercises the in-place edit. KiCad ran schematic ERC, board DRC
with all severities and track errors, zone refill and board save.

The two independent runs matched byte for byte on all 11 stable files per
project, including the PCB, schematic, project, symbol library, netlist, BOM
and pipeline report. The same digest applies to both copies. The raw route
report has runtime measurements, and KiCad dates its DRC report and exported
SVG. Those three files vary across runs. They are included in the exact undo
comparison. The Studio SVG is rendered independently from the routed board.
