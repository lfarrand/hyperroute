# kit-dev-coldfire-xilinx_5213.routed: hyperroute against pcb-routing

| | hyperroute | pcb-routing |
|---|---|---|
| connections routed | 517/534 | 527/534 |
| unrouted, KiCad's count | 17 | 7 |
| unrouted, by this tool | 17 | 7 |
| vias | 297 | 146 |
| track (mm) | 7105 | 8921 |
| track segments | 1980 | 2086 |
| track per layer (mm) | B.Cu 1435, In1.Cu 1531, In2.Cu 1719, Top_layer 2421 | B.Cu 1739, In1.Cu 1846, In2.Cu 1611, Top_layer 3725 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| +3.3V | C114-1 to U102-41 | 2.2 | pcb-routing | routed it |
| +3.3V | C115-1 to U102-57 | 3.2 | pcb-routing | routed it |
| /AN1 | MCU_PORT201-12 to U102-44 | 56.2 | hyperroute | routed it |
| /AN2 | MCU_PORT201-14 to U102-45 | 53.9 | hyperroute | routed it |
| /AN3 | MCU_PORT201-16 to U102-46 | 51.7 | hyperroute | routed it |
| /AN4 | MCU_PORT201-18 to U102-54 | 44.9 | hyperroute | routed it |
| /DDAT1 | BDM_PORT101-18 to U102-78 | 67.3 | hyperroute | routed it |
| /DDAT3 | BDM_PORT101-16 to U102-84 | 67.4 | hyperroute | routed it |
| /DTIN0 | U201-2 to U102-36 | 33.3 | hyperroute | routed it |
| /GPT2 | MCU_PORT201-51 to U102-61 | 30.9 | hyperroute | routed it |
| /GPT3 | MCU_PORT201-52 to U102-62 | 33.4 | hyperroute | routed it |
| /IRQ-7 | R124-1 to U102-95 | 9.3 | hyperroute | routed it |
| /PST3 | BDM_PORT101-12 to U102-70 | 60.8 | hyperroute | routed it |
| /PWM1 | MCU_PORT201-13 to U102-38 | 54.5 | hyperroute | routed it |
| /QSPI_CLK | PULUPEN201-1 to U102-18 | 40.4 | hyperroute | routed it |
| /QSPI_DIN | MCU_PORT201-19 to U301-46 | 41.8 | hyperroute | routed it |
| /QSPI_DIN | MCU_PORT201-19 to U102-16 | 51.2 | hyperroute | routed it |
| /UTXD2 | UART_EN203-2 to U102-29 | 24.8 | hyperroute | routed it |
| GND | U102-56 to C115-2 | 3.2 | hyperroute | left it too |
| GND | U102-71 to U102-67 | 2.0 | pcb-routing | routed it |
| GND | C118-2 to U102-92 | 2.5 | pcb-routing | routed it |
| GND | C110-2 to U102-3 | 2.8 | pcb-routing | routed it |
| GND | C115-2 to U102-56 | 3.2 | pcb-routing | left it too |
| GND | U102-35 to U102-42 | 3.5 | pcb-routing | routed it |

hyperroute leaves 17; pcb-routing routes 16 of them.

pcb-routing leaves 7; hyperroute routes 6 of them.

## Where pcb-routing runs the connections hyperroute misses

