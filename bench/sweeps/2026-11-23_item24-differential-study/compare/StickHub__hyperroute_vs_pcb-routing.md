# StickHub.routed: hyperroute against pcb-routing

| | hyperroute | pcb-routing |
|---|---|---|
| connections routed | 224/226 | 225/226 |
| unrouted, KiCad's count | 2 | 1 |
| unrouted, by this tool | 2 | 1 |
| vias | 65 | 64 |
| track (mm) | 472 | 1241 |
| track segments | 518 | 954 |
| track per layer (mm) | B.Cu 305, F.Cu 167 | B.Cu 646, F.Cu 595 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| +1V8 | U1-25 to U1-28 | 1.5 | hyperroute | routed it |
| +1V8 | U1-28 to C13-1 | 1.4 | hyperroute | routed it |
| /U1D+ | J2-3 to U1-19 | 2.9 | pcb-routing | routed it |

hyperroute leaves 2; pcb-routing routes 2 of them.

pcb-routing leaves 1; hyperroute routes 1 of them.

## Where pcb-routing runs the connections hyperroute misses

**+1V8, U1-25 to U1-28** (1.5 mm apart): pcb-routing uses 11.5 mm of track, 2 vias, on B.Cu 8, F.Cu 3, through U1-21.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| +3.3V | 2 | -0.150 | B.Cu | 6, 32.7, B.Cu 28, F.Cu 5 | 8, 80.8, B.Cu 63, F.Cu 18 |
| /U1D+ | 2 | -0.150 | F.Cu | 1, 4.1, B.Cu 0, F.Cu 4 | 0, 1.5, F.Cu 1 |
| +5V | 1 | -0.125 | F.Cu | 7, 68.6, B.Cu 46, F.Cu 23 | 11, 114.4, B.Cu 39, F.Cu 75 |
| /U1D- | 1 | -0.167 | F.Cu | 1, 6.7, B.Cu 1, F.Cu 6 | 1, 8.3, B.Cu 1, F.Cu 7 |

**+1V8, U1-28 to C13-1** (1.4 mm apart): pcb-routing uses 1.3 mm of track, 0 vias, on B.Cu 1.

No copper of hyperroute lies on it.


## Vias by cause

| kind of net | cause | hyperroute | pcb-routing |
|---|---|---|---|
| plane | escape | 27 | 22 |
| plane | mid_route | 2 | 4 |
| signal | escape | 29 | 24 |
| signal | mid_route | 7 | 14 |
| all | | 65 | 64 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | pcb-routing: vias (escape, mid-route) |
|---|---|---|---|
| GND | plane | 20 (19, 1) | 13 (12, 1) |
| /LC | signal | 6 (6, 0) | 1 (1, 0) |
| +5V | plane | 7 (7, 0) | 11 (9, 2) |
| +3.3V | signal | 6 (3, 3) | 8 (3, 5) |
| /U6D- | signal | 1 (1, 0) | 3 (0, 3) |
| /U7D- | signal | 1 (1, 0) | 3 (0, 3) |
| Net-(U1-VBUS_SENSE) | signal | 0 | 2 (2, 0) |
| /U1D+ | signal | 1 (1, 0) | 0 |
| +1V8 | plane | 2 (1, 1) | 2 (1, 1) |
| /D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /D- | signal | 1 (0, 1) | 1 (1, 0) |
| /U1D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U2D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U2D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U3D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U3D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U4D+ | signal | 1 (0, 1) | 1 (0, 1) |
| /U4D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U5D+ | signal | 1 (0, 1) | 1 (0, 1) |
| /U5D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U6D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U7D+ | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D15-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D16-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D17-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D18-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D19-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D20-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D21-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(J1-Pin_1) | signal | 1 (0, 1) | 1 (0, 1) |

