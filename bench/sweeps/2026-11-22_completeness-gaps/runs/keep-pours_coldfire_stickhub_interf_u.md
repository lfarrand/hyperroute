| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |
|---|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | 444/478 | 92.9 | 124.75 | 323 | 6039.7 | 0 |
| StickHub | hyperroute | 97/128 | 75.8 | 0.80 | 34 | 302.0 | 0 |
| interf_u | hyperroute | 141/164 | 86.0 | 14.03 | 66 | 4201.5 | 4 {"starved_thermal": 4} |

| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |
|---|---|---|---|---|
| hyperroute | 3/3 | 682/770 (88.6%) | 139.6 | 4 |

A board without a result counts as nothing routed; times count the boards with a result.

| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |
|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | 1.18 | 124.75 | 0.72 | 5.19 | 5% |
| StickHub | hyperroute | 0.61 | 0.80 | 0.19 | 1.58 | 75% |
| interf_u | hyperroute | 0.52 | 14.03 | 0.20 | 1.58 | 14% |

| board | router | unconnected: ours | original | vias: ours | original | ratio | track (mm): ours | original | ratio |
|---|---|---|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | 34 | 0 | 323 | 253 |  | 6039.7 | 9412.3 |  |
| StickHub | hyperroute | 31 | 0 | 34 | 87 |  | 302.0 | 742.7 |  |
| interf_u | hyperroute | 23 | 0 | 66 | 84 |  | 4201.5 | 5101.5 |  |

Original: the tracks and vias the board file came with, before it was stripped for routing; its pours are not counted as track. A ratio is given only where both leave the same number of connections open; elsewhere the copper is not comparable.