**/AN1, MCU_PORT201-12 to U102-44** (56.2 mm apart): pcb-routing uses 60.4 mm of track, 1 vias, on In2.Cu 53, Top_layer 8.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PWM7 | 4 | -0.310 | In2.Cu, Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /GPT1 | 3 | -0.179 | In1.Cu, In2.Cu, Top_layer | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 1, 34.4, In1.Cu 22, Top_layer 12 |
| /IRQ-2 | 3 | -0.375 | In2.Cu | 4, 97.4, In1.Cu 11, In2.Cu 53, Top_layer 34 | 3, 90.2, In2.Cu 53, Top_layer 38 |
| /QSPI_CS1 | 3 | -0.200 | In2.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 2, 108.3, B.Cu 42, In1.Cu 55, Top_layer 12 |
| /QSPI_CS2 | 3 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /PWM3 | 2 | -0.054 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| +3.3V | 1 | -0.355 | In2.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /BKPT- | 1 | -0.135 | In2.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 1, 69.2, In2.Cu 56, Top_layer 14 |
| /DDAT0 | 1 | 0.053 | In2.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /DSCLK | 1 | -0.340 | Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /DSI | 1 | -0.375 | In2.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /GPT0 | 1 | 0.141 | In2.Cu | 2, 41.2, B.Cu 21, Top_layer 20 | 2, 32.8, In1.Cu 5, In2.Cu 23, Top_layer 5 |
| /RSTI- | 1 | 0.141 | Top_layer | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 1, 156.6, B.Cu 59, In1.Cu 71, Top_layer 26 |
| /URTS0 | 1 | -0.282 | B.Cu | 2, 115.4, B.Cu 96, In1.Cu 19, Top_layer 1 | 1, 122.8, B.Cu 46, In2.Cu 72, Top_layer 5 |
| /URXD0 | 1 | 0.160 | Top_layer | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 1, 122.2, B.Cu 45, In2.Cu 76, Top_layer 1 |
| GND | 1 | -0.166 | In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/AN2, MCU_PORT201-14 to U102-45** (53.9 mm apart): pcb-routing uses 56.7 mm of track, 1 vias, on In2.Cu 54, Top_layer 3.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /RSTI- | 3 | -0.341 | B.Cu, In1.Cu, In2.Cu, Top_layer | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 1, 156.6, B.Cu 59, In1.Cu 71, Top_layer 26 |
| /DSPI_DOUT | 2 | -0.200 | In2.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| +3.3V | 1 | -0.215 | In2.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /AN0 | 1 | -0.200 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 1, 62.2, In2.Cu 55, Top_layer 7 |
| /PWM3 | 1 | -0.200 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| /PWM7 | 1 | 0.010 | Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /QSPI_CS2 | 1 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| GND | 1 | 0.173 | In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/AN3, MCU_PORT201-16 to U102-46** (51.7 mm apart): pcb-routing uses 54.0 mm of track, 1 vias, on In2.Cu 52, Top_layer 2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 1 | 0.138 | In2.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /AN0 | 1 | -0.200 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 1, 62.2, In2.Cu 55, Top_layer 7 |
| /BKPT- | 1 | -0.213 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 1, 69.2, In2.Cu 56, Top_layer 14 |
| /DSPI_DOUT | 1 | -0.200 | In2.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /DTIN1 | 1 | -0.383 | B.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /PWM3 | 1 | -0.200 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| /QSPI_CS2 | 1 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /RSTI- | 1 | -0.092 | Top_layer | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 1, 156.6, B.Cu 59, In1.Cu 71, Top_layer 26 |
| /XTAL | 1 | -0.140 | In2.Cu | 3, 100.7, B.Cu 24, In1.Cu 44, Top_layer 33 | 0, 140.8, Top_layer 141 |
| GND | 1 | -0.180 | In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/AN4, MCU_PORT201-18 to U102-54** (44.9 mm apart): pcb-routing uses 47.4 mm of track, 1 vias, on In2.Cu 46, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /AN0 | 3 | 0.085 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 1, 62.2, In2.Cu 55, Top_layer 7 |
| +3.3V | 2 | 0.195 | Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /AN5 | 2 | -0.142 | Top_layer | 1, 43.8, In2.Cu 39, Top_layer 5 | 1, 46.7, In2.Cu 45, Top_layer 1 |
| /CLKIN{slash}EXTAL | 2 | -0.123 | In2.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 39.3, In1.Cu 21, Top_layer 18 |
| /PWM3 | 2 | -0.318 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| /DTIN1 | 1 | 0.113 | B.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /PST1 | 1 | -0.284 | In2.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 1, 65.1, In1.Cu 58, Top_layer 7 |
| /QSPI_CS2 | 1 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /URXD0 | 1 | -0.236 | B.Cu | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 1, 122.2, B.Cu 45, In2.Cu 76, Top_layer 1 |
| GND | 1 | -0.300 | In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/DDAT1, BDM_PORT101-18 to U102-78** (67.3 mm apart): pcb-routing uses 75.9 mm of track, 1 vias, on In1.Cu 75, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 3 | -0.352 | B.Cu, In1.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /BKPT- | 2 | -0.200 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 1, 69.2, In2.Cu 56, Top_layer 14 |
| /DSI | 2 | -0.200 | In1.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /ALLPST | 1 | -0.200 | In1.Cu | 2, 23.1, In1.Cu 10, Top_layer 13 | 0, 9.0, Top_layer 9 |
| /AN6 | 1 | -0.200 | In1.Cu | 2, 45.8, In1.Cu 6, In2.Cu 35, Top_layer 5 | 1, 48.3, In2.Cu 42, Top_layer 7 |
| /DDAT0 | 1 | -0.200 | In1.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /DSPI_DOUT | 1 | 0.030 | In2.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /PST1 | 1 | -0.200 | In1.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 1, 65.1, In1.Cu 58, Top_layer 7 |
| /QSPI_CS0 | 1 | -0.389 | In2.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 1, 63.2, In1.Cu 22, In2.Cu 40, Top_layer 1 |

