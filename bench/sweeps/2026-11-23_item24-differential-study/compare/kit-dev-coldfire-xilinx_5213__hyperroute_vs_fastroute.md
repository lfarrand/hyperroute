# kit-dev-coldfire-xilinx_5213.routed: hyperroute against fastroute

| | hyperroute | fastroute |
|---|---|---|
| connections routed | 517/534 | 524/534 |
| unrouted, KiCad's count | 17 | 10 |
| unrouted, by this tool | 17 | 10 |
| vias | 297 | 226 |
| track (mm) | 7105 | 9390 |
| track segments | 1980 | 2631 |
| track per layer (mm) | B.Cu 1435, In1.Cu 1531, In2.Cu 1719, Top_layer 2421 | B.Cu 676, In1.Cu 3751, In2.Cu 2980, Top_layer 1982 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| +3.3V | C117-1 to U102-81 | 2.4 | fastroute | routed it |
| +3.3V | C307-1 to U301-24 | 9.2 | fastroute | routed it |
| +3.3V | U301-123 to U301-130 | 3.5 | fastroute | routed it |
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
| GND | U102-56 to C115-2 | 3.2 | hyperroute | routed it |
| GND | U301-127 to U301-129 | 1.0 | fastroute | routed it |
| GND | U301-59 to U301-57 | 1.0 | fastroute | routed it |
| GND | C311-2 to U301-64 | 1.8 | fastroute | routed it |
| GND | C306-2 to U301-105 | 2.3 | fastroute | routed it |
| GND | C118-2 to U102-92 | 2.5 | fastroute | routed it |
| GND | C113-2 to U102-35 | 2.5 | fastroute | routed it |
| GND | C310-2 to U301-85 | 2.6 | fastroute | routed it |

hyperroute leaves 17; fastroute routes 17 of them.

fastroute leaves 10; hyperroute routes 10 of them.

## Where fastroute runs the connections hyperroute misses

**/AN1, MCU_PORT201-12 to U102-44** (56.2 mm apart): fastroute uses 78.3 mm of track, 2 vias, on In1.Cu 49, In2.Cu 28, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /PWM7 | 3 | -0.074 | B.Cu, In1.Cu, In2.Cu, Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /CANRX | 2 | -0.200 | In2.Cu | 2, 78.3, In1.Cu 22, In2.Cu 43, Top_layer 13 | 1, 97.4, In1.Cu 73, In2.Cu 23, Top_layer 1 |
| /CANTX | 2 | -0.200 | In2.Cu | 4, 85.8, B.Cu 7, In1.Cu 15, In2.Cu 57, Top_layer 6 | 1, 90.5, B.Cu 37, In1.Cu 24, In2.Cu 28, Top_layer 1 |
| /DTIN1 | 2 | -0.366 | B.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 91.5, In1.Cu 67, Top_layer 24 |
| /QSPI_CS1 | 2 | -0.200 | In1.Cu, In2.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| /URXD1 | 2 | -0.373 | In2.Cu | 4, 91.1, B.Cu 7, In2.Cu 76, Top_layer 8 | 1, 93.7, In1.Cu 91, Top_layer 2 |
| +3.3V | 1 | -0.344 | Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /AN0 | 1 | -0.200 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /DDAT2 | 1 | -0.164 | In2.Cu | 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 2, 84.1, In1.Cu 11, In2.Cu 68, Top_layer 5 |
| /DSPI_DOUT | 1 | -0.200 | In2.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 5, 121.3, In1.Cu 65, In2.Cu 52, Top_layer 4 |
| /GPT1 | 1 | -0.043 | In2.Cu | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 2, 38.7, B.Cu 23, In1.Cu 14, Top_layer 2 |
| /IRQ-1 | 1 | -0.200 | In2.Cu | 6, 82.8, B.Cu 27, In1.Cu 18, In2.Cu 31, Top_layer 7 | 3, 88.8, In1.Cu 36, In2.Cu 45, Top_layer 8 |
| /IRQ-3 | 1 | -0.200 | In2.Cu | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 99.2, In1.Cu 50, In2.Cu 45, Top_layer 5 |
| /IRQ-4 | 1 | -0.339 | In1.Cu | 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 3, 90.8, In1.Cu 49, In2.Cu 36, Top_layer 6 |
| /IRQ-5 | 1 | -0.200 | In1.Cu | 1, 77.1, B.Cu 34, In1.Cu 34, Top_layer 8 | 2, 76.6, In1.Cu 22, In2.Cu 46, Top_layer 9 |
| /IRQ-7 | 1 | -0.200 | In2.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /PWM3 | 1 | -0.200 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 1, 57.9, B.Cu 56, Top_layer 2 |
| /QSPI_CS0 | 1 | -0.200 | In2.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 2, 69.5, B.Cu 27, In1.Cu 22, In2.Cu 19, Top_layer 2 |
| /QSPI_CS2 | 1 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 4, 100.9, In1.Cu 39, In2.Cu 53, Top_layer 8 |
| /RSTI- | 1 | -0.048 | In2.Cu | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 2, 154.3, In1.Cu 55, In2.Cu 93, Top_layer 6 |
| /UCTS0 | 1 | 0.135 | In2.Cu | 5, 124.4, B.Cu 39, In1.Cu 46, In2.Cu 22, Top_layer 17 | 2, 129.2, In1.Cu 69, In2.Cu 58, Top_layer 1 |
| /UTXD0 | 1 | 0.135 | In2.Cu | 6, 125.3, B.Cu 23, In1.Cu 49, In2.Cu 46, Top_layer 6 | 2, 125.3, B.Cu 5, In1.Cu 49, In2.Cu 70, Top_layer 2 |
| GND | 1 | -0.242 | In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |

**/AN2, MCU_PORT201-14 to U102-45** (53.9 mm apart): fastroute uses 71.9 mm of track, 2 vias, on In1.Cu 40, In2.Cu 30, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| GND | 5 | -0.406 | In2.Cu, Top_layer | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| /AN0 | 2 | -0.369 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /CANRX | 2 | -0.200 | In2.Cu | 2, 78.3, In1.Cu 22, In2.Cu 43, Top_layer 13 | 1, 97.4, In1.Cu 73, In2.Cu 23, Top_layer 1 |
| /IRQ-7 | 2 | -0.200 | In2.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /QSPI_CS1 | 2 | -0.200 | In1.Cu, In2.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| /UCTS0 | 2 | -0.383 | In2.Cu, Top_layer | 5, 124.4, B.Cu 39, In1.Cu 46, In2.Cu 22, Top_layer 17 | 2, 129.2, In1.Cu 69, In2.Cu 58, Top_layer 1 |
| /URXD1 | 2 | -0.200 | In2.Cu | 4, 91.1, B.Cu 7, In2.Cu 76, Top_layer 8 | 1, 93.7, In1.Cu 91, Top_layer 2 |
| /URXD2 | 2 | -0.200 | In2.Cu | 4, 68.4, B.Cu 26, In1.Cu 15, In2.Cu 24, Top_layer 2 | 1, 68.0, In1.Cu 67, Top_layer 1 |
| /CANTX | 1 | -0.200 | In2.Cu | 4, 85.8, B.Cu 7, In1.Cu 15, In2.Cu 57, Top_layer 6 | 1, 90.5, B.Cu 37, In1.Cu 24, In2.Cu 28, Top_layer 1 |
| /DDAT2 | 1 | -0.284 | In2.Cu | 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 2, 84.1, In1.Cu 11, In2.Cu 68, Top_layer 5 |
| /DSPI_DOUT | 1 | -0.200 | In2.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 5, 121.3, In1.Cu 65, In2.Cu 52, Top_layer 4 |
| /IRQ-1 | 1 | -0.200 | In2.Cu | 6, 82.8, B.Cu 27, In1.Cu 18, In2.Cu 31, Top_layer 7 | 3, 88.8, In1.Cu 36, In2.Cu 45, Top_layer 8 |
| /IRQ-3 | 1 | -0.200 | In2.Cu | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 99.2, In1.Cu 50, In2.Cu 45, Top_layer 5 |
| /IRQ-4 | 1 | 0.012 | In1.Cu | 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 3, 90.8, In1.Cu 49, In2.Cu 36, Top_layer 6 |
| /IRQ-5 | 1 | -0.200 | In1.Cu | 1, 77.1, B.Cu 34, In1.Cu 34, Top_layer 8 | 2, 76.6, In1.Cu 22, In2.Cu 46, Top_layer 9 |
| /PWM3 | 1 | -0.200 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 1, 57.9, B.Cu 56, Top_layer 2 |
| /PWM7 | 1 | 0.191 | B.Cu, In1.Cu, In2.Cu, Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /QSPI_CS0 | 1 | -0.200 | In2.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 2, 69.5, B.Cu 27, In1.Cu 22, In2.Cu 19, Top_layer 2 |
| /QSPI_CS2 | 1 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 4, 100.9, In1.Cu 39, In2.Cu 53, Top_layer 8 |
| /URXD0 | 1 | -0.030 | In2.Cu | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 2, 122.0, In1.Cu 78, In2.Cu 42, Top_layer 2 |
| /UTXD0 | 1 | -0.383 | In2.Cu | 6, 125.3, B.Cu 23, In1.Cu 49, In2.Cu 46, Top_layer 6 | 2, 125.3, B.Cu 5, In1.Cu 49, In2.Cu 70, Top_layer 2 |

**/AN3, MCU_PORT201-16 to U102-46** (51.7 mm apart): fastroute uses 75.8 mm of track, 3 vias, on B.Cu 6, In1.Cu 30, In2.Cu 36, Top_layer 4.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /CANTX | 4 | -0.375 | In2.Cu | 4, 85.8, B.Cu 7, In1.Cu 15, In2.Cu 57, Top_layer 6 | 1, 90.5, B.Cu 37, In1.Cu 24, In2.Cu 28, Top_layer 1 |
| /DSPI_DOUT | 4 | -0.398 | B.Cu, In2.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 5, 121.3, In1.Cu 65, In2.Cu 52, Top_layer 4 |
| /QSPI_CS1 | 3 | -0.200 | In1.Cu, In2.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| /UCTS2 | 3 | -0.483 | B.Cu, In1.Cu, In2.Cu, Top_layer | 3, 67.0, B.Cu 51, In1.Cu 16, Top_layer 1 | 2, 68.4, B.Cu 25, In1.Cu 40, Top_layer 3 |
| /CANRX | 2 | -0.200 | In2.Cu | 2, 78.3, In1.Cu 22, In2.Cu 43, Top_layer 13 | 1, 97.4, In1.Cu 73, In2.Cu 23, Top_layer 1 |
| /IRQ-3 | 2 | -0.207 | In2.Cu | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 99.2, In1.Cu 50, In2.Cu 45, Top_layer 5 |
| /IRQ-5 | 2 | -0.200 | In1.Cu | 1, 77.1, B.Cu 34, In1.Cu 34, Top_layer 8 | 2, 76.6, In1.Cu 22, In2.Cu 46, Top_layer 9 |
| GND | 2 | 0.178 | Top_layer | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| +3.3V | 1 | -0.263 | In2.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /AN0 | 1 | -0.200 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /DSO | 1 | -0.383 | In2.Cu | 5, 85.9, B.Cu 38, In1.Cu 12, In2.Cu 30, Top_layer 7 | 1, 77.5, In2.Cu 68, Top_layer 9 |
| /GPT0 | 1 | -0.095 | In2.Cu | 2, 41.2, B.Cu 21, Top_layer 20 | 1, 31.7, B.Cu 30, Top_layer 1 |
| /GPT1 | 1 | 0.190 | In2.Cu | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 2, 38.7, B.Cu 23, In1.Cu 14, Top_layer 2 |
| /IRQ-4 | 1 | -0.109 | In1.Cu | 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 3, 90.8, In1.Cu 49, In2.Cu 36, Top_layer 6 |
| /IRQ-7 | 1 | -0.200 | In2.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /PST0 | 1 | -0.333 | In2.Cu | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 68.3, In2.Cu 64, Top_layer 4 |
| /PWM3 | 1 | -0.200 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 1, 57.9, B.Cu 56, Top_layer 2 |
| /PWM7 | 1 | -0.282 | In2.Cu, Top_layer | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /QSPI_CS0 | 1 | -0.200 | In2.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 2, 69.5, B.Cu 27, In1.Cu 22, In2.Cu 19, Top_layer 2 |
| /QSPI_CS2 | 1 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 4, 100.9, In1.Cu 39, In2.Cu 53, Top_layer 8 |
| /RSTI- | 1 | -0.095 | In2.Cu | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 2, 154.3, In1.Cu 55, In2.Cu 93, Top_layer 6 |
| /URXD2 | 1 | -0.200 | In2.Cu | 4, 68.4, B.Cu 26, In1.Cu 15, In2.Cu 24, Top_layer 2 | 1, 68.0, In1.Cu 67, Top_layer 1 |