## Nets routed differently (45 of 47; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | pcb-routing: routed, vias, mm, layers |
|---|---|---|---|
| +1V8 | 8 | 5/7, 2, 11.1, B.Cu 9, F.Cu 2 | 7/7, 2, 24.3, B.Cu 21, F.Cu 3 |
| /U1D+ | 3 | 2/2, 1, 4.1, B.Cu 0, F.Cu 4 | 1/2, 0, 1.5, F.Cu 1 |
| GND | 87 | 86/86, 20, 91.7, B.Cu 38, F.Cu 54 | 86/86, 13, 588.8, B.Cu 273, F.Cu 316 |
| +3.3V | 17 | 16/16, 6, 32.7, B.Cu 28, F.Cu 5 | 16/16, 8, 80.8, B.Cu 63, F.Cu 18 |
| +5V | 35 | 34/34, 7, 68.6, B.Cu 46, F.Cu 23 | 34/34, 11, 114.4, B.Cu 39, F.Cu 75 |
| /D- | 3 | 2/2, 1, 11.9, B.Cu 12 | 2/2, 1, 45.1, B.Cu 24, F.Cu 21 |
| /D+ | 3 | 2/2, 1, 17.3, B.Cu 15, F.Cu 2 | 2/2, 1, 48.8, B.Cu 27, F.Cu 22 |
| /U6D- | 3 | 2/2, 1, 3.4, B.Cu 3, F.Cu 0 | 2/2, 3, 15.1, B.Cu 7, F.Cu 8 |
| /LC | 15 | 14/14, 6, 23.1, B.Cu 15, F.Cu 9 | 14/14, 1, 34.7, B.Cu 8, F.Cu 27 |
| /U6D+ | 3 | 2/2, 1, 2.0, B.Cu 1, F.Cu 0 | 2/2, 1, 11.9, B.Cu 7, F.Cu 5 |
| /U7D- | 3 | 2/2, 1, 8.4, F.Cu 8 | 2/2, 3, 16.2, B.Cu 8, F.Cu 8 |
| /U7D+ | 3 | 2/2, 1, 8.5, B.Cu 1, F.Cu 8 | 2/2, 1, 16.2, B.Cu 1, F.Cu 15 |
| Net-(J1-Pin_1) | 2 | 1/1, 1, 4.2, B.Cu 3, F.Cu 1 | 1/1, 1, 9.7, B.Cu 5, F.Cu 5 |
| VIN | 6 | 5/5, 0, 2.8, B.Cu 3 | 5/5, 0, 7.9, B.Cu 8 |
| Net-(U1-VBUS_SENSE) | 4 | 3/3, 0, 2.5, B.Cu 2 | 3/3, 2, 7.4, B.Cu 4, F.Cu 4 |
| /U3D+ | 3 | 2/2, 1, 11.5, B.Cu 2, F.Cu 10 | 2/2, 1, 15.1, B.Cu 1, F.Cu 14 |
| /U4D- | 3 | 2/2, 1, 15.8, B.Cu 14, F.Cu 2 | 2/2, 1, 18.7, B.Cu 15, F.Cu 4 |
| /U5D- | 3 | 2/2, 1, 5.2, B.Cu 0, F.Cu 5 | 2/2, 1, 8.0, B.Cu 5, F.Cu 3 |
| /U4D+ | 3 | 2/2, 1, 17.2, B.Cu 15, F.Cu 2 | 2/2, 1, 19.9, B.Cu 15, F.Cu 5 |
| /U2D+ | 3 | 2/2, 1, 4.1, B.Cu 4, F.Cu 0 | 2/2, 1, 6.7, B.Cu 4, F.Cu 3 |
| /U3D- | 3 | 2/2, 1, 9.6, B.Cu 0, F.Cu 10 | 2/2, 1, 11.8, B.Cu 1, F.Cu 11 |
| /U2D- | 3 | 2/2, 1, 3.8, B.Cu 2, F.Cu 1 | 2/2, 1, 5.4, B.Cu 2, F.Cu 4 |
| /U1D- | 3 | 2/2, 1, 6.7, B.Cu 1, F.Cu 6 | 2/2, 1, 8.3, B.Cu 1, F.Cu 7 |
| /XI | 2 | 1/1, 0, 1.9, B.Cu 2 | 1/1, 0, 3.4, B.Cu 3 |
| Net-(D17-1) | 3 | 2/2, 1, 13.4, B.Cu 12, F.Cu 1 | 2/2, 1, 14.9, B.Cu 13, F.Cu 1 |
| Net-(D16-1) | 3 | 2/2, 1, 11.9, B.Cu 10, F.Cu 2 | 2/2, 1, 13.3, B.Cu 12, F.Cu 1 |
| /XO | 2 | 1/1, 0, 3.6, B.Cu 4 | 1/1, 0, 4.9, B.Cu 5 |
| Net-(D18-1) | 3 | 2/2, 1, 15.8, B.Cu 14, F.Cu 2 | 2/2, 1, 17.0, B.Cu 15, F.Cu 2 |
| /LED3 | 2 | 1/1, 0, 1.0, B.Cu 1 | 1/1, 0, 1.9, B.Cu 2 |
| /LED2 | 2 | 1/1, 0, 1.1, B.Cu 1 | 1/1, 0, 2.1, B.Cu 2 |
| /LED7 | 2 | 1/1, 0, 0.7, B.Cu 1 | 1/1, 0, 1.7, B.Cu 2 |
| /LED5 | 2 | 1/1, 0, 1.0, B.Cu 1 | 1/1, 0, 1.9, B.Cu 2 |
| /LED1 | 2 | 1/1, 0, 1.2, B.Cu 1 | 1/1, 0, 2.2, B.Cu 2 |
| /LED6 | 2 | 1/1, 0, 0.9, B.Cu 1 | 1/1, 0, 1.8, B.Cu 2 |
| Net-(U1-TEST1#) | 2 | 1/1, 0, 0.8, B.Cu 1 | 1/1, 0, 1.7, B.Cu 2 |
| Net-(U1-EXT_RST#) | 2 | 1/1, 0, 0.8, B.Cu 1 | 1/1, 0, 1.7, B.Cu 2 |
| Net-(U1-TEST3#) | 2 | 1/1, 0, 0.7, B.Cu 1 | 1/1, 0, 1.6, B.Cu 2 |
| Net-(U1-REXT) | 2 | 1/1, 0, 0.5, B.Cu 1 | 1/1, 0, 1.4, B.Cu 1 |
| /LED4 | 2 | 1/1, 0, 0.9, B.Cu 1 | 1/1, 0, 1.8, B.Cu 2 |
| Net-(D19-1) | 3 | 2/2, 1, 8.4, B.Cu 6, F.Cu 3 | 2/2, 1, 7.7, B.Cu 5, F.Cu 3 |