**/DDAT3, BDM_PORT101-16 to U102-84** (67.4 mm apart): pcb-routing uses 72.4 mm of track, 1 vias, on In1.Cu 67, Top_layer 5.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /DSCLK | 3 | -0.200 | Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /PWM7 | 3 | -0.248 | In1.Cu | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /AN6 | 2 | -0.009 | In1.Cu | 2, 45.8, In1.Cu 6, In2.Cu 35, Top_layer 5 | 1, 48.3, In2.Cu 42, Top_layer 7 |
| /AN7 | 1 | -0.308 | In1.Cu | 1, 40.8, In2.Cu 40, Top_layer 1 | 1, 47.3, In2.Cu 41, Top_layer 6 |
| /BKPT- | 1 | -0.200 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 1, 69.2, In2.Cu 56, Top_layer 14 |
| /DDAT0 | 1 | -0.200 | In1.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /DDAT2 | 1 | 0.086 | Top_layer | 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| /DSI | 1 | -0.200 | In1.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /GPT0 | 1 | 0.112 | In1.Cu | 2, 41.2, B.Cu 21, Top_layer 20 | 2, 32.8, In1.Cu 5, In2.Cu 23, Top_layer 5 |
| /GPT1 | 1 | -0.200 | In1.Cu | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 1, 34.4, In1.Cu 22, Top_layer 12 |
| /PST1 | 1 | -0.200 | In1.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 1, 65.1, In1.Cu 58, Top_layer 7 |
| /QSPI_CS3 | 1 | -0.355 | B.Cu | 2, 47.1, B.Cu 23, Top_layer 24 | 1, 49.6, In1.Cu 47, Top_layer 2 |
| GND | 1 | -0.352 | In1.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/DTIN0, U201-2 to U102-36** (33.3 mm apart): pcb-routing uses 52.2 mm of track, 2 vias, on In1.Cu 42, Top_layer 10.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PWM7 | 6 | -0.454 | B.Cu, In1.Cu, In2.Cu, Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /DDAT2 | 3 | -0.172 | In2.Cu, Top_layer | 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| Net-(U201A-E) | 3 | -0.340 | Top_layer | 0, 15.6, Top_layer 16 | 0, 25.6, Top_layer 26 |
| +3.3V | 2 | -0.445 | In1.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /DSI | 2 | -0.200 | In1.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /RSTI- | 2 | -0.200 | In1.Cu | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 1, 156.6, B.Cu 59, In1.Cu 71, Top_layer 26 |
| /BKPT- | 1 | -0.200 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 1, 69.2, In2.Cu 56, Top_layer 14 |
| /DTIN1 | 1 | 0.134 | Top_layer | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /DTIN3 | 1 | -0.362 | In1.Cu | 3, 74.5, B.Cu 24, In2.Cu 24, Top_layer 27 | 2, 72.9, B.Cu 22, Top_layer 51 |
| /PWM3 | 1 | -0.200 | Top_layer | 2, 55.3, In2.Cu 26, Top_layer 29 | 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| /URXD0 | 1 | -0.200 | In1.Cu | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 1, 122.2, B.Cu 45, In2.Cu 76, Top_layer 1 |

**/GPT2, MCU_PORT201-51 to U102-61** (30.9 mm apart): pcb-routing uses 38.0 mm of track, 1 vias, on In2.Cu 21, Top_layer 17.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /AN6 | 4 | -0.165 | Top_layer | 2, 45.8, In1.Cu 6, In2.Cu 35, Top_layer 5 | 1, 48.3, In2.Cu 42, Top_layer 7 |
| /GPT0 | 2 | -0.200 | Top_layer | 2, 41.2, B.Cu 21, Top_layer 20 | 2, 32.8, In1.Cu 5, In2.Cu 23, Top_layer 5 |
| /GPT1 | 2 | -0.200 | Top_layer | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 1, 34.4, In1.Cu 22, Top_layer 12 |
| GND | 2 | -0.281 | Top_layer | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| /DTIN1 | 1 | -0.200 | In2.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /DTIN2 | 1 | -0.200 | In2.Cu | 5, 73.4, B.Cu 28, In1.Cu 19, In2.Cu 25, Top_layer 1 | 2, 73.0, B.Cu 23, Top_layer 50 |
| /DTIN3 | 1 | -0.200 | In2.Cu | 3, 74.5, B.Cu 24, In2.Cu 24, Top_layer 27 | 2, 72.9, B.Cu 22, Top_layer 51 |
| /PST0 | 1 | -0.200 | In2.Cu | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 71.9, In2.Cu 64, Top_layer 8 |
| /PST2 | 1 | -0.200 | In2.Cu | 1, 69.1, In2.Cu 53, Top_layer 16 | 1, 68.4, In2.Cu 67, Top_layer 1 |
| /TCLK | 1 | -0.276 | In2.Cu | 3, 77.2, B.Cu 51, In1.Cu 4, In2.Cu 10, Top_layer 13 | 1, 90.8, B.Cu 6, In1.Cu 53, Top_layer 33 |
| /URXD2 | 1 | -0.012 | Top_layer | 4, 68.4, B.Cu 26, In1.Cu 15, In2.Cu 24, Top_layer 2 | 1, 66.1, B.Cu 41, In2.Cu 24, Top_layer 1 |