**/AN4, MCU_PORT201-18 to U102-54** (44.9 mm apart): fastroute uses 57.3 mm of track, 2 vias, on In1.Cu 29, In2.Cu 27, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 3 | 0.028 | Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /AN7 | 3 | -0.134 | In2.Cu | 1, 40.8, In2.Cu 40, Top_layer 1 | 1, 51.2, In1.Cu 48, Top_layer 3 |
| /AN5 | 1 | 0.010 | Top_layer | 1, 43.8, In2.Cu 39, Top_layer 5 | 1, 50.7, B.Cu 49, Top_layer 1 |
| /AN6 | 1 | -0.200 | In1.Cu | 2, 45.8, In1.Cu 6, In2.Cu 35, Top_layer 5 | 1, 46.9, B.Cu 46, Top_layer 1 |
| /CLKIN{slash}EXTAL | 1 | -0.200 | In1.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 37.8, In2.Cu 21, Top_layer 17 |
| /GPT0 | 1 | -0.226 | In1.Cu | 2, 41.2, B.Cu 21, Top_layer 20 | 1, 31.7, B.Cu 30, Top_layer 1 |
| /IRQ-7 | 1 | -0.200 | In1.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /PST1 | 1 | -0.200 | In1.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 2, 65.0, In1.Cu 7, In2.Cu 57, Top_layer 1 |
| /PWM5 | 1 | -0.200 | In2.Cu | 2, 34.8, B.Cu 11, In2.Cu 23, Top_layer 1 | 1, 36.6, B.Cu 35, Top_layer 1 |
| /PWM7 | 1 | -0.200 | In2.Cu | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /URTS0 | 1 | -0.200 | In1.Cu | 2, 115.4, B.Cu 96, In1.Cu 19, Top_layer 1 | 1, 128.4, In1.Cu 51, In2.Cu 75, Top_layer 2 |
| /URXD0 | 1 | -0.246 | B.Cu | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 2, 122.0, In1.Cu 78, In2.Cu 42, Top_layer 2 |
| /UTXD0 | 1 | -0.200 | In1.Cu | 6, 125.3, B.Cu 23, In1.Cu 49, In2.Cu 46, Top_layer 6 | 2, 125.3, B.Cu 5, In1.Cu 49, In2.Cu 70, Top_layer 2 |

**/DDAT1, BDM_PORT101-18 to U102-78** (67.3 mm apart): fastroute uses 75.5 mm of track, 1 vias, on In2.Cu 74, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| GND | 5 | -0.354 | B.Cu, In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| /AN0 | 2 | -0.200 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /CLKIN{slash}EXTAL | 2 | -0.200 | In2.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 37.8, In2.Cu 21, Top_layer 17 |
| /DSI | 2 | -0.186 | Top_layer | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 72.4, In1.Cu 6, In2.Cu 64, Top_layer 2 |
| /PST0 | 2 | -0.243 | In2.Cu | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 68.3, In2.Cu 64, Top_layer 4 |
| /QSPI_CS1 | 2 | -0.038 | In2.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| /AN5 | 1 | -0.200 | In2.Cu | 1, 43.8, In2.Cu 39, Top_layer 5 | 1, 50.7, B.Cu 49, Top_layer 1 |
| /AN6 | 1 | -0.200 | In2.Cu | 2, 45.8, In1.Cu 6, In2.Cu 35, Top_layer 5 | 1, 46.9, B.Cu 46, Top_layer 1 |
| /AN7 | 1 | -0.200 | In2.Cu | 1, 40.8, In2.Cu 40, Top_layer 1 | 1, 51.2, In1.Cu 48, Top_layer 3 |
| /BKPT- | 1 | -0.332 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 2, 76.5, In1.Cu 7, In2.Cu 64, Top_layer 5 |
| /DDAT0 | 1 | -0.200 | In2.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 80.4, In2.Cu 78, Top_layer 2 |
| /DTIN1 | 1 | -0.200 | In2.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 91.5, In1.Cu 67, Top_layer 24 |
| /DTIN2 | 1 | -0.200 | In2.Cu | 5, 73.4, B.Cu 28, In1.Cu 19, In2.Cu 25, Top_layer 1 | 3, 88.8, In1.Cu 52, In2.Cu 34, Top_layer 3 |
| /PWM3 | 1 | -0.200 | In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 1, 57.9, B.Cu 56, Top_layer 2 |
| /PWM7 | 1 | -0.200 | In2.Cu | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /QSPI_CS2 | 1 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 4, 100.9, In1.Cu 39, In2.Cu 53, Top_layer 8 |
| /URTS0 | 1 | -0.258 | In2.Cu | 2, 115.4, B.Cu 96, In1.Cu 19, Top_layer 1 | 1, 128.4, In1.Cu 51, In2.Cu 75, Top_layer 2 |
| Net-(BDM_PORT101-P6) | 1 | -0.200 | In2.Cu | 1, 26.4, B.Cu 15, In2.Cu 11 | 0, 31.9, In1.Cu 32 |

**/DDAT3, BDM_PORT101-16 to U102-84** (67.4 mm apart): fastroute uses 80.3 mm of track, 2 vias, on In1.Cu 20, In2.Cu 55, Top_layer 5.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /DDAT0 | 4 | -0.200 | In1.Cu, In2.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 80.4, In2.Cu 78, Top_layer 2 |
| /PWM7 | 4 | -0.237 | In1.Cu, In2.Cu | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /DDAT2 | 2 | -0.137 | Top_layer | 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 2, 84.1, In1.Cu 11, In2.Cu 68, Top_layer 5 |
| /DSCLK | 2 | -0.200 | Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 71.1, In2.Cu 65, Top_layer 6 |
| /PST0 | 2 | -0.200 | In2.Cu | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 68.3, In2.Cu 64, Top_layer 4 |
| /QSPI_CS3 | 2 | -0.129 | B.Cu | 2, 47.1, B.Cu 23, Top_layer 24 | 1, 54.1, In1.Cu 53, Top_layer 1 |
| +3.3V | 1 | -0.300 | In1.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /ALLPST | 1 | 0.043 | B.Cu, In1.Cu, In2.Cu, Top_layer | 2, 23.1, In1.Cu 10, Top_layer 13 | 0, 9.1, Top_layer 9 |
| /BKPT- | 1 | -0.200 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 2, 76.5, In1.Cu 7, In2.Cu 64, Top_layer 5 |
| /CLKIN{slash}EXTAL | 1 | -0.200 | In1.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 37.8, In2.Cu 21, Top_layer 17 |
| /DSI | 1 | -0.200 | In1.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 72.4, In1.Cu 6, In2.Cu 64, Top_layer 2 |
| /DTIN1 | 1 | -0.175 | In2.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 91.5, In1.Cu 67, Top_layer 24 |
| /GPT0 | 1 | -0.047 | In1.Cu | 2, 41.2, B.Cu 21, Top_layer 20 | 1, 31.7, B.Cu 30, Top_layer 1 |
| /GPT1 | 1 | -0.200 | In1.Cu | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 2, 38.7, B.Cu 23, In1.Cu 14, Top_layer 2 |
| /PST1 | 1 | -0.200 | In1.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 2, 65.0, In1.Cu 7, In2.Cu 57, Top_layer 1 |
| /UTXD2 | 1 | -0.289 | B.Cu | 1, 74.6, B.Cu 70, In1.Cu 5 | 1, 72.1, In1.Cu 70, Top_layer 3 |

