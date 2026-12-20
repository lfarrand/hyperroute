# kit-dev-coldfire-xilinx_5213.routed: hyperroute against pcb-routing

| | hyperroute | pcb-routing |
|---|---|---|
| connections routed | 516/534 | 527/534 |
| unrouted, KiCad's count | 18 | 7 |
| unrouted, by this tool | 18 | 7 |
| vias | 276 | 146 |
| track (mm) | 6900 | 8921 |
| track segments | 1872 | 2086 |
| track per layer (mm) | B.Cu 1456, In1.Cu 1604, In2.Cu 1466, Top_layer 2374 | B.Cu 1739, In1.Cu 1846, In2.Cu 1611, Top_layer 3725 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| +3.3V | C118-1 to U102-93 | 2.4 | hyperroute | routed it |
| +3.3V | C116-1 to U102-68 | 2.7 | hyperroute | routed it |
| +3.3V | C114-1 to U102-41 | 2.2 | pcb-routing | routed it |
| +3.3V | C115-1 to U102-57 | 3.2 | pcb-routing | routed it |
| /AN3 | MCU_PORT201-16 to U102-46 | 51.7 | hyperroute | routed it |
| /BKPT- | R107-2 to U102-76 | 60.7 | hyperroute | routed it |
| /DDAT1 | BDM_PORT101-18 to U102-78 | 67.3 | hyperroute | routed it |
| /DSPI_DOUT | MCU_PORT201-17 to U102-17 | 52.9 | hyperroute | routed it |
| /GPT1 | MCU_PORT201-50 to U102-59 | 31.9 | hyperroute | routed it |
| /GPT2 | MCU_PORT201-51 to U102-61 | 30.9 | hyperroute | routed it |
| /JTAG_EN | R111-2 to U102-26 | 8.7 | hyperroute | routed it |
| /PST0 | BDM_PORT101-15 to U102-65 | 61.9 | hyperroute | routed it |
| /PST1 | BDM_PORT101-14 to U102-66 | 59.3 | hyperroute | routed it |
| /PST3 | BDM_PORT101-12 to U102-70 | 60.8 | hyperroute | routed it |
| /PWM1 | MCU_PORT201-13 to U102-38 | 54.5 | hyperroute | routed it |
| /PWM3 | MCU_PORT201-15 to U102-33 | 54.3 | hyperroute | routed it |
| /QSPI_CS1 | MCU_PORT201-25 to U102-19 | 48.2 | hyperroute | routed it |
| /QSPI_DIN | MCU_PORT201-19 to U301-46 | 41.8 | hyperroute | routed it |
| /UCTS0 | MCU_PORT201-44 to U102-6 | 46.3 | hyperroute | routed it |
| GND | U102-71 to U102-67 | 2.0 | pcb-routing | routed it |
| GND | C118-2 to U102-92 | 2.5 | pcb-routing | routed it |
| GND | C110-2 to U102-3 | 2.8 | pcb-routing | routed it |
| GND | C115-2 to U102-56 | 3.2 | pcb-routing | routed it |
| GND | U102-35 to U102-42 | 3.5 | pcb-routing | routed it |
| Net-(BDM_PORT101-P22-Pad26) | BDM_PORT101-26 to TA-101-1 | 4.9 | hyperroute | routed it |

hyperroute leaves 18; pcb-routing routes 18 of them.

pcb-routing leaves 7; hyperroute routes 7 of them.

## Where pcb-routing runs the connections hyperroute misses

**+3.3V, C118-1 to U102-93** (2.4 mm apart): pcb-routing uses 1.6 mm of track, 1 vias, on Top_layer 2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| GND | 6 | -0.125 | B.Cu, In1.Cu, In2.Cu, Top_layer | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| /IRQ-6 | 1 | 0.148 | Top_layer | 3, 49.0, B.Cu 14, In1.Cu 3, In2.Cu 23, Top_layer 9 | 2, 53.9, In1.Cu 27, In2.Cu 15, Top_layer 12 |

**+3.3V, C116-1 to U102-68** (2.7 mm apart): pcb-routing uses 2.7 mm of track, 0 vias, on Top_layer 3.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PST2 | 2 | -0.200 | Top_layer | 2, 66.9, B.Cu 13, In2.Cu 31, Top_layer 23 | 1, 68.4, In2.Cu 67, Top_layer 1 |
| GND | 2 | 0.186 | Top_layer | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/AN3, MCU_PORT201-16 to U102-46** (51.7 mm apart): pcb-routing uses 54.0 mm of track, 1 vias, on In2.Cu 52, Top_layer 2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /AN2 | 5 | -0.200 | B.Cu, In1.Cu, In2.Cu, Top_layer | 1, 55.1, In1.Cu 53, Top_layer 2 | 1, 56.7, In2.Cu 54, Top_layer 3 |
| /CLKIN{slash}EXTAL | 2 | -0.200 | In2.Cu | 2, 19.6, In2.Cu 6, Top_layer 13 | 1, 39.3, In1.Cu 21, Top_layer 18 |
| /DDAT3 | 2 | -0.200 | In2.Cu | 2, 71.1, B.Cu 18, In2.Cu 48, Top_layer 5 | 1, 73.0, In1.Cu 67, Top_layer 6 |
| +3.3V | 1 | -0.460 | In2.Cu | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /AN4 | 1 | -0.297 | In2.Cu | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /DDAT0 | 1 | -0.200 | In2.Cu | 4, 82.1, B.Cu 46, In1.Cu 4, In2.Cu 18, Top_layer 14 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /DSCLK | 1 | 0.090 | In2.Cu | 2, 63.7, In2.Cu 56, Top_layer 7 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /DSI | 1 | -0.200 | In2.Cu | 2, 74.2, In2.Cu 71, Top_layer 4 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /DSO | 1 | -0.200 | In2.Cu | 1, 78.4, In2.Cu 69, Top_layer 10 | 1, 80.1, In1.Cu 61, Top_layer 19 |
| /DTIN0 | 1 | 0.090 | In1.Cu | 4, 89.4, In1.Cu 35, In2.Cu 47, Top_layer 7 | 2, 93.1, B.Cu 39, In1.Cu 43, Top_layer 11 |
| /DTIN1 | 1 | -0.152 | B.Cu | 5, 77.1, B.Cu 43, In1.Cu 13, Top_layer 21 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /IRQ-4 | 1 | -0.200 | In2.Cu | 3, 77.4, In2.Cu 57, Top_layer 20 | 1, 82.6, In2.Cu 23, Top_layer 59 |
| /IRQ-5 | 1 | -0.200 | In2.Cu | 5, 76.1, In1.Cu 10, In2.Cu 54, Top_layer 11 | 1, 96.2, In2.Cu 36, Top_layer 60 |
| /IRQ-6 | 1 | -0.200 | In2.Cu | 3, 49.0, B.Cu 14, In1.Cu 3, In2.Cu 23, Top_layer 9 | 2, 53.9, In1.Cu 27, In2.Cu 15, Top_layer 12 |
| /PWM7 | 1 | -0.301 | In2.Cu | 2, 36.3, B.Cu 20, In1.Cu 14, Top_layer 2 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /QSPI_CS1 | 1 | -0.200 | In2.Cu | 2, 46.3, In1.Cu 23, In2.Cu 20, Top_layer 4 | 2, 108.3, B.Cu 42, In1.Cu 55, Top_layer 12 |
| /UCTS0 | 1 | -0.200 | In2.Cu | 4, 93.1, B.Cu 15, In1.Cu 46, In2.Cu 24, Top_layer 8 | 1, 116.4, B.Cu 48, In2.Cu 66, Top_layer 2 |
| GND | 1 | -0.401 | In2.Cu | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/BKPT-, R107-2 to U102-76** (60.7 mm apart): pcb-routing uses 67.3 mm of track, 1 vias, on In2.Cu 55, Top_layer 13, through BDM_PORT101-2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 3 | -0.495 | In2.Cu, Top_layer | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /DDAT0 | 3 | -0.200 | Top_layer | 4, 82.1, B.Cu 46, In1.Cu 4, In2.Cu 18, Top_layer 14 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /DDAT3 | 3 | 0.103 | In2.Cu | 2, 71.1, B.Cu 18, In2.Cu 48, Top_layer 5 | 1, 73.0, In1.Cu 67, Top_layer 6 |
| /AN4 | 1 | -0.149 | In1.Cu | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /UTXD0 | 1 | -0.073 | B.Cu | 1, 119.6, B.Cu 118, Top_layer 1 | 1, 117.2, B.Cu 43, In2.Cu 71, Top_layer 3 |