**/GPT3, MCU_PORT201-52 to U102-62** (33.4 mm apart): pcb-routing uses 40.9 mm of track, 1 vias, on In1.Cu 38, Top_layer 3.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PWM5 | 5 | -0.255 | B.Cu, In1.Cu, In2.Cu, Top_layer | 2, 34.8, B.Cu 11, In2.Cu 23, Top_layer 1 | 1, 37.5, In1.Cu 36, Top_layer 2 |
| /DTIN0 | 3 | -0.200 | In1.Cu | 4, 56.6, In1.Cu 19, In2.Cu 4, Top_layer 33 | 2, 93.1, B.Cu 39, In1.Cu 43, Top_layer 11 |
| /PST1 | 2 | -0.200 | In1.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 1, 65.1, In1.Cu 58, Top_layer 7 |
| Net-(U102-TCLK{slash}PSTCLK{slash}CLKOUT) | 2 | 0.160 | Top_layer | 0, 2.4, Top_layer 2 | 0, 3.8, Top_layer 4 |
| /CLKIN{slash}EXTAL | 1 | -0.200 | In1.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 39.3, In1.Cu 21, Top_layer 18 |

**/IRQ-7, R124-1 to U102-95** (9.3 mm apart): pcb-routing uses 9.9 mm of track, 0 vias, on Top_layer 10.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 3 | -0.402 | Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /IRQ-3 | 3 | -0.132 | Top_layer | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /UTXD1 | 1 | -0.024 | Top_layer | 3, 94.4, In1.Cu 10, In2.Cu 80, Top_layer 4 | 2, 112.1, In1.Cu 43, In2.Cu 20, Top_layer 48 |