**/DTIN0, U201-2 to U102-36** (33.3 mm apart): fastroute uses 40.1 mm of track, 3 vias, on In1.Cu 21, In2.Cu 17, Top_layer 2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /DTIN1 | 5 | -0.397 | B.Cu, In1.Cu, In2.Cu, Top_layer | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 91.5, In1.Cu 67, Top_layer 24 |
| GND | 4 | -0.358 | In1.Cu, In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| /DDAT2 | 2 | -0.366 | In2.Cu | 3, 92.6, B.Cu 6, In1.Cu 10, In2.Cu 73, Top_layer 3 | 2, 84.1, In1.Cu 11, In2.Cu 68, Top_layer 5 |
| /GPT1 | 2 | 0.152 | B.Cu | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 2, 38.7, B.Cu 23, In1.Cu 14, Top_layer 2 |
| +3.3V | 1 | 0.194 | In1.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /BKPT- | 1 | -0.200 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 2, 76.5, In1.Cu 7, In2.Cu 64, Top_layer 5 |
| /DSCLK | 1 | -0.200 | In1.Cu | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 71.1, In2.Cu 65, Top_layer 6 |
| /DSO | 1 | -0.200 | In2.Cu | 5, 85.9, B.Cu 38, In1.Cu 12, In2.Cu 30, Top_layer 7 | 1, 77.5, In2.Cu 68, Top_layer 9 |
| /RSTI- | 1 | -0.200 | In1.Cu | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 2, 154.3, In1.Cu 55, In2.Cu 93, Top_layer 6 |

**/GPT2, MCU_PORT201-51 to U102-61** (30.9 mm apart): fastroute uses 57.9 mm of track, 1 vias, on In1.Cu 57, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /CLKIN{slash}EXTAL | 3 | -0.351 | In1.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 37.8, In2.Cu 21, Top_layer 17 |
| /AN6 | 2 | -0.200 | In1.Cu | 2, 45.8, In1.Cu 6, In2.Cu 35, Top_layer 5 | 1, 46.9, B.Cu 46, Top_layer 1 |
| /GPT0 | 2 | 0.130 | In1.Cu, Top_layer | 2, 41.2, B.Cu 21, Top_layer 20 | 1, 31.7, B.Cu 30, Top_layer 1 |
| /AN0 | 1 | 0.066 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /AN7 | 1 | -0.370 | In1.Cu | 1, 40.8, In2.Cu 40, Top_layer 1 | 1, 51.2, In1.Cu 48, Top_layer 3 |
| /DDAT0 | 1 | -0.200 | In1.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 80.4, In2.Cu 78, Top_layer 2 |
| /DSI | 1 | -0.200 | In1.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 72.4, In1.Cu 6, In2.Cu 64, Top_layer 2 |
| /DTIN1 | 1 | -0.092 | In1.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 91.5, In1.Cu 67, Top_layer 24 |
| /GPT1 | 1 | -0.315 | Top_layer | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 2, 38.7, B.Cu 23, In1.Cu 14, Top_layer 2 |
| /IRQ-7 | 1 | -0.200 | In1.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /PST1 | 1 | -0.200 | In1.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 2, 65.0, In1.Cu 7, In2.Cu 57, Top_layer 1 |
| /PST2 | 1 | -0.267 | In1.Cu | 1, 69.1, In2.Cu 53, Top_layer 16 | 1, 72.4, In2.Cu 71, Top_layer 1 |
| /URTS0 | 1 | -0.200 | In1.Cu | 2, 115.4, B.Cu 96, In1.Cu 19, Top_layer 1 | 1, 128.4, In1.Cu 51, In2.Cu 75, Top_layer 2 |
| /UTXD0 | 1 | -0.200 | In1.Cu | 6, 125.3, B.Cu 23, In1.Cu 49, In2.Cu 46, Top_layer 6 | 2, 125.3, B.Cu 5, In1.Cu 49, In2.Cu 70, Top_layer 2 |
| /UTXD2 | 1 | 0.081 | B.Cu | 1, 74.6, B.Cu 70, In1.Cu 5 | 1, 72.1, In1.Cu 70, Top_layer 3 |
| GND | 1 | -0.116 | In1.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |

**/GPT3, MCU_PORT201-52 to U102-62** (33.4 mm apart): fastroute uses 49.0 mm of track, 2 vias, on In1.Cu 32, In2.Cu 12, Top_layer 5.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /DSCLK | 4 | -0.279 | In2.Cu, Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 71.1, In2.Cu 65, Top_layer 6 |
| /URXD0 | 2 | -0.391 | B.Cu | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 2, 122.0, In1.Cu 78, In2.Cu 42, Top_layer 2 |
| /CLKIN{slash}EXTAL | 1 | -0.200 | In1.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 37.8, In2.Cu 21, Top_layer 17 |
| /DDAT0 | 1 | -0.200 | In1.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 80.4, In2.Cu 78, Top_layer 2 |
| /DSI | 1 | -0.200 | In1.Cu | 2, 70.5, In1.Cu 68, Top_layer 2 | 2, 72.4, In1.Cu 6, In2.Cu 64, Top_layer 2 |
| /DTIN2 | 1 | -0.377 | In2.Cu | 5, 73.4, B.Cu 28, In1.Cu 19, In2.Cu 25, Top_layer 1 | 3, 88.8, In1.Cu 52, In2.Cu 34, Top_layer 3 |
| /DTIN3 | 1 | -0.200 | In2.Cu | 3, 74.5, B.Cu 24, In2.Cu 24, Top_layer 27 | 3, 85.3, In1.Cu 46, In2.Cu 27, Top_layer 12 |
| /GPT0 | 1 | -0.200 | Top_layer | 2, 41.2, B.Cu 21, Top_layer 20 | 1, 31.7, B.Cu 30, Top_layer 1 |
| /GPT1 | 1 | -0.200 | Top_layer | 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 2, 38.7, B.Cu 23, In1.Cu 14, Top_layer 2 |
| /PST0 | 1 | 0.057 | In1.Cu | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 68.3, In2.Cu 64, Top_layer 4 |
| /PST1 | 1 | -0.200 | In1.Cu | 1, 66.2, In1.Cu 62, Top_layer 4 | 2, 65.0, In1.Cu 7, In2.Cu 57, Top_layer 1 |
| /RSTI- | 1 | 0.129 | In1.Cu | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 2, 154.3, In1.Cu 55, In2.Cu 93, Top_layer 6 |
| /UTXD2 | 1 | -0.200 | In1.Cu | 1, 74.6, B.Cu 70, In1.Cu 5 | 1, 72.1, In1.Cu 70, Top_layer 3 |

**/IRQ-7, R124-1 to U102-95** (9.3 mm apart): fastroute uses 9.9 mm of track, 0 vias, on Top_layer 10.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 3 | -0.402 | Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /IRQ-3 | 3 | -0.132 | Top_layer | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 99.2, In1.Cu 50, In2.Cu 45, Top_layer 5 |
| /UTXD1 | 1 | -0.023 | Top_layer | 3, 94.4, In1.Cu 10, In2.Cu 80, Top_layer 4 | 1, 106.8, In1.Cu 106, Top_layer 1 |