**/DDAT1, BDM_PORT101-18 to U102-78** (67.3 mm apart): pcb-routing uses 75.9 mm of track, 1 vias, on In1.Cu 75, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /DSI | 3 | -0.200 | Top_layer | 2, 74.2, In2.Cu 71, Top_layer 4 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /AN7 | 2 | -0.200 | In1.Cu | 1, 44.9, In1.Cu 41, Top_layer 4 | 1, 47.3, In2.Cu 41, Top_layer 6 |
| /DSO | 2 | -0.280 | Top_layer | 1, 78.4, In2.Cu 69, Top_layer 10 | 1, 80.1, In1.Cu 61, Top_layer 19 |
| /DTIN0 | 2 | -0.200 | In1.Cu | 4, 89.4, In1.Cu 35, In2.Cu 47, Top_layer 7 | 2, 93.1, B.Cu 39, In1.Cu 43, Top_layer 11 |
| /TCLK | 2 | -0.200 | In1.Cu | 4, 78.0, B.Cu 32, In1.Cu 37, Top_layer 9 | 1, 90.8, B.Cu 6, In1.Cu 53, Top_layer 33 |
| Net-(BDM_PORT101-P6) | 2 | -0.200 | In1.Cu | 1, 26.4, In1.Cu 17, In2.Cu 9 | 0, 28.4, B.Cu 28 |
| /AN0 | 1 | -0.200 | In1.Cu | 1, 60.2, In1.Cu 56, Top_layer 4 | 1, 62.2, In2.Cu 55, Top_layer 7 |
| /AN1 | 1 | -0.200 | In1.Cu | 2, 64.1, In1.Cu 47, Top_layer 17 | 1, 60.4, In2.Cu 53, Top_layer 8 |
| /AN2 | 1 | -0.200 | In1.Cu | 1, 55.1, In1.Cu 53, Top_layer 2 | 1, 56.7, In2.Cu 54, Top_layer 3 |
| /AN4 | 1 | -0.200 | In1.Cu | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /AN5 | 1 | -0.200 | In1.Cu | 1, 43.7, In1.Cu 43, Top_layer 1 | 1, 46.7, In2.Cu 45, Top_layer 1 |
| /CANTX | 1 | -0.171 | In2.Cu | 2, 84.6, B.Cu 22, In1.Cu 27, In2.Cu 32, Top_layer 4 | 1, 93.0, In1.Cu 58, In2.Cu 28, Top_layer 7 |
| /DTIN1 | 1 | -0.200 | In1.Cu | 5, 77.1, B.Cu 43, In1.Cu 13, Top_layer 21 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /DTIN2 | 1 | -0.200 | In1.Cu | 4, 74.4, B.Cu 10, In1.Cu 63, Top_layer 1 | 2, 73.0, B.Cu 23, Top_layer 50 |
| /DTIN3 | 1 | -0.200 | In1.Cu | 2, 73.8, In1.Cu 70, Top_layer 4 | 2, 72.9, B.Cu 22, Top_layer 51 |
| /QSPI_CS2 | 1 | 0.150 | In2.Cu | 4, 92.7, B.Cu 38, In2.Cu 23, Top_layer 32 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /QSPI_DIN | 1 | -0.200 | In1.Cu | 4, 52.9, B.Cu 5, In1.Cu 31, In2.Cu 6, Top_layer 11 | 3, 101.1, B.Cu 43, In1.Cu 41, In2.Cu 3, Top_layer 14 |
| /RCON- | 1 | -0.200 | In1.Cu | 3, 73.6, In1.Cu 38, In2.Cu 27, Top_layer 8 | 2, 77.1, B.Cu 74, Top_layer 3 |
| GND | 1 | -0.173 | In1.Cu | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/DSPI_DOUT, MCU_PORT201-17 to U102-17** (52.9 mm apart): pcb-routing uses 59.0 mm of track, 1 vias, on B.Cu 48, Top_layer 11.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /QSPI_CLK | 4 | -0.200 | B.Cu, Top_layer | 3, 95.3, B.Cu 23, In1.Cu 9, In2.Cu 33, Top_layer 30 | 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /QSPI_DIN | 4 | -0.312 | In1.Cu, Top_layer | 4, 52.9, B.Cu 5, In1.Cu 31, In2.Cu 6, Top_layer 11 | 3, 101.1, B.Cu 43, In1.Cu 41, In2.Cu 3, Top_layer 14 |
| /QSPI_CS3 | 3 | -0.200 | B.Cu, Top_layer | 3, 56.0, B.Cu 41, In1.Cu 4, Top_layer 12 | 1, 49.6, In1.Cu 47, Top_layer 2 |
| /QSPI_CS2 | 2 | -0.200 | B.Cu, In2.Cu | 4, 92.7, B.Cu 38, In2.Cu 23, Top_layer 32 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /URXD0 | 2 | -0.200 | Top_layer | 2, 117.3, B.Cu 103, Top_layer 15 | 1, 122.2, B.Cu 45, In2.Cu 76, Top_layer 1 |
| /AN1 | 1 | -0.200 | Top_layer | 2, 64.1, In1.Cu 47, Top_layer 17 | 1, 60.4, In2.Cu 53, Top_layer 8 |
| /AN4 | 1 | 0.188 | B.Cu | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /CANRX | 1 | -0.200 | B.Cu | 2, 80.7, B.Cu 22, In1.Cu 28, In2.Cu 30, Top_layer 1 | 2, 81.9, In1.Cu 47, In2.Cu 23, Top_layer 12 |
| /CANTX | 1 | -0.200 | B.Cu | 2, 84.6, B.Cu 22, In1.Cu 27, In2.Cu 32, Top_layer 4 | 1, 93.0, In1.Cu 58, In2.Cu 28, Top_layer 7 |
| /DSCLK | 1 | 0.155 | Top_layer | 2, 63.7, In2.Cu 56, Top_layer 7 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /IRQ-3 | 1 | -0.200 | B.Cu | 5, 91.3, B.Cu 37, In1.Cu 6, In2.Cu 34, Top_layer 13 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /IRQ-7 | 1 | -0.153 | B.Cu | 1, 58.5, B.Cu 40, Top_layer 18 | 3, 63.2, B.Cu 44, Top_layer 20 |
| /QSPI_CS0 | 1 | -0.200 | B.Cu | 1, 66.2, B.Cu 20, In2.Cu 45, Top_layer 1 | 1, 63.2, In1.Cu 22, In2.Cu 40, Top_layer 1 |