**/PST3, BDM_PORT101-12 to U102-70** (60.8 mm apart): pcb-routing uses 67.9 mm of track, 1 vias, on In1.Cu 57, Top_layer 11.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /DSCLK | 4 | -0.320 | In2.Cu, Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /DSI | 4 | -0.200 | In1.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /RSTI- | 4 | -0.259 | B.Cu, In1.Cu, In2.Cu, Top_layer | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 1, 156.6, B.Cu 59, In1.Cu 71, Top_layer 26 |
| /PST0 | 3 | -0.200 | Top_layer | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 71.9, In2.Cu 64, Top_layer 8 |
| /DDAT0 | 2 | -0.200 | In1.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /GPT0 | 1 | -0.200 | Top_layer | 2, 41.2, B.Cu 21, Top_layer 20 | 2, 32.8, In1.Cu 5, In2.Cu 23, Top_layer 5 |
| /GPT1 | 1 | -0.200 | Top_layer | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 1, 34.4, In1.Cu 22, Top_layer 12 |
| /PWM7 | 1 | -0.200 | Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /URXD2 | 1 | -0.152 | In1.Cu | 4, 68.4, B.Cu 26, In1.Cu 15, In2.Cu 24, Top_layer 2 | 1, 66.1, B.Cu 41, In2.Cu 24, Top_layer 1 |
| GND | 1 | -0.200 | Top_layer | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/PWM1, MCU_PORT201-13 to U102-38** (54.5 mm apart): pcb-routing uses 58.1 mm of track, 1 vias, on B.Cu 44, Top_layer 14.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PWM7 | 4 | -0.317 | Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /GPT1 | 3 | -0.313 | Top_layer | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 1, 34.4, In1.Cu 22, Top_layer 12 |
| /PST0 | 3 | -0.362 | B.Cu, In1.Cu, In2.Cu, Top_layer | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 71.9, In2.Cu 64, Top_layer 8 |
| /DSCLK | 2 | -0.200 | Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /PWM3 | 2 | -0.104 | Top_layer | 2, 55.3, In2.Cu 26, Top_layer 29 | 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| /QSPI_CLK | 2 | -0.200 | B.Cu | 1, 47.6, B.Cu 13, In1.Cu 6, Top_layer 28 | 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /QSPI_CS0 | 2 | -0.200 | B.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 1, 63.2, In1.Cu 22, In2.Cu 40, Top_layer 1 |
| +3.3V | 1 | -0.201 | B.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /CLKIN{slash}EXTAL | 1 | 0.139 | B.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 39.3, In1.Cu 21, Top_layer 18 |
| /DSI | 1 | -0.015 | B.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /DSPI_DOUT | 1 | -0.200 | B.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /DTIN1 | 1 | 0.066 | Top_layer | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /IRQ-4 | 1 | -0.200 | B.Cu | 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 1, 82.6, In2.Cu 23, Top_layer 59 |
| /IRQ-5 | 1 | -0.200 | B.Cu | 1, 77.1, B.Cu 34, In1.Cu 34, Top_layer 8 | 1, 96.2, In2.Cu 36, Top_layer 60 |
| /IRQ-6 | 1 | -0.200 | B.Cu | 3, 56.4, B.Cu 42, In1.Cu 12, Top_layer 2 | 2, 53.9, In1.Cu 27, In2.Cu 15, Top_layer 12 |
| /UCTS0 | 1 | -0.200 | B.Cu | 5, 124.4, B.Cu 39, In1.Cu 46, In2.Cu 22, Top_layer 17 | 1, 116.4, B.Cu 48, In2.Cu 66, Top_layer 2 |
| /URXD2 | 1 | 0.066 | Top_layer | 4, 68.4, B.Cu 26, In1.Cu 15, In2.Cu 24, Top_layer 2 | 1, 66.1, B.Cu 41, In2.Cu 24, Top_layer 1 |
| /XTAL | 1 | -0.200 | B.Cu | 3, 100.7, B.Cu 24, In1.Cu 44, Top_layer 33 | 0, 140.8, Top_layer 141 |
| GND | 1 | -0.300 | B.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/QSPI_CLK, PULUPEN201-1 to U102-18** (40.4 mm apart): pcb-routing uses 44.8 mm of track, 1 vias, on In2.Cu 44, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /IRQ-3 | 5 | -0.200 | In2.Cu | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /CANRX | 2 | -0.200 | In2.Cu | 2, 78.3, In1.Cu 22, In2.Cu 43, Top_layer 13 | 2, 81.9, In1.Cu 47, In2.Cu 23, Top_layer 12 |
| /CANTX | 2 | -0.200 | In2.Cu | 4, 85.8, B.Cu 7, In1.Cu 15, In2.Cu 57, Top_layer 6 | 1, 93.0, In1.Cu 58, In2.Cu 28, Top_layer 7 |
| /IRQ-6 | 2 | -0.367 | In2.Cu | 3, 56.4, B.Cu 42, In1.Cu 12, Top_layer 2 | 2, 53.9, In1.Cu 27, In2.Cu 15, Top_layer 12 |
| /QSPI_CS0 | 2 | -0.181 | In2.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 1, 63.2, In1.Cu 22, In2.Cu 40, Top_layer 1 |
| GND | 2 | -0.300 | In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| +3.3V | 1 | 0.140 | In2.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /DDAT2 | 1 | -0.263 | In2.Cu | 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| /DSPI_DOUT | 1 | 0.035 | Top_layer | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /IRQ-7 | 1 | -0.200 | In2.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 63.2, B.Cu 44, Top_layer 20 |
| /UCTS0 | 1 | -0.340 | In2.Cu | 5, 124.4, B.Cu 39, In1.Cu 46, In2.Cu 22, Top_layer 17 | 1, 116.4, B.Cu 48, In2.Cu 66, Top_layer 2 |
| /URXD0 | 1 | 0.156 | In2.Cu | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 1, 122.2, B.Cu 45, In2.Cu 76, Top_layer 1 |
| /URXD1 | 1 | -0.200 | In2.Cu | 4, 91.1, B.Cu 7, In2.Cu 76, Top_layer 8 | 1, 103.9, In2.Cu 11, Top_layer 93 |

**/QSPI_DIN, MCU_PORT201-19 to U301-46** (41.8 mm apart): pcb-routing uses 46.2 mm of track, 2 vias, on In1.Cu 41, In2.Cu 3, Top_layer 3.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /IRQ-2 | 3 | -0.504 | B.Cu, In1.Cu, In2.Cu, Top_layer | 4, 97.4, In1.Cu 11, In2.Cu 53, Top_layer 34 | 3, 90.2, In2.Cu 53, Top_layer 38 |
| /DSPI_DOUT | 2 | -0.223 | B.Cu, In1.Cu, In2.Cu, Top_layer | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /IRQ-3 | 2 | -0.200 | Top_layer | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /QSPI_CS2 | 2 | -0.200 | Top_layer | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /UCTS1 | 2 | -0.161 | In1.Cu | 5, 115.4, B.Cu 7, In1.Cu 52, In2.Cu 5, Top_layer 51 | 1, 135.2, B.Cu 35, In2.Cu 20, Top_layer 81 |
| /QSPI_CLK | 1 | 0.081 | Top_layer | 1, 47.6, B.Cu 13, In1.Cu 6, Top_layer 28 | 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /QSPI_CS1 | 1 | -0.200 | In1.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 2, 108.3, B.Cu 42, In1.Cu 55, Top_layer 12 |
| /XTAL | 1 | -0.200 | In1.Cu | 3, 100.7, B.Cu 24, In1.Cu 44, Top_layer 33 | 0, 140.8, Top_layer 141 |