**/PST3, BDM_PORT101-12 to U102-70** (60.8 mm apart): fastroute uses 66.5 mm of track, 1 vias, on In2.Cu 65, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /PST2 | 4 | -0.330 | In2.Cu, Top_layer | 1, 69.1, In2.Cu 53, Top_layer 16 | 1, 72.4, In2.Cu 71, Top_layer 1 |
| +3.3V | 2 | -0.430 | In1.Cu, In2.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /DTIN1 | 2 | -0.101 | In2.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 91.5, In1.Cu 67, Top_layer 24 |
| /PWM7 | 2 | -0.200 | In2.Cu | 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /TCLK | 2 | -0.219 | In2.Cu | 3, 77.2, B.Cu 51, In1.Cu 4, In2.Cu 10, Top_layer 13 | 1, 90.3, In1.Cu 23, In2.Cu 10, Top_layer 58 |
| GND | 2 | -0.300 | In2.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| /AN0 | 1 | -0.200 | In2.Cu | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /AN6 | 1 | -0.255 | In2.Cu | 2, 45.8, In1.Cu 6, In2.Cu 35, Top_layer 5 | 1, 46.9, B.Cu 46, Top_layer 1 |
| /AN7 | 1 | -0.200 | In2.Cu | 1, 40.8, In2.Cu 40, Top_layer 1 | 1, 51.2, In1.Cu 48, Top_layer 3 |
| /PST0 | 1 | -0.344 | B.Cu | 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1, 68.3, In2.Cu 64, Top_layer 4 |
| /PWM5 | 1 | 0.168 | In2.Cu | 2, 34.8, B.Cu 11, In2.Cu 23, Top_layer 1 | 1, 36.6, B.Cu 35, Top_layer 1 |

**/PWM1, MCU_PORT201-13 to U102-38** (54.5 mm apart): fastroute uses 67.6 mm of track, 4 vias, on In1.Cu 32, In2.Cu 34, Top_layer 2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /QSPI_CS1 | 4 | -0.259 | In2.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| +3.3V | 3 | -0.473 | In1.Cu | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /BKPT- | 3 | -0.200 | In1.Cu | 2, 68.3, In1.Cu 64, Top_layer 4 | 2, 76.5, In1.Cu 7, In2.Cu 64, Top_layer 5 |
| /URXD2 | 3 | -0.362 | In2.Cu | 4, 68.4, B.Cu 26, In1.Cu 15, In2.Cu 24, Top_layer 2 | 1, 68.0, In1.Cu 67, Top_layer 1 |
| /ALLPST | 2 | -0.247 | In1.Cu, Top_layer | 2, 23.1, In1.Cu 10, Top_layer 13 | 0, 9.1, Top_layer 9 |
| /CLKIN{slash}EXTAL | 2 | -0.200 | In1.Cu | 6, 35.7, In1.Cu 24, In2.Cu 4, Top_layer 7 | 1, 37.8, In2.Cu 21, Top_layer 17 |
| /DDAT0 | 2 | -0.200 | In1.Cu | 2, 77.1, In1.Cu 36, In2.Cu 38, Top_layer 3 | 1, 80.4, In2.Cu 78, Top_layer 2 |
| /DSPI_DOUT | 2 | -0.200 | In2.Cu | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 5, 121.3, In1.Cu 65, In2.Cu 52, Top_layer 4 |
| /PWM3 | 2 | -0.200 | In1.Cu, In2.Cu | 2, 55.3, In2.Cu 26, Top_layer 29 | 1, 57.9, B.Cu 56, Top_layer 2 |
| /QSPI_CS2 | 2 | -0.200 | In2.Cu | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 4, 100.9, In1.Cu 39, In2.Cu 53, Top_layer 8 |
| /DSCLK | 1 | 0.176 | Top_layer | 3, 67.3, In1.Cu 33, In2.Cu 20, Top_layer 15 | 1, 71.1, In2.Cu 65, Top_layer 6 |
| /DTIN1 | 1 | -0.357 | B.Cu | 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2, 91.5, In1.Cu 67, Top_layer 24 |
| /IRQ-2 | 1 | -0.200 | In2.Cu | 4, 97.4, In1.Cu 11, In2.Cu 53, Top_layer 34 | 3, 93.5, B.Cu 17, In1.Cu 22, In2.Cu 46, Top_layer 8 |
| /IRQ-7 | 1 | -0.200 | In1.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /QSPI_CS0 | 1 | -0.373 | In2.Cu | 3, 67.4, B.Cu 10, In1.Cu 20, In2.Cu 33, Top_layer 5 | 2, 69.5, B.Cu 27, In1.Cu 22, In2.Cu 19, Top_layer 2 |
| /QSPI_CS3 | 1 | -0.362 | In2.Cu | 2, 47.1, B.Cu 23, Top_layer 24 | 1, 54.1, In1.Cu 53, Top_layer 1 |
| /UTXD0 | 1 | -0.200 | In1.Cu | 6, 125.3, B.Cu 23, In1.Cu 49, In2.Cu 46, Top_layer 6 | 2, 125.3, B.Cu 5, In1.Cu 49, In2.Cu 70, Top_layer 2 |

**/QSPI_CLK, PULUPEN201-1 to U102-18** (40.4 mm apart): fastroute uses 68.6 mm of track, 1 vias, on In1.Cu 67, Top_layer 1.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 8 | -0.476 | B.Cu, In1.Cu, In2.Cu, Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /UCTS0 | 7 | -0.200 | In1.Cu | 5, 124.4, B.Cu 39, In1.Cu 46, In2.Cu 22, Top_layer 17 | 2, 129.2, In1.Cu 69, In2.Cu 58, Top_layer 1 |
| /UTXD1 | 3 | -0.282 | In1.Cu | 3, 94.4, In1.Cu 10, In2.Cu 80, Top_layer 4 | 1, 106.8, In1.Cu 106, Top_layer 1 |
| /UTXD0 | 2 | -0.224 | In1.Cu | 6, 125.3, B.Cu 23, In1.Cu 49, In2.Cu 46, Top_layer 6 | 2, 125.3, B.Cu 5, In1.Cu 49, In2.Cu 70, Top_layer 2 |
| GND | 2 | -0.323 | In1.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| Net-(U102-TEST) | 2 | -0.333 | In1.Cu | 2, 7.0, In1.Cu 3, Top_layer 4 | 2, 7.9, In1.Cu 6, Top_layer 2 |
| /IRQ-4 | 1 | -0.200 | In1.Cu | 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 3, 90.8, In1.Cu 49, In2.Cu 36, Top_layer 6 |
| /IRQ-5 | 1 | -0.200 | In1.Cu | 1, 77.1, B.Cu 34, In1.Cu 34, Top_layer 8 | 2, 76.6, In1.Cu 22, In2.Cu 46, Top_layer 9 |
| /IRQ-7 | 1 | 0.028 | In1.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /RSTO- | 1 | -0.356 | In1.Cu | 2, 73.4, In2.Cu 71, Top_layer 2 | 2, 82.2, In1.Cu 62, In2.Cu 17, Top_layer 3 |
| /URTS1 | 1 | 0.079 | In1.Cu | 3, 119.5, In1.Cu 54, In2.Cu 28, Top_layer 37 | 3, 168.3, B.Cu 3, In1.Cu 87, In2.Cu 73, Top_layer 5 |