**/GPT1, MCU_PORT201-50 to U102-59** (31.9 mm apart): pcb-routing uses 33.5 mm of track, 1 vias, on In1.Cu 22, Top_layer 11.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 3 | -0.200 | Top_layer | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /DTIN1 | 2 | -0.301 | B.Cu, In1.Cu | 5, 77.1, B.Cu 43, In1.Cu 13, Top_layer 21 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| GND | 2 | -0.018 | Top_layer | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| /CLKIN{slash}EXTAL | 1 | -0.337 | Top_layer | 2, 19.6, In2.Cu 6, Top_layer 13 | 1, 39.3, In1.Cu 21, Top_layer 18 |
| /DTIN2 | 1 | -0.200 | In1.Cu | 4, 74.4, B.Cu 10, In1.Cu 63, Top_layer 1 | 2, 73.0, B.Cu 23, Top_layer 50 |
| /DTIN3 | 1 | -0.200 | In1.Cu | 2, 73.8, In1.Cu 70, Top_layer 4 | 2, 72.9, B.Cu 22, Top_layer 51 |
| /GPT3 | 1 | -0.200 | Top_layer | 1, 37.8, In2.Cu 26, Top_layer 12 | 1, 41.2, In1.Cu 38, Top_layer 3 |
| /PST2 | 1 | -0.200 | Top_layer | 2, 66.9, B.Cu 13, In2.Cu 31, Top_layer 23 | 1, 68.4, In2.Cu 67, Top_layer 1 |
| /URTS2 | 1 | 0.122 | B.Cu | 3, 66.8, B.Cu 59, In1.Cu 4, Top_layer 4 | 1, 68.0, B.Cu 43, In2.Cu 23, Top_layer 2 |

**/GPT2, MCU_PORT201-51 to U102-61** (30.9 mm apart): pcb-routing uses 38.0 mm of track, 1 vias, on In2.Cu 21, Top_layer 17.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 5 | -0.200 | Top_layer | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /DDAT2 | 3 | -0.200 | In2.Cu, Top_layer | 2, 75.8, In1.Cu 7, In2.Cu 39, Top_layer 29 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| /AN4 | 2 | -0.200 | Top_layer | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /DDAT0 | 2 | 0.169 | Top_layer | 4, 82.1, B.Cu 46, In1.Cu 4, In2.Cu 18, Top_layer 14 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /GPT0 | 2 | -0.200 | Top_layer | 2, 32.7, B.Cu 13, In2.Cu 19, Top_layer 1 | 2, 32.8, In1.Cu 5, In2.Cu 23, Top_layer 5 |
| GNDA | 2 | -0.112 | In2.Cu, Top_layer | 2, 42.5, In1.Cu 3, In2.Cu 30, Top_layer 10 | 1, 56.0, B.Cu 40, Top_layer 16 |
| /PST2 | 1 | -0.234 | In2.Cu | 2, 66.9, B.Cu 13, In2.Cu 31, Top_layer 23 | 1, 68.4, In2.Cu 67, Top_layer 1 |

**/JTAG_EN, R111-2 to U102-26** (8.7 mm apart): pcb-routing uses 8.5 mm of track, 0 vias, on Top_layer 8.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /UCTS2 | 3 | -0.200 | Top_layer | 1, 62.6, B.Cu 45, Top_layer 18 | 1, 63.6, B.Cu 45, In2.Cu 18, Top_layer 1 |
| /URXD2 | 1 | -0.200 | Top_layer | 1, 65.6, B.Cu 40, Top_layer 25 | 1, 66.1, B.Cu 41, In2.Cu 24, Top_layer 1 |

