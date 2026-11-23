| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 20/20 | 100.0 | 0.05 | 0 | 206.0 | 0 |
| interf_u | hyperroute | 198/200 | 99.0 | 26.16 | 77 | 4862.8 | 0 |
| pic_programmer | hyperroute | 125/125 | 100.0 | 2.36 | 9 | 1698.6 | 0 |
| StickHub | hyperroute | 224/226 | 99.1 | 3.73 | 65 | 472.2 | 0 |
| multichannel_mixer-unrouted | hyperroute | 160/200 | 80.0 | 2.69 | 34 | 1612.1 | 0 |
| complex_hierarchy | hyperroute | 112/112 | 100.0 | 0.70 | 3 | 1142.8 | 0 |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 516/534 | 96.6 | 179.52 | 297 | 7101.7 | 0 |
| video | hyperroute | router exited with -9 | | 21.1 | | | |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 7/8 | 1355/1417 (95.6%) | 215.2 | 0 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0.27 | 0.05 | 0.04 | 0.58 | 94% |
| interf_u | hyperroute | 0.55 | 26.16 | 0.12 | 0.96 | 6% |
| pic_programmer | hyperroute | 0.54 | 2.36 | 0.08 | 1.00 | 41% |
| StickHub | hyperroute | 0.63 | 3.73 | 0.14 | 1.02 | 32% |
| multichannel_mixer-unrouted | hyperroute | 0.52 | 2.69 | 0.22 | 1.24 | 42% |
| complex_hierarchy | hyperroute | 0.67 | 0.70 | 0.07 | 0.96 | 71% |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 1.26 | 179.52 | 0.39 | 1.92 | 2% |
| video | hyperroute | 5.73 | 21.11 |  |  |  |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| ecc83-pp | hyperroute | 0 | 0 | 0 | 0 |  | 206.0 | 211.0 | 0.98x |
| interf_u | hyperroute | 2 | 0 | 77 | 84 |  | 4862.8 | 5101.5 |  |
| pic_programmer | hyperroute | 0 | 0 | 9 | 6 | 1.50x | 1698.6 | 1745.7 | 0.97x |
| StickHub | hyperroute | 2 | 0 | 65 | 87 |  | 472.2 | 742.7 |  |
| multichannel_mixer-unrouted | hyperroute | 40 | 148 | 34 | 19 |  | 1612.1 | 453.8 |  |
| complex_hierarchy | hyperroute | 0 | 0 | 3 | 0 |  | 1142.8 | 1264.7 | 0.90x |
| kit-dev-coldfire-xilinx_5213 | hyperroute | 18 | 0 | 297 | 253 |  | 7101.7 | 9412.3 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.

| board | router | net | pad | kind | nets in the way (cells) | at (mm) | lost at |
|---|---|---|---|---|---|---|---|
| interf_u | hyperroute | /DONE | U9-L11 | blocked by other nets | /SEL_LPT (5; 6 of its own), /PC-A2 (2; 1 of its own), /D1 (0; 1 of its own) | 174.466, 108.267 | no room left by other nets' routing |
| interf_u | hyperroute | /MA10 | U9-C9 | blocked by other nets | /OE- (42; 46 of its own), GND (26; 30 of its own), /MA0 (13; 13 of its own), /MA13 (0; 1 of its own) | 159.861, 73.343 | no room left by other nets' routing |
| StickHub | hyperroute | +1V8 | U1-28 | blocked by other nets | +3.3V (6; 6 of its own) | 150.721, 101.607 | no room left by other nets' routing |
| StickHub | hyperroute | +1V8 | C13-1 | blocked by other nets | +3.3V (6; 6 of its own) | 150.721, 101.607 | no room left by other nets' routing |
| multichannel_mixer-unrouted | hyperroute | GND | C20-1 | no terminal |  | 43.615, 111.865 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | GND | C21-1 | no terminal |  | 31.715, 81.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | GND | IC3-4 | no terminal |  | 41.485, 78.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | vbias | IC3-3 | no terminal |  | 40.215, 78.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | vbias | IC3-5 | no terminal |  | 41.485, 84.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | +12V | C21-2 | no terminal |  | 34.715, 81.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | +12V | IC3-8 | no terminal |  | 37.675, 84.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C14-Pad1) | R15-1 | no terminal |  | 31.765, 73.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-IN-) | R16-1 | no terminal |  | 39.665, 73.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-IN-) | C15-1 | no terminal |  | 39.715, 76.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-IN-) | IC3-2 | no terminal |  | 38.945, 78.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-IN-) | R15-2 | no terminal |  | 34.665, 73.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-OUT) | R16-2 | no terminal |  | 36.765, 73.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-OUT) | R18-1 | no terminal |  | 43.065, 97.765 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-OUT) | R17-1 | no terminal |  | 43.065, 100.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-OUT) | C15-2 | no terminal |  | 36.715, 76.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-OUT) | IC3-1 | no terminal |  | 37.675, 78.965 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3A-OUT) | R19-2 | no terminal |  | 43.665, 133.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C16-Pad1) | R17-2 | no terminal |  | 40.165, 100.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C16-Pad1) | C16-1 | no terminal |  | 41.215, 115.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C16-Pad2) | C16-2 | no terminal |  | 38.215, 115.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C16-Pad2) | R20-1 | no terminal |  | 35.665, 115.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C17-Pad2) | R21-1 | no terminal |  | 32.815, 109.715 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C17-Pad2) | C17-2 | no terminal |  | 33.715, 100.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C17-Pad1) | R18-2 | no terminal |  | 40.165, 97.765 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C17-Pad1) | C17-1 | no terminal |  | 36.715, 100.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C18-Pad1) | C18-1 | no terminal |  | 38.215, 119.765 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-IN-) | R22-2 | no terminal |  | 38.215, 89.115 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-IN-) | C19-2 | no terminal |  | 38.215, 125.065 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-IN-) | C18-2 | no terminal |  | 38.215, 122.765 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-IN-) | IC3-6 | no terminal |  | 40.215, 84.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-IN-) | R24-2 | no terminal |  | 40.765, 118.565 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C19-Pad1) | C19-1 | no terminal |  | 38.215, 128.065 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C20-Pad2) | C20-2 | no terminal |  | 43.615, 114.865 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C20-Pad2) | R24-1 | no terminal |  | 43.665, 118.565 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(C22-Pad1) | R25-2 | no terminal |  | 38.165, 143.515 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-OUT) | R23-1 | no terminal |  | 32.765, 133.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-OUT) | R21-2 | no terminal |  | 32.815, 112.615 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-OUT) | R20-2 | no terminal |  | 32.765, 115.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(IC3B-OUT) | IC3-7 | no terminal |  | 38.945, 84.365 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(R19-Pad1) | R19-1 | no terminal |  | 40.765, 133.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(R22-Pad1) | R22-1 | no terminal |  | 38.215, 92.015 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(R23-Pad2) | R23-2 | no terminal |  | 35.665, 133.465 | outside the board outline |
| multichannel_mixer-unrouted | hyperroute | Net-(R25-Pad1) | R25-1 | no terminal |  | 38.165, 146.415 | outside the board outline |
| kit-dev-coldfire-xilinx_5213 | hyperroute | GND | C115-2 | blocked by other nets |  | 131.003, 112.268 | no room left by other nets' routing |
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
