# Native declaration-order test fixtures (`native_order_cross`)

**License:** `CC0-1.0` (clean-room authored for HyperRoute Plan Item 309).

This folder holds one small 2-layer crossing circuit board (`native_order_cross`, 24.0 mm by 18.0 mm) in all three native binary/text EDA formats that HyperRoute reads directly:

1. `kicad/` - Native KiCad `.kicad_pcb` and `.kicad_pro`.
2. `altium/` - Clean-room MS-CFB v3 binary Altium `.PcbDoc`.
3. `allegro/` - Clean-room Cadence Allegro 17.4 binary `.brd`.

## Design features

Every representation describes the same canonical geometry (micrometres, Y up, layer 0 = top copper):

- **Copper layers (2):** `0` top, `1` bottom.
- **Board outline:** `[0, 0]` to `[24000, 18000]` um.
- **Rules:** `Default` width `200 um`, clearance `200 um`, through via `600 um` diameter / `300 um` drill.
  The Allegro file declares two through-via padstacks (`VIA_THRU_600` at `600/300 um` and `VIA_THRU_700` at `700/350 um`) so padstack declaration order is also exercised.
- **Components (4):**
  - `U1` (top, `(4000, 7000)` um): 6 top SMD pads (`1000x800 um`) and 1 plated through-hole pad (`1400/700 um`):
    - `U1-1` (`SIG_1`, `(4000, 3000)`), `U1-2` (`SIG_2`, `(4000, 5000)`), `U1-3` (`SIG_3`, `(4000, 7000)`), `U1-4` (`SIG_4`, `(4000, 9000)`),
    - `U1-5` (`PWR_3V3`, `(4000, 11500)`), `U1-6` (`PWR_3V3`, `(4000, 14500)`) — two pads on one footprint sharing the same net,
    - `U1-7` (`GND`, `(6500, 14500)`).
  - `U2` (top, `(20000, 7000)` um): 5 top SMD pads (`1000x800 um`) and 1 plated through-hole pad (`1400/700 um`):
    - `U2-1` (`SIG_4`, `(20000, 3000)`), `U2-2` (`SIG_3`, `(20000, 5000)`), `U2-3` (`SIG_2`, `(20000, 7000)`), `U2-4` (`SIG_1`, `(20000, 9000)`),
    - `U2-5` (`GND`, `(17500, 14500)`), `U2-6` (`SIG_LOCKED`, `(20000, 12000)`).
  - `R1` (top, `(12000, 14500)` um): `R1-1` (`PWR_3V3`, `(10500, 14500)`), `R1-2` (`GND`, `(13500, 14500)`).
  - `R2` (top, `(15000, 11000)` um): `R2-1` (`SIG_LOCKED`, `(15000, 12000)`), `R2-2` (`PWR_3V3`, `(15000, 10000)`).
- **Equal-HPWL crossing pairs:** `SIG_1` and `SIG_4` share exact HPWL `22000 um`; `SIG_2` and `SIG_3` share exact HPWL `18000 um`. All four cross in the middle of the board.
- **Locked copper:** `SIG_LOCKED` connects `R2-1` to `U2-6` through three locked track segments (top -> bottom -> top) and two locked through vias (`600/300 um`) at `(17500, 12000)` and `(18800, 12000)`.