**/PST0, BDM_PORT101-15 to U102-65** (61.9 mm apart): pcb-routing uses 71.9 mm of track, 1 vias, on In2.Cu 64, Top_layer 8.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PST2 | 3 | -0.200 | Top_layer | 2, 66.9, B.Cu 13, In2.Cu 31, Top_layer 23 | 1, 68.4, In2.Cu 67, Top_layer 1 |
| GND | 3 | -0.200 | Top_layer | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| /DDAT2 | 2 | -0.044 | In2.Cu | 2, 75.8, In1.Cu 7, In2.Cu 39, Top_layer 29 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| /DSO | 2 | -0.200 | In2.Cu | 1, 78.4, In2.Cu 69, Top_layer 10 | 1, 80.1, In1.Cu 61, Top_layer 19 |
| /TCLK | 2 | -0.337 | In2.Cu | 4, 78.0, B.Cu 32, In1.Cu 37, Top_layer 9 | 1, 90.8, B.Cu 6, In1.Cu 53, Top_layer 33 |
| /DTIN0 | 1 | -0.208 | Top_layer | 4, 89.4, In1.Cu 35, In2.Cu 47, Top_layer 7 | 2, 93.1, B.Cu 39, In1.Cu 43, Top_layer 11 |
| /PWM5 | 1 | 0.188 | B.Cu | 2, 34.8, B.Cu 12, In1.Cu 22, Top_layer 1 | 1, 37.5, In1.Cu 36, Top_layer 2 |
| /URTS0 | 1 | -0.141 | B.Cu | 2, 116.0, B.Cu 45, In2.Cu 70, Top_layer 1 | 1, 122.8, B.Cu 46, In2.Cu 72, Top_layer 5 |
| GNDA | 1 | -0.300 | In2.Cu | 2, 42.5, In1.Cu 3, In2.Cu 30, Top_layer 10 | 1, 56.0, B.Cu 40, Top_layer 16 |

**/PST1, BDM_PORT101-14 to U102-66** (59.3 mm apart): pcb-routing uses 64.0 mm of track, 1 vias, on In1.Cu 58, Top_layer 6.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 4 | -0.200 | Top_layer | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /DDAT2 | 3 | -0.274 | In1.Cu | 2, 75.8, In1.Cu 7, In2.Cu 39, Top_layer 29 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| /DTIN1 | 3 | -0.200 | In1.Cu | 5, 77.1, B.Cu 43, In1.Cu 13, Top_layer 21 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /PWM7 | 3 | -0.200 | Top_layer | 2, 36.3, B.Cu 20, In1.Cu 14, Top_layer 2 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /AN4 | 2 | -0.334 | Top_layer | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /GPT0 | 2 | -0.219 | Top_layer | 2, 32.7, B.Cu 13, In2.Cu 19, Top_layer 1 | 2, 32.8, In1.Cu 5, In2.Cu 23, Top_layer 5 |
| /TCLK | 2 | -0.200 | In1.Cu | 4, 78.0, B.Cu 32, In1.Cu 37, Top_layer 9 | 1, 90.8, B.Cu 6, In1.Cu 53, Top_layer 33 |
| /AN2 | 1 | -0.200 | In1.Cu | 1, 55.1, In1.Cu 53, Top_layer 2 | 1, 56.7, In2.Cu 54, Top_layer 3 |
| /AN7 | 1 | 0.132 | In1.Cu | 1, 44.9, In1.Cu 41, Top_layer 4 | 1, 47.3, In2.Cu 41, Top_layer 6 |
| /DDAT3 | 1 | -0.103 | In2.Cu | 2, 71.1, B.Cu 18, In2.Cu 48, Top_layer 5 | 1, 73.0, In1.Cu 67, Top_layer 6 |
| /DTIN0 | 1 | 0.141 | In1.Cu | 4, 89.4, In1.Cu 35, In2.Cu 47, Top_layer 7 | 2, 93.1, B.Cu 39, In1.Cu 43, Top_layer 11 |
| /DTIN2 | 1 | -0.200 | In1.Cu | 4, 74.4, B.Cu 10, In1.Cu 63, Top_layer 1 | 2, 73.0, B.Cu 23, Top_layer 50 |
| /DTIN3 | 1 | -0.200 | In1.Cu | 2, 73.8, In1.Cu 70, Top_layer 4 | 2, 72.9, B.Cu 22, Top_layer 51 |
| /RCON- | 1 | -0.200 | In1.Cu | 3, 73.6, In1.Cu 38, In2.Cu 27, Top_layer 8 | 2, 77.1, B.Cu 74, Top_layer 3 |
| /URXD0 | 1 | -0.197 | B.Cu | 2, 117.3, B.Cu 103, Top_layer 15 | 1, 122.2, B.Cu 45, In2.Cu 76, Top_layer 1 |
| Net-(BDM_PORT101-P6) | 1 | -0.200 | In1.Cu | 1, 26.4, In1.Cu 17, In2.Cu 9 | 0, 28.4, B.Cu 28 |
| Net-(U201D-O) | 1 | -0.200 | In1.Cu | 2, 10.8, In1.Cu 10, Top_layer 0 | 0, 12.4, Top_layer 12 |

**/PST3, BDM_PORT101-12 to U102-70** (60.8 mm apart): pcb-routing uses 67.9 mm of track, 1 vias, on In1.Cu 57, Top_layer 11.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /DDAT2 | 3 | -0.200 | In1.Cu, Top_layer | 2, 75.8, In1.Cu 7, In2.Cu 39, Top_layer 29 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| +3.3V | 2 | -0.300 | Top_layer | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /AN2 | 2 | 0.050 | In1.Cu | 1, 55.1, In1.Cu 53, Top_layer 2 | 1, 56.7, In2.Cu 54, Top_layer 3 |
| /AN4 | 2 | -0.200 | Top_layer | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /DTIN1 | 2 | 0.110 | B.Cu, In1.Cu | 5, 77.1, B.Cu 43, In1.Cu 13, Top_layer 21 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /RCON- | 2 | -0.200 | In1.Cu | 3, 73.6, In1.Cu 38, In2.Cu 27, Top_layer 8 | 2, 77.1, B.Cu 74, Top_layer 3 |
| /TCLK | 2 | -0.200 | In1.Cu | 4, 78.0, B.Cu 32, In1.Cu 37, Top_layer 9 | 1, 90.8, B.Cu 6, In1.Cu 53, Top_layer 33 |
| GND | 2 | -0.200 | Top_layer | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| GNDA | 2 | -0.300 | In1.Cu | 2, 42.5, In1.Cu 3, In2.Cu 30, Top_layer 10 | 1, 56.0, B.Cu 40, Top_layer 16 |
| /DDAT3 | 1 | -0.103 | In2.Cu | 2, 71.1, B.Cu 18, In2.Cu 48, Top_layer 5 | 1, 73.0, In1.Cu 67, Top_layer 6 |
| /DSI | 1 | -0.105 | In1.Cu | 2, 74.2, In2.Cu 71, Top_layer 4 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /DTIN2 | 1 | -0.200 | In1.Cu | 4, 74.4, B.Cu 10, In1.Cu 63, Top_layer 1 | 2, 73.0, B.Cu 23, Top_layer 50 |
| /DTIN3 | 1 | -0.200 | In1.Cu | 2, 73.8, In1.Cu 70, Top_layer 4 | 2, 72.9, B.Cu 22, Top_layer 51 |
| /PWM7 | 1 | 0.181 | Top_layer | 2, 36.3, B.Cu 20, In1.Cu 14, Top_layer 2 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /URTS2 | 1 | 0.022 | B.Cu | 3, 66.8, B.Cu 59, In1.Cu 4, Top_layer 4 | 1, 68.0, B.Cu 43, In2.Cu 23, Top_layer 2 |
| Net-(BDM_PORT101-P6) | 1 | -0.200 | In1.Cu | 1, 26.4, In1.Cu 17, In2.Cu 9 | 0, 28.4, B.Cu 28 |
| Net-(U201D-O) | 1 | -0.200 | In1.Cu | 2, 10.8, In1.Cu 10, Top_layer 0 | 0, 12.4, Top_layer 12 |

