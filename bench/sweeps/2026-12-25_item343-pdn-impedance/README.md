# Item 343: Supply rail PDN impedance verification and USB-C comparison

**Date:** 2026-12-25
**Compiler:** GCC 13.3.0 (`-O3 -Wall -Wextra -Wpedantic -ffp-contract=off -Werror`)
**SPICE simulator:** `ngspice-47` (`C:\ProgramData\chocolatey\bin\ngspice_con.exe`, KLU Direct Linear Solver)
**Test board:** `tests/fixtures/protection_switch/usb_c.kicad_pcb` (`+3V3` rail, 5 IC supply pins: `U1.10`, `U2.3`, `U2.4`, `U2.12`, `U2.13`; 4 decoupling capacitors: `C2`, `C3`, `C4`, `C8`)

## 1. Kill criterion outcome

Plan item 343 states:

> If no published board with a full stackup and part list exists for the comparison, keep the output as a relative comparison between two placements and give no pass or fail.

We searched primary public power-integrity references (Istvan Novak, Eric Bogatin, Larry Smith, DesignCon papers, IEEE/university test fixtures, and public GitHub/Zenodo repositories). While published articles describe VNA 2-port shunt-through methods and typical capacitor tables, no publicly downloadable measured PDN board dataset was found that provides all of:

1. a complete physical stackup (exact dielectric thicknesses, `epsilon_r`, copper weights and plane extents),
2. a complete part list with exact part numbers, `C`, `ESR`, `ESL`, VRM parameters and physical mounting coordinates, and
3. a tabulated or Touchstone VNA impedance curve `|Z(f)|` from the same hardware build.

Under the kill criterion, HyperRoute keeps `pdn_impedance` as an **informational relative comparison** (`relative_comparison_only: true`, `verdict: "informational"`) and gives **no pass or fail verdict**, even when the user supplies target impedance inputs (`Z_target = voltage * ripple / step`). Every report states four explicit model limits: no IC package model, no on-die capacitance or grid impedance, no distributed plane cavity modes above the quarter-wave lumped limit, and relative comparison only with no pass or fail verdict.

## 2. SPICE (`ngspice-47`) agreement

`verify_spice.py` exports the exact lumped-element RLC networks (`I_probe 0 pin AC 1`, where `|V(pin)| = |Z(f)|`) and runs `ngspice-47` (`ac dec 50`). Full results are in `spice_results.json`.

| Network | Frequency range | Points | Max relative error (`model` vs `ngspice-47`) |
| --- | --- | ---: | ---: |
| `single_cap_avx_sierra` (`0.1 uF`, `30 mohm`, AVX `0.87 nH` + Sierra Circuits `1.53 nH` via pair) | `1 kHz` to `500 MHz` | 285 | `1.886e-8` |
| `two_cap_antiresonance` (`10 uF` / `10 mohm` / `1.25 nH` in parallel with `0.1 uF` / `30 mohm` / `0.60 nH`) | `1 kHz` to `500 MHz` | 285 | `8.811e-9` |
| `three_cap_vrm_plane` (VRM `5 mohm` / `100 nH` + `1.2 nF` plane + `10 uF`, `1 uF`, `0.1 uF` + pin escape) | `1 kHz` to `300 MHz` | 274 | `1.067e-7` |

Selected points of `three_cap_vrm_plane` (pinned in `tests/test_pdn_impedance.cpp`):

| Frequency (Hz) | `ngspice-47` `\|Z\|` (ohm) | HyperRoute `\|Z\|` (ohm) | Relative error |
| ---: | ---: | ---: | ---: |
| `1,000.0` | `0.00702862008` | `0.007028620084` | `5.74e-10` |
| `101,454.5` | `0.115876827` | `0.1158768264` | `4.92e-9` |
| `1,021,897.4` | `0.0148074929` | `0.01480749292` | `1.50e-9` |
| `9,828,343.5` | `0.114715281` | `0.1147152811` | `4.86e-10` |
| `98,995,645.0` | `0.697392027` | `0.6973920269` | `7.89e-11` |
| `300,000,000.0` | `0.0900568969` | `0.09005689689` | `1.24e-10` |

## 3. USB-C test board: three capacitor values vs one capacitor value

`run_usbc_comparison.py` evaluates the `+3V3` rail on `usb_c.kicad_pcb` (`1 kHz` to `500 MHz`, below the `966 MHz` quarter-wave limit of the 37 mm board) with explicit reference input `+3V3=3.3:0.05:0.25` (`Z_target = 0.66 ohm`, informational only, no pass or fail verdict).

### Nominal capacitance (no DC bias cache)