**/QSPI_DIN, MCU_PORT201-19 to U301-46** (41.8 mm apart): fastroute uses 52.7 mm of track, 2 vias, on In1.Cu 31, Top_layer 21.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /PWM3 | 3 | -0.200 | Top_layer | 2, 55.3, In2.Cu 26, Top_layer 29 | 1, 57.9, B.Cu 56, Top_layer 2 |
| /DSPI_DOUT | 2 | -0.226 | Top_layer | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 5, 121.3, In1.Cu 65, In2.Cu 52, Top_layer 4 |
| /QSPI_CLK | 2 | 0.084 | Top_layer | 1, 47.6, B.Cu 13, In1.Cu 6, Top_layer 28 | 3, 122.3, In1.Cu 101, In2.Cu 19, Top_layer 3 |
| /QSPI_CS2 | 2 | -0.117 | Top_layer | 4, 95.0, B.Cu 18, In2.Cu 35, Top_layer 43 | 4, 100.9, In1.Cu 39, In2.Cu 53, Top_layer 8 |
| GND | 2 | -0.053 | B.Cu, In1.Cu | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| /AN0 | 1 | -0.200 | Top_layer | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /IRQ-2 | 1 | -0.206 | In1.Cu | 4, 97.4, In1.Cu 11, In2.Cu 53, Top_layer 34 | 3, 93.5, B.Cu 17, In1.Cu 22, In2.Cu 46, Top_layer 8 |
| /QSPI_CS1 | 1 | -0.200 | In1.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| /RSTI- | 1 | -0.240 | B.Cu | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 2, 154.3, In1.Cu 55, In2.Cu 93, Top_layer 6 |
| /URTS1 | 1 | -0.200 | Top_layer | 3, 119.5, In1.Cu 54, In2.Cu 28, Top_layer 37 | 3, 168.3, B.Cu 3, In1.Cu 87, In2.Cu 73, Top_layer 5 |
| /UTXD1 | 1 | 0.026 | In2.Cu | 3, 94.4, In1.Cu 10, In2.Cu 80, Top_layer 4 | 1, 106.8, In1.Cu 106, Top_layer 1 |
| /XTAL | 1 | -0.200 | In1.Cu | 3, 100.7, B.Cu 24, In1.Cu 44, Top_layer 33 | 3, 120.2, In1.Cu 4, In2.Cu 99, Top_layer 18 |

**/QSPI_DIN, MCU_PORT201-19 to U102-16** (51.2 mm apart): fastroute uses 118.6 mm of track, 4 vias, on B.Cu 24, In1.Cu 31, In2.Cu 36, Top_layer 27.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| GND | 7 | -0.228 | B.Cu, In1.Cu, Top_layer | 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| /UTXD0 | 5 | -0.206 | B.Cu, Top_layer | 6, 125.3, B.Cu 23, In1.Cu 49, In2.Cu 46, Top_layer 6 | 2, 125.3, B.Cu 5, In1.Cu 49, In2.Cu 70, Top_layer 2 |
| /IRQ-6 | 4 | -0.279 | B.Cu | 3, 56.4, B.Cu 42, In1.Cu 12, Top_layer 2 | 2, 55.6, B.Cu 7, In1.Cu 34, Top_layer 14 |
| +3.3V | 3 | -0.300 | B.Cu, Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /IRQ-1 | 3 | -0.200 | B.Cu, In2.Cu | 6, 82.8, B.Cu 27, In1.Cu 18, In2.Cu 31, Top_layer 7 | 3, 88.8, In1.Cu 36, In2.Cu 45, Top_layer 8 |
| /PWM3 | 3 | -0.200 | Top_layer | 2, 55.3, In2.Cu 26, Top_layer 29 | 1, 57.9, B.Cu 56, Top_layer 2 |
| /UCTS0 | 3 | -0.399 | B.Cu, Top_layer | 5, 124.4, B.Cu 39, In1.Cu 46, In2.Cu 22, Top_layer 17 | 2, 129.2, In1.Cu 69, In2.Cu 58, Top_layer 1 |
| /UTXD1 | 3 | -0.200 | B.Cu, In2.Cu | 3, 94.4, In1.Cu 10, In2.Cu 80, Top_layer 4 | 1, 106.8, In1.Cu 106, Top_layer 1 |
| Net-(U102-TEST) | 3 | -0.360 | B.Cu, In1.Cu, In2.Cu, Top_layer | 2, 7.0, In1.Cu 3, Top_layer 4 | 2, 7.9, In1.Cu 6, Top_layer 2 |
| /DSPI_DOUT | 2 | -0.226 | Top_layer | 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 5, 121.3, In1.Cu 65, In2.Cu 52, Top_layer 4 |
| /IRQ-2 | 2 | -0.206 | In1.Cu, In2.Cu | 4, 97.4, In1.Cu 11, In2.Cu 53, Top_layer 34 | 3, 93.5, B.Cu 17, In1.Cu 22, In2.Cu 46, Top_layer 8 |
| /IRQ-3 | 2 | 0.003 | B.Cu, In2.Cu | 5, 93.4, B.Cu 23, In1.Cu 29, In2.Cu 21, Top_layer 20 | 3, 99.2, In1.Cu 50, In2.Cu 45, Top_layer 5 |
| /QSPI_CLK | 2 | 0.084 | Top_layer | 1, 47.6, B.Cu 13, In1.Cu 6, Top_layer 28 | 3, 122.3, In1.Cu 101, In2.Cu 19, Top_layer 3 |
| /RSTI- | 2 | -0.240 | B.Cu, In2.Cu | 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 2, 154.3, In1.Cu 55, In2.Cu 93, Top_layer 6 |
| /URTS0 | 2 | -0.200 | B.Cu | 2, 115.4, B.Cu 96, In1.Cu 19, Top_layer 1 | 1, 128.4, In1.Cu 51, In2.Cu 75, Top_layer 2 |
| /URTS1 | 2 | -0.200 | B.Cu, Top_layer | 3, 119.5, In1.Cu 54, In2.Cu 28, Top_layer 37 | 3, 168.3, B.Cu 3, In1.Cu 87, In2.Cu 73, Top_layer 5 |
| /AN0 | 1 | -0.200 | Top_layer | 2, 61.5, In2.Cu 22, Top_layer 39 | 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /IRQ-4 | 1 | -0.272 | B.Cu | 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 3, 90.8, In1.Cu 49, In2.Cu 36, Top_layer 6 |
| /IRQ-7 | 1 | -0.200 | In2.Cu | 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /QSPI_CS1 | 1 | -0.200 | In1.Cu | 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| /RSTO- | 1 | -0.200 | In2.Cu | 2, 73.4, In2.Cu 71, Top_layer 2 | 2, 82.2, In1.Cu 62, In2.Cu 17, Top_layer 3 |
| /URXD0 | 1 | -0.200 | B.Cu | 4, 112.8, B.Cu 77, In1.Cu 10, In2.Cu 23, Top_layer 2 | 2, 122.0, In1.Cu 78, In2.Cu 42, Top_layer 2 |
| /XTAL | 1 | -0.200 | In1.Cu | 3, 100.7, B.Cu 24, In1.Cu 44, Top_layer 33 | 3, 120.2, In1.Cu 4, In2.Cu 99, Top_layer 18 |
| Net-(ABRT_SW101-Pad1) | 1 | -0.200 | In2.Cu | 1, 20.4, In2.Cu 10, Top_layer 10 | 1, 23.5, In1.Cu 15, In2.Cu 8, Top_layer 1 |