**/PWM1, MCU_PORT201-13 to U102-38** (54.5 mm apart): pcb-routing uses 58.1 mm of track, 1 vias, on B.Cu 44, Top_layer 14.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 2 | -0.300 | B.Cu | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /DDAT0 | 2 | -0.193 | B.Cu | 4, 82.1, B.Cu 46, In1.Cu 4, In2.Cu 18, Top_layer 14 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /DDAT3 | 2 | -0.313 | Top_layer | 2, 71.1, B.Cu 18, In2.Cu 48, Top_layer 5 | 1, 73.0, In1.Cu 67, Top_layer 6 |
| /DTIN0 | 2 | -0.240 | Top_layer | 4, 89.4, In1.Cu 35, In2.Cu 47, Top_layer 7 | 2, 93.1, B.Cu 39, In1.Cu 43, Top_layer 11 |
| /DTIN1 | 2 | -0.273 | Top_layer | 5, 77.1, B.Cu 43, In1.Cu 13, Top_layer 21 | 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /QSPI_CLK | 2 | -0.200 | B.Cu | 3, 95.3, B.Cu 23, In1.Cu 9, In2.Cu 33, Top_layer 30 | 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /QSPI_DIN | 2 | -0.280 | B.Cu | 4, 52.9, B.Cu 5, In1.Cu 31, In2.Cu 6, Top_layer 11 | 3, 101.1, B.Cu 43, In1.Cu 41, In2.Cu 3, Top_layer 14 |
| /AN1 | 1 | -0.200 | Top_layer | 2, 64.1, In1.Cu 47, Top_layer 17 | 1, 60.4, In2.Cu 53, Top_layer 8 |
| /CANRX | 1 | -0.200 | B.Cu | 2, 80.7, B.Cu 22, In1.Cu 28, In2.Cu 30, Top_layer 1 | 2, 81.9, In1.Cu 47, In2.Cu 23, Top_layer 12 |
| /CANTX | 1 | -0.200 | B.Cu | 2, 84.6, B.Cu 22, In1.Cu 27, In2.Cu 32, Top_layer 4 | 1, 93.0, In1.Cu 58, In2.Cu 28, Top_layer 7 |
| /DDAT2 | 1 | -0.200 | Top_layer | 2, 75.8, In1.Cu 7, In2.Cu 39, Top_layer 29 | 1, 76.1, In1.Cu 74, Top_layer 3 |
| /IRQ-3 | 1 | -0.200 | B.Cu | 5, 91.3, B.Cu 37, In1.Cu 6, In2.Cu 34, Top_layer 13 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /QSPI_CS0 | 1 | -0.200 | B.Cu | 1, 66.2, B.Cu 20, In2.Cu 45, Top_layer 1 | 1, 63.2, In1.Cu 22, In2.Cu 40, Top_layer 1 |
| /QSPI_CS2 | 1 | -0.200 | B.Cu | 4, 92.7, B.Cu 38, In2.Cu 23, Top_layer 32 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /QSPI_CS3 | 1 | -0.200 | B.Cu | 3, 56.0, B.Cu 41, In1.Cu 4, Top_layer 12 | 1, 49.6, In1.Cu 47, Top_layer 2 |
| GND | 1 | -0.300 | B.Cu | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**/PWM3, MCU_PORT201-15 to U102-33** (54.3 mm apart): pcb-routing uses 53.7 mm of track, 2 vias, on B.Cu 32, In2.Cu 22.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 7 | -0.300 | B.Cu, In1.Cu, In2.Cu, Top_layer | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /CANRX | 2 | -0.200 | B.Cu | 2, 80.7, B.Cu 22, In1.Cu 28, In2.Cu 30, Top_layer 1 | 2, 81.9, In1.Cu 47, In2.Cu 23, Top_layer 12 |
| /QSPI_CS0 | 2 | -0.200 | B.Cu | 1, 66.2, B.Cu 20, In2.Cu 45, Top_layer 1 | 1, 63.2, In1.Cu 22, In2.Cu 40, Top_layer 1 |
| GND | 2 | 0.108 | In2.Cu, Top_layer | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| /CANTX | 1 | -0.200 | B.Cu | 2, 84.6, B.Cu 22, In1.Cu 27, In2.Cu 32, Top_layer 4 | 1, 93.0, In1.Cu 58, In2.Cu 28, Top_layer 7 |
| /CLKIN{slash}EXTAL | 1 | 0.099 | In2.Cu | 2, 19.6, In2.Cu 6, Top_layer 13 | 1, 39.3, In1.Cu 21, Top_layer 18 |
| /DDAT0 | 1 | -0.200 | In2.Cu | 4, 82.1, B.Cu 46, In1.Cu 4, In2.Cu 18, Top_layer 14 | 1, 79.4, In1.Cu 78, Top_layer 1 |
| /DDAT3 | 1 | -0.200 | In2.Cu | 2, 71.1, B.Cu 18, In2.Cu 48, Top_layer 5 | 1, 73.0, In1.Cu 67, Top_layer 6 |
| /DSCLK | 1 | -0.200 | In2.Cu | 2, 63.7, In2.Cu 56, Top_layer 7 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /DSI | 1 | -0.200 | In2.Cu | 2, 74.2, In2.Cu 71, Top_layer 4 | 2, 77.7, In1.Cu 55, Top_layer 22 |
| /DSO | 1 | -0.200 | In2.Cu | 1, 78.4, In2.Cu 69, Top_layer 10 | 1, 80.1, In1.Cu 61, Top_layer 19 |
| /IRQ-3 | 1 | -0.200 | B.Cu | 5, 91.3, B.Cu 37, In1.Cu 6, In2.Cu 34, Top_layer 13 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /QSPI_CLK | 1 | -0.200 | B.Cu | 3, 95.3, B.Cu 23, In1.Cu 9, In2.Cu 33, Top_layer 30 | 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /QSPI_CS2 | 1 | -0.200 | B.Cu | 4, 92.7, B.Cu 38, In2.Cu 23, Top_layer 32 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /QSPI_DIN | 1 | -0.200 | B.Cu | 4, 52.9, B.Cu 5, In1.Cu 31, In2.Cu 6, Top_layer 11 | 3, 101.1, B.Cu 43, In1.Cu 41, In2.Cu 3, Top_layer 14 |
| /UTXD2 | 1 | 0.130 | B.Cu | 1, 66.6, B.Cu 66, Top_layer 1 | 1, 71.3, B.Cu 41, In2.Cu 28, Top_layer 3 |