**/QSPI_DIN, MCU_PORT201-19 to U102-16** (51.2 mm apart): pcb-routing uses 53.5 mm of track, 1 vias, on B.Cu 43, Top_layer 10.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /ALLPST | 3 | -0.269 | In1.Cu, Top_layer | 2, 23.1, In1.Cu 10, Top_layer 13 | 0, 9.0, Top_layer 9 |
| /DSPI_DOUT | 3 | -0.335 | In2.Cu, Top_layer | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /CLKIN{slash}EXTAL | 2 | -0.262 | B.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 39.3, In1.Cu 21, Top_layer 18 |
| /PST0 | 2 | -0.200 | B.Cu | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 71.9, In2.Cu 64, Top_layer 8 |
| /QSPI_CS0 | 2 | -0.200 | B.Cu, In2.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 1, 63.2, In1.Cu 22, In2.Cu 40, Top_layer 1 |
| /DSCLK | 1 | 0.155 | Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /IRQ-4 | 1 | -0.200 | B.Cu | 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 1, 82.6, In2.Cu 23, Top_layer 59 |
| /IRQ-5 | 1 | -0.200 | B.Cu | 1, 77.1, B.Cu 34, In1.Cu 34, Top_layer 8 | 1, 96.2, In2.Cu 36, Top_layer 60 |
| /IRQ-6 | 1 | -0.200 | B.Cu | 3, 56.4, B.Cu 42, In1.Cu 12, Top_layer 2 | 2, 53.9, In1.Cu 27, In2.Cu 15, Top_layer 12 |
| /PWM3 | 1 | -0.177 | B.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| /PWM7 | 1 | -0.031 | B.Cu | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /QSPI_CLK | 1 | -0.200 | B.Cu | 1, 47.6, B.Cu 13, In1.Cu 6, Top_layer 28 | 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /QSPI_CS1 | 1 | 0.074 | In2.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 2, 108.3, B.Cu 42, In1.Cu 55, Top_layer 12 |
| /QSPI_CS2 | 1 | -0.200 | Top_layer | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /QSPI_CS3 | 1 | -0.200 | Top_layer | 2, 47.1, B.Cu 23, Top_layer 24 | 1, 49.6, In1.Cu 47, Top_layer 2 |
| /UCTS0 | 1 | -0.200 | B.Cu | 5, 124.4, B.Cu 39, In1.Cu 46, In2.Cu 22, Top_layer 17 | 1, 116.4, B.Cu 48, In2.Cu 66, Top_layer 2 |
| GND | 1 | -0.300 | B.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/UTXD2, UART_EN203-2 to U102-29** (24.8 mm apart): pcb-routing uses 30.5 mm of track, 1 vias, on In2.Cu 28, Top_layer 3.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /URTS2 | 5 | -0.250 | In2.Cu, Top_layer | 2, 65.9, B.Cu 43, In1.Cu 19, Top_layer 5 | 1, 68.0, B.Cu 43, In2.Cu 23, Top_layer 2 |
| +3.3V | 4 | -0.300 | In2.Cu, Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /RCON- | 3 | -0.200 | In2.Cu | 4, 73.2, B.Cu 25, In2.Cu 42, Top_layer 6 | 2, 77.1, B.Cu 74, Top_layer 3 |
| /CANRX | 2 | -0.200 | In2.Cu | 2, 78.3, In1.Cu 22, In2.Cu 43, Top_layer 13 | 2, 81.9, In1.Cu 47, In2.Cu 23, Top_layer 12 |
| /URXD2 | 2 | -0.191 | In1.Cu | 4, 68.4, B.Cu 26, In1.Cu 15, In2.Cu 24, Top_layer 2 | 1, 66.1, B.Cu 41, In2.Cu 24, Top_layer 1 |
| /CANTX | 1 | -0.200 | In2.Cu | 4, 85.8, B.Cu 7, In1.Cu 15, In2.Cu 57, Top_layer 6 | 1, 93.0, In1.Cu 58, In2.Cu 28, Top_layer 7 |


## Vias by cause