| Configuration (`C2`, `C3`, `C4`, `C8`) | Pin | VRM-bulk peak | Cap-to-cap anti-resonances | `\|Z\|` at `1 MHz` (ohm) | `\|Z\|` at `10 MHz` (ohm) | `\|Z\|` at `100 MHz` (ohm) |
| --- | --- | --- | --- | ---: | ---: | ---: |
| **3 values** (`1u`, `100n`, `1u`, `10u`) | `U1.10` | `0.14 MHz`: `0.2819 ohm` | `1.11 MHz` (`0.0833`), `2.56 MHz` (`0.0238`), `6.15 MHz` (`0.0721`) | `0.0772` | `0.0555` | `0.6953` |
| **3 values** (`1u`, `100n`, `1u`, `10u`) | `U2.3` | `0.14 MHz`: `0.3531 ohm` | `1.23 MHz` (`0.0564`), `7.85 MHz` (`0.2669`) | `0.0446` | `0.0254` | `0.6352` |
| **3 values** (`1u`, `100n`, `1u`, `10u`) | `U2.12` | `0.14 MHz`: `0.3970 ohm` | `1.26 MHz` (`0.0412`), `6.54 MHz` (`0.1759`) | `0.0317` | `0.0520` | `0.7962` |
| **1 value (`4 x 1 uF`)** | `U1.10` | `0.25 MHz`: `2.0481 ohm` | `2.78 MHz` (`0.0155`) | `0.0330` | `0.0651` | `0.6960` |
| **1 value (`4 x 1 uF`)** | `U2.3` | `0.25 MHz`: `2.1601 ohm` | `2.88 MHz` (`0.0136`) | `0.0345` | `0.0595` | `0.6380` |
| **1 value (`4 x 1 uF`)** | `U2.12` | `0.25 MHz`: `2.0887 ohm` | none | `0.0336` | `0.0760` | `0.7976` |
| **1 value (`4 x 10 uF`)** | `U1.10` | `0.08 MHz`: `0.2313 ohm` | none | `0.0068` | `0.0694` | `0.6964` |
| **1 value (`4 x 10 uF`)** | `U2.3` | `0.08 MHz`: `0.2449 ohm` | none | `0.0062` | `0.0636` | `0.6384` |
| **1 value (`4 x 10 uF`)** | `U2.12` | `0.08 MHz`: `0.2360 ohm` | none | `0.0068` | `0.0796` | `0.7980` |

### With Item 342 DC-bias capacitance at `3.3 V`

Using qualified DC-bias curves (`0603 10 uF -> 6.8 uF`, `0402 10 uF -> 3.6 uF`, `0402 1 uF -> 0.72 uF`, `0402 100 nF -> 92 nF`):

| Configuration (`C2`, `C3`, `C4`, `C8`) | Pin | VRM-bulk peak | Cap-to-cap anti-resonances | `\|Z\|` at `1 MHz` (ohm) | `\|Z\|` at `10 MHz` (ohm) | `\|Z\|` at `100 MHz` (ohm) |
| --- | --- | --- | --- | ---: | ---: | ---: |
| **3 values (DC bias)** | `U1.10` | `0.17 MHz`: `0.4302 ohm` | `1.33 MHz` (`0.1116`), `3.03 MHz` (`0.0287`), `6.40 MHz` (`0.0573`) | `0.0652` | `0.0533` | `0.6951` |
| **3 values (DC bias)** | `U2.3` | `0.17 MHz`: `0.5487 ohm` | `1.48 MHz` (`0.0750`), `8.14 MHz` (`0.1941`) | `0.0343` | `0.0514` | `0.6350` |
| **3 values (DC bias)** | `U2.12` | `0.17 MHz`: `0.6227 ohm` | `1.52 MHz` (`0.0534`), `6.77 MHz` (`0.1367`) | `0.0238` | `0.0501` | `0.7961` |
| **1 value (`4 x 1 uF`, DC bias)** | `U1.10` | `0.29 MHz`: `2.6715 ohm` | `1.90 MHz` (`0.0206`), `3.25 MHz` (`0.0187`) | `0.0467` | `0.0631` | `0.6958` |
| **1 value (`4 x 1 uF`, DC bias)** | `U2.12` | `0.29 MHz`: `2.7866 ohm` | none | `0.0482` | `0.0746` | `0.7975` |
| **1 value (`4 x 10 uF`, DC bias)** | `U1.10` | `0.12 MHz`: `0.4491 ohm` | none | `0.0096` | `0.0686` | `0.6963` |
| **1 value (`4 x 10 uF`, DC bias)** | `U2.3` | `0.12 MHz`: `0.5031 ohm` | none | `0.0090` | `0.0629` | `0.6383` |
| **1 value (`4 x 10 uF`, DC bias)** | `U2.12` | `0.12 MHz`: `0.5101 ohm` | none | `0.0077` | `0.0790` | `0.7979` |

### Key findings on `usb_c`

- **Three values (`10 uF`, `1 uF`, `100 nF`)** produce parallel anti-resonance peaks at `6.15` to `8.14 MHz` (`0.057` to `0.267 ohm`) where the inductive `1 uF` capacitors oppose the capacitive `100 nF` capacitor.
- **One small value (`4 x 1 uF`)** removes the `6` to `8 MHz` anti-resonance peak, but reduces total bulk capacitance and increases the VRM-to-bulk resonance peak at `0.25` to `0.29 MHz` to `2.05` to `2.85 ohm`.
- **One large value (`4 x 10 uF`)** removes all capacitor-to-capacitor anti-resonance peaks and keeps the VRM-to-bulk resonance low (`0.23` to `0.24 ohm` nominal, `0.45` to `0.52 ohm` under `3.3 V` DC bias).
- **Above resonance (`100 MHz`)**, all configurations give `0.635` to `0.798 ohm` because routed track and via mounting inductance dominates over capacitance value.