**/QSPI_CS1, MCU_PORT201-25 to U102-19** (48.2 mm apart): pcb-routing uses 52.0 mm of track, 1 vias, on B.Cu 42, Top_layer 10.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /QSPI_CS3 | 4 | -0.200 | B.Cu, Top_layer | 3, 56.0, B.Cu 41, In1.Cu 4, Top_layer 12 | 1, 49.6, In1.Cu 47, Top_layer 2 |
| /PWM7 | 2 | -0.200 | B.Cu | 2, 36.3, B.Cu 20, In1.Cu 14, Top_layer 2 | 2, 34.9, In1.Cu 14, In2.Cu 19, Top_layer 2 |
| /QSPI_CLK | 2 | -0.161 | Top_layer | 3, 95.3, B.Cu 23, In1.Cu 9, In2.Cu 33, Top_layer 30 | 2, 97.0, In1.Cu 49, In2.Cu 44, Top_layer 4 |
| /QSPI_DIN | 2 | 0.078 | In1.Cu, Top_layer | 4, 52.9, B.Cu 5, In1.Cu 31, In2.Cu 6, Top_layer 11 | 3, 101.1, B.Cu 43, In1.Cu 41, In2.Cu 3, Top_layer 14 |
| /AN1 | 1 | -0.200 | Top_layer | 2, 64.1, In1.Cu 47, Top_layer 17 | 1, 60.4, In2.Cu 53, Top_layer 8 |
| /CANRX | 1 | -0.200 | B.Cu | 2, 80.7, B.Cu 22, In1.Cu 28, In2.Cu 30, Top_layer 1 | 2, 81.9, In1.Cu 47, In2.Cu 23, Top_layer 12 |
| /DDAT3 | 1 | 0.061 | B.Cu | 2, 71.1, B.Cu 18, In2.Cu 48, Top_layer 5 | 1, 73.0, In1.Cu 67, Top_layer 6 |
| /DSCLK | 1 | -0.109 | B.Cu | 2, 63.7, In2.Cu 56, Top_layer 7 | 1, 72.0, In1.Cu 61, Top_layer 11 |
| /IRQ-3 | 1 | -0.200 | B.Cu | 5, 91.3, B.Cu 37, In1.Cu 6, In2.Cu 34, Top_layer 13 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /IRQ-7 | 1 | -0.200 | B.Cu | 1, 58.5, B.Cu 40, Top_layer 18 | 3, 63.2, B.Cu 44, Top_layer 20 |
| /QSPI_CS2 | 1 | -0.200 | B.Cu | 4, 92.7, B.Cu 38, In2.Cu 23, Top_layer 32 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /URXD0 | 1 | -0.200 | Top_layer | 2, 117.3, B.Cu 103, Top_layer 15 | 1, 122.2, B.Cu 45, In2.Cu 76, Top_layer 1 |

**/QSPI_DIN, MCU_PORT201-19 to U301-46** (41.8 mm apart): pcb-routing uses 46.2 mm of track, 2 vias, on In1.Cu 41, In2.Cu 3, Top_layer 3.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /IRQ-2 | 5 | -0.091 | B.Cu, In1.Cu, In2.Cu, Top_layer | 4, 87.0, B.Cu 51, In1.Cu 17, Top_layer 19 | 3, 90.2, In2.Cu 53, Top_layer 38 |
| /DSPI_DOUT | 2 | -0.278 | In1.Cu, Top_layer | 2, 39.4, In2.Cu 14, Top_layer 25 | 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /IRQ-3 | 2 | -0.200 | Top_layer | 5, 91.3, B.Cu 37, In1.Cu 6, In2.Cu 34, Top_layer 13 | 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /QSPI_CS2 | 2 | -0.200 | Top_layer | 4, 92.7, B.Cu 38, In2.Cu 23, Top_layer 32 | 2, 96.5, In1.Cu 92, Top_layer 4 |
| /AN0 | 1 | -0.200 | In1.Cu | 1, 60.2, In1.Cu 56, Top_layer 4 | 1, 62.2, In2.Cu 55, Top_layer 7 |
| /AN1 | 1 | -0.200 | In1.Cu | 2, 64.1, In1.Cu 47, Top_layer 17 | 1, 60.4, In2.Cu 53, Top_layer 8 |
| /AN2 | 1 | -0.200 | In1.Cu | 1, 55.1, In1.Cu 53, Top_layer 2 | 1, 56.7, In2.Cu 54, Top_layer 3 |
| /IRQ-1 | 1 | -0.085 | In2.Cu | 5, 83.3, B.Cu 39, In1.Cu 18, In2.Cu 17, Top_layer 9 | 2, 98.7, In1.Cu 36, Top_layer 63 |
| /QSPI_CS1 | 1 | -0.200 | In1.Cu | 2, 46.3, In1.Cu 23, In2.Cu 20, Top_layer 4 | 2, 108.3, B.Cu 42, In1.Cu 55, Top_layer 12 |
| /URXD1 | 1 | -0.200 | In1.Cu | 3, 92.2, In1.Cu 88, Top_layer 4 | 1, 103.9, In2.Cu 11, Top_layer 93 |
| /XTAL | 1 | -0.200 | In1.Cu | 3, 99.9, B.Cu 19, In1.Cu 39, Top_layer 42 | 0, 140.8, Top_layer 141 |