| board | router | net | pad | kind | nets in the way (cells) | at (mm) | lost at |
|---|---|---|---|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | hyperroute | GND | C115-2 | plane fan-out |  | 131.003, 112.268 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | GND | U102-3 | plane fan-out |  | 140.382, 93.798 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | GND | U102-35 | plane fan-out |  | 127.707, 99.973 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | GND | U102-56 | plane fan-out |  | 131.882, 109.148 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | GND | U102-92 | plane fan-out |  | 143.057, 99.473 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /PST2 | U102-69 | blocked by other nets | +3.3V (4; 1 of its own), /URTS0 (1; 13 of its own), /DDAT1 (1; 11 of its own), /AN0 (1; 5 of its own), GND (0; 2 of its own), /BKPT- (0; 1 of its own), /DSI (0; 1 of its own), /PST3 (0; 1 of its own), /DTIN2 (0; 1 of its own), /UCTS2 (0; 1 of its own) | 138.091, 107.103 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /PST0 | U102-65 | blocked by other nets | /PST3 (6; 8 of its own), /BKPT- (6; 7 of its own), /AN1 (1; 9 of its own), /UTXD0 (1; 7 of its own), GND (0; 3 of its own), Net-(U102-TCLK{slash}PSTCLK{slash}CLKOUT) (0; 1 of its own) | 136.398, 107.781 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /DDAT2 | U102-83 | blocked by other nets | GND (0; 14 of its own), +3.3V (0; 1 of its own), /DSO (0; 1 of its own), /PST3 (0; 1 of its own), /DDAT1 (0; 1 of its own), /AN5 (0; 1 of its own) | 143.057, 103.973 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /IRQ-1 | U102-87 | blocked by other nets | /ALLPST (9; 9 of its own), /IRQ-2 (8; 9 of its own), GND (0; 4 of its own) | 143.933, 102.023 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /AN4 | U102-54 | blocked by other nets | Net-(U102-TCLK{slash}PSTCLK{slash}CLKOUT) (12; 9 of its own), /GPT1 (9; 9 of its own), +3.3V (0; 1 of its own), /IRQ-5 (0; 1 of its own) | 131.064, 111.167 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /QSPI_DIN | U102-16 | blocked by other nets | +3.3V (7; 2 of its own), /URXD0 (5; 6 of its own), /QSPI_CLK (5; 1 of its own), /QSPI_CS2 (0; 2 of its own), GND (0; 1 of its own), /XTAL (0; 1 of its own), /QSPI_CS1 (0; 1 of its own), /CANTX (0; 1 of its own), /CANRX (0; 1 of its own), /URTS0 (0; 1 of its own) | 133.773, 94.996 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /QSPI_CS3 | U102-12 | blocked by other nets | /DDAT3 (0; 1 of its own), /DDAT0 (0; 1 of its own), /CANTX (0; 1 of its own), /CANRX (0; 1 of its own), /URTS0 (0; 1 of its own), /URXD0 (0; 1 of its own) | 135.882, 93.798 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /DTIN0 | U102-36 | blocked by other nets | GND (13; 2 of its own), /DTIN1 (6; 7 of its own), /DTIN2 (0; 1 of its own) | 125.137, 101.600 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /GPT2 | U102-61 | blocked by other nets | /PWM7 (8; 8 of its own), /PST1 (5; 9 of its own), /GPT1 (1; 7 of its own), /UTXD0 (1; 5 of its own), /CLKIN{slash}EXTAL (0; 1 of its own) | 134.451, 110.067 | no room left by other nets' routing |
| kit-dev-coldfire-xilinx_5213 | hyperroute | /GPT3 | U102-62 | blocked by other nets | /PWM7 (9; 9 of its own), /PST1 (5; 9 of its own), /GPT1 (1; 7 of its own), /UTXD0 (1; 5 of its own), /CLKIN{slash}EXTAL (0; 1 of its own) | 134.874, 109.982 | no room left by other nets' routing |
| StickHub | hyperroute | +5V | J7-1 | plane fan-out |  | 148.150, 96.250 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | C18-1 | plane fan-out |  | 150.825, 93.500 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | C16-1 | plane fan-out |  | 150.825, 100.500 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | C14-1 | plane fan-out |  | 150.825, 107.500 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | C15-1 | plane fan-out |  | 149.175, 102.000 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | J2-1 | plane fan-out |  | 151.850, 106.250 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | C17-1 | plane fan-out |  | 149.175, 94.950 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | J4-1 | plane fan-out |  | 151.850, 92.250 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | J6-1 | plane fan-out |  | 148.150, 103.250 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | C19-1 | plane fan-out |  | 149.175, 88.000 | no legal via site in the pour within --plane-fanout-um |
| StickHub | hyperroute | +5V | J3-1 | plane fan-out |  | 151.850, 99.250 | no legal via site in the pour within --plane-fanout-um |
| interf_u | hyperroute | /MA16 | U9-C8 | blocked by other nets | VCC (9; 11 of its own), /MA11 (9; 9 of its own), /MA1 (8; 7 of its own), /MA3 (5; 6 of its own), /MA14 (5; 5 of its own), /MA15 (5; 5 of its own) | 147.637, 73.660 | no room left by other nets' routing |
| interf_u | hyperroute | /PC-A6 | BUS1-56 | blocked by other nets | /REF7 (5; 7 of its own), /REF9 (5; 6 of its own) | 108.267, 122.396 | no room left by other nets' routing |
| interf_u | hyperroute | /PC-A8 | U9-H1 | blocked by other nets | /PC-A5 (9; 9 of its own), VCC (8; 10 of its own), /MATCHL (6; 8 of its own), /REF8 (5; 6 of its own), /ENBBUF (5; 5 of its own), /REF9 (0; 1 of its own) | 121.285, 103.029 | no room left by other nets' routing |
| interf_u | hyperroute | /PC-A8 | BUS1-54 | blocked by other nets | /PC-A7 (5; 6 of its own) | 110.331, 132.239 | no room left by other nets' routing |
| interf_u | hyperroute | /PC-RD | U8-14 | blocked by other nets | /WR_REG (5; 6 of its own), /CLKLCA (0; 1 of its own), /PC-A9 (0; 1 of its own) | 148.273, 106.045 | no room left by other nets' routing |