**/UTXD2, UART_EN203-2 to U102-29** (24.8 mm apart): fastroute uses 29.3 mm of track, 1 vias, on In1.Cu 27, Top_layer 2.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 6 | -0.369 | B.Cu, In1.Cu, In2.Cu, Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /RCON- | 1 | -0.091 | In1.Cu | 4, 73.2, B.Cu 25, In2.Cu 42, Top_layer 6 | 3, 81.6, B.Cu 41, In1.Cu 28, In2.Cu 10, Top_layer 3 |
| /URTS2 | 1 | -0.200 | Top_layer | 2, 65.9, B.Cu 43, In1.Cu 19, Top_layer 5 | 1, 77.5, In1.Cu 76, Top_layer 2 |

**GND, U102-56 to C115-2** (3.2 mm apart): fastroute uses 3.2 mm of track, 0 vias, on Top_layer 3.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 3 | -0.300 | Top_layer | 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /AN5 | 2 | -0.300 | Top_layer | 1, 43.8, In2.Cu 39, Top_layer 5 | 1, 50.7, B.Cu 49, Top_layer 1 |


## Vias by cause

| kind of net | cause | hyperroute | fastroute |
|---|---|---|---|
| plane | escape | 59 | 25 |
| plane | mid_route | 22 | 5 |
| signal | escape | 48 | 105 |
| signal | mid_route | 167 | 91 |
| signal | th_only | 1 | 0 |
| all | | 297 | 226 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | fastroute: vias (escape, mid-route) |
|---|---|---|---|
| GND | plane | 41 (30, 11) | 13 (12, 1) |
| +3.3V | plane | 40 (29, 11) | 17 (13, 4) |
| /CLKIN{slash}EXTAL | signal | 6 (3, 3) | 1 (1, 0) |
| /DSO | signal | 5 (1, 4) | 1 (0, 1) |
| /PWM1 | signal | 0 | 4 (1, 3) |
| /QSPI_DIN | signal | 0 | 4 (0, 4) |
| /RSTI- | signal | 6 (2, 4) | 2 (1, 1) |
| /UCTS1 | signal | 5 (0, 5) | 1 (1, 0) |
| /UTXD0 | signal | 6 (0, 6) | 2 (1, 1) |
| /AN3 | signal | 0 | 3 (0, 3) |
| /CANTX | signal | 4 (0, 4) | 1 (1, 0) |
| /IRQ-1 | signal | 6 (1, 5) | 3 (1, 2) |
| /PWM7 | signal | 5 (0, 5) | 2 (1, 1) |
| /UCTS0 | signal | 5 (0, 5) | 2 (1, 1) |
| /URXD1 | signal | 4 (1, 3) | 1 (0, 1) |
| /URXD2 | signal | 4 (1, 3) | 1 (1, 0) |
| /ALLPST | signal | 2 (0, 2) | 0 |
| /AN1 | signal | 0 | 2 (1, 1) |
| /AN2 | signal | 0 | 2 (1, 1) |
| /AN4 | signal | 0 | 2 (1, 1) |
| /DDAT3 | signal | 0 | 2 (0, 2) |
| /DSCLK | signal | 3 (1, 2) | 1 (1, 0) |
| /DTIN2 | signal | 5 (2, 3) | 3 (2, 1) |
| /GPT3 | signal | 0 | 2 (0, 2) |
| /IRQ-3 | signal | 5 (0, 5) | 3 (3, 0) |
| /PST0 | signal | 3 (0, 3) | 1 (0, 1) |
| /QSPI_CLK | signal | 1 (0, 1) | 3 (2, 1) |
| /TCLK | signal | 3 (1, 2) | 1 (0, 1) |
| /URXD0 | signal | 4 (1, 3) | 2 (0, 2) |
| /UTXD1 | signal | 3 (0, 3) | 1 (1, 0) |
| /xilinx/LED_TEST1 | signal | 0 | 2 (2, 0) |
| /xilinx/LED_TEST2 | signal | 0 | 2 (1, 1) |
| Net-(U201C-O) | signal | 0 | 2 (2, 0) |
| /AN6 | signal | 2 (0, 2) | 1 (1, 0) |
| /CANRX | signal | 2 (1, 1) | 1 (1, 0) |
| /DDAT0 | signal | 2 (0, 2) | 1 (1, 0) |
| /DDAT1 | signal | 0 | 1 (1, 0) |
| /DDAT2 | signal | 3 (0, 3) | 2 (0, 2) |
| /DSPI_DOUT | signal | 4 (0, 4) | 5 (1, 4) |
| /DTIN0 | signal | 4 (1, 3) | 3 (2, 1) |