| kind of net | cause | hyperroute | pcb-routing |
|---|---|---|---|
| plane | escape | 59 | 20 |
| plane | mid_route | 22 | 12 |
| signal | escape | 48 | 43 |
| signal | mid_route | 167 | 71 |
| signal | th_only | 1 | 0 |
| all | | 297 | 146 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | pcb-routing: vias (escape, mid-route) |
|---|---|---|---|
| GND | plane | 41 (30, 11) | 16 (9, 7) |
| +3.3V | plane | 40 (29, 11) | 16 (11, 5) |
| /CLKIN{slash}EXTAL | signal | 6 (3, 3) | 1 (0, 1) |
| /RSTI- | signal | 6 (2, 4) | 1 (0, 1) |
| /UTXD0 | signal | 6 (0, 6) | 1 (0, 1) |
| /DSO | signal | 5 (1, 4) | 1 (0, 1) |
| /IRQ-1 | signal | 6 (1, 5) | 2 (1, 1) |
| /UCTS0 | signal | 5 (0, 5) | 1 (1, 0) |
| /UCTS1 | signal | 5 (0, 5) | 1 (0, 1) |
| /CANTX | signal | 4 (0, 4) | 1 (0, 1) |
| /DTIN2 | signal | 5 (2, 3) | 2 (1, 1) |
| /PWM7 | signal | 5 (0, 5) | 2 (1, 1) |
| /QSPI_DIN | signal | 0 | 3 (0, 3) |
| /URXD0 | signal | 4 (1, 3) | 1 (1, 0) |
| /URXD1 | signal | 4 (1, 3) | 1 (0, 1) |
| /URXD2 | signal | 4 (1, 3) | 1 (1, 0) |
| /XTAL | signal | 3 (0, 3) | 0 |
| /ALLPST | signal | 2 (0, 2) | 0 |
| /DDAT2 | signal | 3 (0, 3) | 1 (0, 1) |
| /DSCLK | signal | 3 (1, 2) | 1 (0, 1) |
| /DSPI_DOUT | signal | 4 (0, 4) | 2 (0, 2) |
| /DTIN0 | signal | 4 (1, 3) | 2 (1, 1) |
| /GPT1 | signal | 3 (0, 3) | 1 (0, 1) |
| /IRQ-3 | signal | 5 (0, 5) | 3 (2, 1) |
| /PST0 | signal | 3 (0, 3) | 1 (0, 1) |
| /QSPI_CS0 | signal | 3 (0, 3) | 1 (1, 0) |
| /QSPI_CS2 | signal | 4 (0, 4) | 2 (1, 1) |
| /RCON- | signal | 4 (1, 3) | 2 (2, 0) |
| /TCLK | signal | 3 (1, 2) | 1 (1, 0) |
| /UCTS2 | signal | 3 (1, 2) | 1 (1, 0) |
| Net-(U102-TEST) | signal | 2 (1, 1) | 0 |
| Net-(U201D-O) | signal | 2 (2, 0) | 0 |
| /AN0 | signal | 2 (0, 2) | 1 (0, 1) |
| /AN1 | signal | 0 | 1 (0, 1) |
| /AN2 | signal | 0 | 1 (0, 1) |
| /AN3 | signal | 0 | 1 (0, 1) |
| /AN4 | signal | 0 | 1 (1, 0) |
| /AN6 | signal | 2 (0, 2) | 1 (0, 1) |
| /BKPT- | signal | 2 (2, 0) | 1 (0, 1) |
| /DDAT0 | signal | 2 (0, 2) | 1 (1, 0) |

