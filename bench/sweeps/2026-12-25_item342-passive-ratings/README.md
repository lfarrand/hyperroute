# Item 342: Passive part rating checks on three boards

**Date:** 2026-12-25
**KiCad:** 10.0.9 (demo boards from `/usr/share/kicad/demos`)
**Compiler:** GCC 13.3.0 (`-O3 -Wall -Wextra -Wpedantic -ffp-contract=off -Werror`)
**Margin factor:** `2.0` for capacitors, resistors and inductors (default assumption of HyperRoute with no published source)

## Summary

Each run used `--pcb-in <board> --part-data <cache> --passive-ratings --audit-json <out.json> --report-html <out.html>`.
`usb_c` also used `--plan` with explicit `rail_voltages` (`GND = 0 V`, `+3V3 = 3.3 V`, `VBUS = 5.0 V`).
`StickHub` and `pic_programmer` ran without a plan file.

| Board | Total passives | Fitted | Not fitted | Pass | Margin fail | Exceeded | Unknown | Net-name voltage | DC bias evaluated |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `usb_c` (`tests/fixtures/protection_switch/usb_c.kicad_pcb`) | 14 | 12 | 2 | 9 | 0 | 0 | 3 | 0 | 3 |
| `StickHub` (KiCad 10.0.9 demo) | 51 | 51 | 0 | 26 | 0 | 0 | 25 | 39 | 15 |
| `pic_programmer` (KiCad 10.0.9 demo) | 31 | 31 | 0 | 2 | 0 | 0 | 29 | 1 | 0 |

## Board notes

- **`usb_c`**: Two resistors (`R5`, `R6`) have the `dnp` attribute and report `not_fitted` with no finding. Five capacitors (`C2`, `C3`, `C4`, `C7`, `C8`) and four pull-up resistors (`R1` to `R4`) pass with ratios from `0.017` to `0.33`. Three capacitors (`C2`, `C4`, `C8`) evaluate DC bias capacitance at `3.3 V` (`C8` drops from `10 uF` nominal to `6.8 uF`). Three parts (`C1`, `C5`, `C6`) have no cached rating or rail voltage and report `unknown` (`passive_rating.unknown`).
- **`StickHub`**: Fifteen `22 uF 10 V` capacitors (`C22` to `C37`, Murata `GRM188R61A226ME15D`) on `+5V` to `GND` pass at ratio `0.50` and report `5.8 uF` under `5 V` DC bias. Seven `0.1 uF 100 V` capacitors (`C14` to `C20`) pass at ratio `0.05`. Four `0402` resistors (`R1`, `R3`, `R4`, `R5`) pass at ratios `0.002` to `0.04`. Twenty-five parts without cached ratings or known operating points report `unknown`. Every part that used a voltage from `+5V`, `+3.3V`, `+1V8` or `GND` carries `inferred_from_net_name: true` and an explicit note.
- **`pic_programmer`**: Fixed-regulator net analysis (`7805`) resolves `5 V` without using net names (`net_name_voltage_count = 1` for `GND`), so `R14` (ratio `0.213`) and `R20` (ratio `0.045`) pass. Twenty-nine parts on rails without a declared voltage or known operating current (including `L1`, `22 uH`) report `unknown`.