## Nets routed differently (209 of 278; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | fastroute: routed, vias, mm, layers |
|---|---|---|---|
| GND | 124 | 122/123, 41, 660.4, B.Cu 143, In1.Cu 69, In2.Cu 33, Top_layer 415 | 116/123, 13, 1029.8, B.Cu 117, In1.Cu 302, In2.Cu 182, Top_layer 430 |
| +3.3V | 99 | 98/98, 40, 568.9, B.Cu 125, In1.Cu 147, In2.Cu 16, Top_layer 280 | 95/98, 17, 853.5, B.Cu 95, In1.Cu 211, In2.Cu 122, Top_layer 427 |
| /QSPI_DIN | 3 | 0/2, 0, 0.0, none | 2/2, 4, 121.3, B.Cu 24, In1.Cu 31, In2.Cu 36, Top_layer 29 |
| /DDAT3 | 2 | 0/1, 0, 0.0, none | 1/1, 2, 81.2, In1.Cu 20, In2.Cu 55, Top_layer 6 |
| /AN1 | 2 | 0/1, 0, 0.0, none | 1/1, 2, 79.0, In1.Cu 49, In2.Cu 28, Top_layer 1 |
| /DDAT1 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 76.5, In2.Cu 75, Top_layer 1 |
| /AN3 | 2 | 0/1, 0, 0.0, none | 1/1, 3, 76.2, B.Cu 6, In1.Cu 30, In2.Cu 36, Top_layer 4 |
| /QSPI_CLK | 4 | 2/3, 1, 47.6, B.Cu 13, In1.Cu 6, Top_layer 28 | 3/3, 3, 122.3, In1.Cu 101, In2.Cu 19, Top_layer 3 |
| /AN2 | 2 | 0/1, 0, 0.0, none | 1/1, 2, 72.1, In1.Cu 40, In2.Cu 30, Top_layer 2 |
| /PWM1 | 2 | 0/1, 0, 0.0, none | 1/1, 4, 67.8, In1.Cu 32, In2.Cu 34, Top_layer 2 |
| /PST3 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 66.5, In2.Cu 65, Top_layer 1 |
| /GPT2 | 2 | 0/1, 0, 0.0, none | 1/1, 1, 59.0, In1.Cu 58, Top_layer 1 |
| /AN4 | 2 | 0/1, 0, 0.0, none | 1/1, 2, 57.6, In1.Cu 29, In2.Cu 27, Top_layer 1 |
| /DTIN0 | 3 | 1/2, 4, 56.6, In1.Cu 19, In2.Cu 4, Top_layer 33 | 2/2, 3, 112.1, In1.Cu 92, In2.Cu 17, Top_layer 3 |
| /GPT3 | 2 | 0/1, 0, 0.0, none | 1/1, 2, 49.0, In1.Cu 32, In2.Cu 12, Top_layer 5 |
| /IRQ-7 | 4 | 2/3, 3, 52.1, In1.Cu 27, In2.Cu 7, Top_layer 18 | 3/3, 3, 72.2, In1.Cu 47, In2.Cu 10, Top_layer 16 |
| /UTXD2 | 3 | 1/2, 1, 74.6, B.Cu 70, In1.Cu 5 | 2/2, 1, 72.1, In1.Cu 70, Top_layer 3 |
| /URTS1 | 5 | 4/4, 3, 119.5, In1.Cu 54, In2.Cu 28, Top_layer 37 | 4/4, 3, 168.3, B.Cu 3, In1.Cu 87, In2.Cu 73, Top_layer 5 |
| /QSPI_CS1 | 3 | 2/2, 3, 92.5, In1.Cu 43, In2.Cu 44, Top_layer 6 | 2/2, 4, 120.0, In1.Cu 75, In2.Cu 42, Top_layer 3 |
| /DSPI_DOUT | 3 | 2/2, 4, 93.8, B.Cu 37, In1.Cu 9, In2.Cu 43, Top_layer 5 | 2/2, 5, 121.3, In1.Cu 65, In2.Cu 52, Top_layer 4 |
| /PWM7 | 2 | 1/1, 5, 63.6, B.Cu 9, In1.Cu 8, In2.Cu 33, Top_layer 13 | 1/1, 2, 38.3, B.Cu 6, In1.Cu 31, Top_layer 2 |
| /UCTS1 | 5 | 4/4, 5, 115.4, B.Cu 7, In1.Cu 52, In2.Cu 5, Top_layer 51 | 4/4, 1, 138.8, In1.Cu 75, In2.Cu 27, Top_layer 36 |
| /PST0 | 2 | 1/1, 3, 89.7, B.Cu 21, In2.Cu 55, Top_layer 14 | 1/1, 1, 68.3, In2.Cu 64, Top_layer 4 |
| /GPT1 | 2 | 1/1, 3, 59.8, B.Cu 41, In1.Cu 5, Top_layer 14 | 1/1, 2, 38.7, B.Cu 23, In1.Cu 14, Top_layer 2 |
| /XTAL | 5 | 4/4, 3, 100.7, B.Cu 24, In1.Cu 44, Top_layer 33 | 4/4, 3, 120.2, In1.Cu 4, In2.Cu 99, Top_layer 18 |
| /CANRX | 4 | 3/3, 2, 78.3, In1.Cu 22, In2.Cu 43, Top_layer 13 | 3/3, 1, 97.4, In1.Cu 73, In2.Cu 23, Top_layer 1 |
| /AN0 | 2 | 1/1, 2, 61.5, In2.Cu 22, Top_layer 39 | 1/1, 2, 79.3, In1.Cu 25, In2.Cu 52, Top_layer 2 |
| /DTIN2 | 3 | 2/2, 5, 73.4, B.Cu 28, In1.Cu 19, In2.Cu 25, Top_layer 1 | 2/2, 3, 88.8, In1.Cu 52, In2.Cu 34, Top_layer 3 |
| Net-(D201-K) | 5 | 4/4, 1, 22.8, In1.Cu 6, Top_layer 16 | 4/4, 1, 37.7, In1.Cu 19, Top_layer 19 |
| GNDA | 7 | 6/6, 1, 45.2, B.Cu 35, Top_layer 10 | 6/6, 1, 60.1, In1.Cu 40, In2.Cu 3, Top_layer 18 |
| /DTIN1 | 3 | 2/2, 3, 76.7, B.Cu 22, In2.Cu 50, Top_layer 4 | 2/2, 2, 91.5, In1.Cu 67, Top_layer 24 |
| /IRQ-4 | 5 | 4/4, 2, 76.6, B.Cu 41, In1.Cu 20, Top_layer 16 | 4/4, 3, 90.8, In1.Cu 49, In2.Cu 36, Top_layer 6 |
| /ALLPST | 2 | 1/1, 2, 23.1, In1.Cu 10, Top_layer 13 | 1/1, 0, 9.1, Top_layer 9 |
| /TCLK | 5 | 4/4, 3, 77.2, B.Cu 51, In1.Cu 4, In2.Cu 10, Top_layer 13 | 4/4, 1, 90.3, In1.Cu 23, In2.Cu 10, Top_layer 58 |
| /URTS0 | 3 | 2/2, 2, 115.4, B.Cu 96, In1.Cu 19, Top_layer 1 | 2/2, 1, 128.4, In1.Cu 51, In2.Cu 75, Top_layer 2 |
| /RSTI- | 5 | 4/4, 6, 141.8, B.Cu 15, In1.Cu 69, In2.Cu 51, Top_layer 7 | 4/4, 2, 154.3, In1.Cu 55, In2.Cu 93, Top_layer 6 |
| /UTXD1 | 3 | 2/2, 3, 94.4, In1.Cu 10, In2.Cu 80, Top_layer 4 | 2/2, 1, 106.8, In1.Cu 106, Top_layer 1 |
| Net-(TB201-P1) | 3 | 2/2, 0, 21.9, Top_layer 22 | 2/2, 0, 34.3, In1.Cu 11, In2.Cu 23 |
| /URTS2 | 3 | 2/2, 2, 65.9, B.Cu 43, In1.Cu 19, Top_layer 5 | 2/2, 1, 77.5, In1.Cu 76, Top_layer 2 |
| /inout_user/CAN_H | 4 | 3/3, 1, 25.1, In2.Cu 24, Top_layer 2 | 3/3, 0, 36.5, In1.Cu 26, Top_layer 11 |