**/UCTS0, MCU_PORT201-44 to U102-6** (46.3 mm apart): pcb-routing uses 50.5 mm of track, 1 vias, on B.Cu 48, Top_layer 2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /URTS0 | 4 | -0.200 | B.Cu | 2, 116.0, B.Cu 45, In2.Cu 70, Top_layer 1 | 1, 122.8, B.Cu 46, In2.Cu 72, Top_layer 5 |
| /GPT0 | 3 | -0.097 | B.Cu | 2, 32.7, B.Cu 13, In2.Cu 19, Top_layer 1 | 2, 32.8, In1.Cu 5, In2.Cu 23, Top_layer 5 |
| Net-(U102-TEST) | 3 | -0.033 | Top_layer | 2, 10.9, In1.Cu 9, Top_layer 2 | 0, 8.5, Top_layer 8 |
| +3.3V | 1 | -0.281 | B.Cu | 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /AN0 | 1 | -0.280 | B.Cu | 1, 60.2, In1.Cu 56, Top_layer 4 | 1, 62.2, In2.Cu 55, Top_layer 7 |
| /AN4 | 1 | -0.097 | B.Cu | 2, 49.5, In1.Cu 40, In2.Cu 6, Top_layer 3 | 1, 47.4, In2.Cu 46, Top_layer 1 |
| /UTXD0 | 1 | -0.200 | B.Cu | 1, 119.6, B.Cu 118, Top_layer 1 | 1, 117.2, B.Cu 43, In2.Cu 71, Top_layer 3 |
| GND | 1 | -0.415 | In1.Cu | 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |

**Net-(BDM_PORT101-P22-Pad26), BDM_PORT101-26 to TA-101-1** (4.9 mm apart): pcb-routing uses 5.3 mm of track, 0 vias, on B.Cu 5.

No copper of hyperroute lies on it.


## Vias by cause

| kind of net | cause | hyperroute | pcb-routing |
|---|---|---|---|
| plane | escape | 61 | 20 |
| plane | mid_route | 20 | 12 |
| signal | escape | 59 | 43 |
| signal | mid_route | 135 | 71 |
| signal | th_only | 1 | 0 |
| all | | 276 | 146 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | pcb-routing: vias (escape, mid-route) |
|---|---|---|---|
| +3.3V | plane | 41 (32, 9) | 16 (11, 5) |
| GND | plane | 40 (29, 11) | 16 (9, 7) |
| /RSTI- | signal | 7 (4, 3) | 1 (0, 1) |
| /IRQ-5 | signal | 5 (1, 4) | 1 (0, 1) |
| /DDAT0 | signal | 4 (0, 4) | 1 (1, 0) |
| /DTIN1 | signal | 5 (0, 5) | 2 (1, 1) |
| /IRQ-1 | signal | 5 (2, 3) | 2 (1, 1) |
| /TCLK | signal | 4 (1, 3) | 1 (1, 0) |
| /UCTS0 | signal | 4 (0, 4) | 1 (1, 0) |
| /XTAL | signal | 3 (0, 3) | 0 |
| /CLKMOD0 | signal | 3 (2, 1) | 1 (0, 1) |
| /DTIN0 | signal | 4 (1, 3) | 2 (1, 1) |
| /DTIN2 | signal | 4 (2, 2) | 2 (1, 1) |
| /IRQ-3 | signal | 5 (2, 3) | 3 (2, 1) |
| /IRQ-4 | signal | 3 (1, 2) | 1 (0, 1) |
| /IRQ-7 | signal | 1 (1, 0) | 3 (2, 1) |
| /PWM3 | signal | 0 | 2 (1, 1) |
| /QSPI_CS2 | signal | 4 (1, 3) | 2 (1, 1) |
| /QSPI_CS3 | signal | 3 (0, 3) | 1 (0, 1) |
| /UCTS1 | signal | 3 (0, 3) | 1 (0, 1) |
| /URTS2 | signal | 3 (0, 3) | 1 (1, 0) |
| /URXD1 | signal | 3 (1, 2) | 1 (0, 1) |
| Net-(U102-TEST) | signal | 2 (1, 1) | 0 |
| Net-(U201D-O) | signal | 2 (2, 0) | 0 |
| /AN1 | signal | 2 (0, 2) | 1 (0, 1) |
| /AN3 | signal | 0 | 1 (0, 1) |
| /AN4 | signal | 2 (0, 2) | 1 (1, 0) |
| /AN6 | signal | 2 (0, 2) | 1 (0, 1) |
| /BKPT- | signal | 0 | 1 (0, 1) |
| /CANTX | signal | 2 (1, 1) | 1 (0, 1) |
| /CLKIN{slash}EXTAL | signal | 2 (1, 1) | 1 (0, 1) |
| /CLKMOD1 | signal | 2 (1, 1) | 1 (1, 0) |
| /DDAT1 | signal | 0 | 1 (1, 0) |
| /DDAT2 | signal | 2 (0, 2) | 1 (0, 1) |
| /DDAT3 | signal | 2 (0, 2) | 1 (0, 1) |
| /DSCLK | signal | 2 (1, 1) | 1 (0, 1) |
| /GPT1 | signal | 0 | 1 (0, 1) |
| /GPT2 | signal | 0 | 1 (0, 1) |
| /IRQ-2 | signal | 4 (2, 2) | 3 (1, 2) |
| /IRQ-6 | signal | 3 (0, 3) | 2 (0, 2) |