## Nets routed differently (209 of 278; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | pcb-routing: routed, vias, mm, layers |
|---|---|---|---|
| GND | 124 | 122/123, 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 118/123, 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| +3.3V | 99 | 98/98, 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 96/98, 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /QSPI_DIN | 3 | 0/2, 0, 0.0, none | 2/2, 3, 101.1, B.Cu 43, In1.Cu 41, In2.Cu 3, Top_layer 14 |
| /DDAT1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 76.5, In1.Cu 75, Top_layer 2 |
| /DDAT3 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 73.0, In1.Cu 67, Top_layer 6 |
| /PST3 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 69.2, In1.Cu 58, Top_layer 12 |
| /AN1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 60.4, In2.Cu 53, Top_layer 8 |
| /PWM1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 58.1, B.Cu 44, Top_layer 14 |
| /AN2 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 56.7, In2.Cu 54, Top_layer 3 |
| /AN3 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 54.0, In2.Cu 52, Top_layer 2 |
| /QSPI_CLK | 4 | 2/3, 1, 47.6, B.Cu 13, In1.Cu 6, Top_layer 28 | 3/3, 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /AN4 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 47.4, In2.Cu 46, Top_layer 1 |
| /GPT3 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 41.2, In1.Cu 38, Top_layer 3 |
| /GPT2 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 38.9, In2.Cu 21, Top_layer 18 |
| /DTIN0 | 3 | 1/2, 4, 56.6, In1.Cu 19, In2.Cu 4, Top_layer 33 | 2/2, 2, 93.1, B.Cu 39, In1.Cu 43, Top_layer 11 |
| /IRQ-7 | 4 | 2/3, 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3/3, 3, 63.2, B.Cu 44, Top_layer 20 |
| /UTXD2 | 3 | 1/2, 1, 74.6, B.Cu 70, In1.Cu 5 | 2/2, 1, 71.3, B.Cu 41, In2.Cu 28, Top_layer 3 |
| /XTAL | 5 | 4/4, 3, 100.7, B.Cu 24, In1.Cu 44, Top_layer 33 | 4/4, 0, 140.8, Top_layer 141 |
| /PWM7 | 2 | 1/1, 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 1/1, 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /GPT1 | 2 | 1/1, 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 1/1, 1, 34.4, In1.Cu 22, Top_layer 12 |
| /DTIN1 | 3 | 2/2, 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2/2, 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /UCTS1 | 5 | 4/4, 5, 115.4, B.Cu 7, In1.Cu 52, In2.Cu 5, Top_layer 51 | 4/4, 1, 135.2, B.Cu 35, In2.Cu 20, Top_layer 81 |
| /IRQ-5 | 5 | 4/4, 1, 77.1, B.Cu 34, In1.Cu 34, Top_layer 8 | 4/4, 1, 96.2, In2.Cu 36, Top_layer 60 |
| /UTXD1 | 3 | 2/2, 3, 94.4, In1.Cu 10, In2.Cu 80, Top_layer 4 | 2/2, 2, 112.1, In1.Cu 43, In2.Cu 20, Top_layer 48 |
| /PST0 | 2 | 1/1, 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1/1, 1, 71.9, In2.Cu 64, Top_layer 8 |
| /DDAT2 | 2 | 1/1, 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 1/1, 1, 76.1, In1.Cu 74, Top_layer 3 |
| /IRQ-1 | 4 | 3/3, 6, 82.8, B.Cu 27, In1.Cu 18, In2.Cu 31, Top_layer 7 | 3/3, 2, 98.7, In1.Cu 36, Top_layer 63 |
| /QSPI_CS1 | 3 | 2/2, 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 2/2, 2, 108.3, B.Cu 42, In1.Cu 55, Top_layer 12 |
| /RSTI- | 5 | 4/4, 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 4/4, 1, 156.6, B.Cu 59, In1.Cu 71, Top_layer 26 |
| /ALLPST | 2 | 1/1, 2, 23.1, In1.Cu 10, Top_layer 13 | 1/1, 0, 9.0, Top_layer 9 |
| /VCCA | 7 | 6/6, 0, 34.3, Top_layer 34 | 6/6, 1, 48.3, In2.Cu 21, Top_layer 27 |
| /IRQ-3 | 4 | 3/3, 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3/3, 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /TCLK | 5 | 4/4, 3, 77.2, B.Cu 51, In1.Cu 4, In2.Cu 10, Top_layer 13 | 4/4, 1, 90.8, B.Cu 6, In1.Cu 53, Top_layer 33 |
| Net-(D201-K) | 5 | 4/4, 1, 22.8, In1.Cu 6, Top_layer 16 | 4/4, 0, 36.0, B.Cu 13, Top_layer 23 |
| /URXD1 | 3 | 2/2, 4, 91.1, B.Cu 7, In2.Cu 76, Top_layer 8 | 2/2, 1, 103.9, In2.Cu 11, Top_layer 93 |
| /URTS1 | 5 | 4/4, 3, 119.5, In1.Cu 54, In2.Cu 28, Top_layer 37 | 4/4, 2, 132.0, B.Cu 33, Top_layer 99 |
| GNDA | 7 | 6/6, 1, 45.2, B.Cu 35, Top_layer 10 | 6/6, 1, 56.0, B.Cu 40, Top_layer 16 |
| /VDDPLL | 4 | 3/3, 0, 7.7, Top_layer 8 | 3/3, 0, 18.1, Top_layer 18 |
| /inout_user/CAN_H | 4 | 3/3, 1, 25.1, In2.Cu 24, Top_layer 2 | 3/3, 0, 35.6, B.Cu 25, Top_layer 11 |
| Net-(U201A-E) | 6 | 5/5, 0, 15.6, Top_layer 16 | 5/5, 0, 25.6, Top_layer 26 |
