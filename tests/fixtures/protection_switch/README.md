# USB-C board with a series protection switch

This board tests the protection check of plan item 203 on real part data.
It is an original synthetic test board. Nobody made or measured it, and it is not a design for manufacture.

`U1` is a TI TPD6S300A. Its series switches are in both CC lines and in both USB 2.0 data lines.
The pin map is from the TI data sheet SLVSEL8 (June 2018), section "Pin Functions".
That table permits the SBU switches in the USB 2.0 lines. `U2` is an onsemi FUSB302B.
The footprints are from the KiCad 10.0.9 libraries.

| Version | Change to `usb_c.kicad_pcb` | Expected result |
|---|---|---|
| Correct | None | Pass for `plug_a` and `plug_b` |
| CC2 bypass | Fit `R5` | Fail for `plug_b` only |
| D+ bypass | Fit `R6` | Fail for both states |
| Open CC1 | Remove the tracks and vias of net `CC1` | Open normal path for `plug_a` only |

`tests/test_protection_audit.cpp` makes the last three versions in memory.

## Run the check

```bash
hyperroute --pcb-in usb_c.kicad_pcb --audit-board --plan plan.json --audit-json audit.json --report-html audit.html
```

## Make the board again

Use the Python of KiCad 10.

```bash
python3 make_board.py place placed/usb_c.kicad_pcb
python3 ../../../tools/kicad_roundtrip.py run placed/usb_c.kicad_pcb routed path/to/hyperroute --threads 4
python3 make_board.py pour routed/usb_c.routed.kicad_pcb usb_c.kicad_pcb
kicad-cli pcb drc --severity-all --refill-zones usb_c.kicad_pcb
```

KiCad writes new identifiers each time, so the file is not byte-identical.
On 23 December 2026, HyperRoute routed all 72 connections.
KiCad 10.0.9 found no unconnected items and two warnings: the silkscreen of `J1` goes across the board edge.