## Nets routed differently (209 of 278; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | pcb-routing: routed, vias, mm, layers |
|---|---|---|---|
| GND | 124 | 123/123, 40, 641.0, B.Cu 136, In1.Cu 59, In2.Cu 42, Top_layer 405 | 118/123, 16, 982.2, B.Cu 277, In1.Cu 26, In2.Cu 17, Top_layer 663 |
| /DDAT1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 76.5, In1.Cu 75, Top_layer 2 |
| /PST0 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 71.9, In2.Cu 64, Top_layer 8 |
| /PST3 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 69.2, In1.Cu 58, Top_layer 12 |
| /BKPT- | 3 | 1/2, 0, 2.8, Top_layer 3 | 2/2, 1, 69.2, In2.Cu 56, Top_layer 14 |
| /PST1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 65.1, In1.Cu 58, Top_layer 7 |
| /DSPI_DOUT | 3 | 1/2, 2, 39.4, In2.Cu 14, Top_layer 25 | 2/2, 2, 103.6, B.Cu 48, In1.Cu 42, Top_layer 13 |
| /QSPI_CS1 | 3 | 1/2, 2, 46.3, In1.Cu 23, In2.Cu 20, Top_layer 4 | 2/2, 2, 108.3, B.Cu 42, In1.Cu 55, Top_layer 12 |
| /PWM1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 58.1, B.Cu 44, Top_layer 14 |
| /PWM3 | 2 | 0/1, 0, 0.0, none | 1/1, 2, 54.8, B.Cu 32, In2.Cu 22, Top_layer 1 |
| /AN3 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 54.0, In2.Cu 52, Top_layer 2 |
| /QSPI_DIN | 3 | 1/2, 4, 52.9, B.Cu 5, In1.Cu 31, In2.Cu 6, Top_layer 11 | 2/2, 3, 101.1, B.Cu 43, In1.Cu 41, In2.Cu 3, Top_layer 14 |
| /GPT2 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 38.9, In2.Cu 21, Top_layer 18 |
| /GPT1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 34.4, In1.Cu 22, Top_layer 12 |
| /UCTS0 | 3 | 1/2, 4, 93.1, B.Cu 15, In1.Cu 46, In2.Cu 24, Top_layer 8 | 2/2, 1, 116.4, B.Cu 48, In2.Cu 66, Top_layer 2 |
| /JTAG_EN | 3 | 1/2, 0, 4.2, Top_layer 4 | 2/2, 0, 15.1, Top_layer 15 |
| Net-(BDM_PORT101-P22-Pad26) | 2 | 0/1, 0, 0.0, none | 1/1, 0, 5.3, B.Cu 5 |
| +3.3V | 99 | 96/98, 41, 546.0, B.Cu 99, In1.Cu 109, In2.Cu 5, Top_layer 333 | 96/98, 16, 789.6, B.Cu 169, In1.Cu 79, In2.Cu 40, Top_layer 502 |
| /XTAL | 5 | 4/4, 3, 99.9, B.Cu 19, In1.Cu 39, Top_layer 42 | 4/4, 0, 140.8, Top_layer 141 |
| /UCTS1 | 5 | 4/4, 3, 115.0, In1.Cu 14, In2.Cu 33, Top_layer 69 | 4/4, 1, 135.2, B.Cu 35, In2.Cu 20, Top_layer 81 |
| /IRQ-5 | 5 | 4/4, 5, 76.1, In1.Cu 10, In2.Cu 54, Top_layer 11 | 4/4, 1, 96.2, In2.Cu 36, Top_layer 60 |
| /DTIN1 | 3 | 2/2, 5, 77.1, B.Cu 43, In1.Cu 13, Top_layer 21 | 2/2, 2, 97.0, B.Cu 56, In1.Cu 36, Top_layer 5 |
| /CLKIN{slash}EXTAL | 4 | 3/3, 2, 19.6, In2.Cu 6, Top_layer 13 | 3/3, 1, 39.3, In1.Cu 21, Top_layer 18 |
| /UTXD1 | 3 | 2/2, 3, 92.8, B.Cu 31, In1.Cu 33, In2.Cu 28, Top_layer 1 | 2/2, 2, 112.1, In1.Cu 43, In2.Cu 20, Top_layer 48 |
| /IRQ-3 | 4 | 3/3, 5, 91.3, B.Cu 37, In1.Cu 6, In2.Cu 34, Top_layer 13 | 3/3, 3, 107.2, B.Cu 20, In1.Cu 82, Top_layer 5 |
| /IRQ-1 | 4 | 3/3, 5, 83.3, B.Cu 39, In1.Cu 18, In2.Cu 17, Top_layer 9 | 3/3, 2, 98.7, In1.Cu 36, Top_layer 63 |
| /RSTI- | 5 | 4/4, 7, 142.4, B.Cu 43, In1.Cu 52, In2.Cu 43, Top_layer 4 | 4/4, 1, 156.6, B.Cu 59, In1.Cu 71, Top_layer 26 |
| GNDA | 7 | 6/6, 2, 42.5, In1.Cu 3, In2.Cu 30, Top_layer 10 | 6/6, 1, 56.0, B.Cu 40, Top_layer 16 |
| Net-(D201-K) | 5 | 4/4, 1, 22.8, In1.Cu 6, Top_layer 16 | 4/4, 0, 36.0, B.Cu 13, Top_layer 23 |
| /TCLK | 5 | 4/4, 4, 78.0, B.Cu 32, In1.Cu 37, Top_layer 9 | 4/4, 1, 90.8, B.Cu 6, In1.Cu 53, Top_layer 33 |
| /URXD1 | 3 | 2/2, 3, 92.2, In1.Cu 88, Top_layer 4 | 2/2, 1, 103.9, In2.Cu 11, Top_layer 93 |
| /VCCA | 7 | 6/6, 0, 36.6, Top_layer 37 | 6/6, 1, 48.3, In2.Cu 21, Top_layer 27 |
| /VDDPLL | 4 | 3/3, 0, 7.7, Top_layer 8 | 3/3, 0, 18.1, Top_layer 18 |
| /inout_user/CAN_H | 4 | 3/3, 1, 25.1, In2.Cu 24, Top_layer 2 | 3/3, 0, 35.6, B.Cu 25, Top_layer 11 |
| Net-(U201A-E) | 6 | 5/5, 0, 15.7, Top_layer 16 | 5/5, 0, 25.6, Top_layer 26 |
| Net-(U202-R1OUT) | 2 | 1/1, 1, 7.0, In1.Cu 5, Top_layer 2 | 1/1, 0, 15.6, Top_layer 16 |
| /DSCLK | 3 | 2/2, 2, 63.7, In2.Cu 56, Top_layer 7 | 2/2, 1, 72.0, In1.Cu 61, Top_layer 11 |
| /CANTX | 4 | 3/3, 2, 84.6, B.Cu 22, In1.Cu 27, In2.Cu 32, Top_layer 4 | 3/3, 1, 93.0, In1.Cu 58, In2.Cu 28, Top_layer 7 |
| Net-(C104-Pad1) | 4 | 3/3, 0, 5.6, Top_layer 6 | 3/3, 0, 13.0, Top_layer 13 |
| Net-(COM_SEL201-P3) | 2 | 1/1, 1, 17.4, In2.Cu 17 | 1/1, 0, 24.7, Top_layer 25 |
