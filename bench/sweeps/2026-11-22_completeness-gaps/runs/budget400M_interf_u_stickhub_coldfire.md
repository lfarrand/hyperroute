| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| interf_u | hyperroute | 198/200 | 99.0 | 33.07 | 77 | 4862.8 | 0 |
| StickHub | hyperroute | 224/226 | 99.1 | 5.00 | 65 | 472.2 | 0 |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 517/534 | 96.8 | 202.90 | 298 | 7110.6 | 0 |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 3/3 | 939/960 (97.8%) | 241.0 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| interf_u | hyperroute | 0.56 | 33.07 | 0.16 | 1.25 | 6% |
| StickHub | hyperroute | 0.84 | 5.00 | 0.17 | 1.20 | 31% |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 1.53 | 202.90 | 0.33 | 1.36 | 2% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| interf_u | hyperroute | 2 | 0 | 77 | 84 |  | 4862.8 | 5101.5 |  |
| StickHub | hyperroute | 2 | 0 | 65 | 87 |  | 472.2 | 742.7 |  |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 17 | 0 | 298 | 253 |  | 7110.6 | 9412.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.

| board | router | net | pad | kind | nets in the way (cells) | at (mm) | lost at |
|---|---|---|---|---|---|---|---|
| interf_u | hyperroute | /DONE | U9-L11 | blocked by other nets | /SEL_LPT (5; 6 of its own), /PC-A2 (2; 1 of its own), /D1 (0; 1 of its own) | 174.466, 108.267 | no room left by other nets' routing |
| interf_u | hyperroute | /MA10 | U9-C9 | blocked by other nets | /OE- (42; 46 of its own), GND (26; 30 of its own), /MA0 (13; 13 of its own), /MA13 (0; 1 of its own) | 159.861, 73.343 | no room left by other nets' routing |
| StickHub | hyperroute | +1V8 | U1-28 | blocked by other nets | +3.3V (6; 6 of its own) | 150.721, 101.607 | no room left by other nets' routing |
| StickHub | hyperroute | +1V8 | C13-1 | blocked by other nets | +3.3V (6; 6 of its own) | 150.721, 101.607 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /PST3 | U102-70 | blocked by other nets | +3.3V (5; 19 of its own), /PST2 (1; 8 of its own), /PST0 (1; 5 of its own), /XTAL (1), /PWM3 (1), /AN6 (0; 1 of its own), /AN7 (0; 1 of its own), /PWM7 (0; 1 of its own), /DTIN0 (0; 1 of its own), Net-(U201D-O) (0; 1 of its own) | 139.361, 110.575 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /DDAT3 | U102-84 | blocked by other nets | /DDAT2 (10; 10 of its own), /BKPT- (9; 9 of its own), /GPT1 (8; 8 of its own), /PWM7 (5; 1 of its own), GND (4; 1 of its own), /DSCLK (0; 1 of its own), /DTIN1 (0; 1 of its own), /DTIN2 (0; 1 of its own), /GPT0 (0; 1 of its own) | 142.155, 103.547 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /DDAT1 | U102-78 | blocked by other nets | /DSI (6; 8 of its own), /BKPT- (1; 7 of its own), GND (1; 4 of its own), /QSPI_CS1 (1) | 141.647, 107.103 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /IRQ-7 | U102-95 | blocked by other nets | /RSTI- (5; 1 of its own), /URXD0 (0; 2 of its own), +3.3V (0; 1 of its own), /RSTO- (0; 1 of its own), /UTXD1 (0; 1 of its own), /CANTX (0; 1 of its own), /IRQ-6 (0; 1 of its own) | 141.647, 97.875 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /AN1 | U102-44 | blocked by other nets | GND (0; 3 of its own), /QSPI_CS3 (0; 1 of its own), /PWM7 (0; 1 of its own) | 127.707, 104.473 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /PWM1 | U102-38 | blocked by other nets | /QSPI_CS2 (5; 6 of its own), /URXD2 (2; 1 of its own), /CLKIN{slash}EXTAL (0; 1 of its own), /IRQ-2 (0; 1 of its own), /PWM3 (0; 1 of its own), /QSPI_CS0 (0; 1 of its own), /GPT0 (0; 1 of its own) | 130.641, 101.515 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /AN2 | U102-45 | blocked by other nets | GND (0; 3 of its own), /QSPI_CS3 (0; 1 of its own), /PWM7 (0; 1 of its own) | 127.707, 104.973 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /AN3 | U102-46 | blocked by other nets | GND (0; 3 of its own), /QSPI_CS3 (0; 1 of its own), /PWM7 (0; 1 of its own) | 127.707, 105.473 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /AN4 | U102-54 | blocked by other nets | +3.3V (0; 1 of its own), /ALLPST (0; 1 of its own), GND (0; 1 of its own), /DSPI_DOUT (0; 1 of its own), /IRQ-3 (0; 1 of its own), /PWM7 (0; 1 of its own), /UTXD0 (0; 1 of its own), /GPT1 (0; 1 of its own) | 130.882, 109.148 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /QSPI_DIN | U102-16 | blocked by other nets | /PST0 (5; 1 of its own), /DSPI_DOUT (4; 1 of its own), /QSPI_CS1 (1; 1 of its own), /QSPI_CS2 (0; 2 of its own), /ALLPST (0; 1 of its own), GND (0; 1 of its own), /DDAT2 (0; 1 of its own), /DDAT0 (0; 1 of its own), /CLKIN{slash}EXTAL (0; 1 of its own), /QSPI_CS0 (0; 1 of its own), /PWM7 (0; 1 of its own) | 134.620, 96.689 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /QSPI_DIN | U301-46 | blocked by other nets | /QSPI_CS2 (14; 14 of its own), /DSPI_DOUT (1; 2 of its own), GND (0; 1 of its own) | 189.992, 107.611 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /QSPI_CLK | U102-18 | blocked by other nets | +3.3V (0; 1 of its own), GND (0; 1 of its own), /DDAT2 (0; 1 of its own), /IRQ-2 (0; 1 of its own), /DSPI_DOUT (0; 1 of its own), /QSPI_CS0 (0; 1 of its own), /QSPI_CS1 (0; 1 of its own), /GPT1 (0; 1 of its own) | 132.882, 93.798 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /DTIN0 | U102-36 | blocked by other nets | /DTIN1 (1; 1 of its own), /URXD2 (1; 1 of its own), /UCTS2 (0; 1 of its own) | 129.794, 101.261 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /UTXD2 | U102-29 | blocked by other nets | /UCTS2 (0; 1 of its own) | 127.707, 96.973 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /GPT2 | U102-61 | blocked by other nets | /AN5 (5; 5 of its own), /CLKIN{slash}EXTAL (0; 1 of its own), /PWM5 (0; 1 of its own) | 132.503, 113.453 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /GPT3 | U102-62 | blocked by other nets | /AN5 (5; 5 of its own), /CLKIN{slash}EXTAL (0; 1 of its own), /PWM5 (0; 1 of its own) | 132.503, 113.453 | no room left by other nets' routing |
