# StickHub.routed: hyperroute against fastroute

| | hyperroute | fastroute |
|---|---|---|
| connections routed | 224/226 | 225/226 |
| unrouted, KiCad's count | 2 | 1 |
| unrouted, by this tool | 2 | 1 |
| vias | 65 | 56 |
| track (mm) | 472 | 730 |
| track segments | 518 | 789 |
| track per layer (mm) | B.Cu 305, F.Cu 167 | B.Cu 343, F.Cu 387 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| +1V8 | U1-25 to U1-28 | 1.5 | hyperroute | routed it |
| +1V8 | U1-28 to C13-1 | 1.4 | hyperroute | routed it |
| /U5D- | J6-2 to U1-32 | 3.2 | fastroute | routed it |

hyperroute leaves 2; fastroute routes 2 of them.

fastroute leaves 1; hyperroute routes 1 of them.

## Where fastroute runs the connections hyperroute misses

**+1V8, U1-25 to U1-28** (1.5 mm apart): fastroute uses 4.6 mm of track, 0 vias, on B.Cu 5, through C4-1, C13-1.

No copper of hyperroute lies on it.

**+1V8, U1-28 to C13-1** (1.4 mm apart): fastroute uses 1.3 mm of track, 0 vias, on B.Cu 1.

No copper of hyperroute lies on it.


## Vias by cause

| kind of net | cause | hyperroute | fastroute |
|---|---|---|---|
| plane | escape | 27 | 15 |
| plane | mid_route | 2 | 1 |
| signal | escape | 29 | 23 |
| signal | mid_route | 7 | 17 |
| all | | 65 | 56 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | fastroute: vias (escape, mid-route) |
|---|---|---|---|
| GND | plane | 20 (19, 1) | 9 (9, 0) |
| /LC | signal | 6 (6, 0) | 1 (0, 1) |
| Net-(D17-1) | signal | 1 (1, 0) | 5 (2, 3) |
| +3.3V | signal | 6 (3, 3) | 4 (1, 3) |
| +5V | plane | 7 (7, 0) | 5 (4, 1) |
| /D+ | signal | 1 (1, 0) | 3 (3, 0) |
| /D- | signal | 1 (0, 1) | 3 (1, 2) |
| /U5D+ | signal | 1 (0, 1) | 3 (2, 1) |
| Net-(D21-1) | signal | 1 (1, 0) | 3 (1, 2) |
| /U5D- | signal | 1 (1, 0) | 0 |
| +1V8 | plane | 2 (1, 1) | 2 (2, 0) |
| /U1D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U1D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U2D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U2D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U3D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U3D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U4D+ | signal | 1 (0, 1) | 1 (1, 0) |
| /U4D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U6D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U6D- | signal | 1 (1, 0) | 1 (1, 0) |
| /U7D+ | signal | 1 (1, 0) | 1 (1, 0) |
| /U7D- | signal | 1 (1, 0) | 1 (0, 1) |
| Net-(D15-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D16-1) | signal | 1 (1, 0) | 1 (0, 1) |
| Net-(D18-1) | signal | 1 (1, 0) | 1 (0, 1) |
| Net-(D19-1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(D20-1) | signal | 1 (1, 0) | 1 (0, 1) |
| Net-(J1-Pin_1) | signal | 1 (0, 1) | 1 (0, 1) |

## Nets routed differently (45 of 47; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | fastroute: routed, vias, mm, layers |
|---|---|---|---|
| +1V8 | 8 | 5/7, 2, 11.1, B.Cu 9, F.Cu 2 | 7/7, 2, 20.5, B.Cu 19, F.Cu 1 |
| /U5D- | 3 | 2/2, 1, 5.2, B.Cu 0, F.Cu 5 | 1/2, 0, 1.5, F.Cu 1 |
| GND | 87 | 86/86, 20, 91.7, B.Cu 38, F.Cu 54 | 86/86, 9, 205.4, B.Cu 86, F.Cu 120 |
| +5V | 35 | 34/34, 7, 68.6, B.Cu 46, F.Cu 23 | 34/34, 5, 100.4, B.Cu 56, F.Cu 44 |
| +3.3V | 17 | 16/16, 6, 32.7, B.Cu 28, F.Cu 5 | 16/16, 4, 44.8, B.Cu 40, F.Cu 4 |
| Net-(D17-1) | 3 | 2/2, 1, 13.4, B.Cu 12, F.Cu 1 | 2/2, 5, 21.5, B.Cu 9, F.Cu 13 |
| /D- | 3 | 2/2, 1, 11.9, B.Cu 12 | 2/2, 3, 19.6, B.Cu 7, F.Cu 12 |
| /U7D- | 3 | 2/2, 1, 8.4, F.Cu 8 | 2/2, 1, 15.2, B.Cu 10, F.Cu 5 |
| Net-(J1-Pin_1) | 2 | 1/1, 1, 4.2, B.Cu 3, F.Cu 1 | 1/1, 1, 9.8, B.Cu 5, F.Cu 5 |
| /LC | 15 | 14/14, 6, 23.1, B.Cu 15, F.Cu 9 | 14/14, 1, 28.7, B.Cu 7, F.Cu 21 |
| /U6D+ | 3 | 2/2, 1, 2.0, B.Cu 1, F.Cu 0 | 2/2, 1, 6.9, B.Cu 1, F.Cu 6 |
| Net-(D18-1) | 3 | 2/2, 1, 15.8, B.Cu 14, F.Cu 2 | 2/2, 1, 20.6, B.Cu 5, F.Cu 16 |
| /U4D+ | 3 | 2/2, 1, 17.2, B.Cu 15, F.Cu 2 | 2/2, 1, 20.8, B.Cu 2, F.Cu 19 |
| /U4D- | 3 | 2/2, 1, 15.8, B.Cu 14, F.Cu 2 | 2/2, 1, 19.1, B.Cu 2, F.Cu 17 |
| VIN | 6 | 5/5, 0, 2.8, B.Cu 3 | 5/5, 0, 6.1, B.Cu 6 |
| /U3D- | 3 | 2/2, 1, 9.6, B.Cu 0, F.Cu 10 | 2/2, 1, 12.7, B.Cu 1, F.Cu 12 |
| /U7D+ | 3 | 2/2, 1, 8.5, B.Cu 1, F.Cu 8 | 2/2, 1, 11.5, B.Cu 2, F.Cu 10 |
| Net-(D20-1) | 3 | 2/2, 1, 8.9, B.Cu 8, F.Cu 1 | 2/2, 1, 11.9, B.Cu 4, F.Cu 8 |
| /U6D- | 3 | 2/2, 1, 3.4, B.Cu 3, F.Cu 0 | 2/2, 1, 6.2, B.Cu 2, F.Cu 4 |
| /U2D+ | 3 | 2/2, 1, 4.1, B.Cu 4, F.Cu 0 | 2/2, 1, 6.6, B.Cu 1, F.Cu 5 |
| /U1D+ | 3 | 2/2, 1, 4.1, B.Cu 0, F.Cu 4 | 2/2, 1, 6.5, B.Cu 1, F.Cu 5 |
| Net-(D21-1) | 3 | 2/2, 1, 11.4, B.Cu 10, F.Cu 1 | 2/2, 3, 13.7, B.Cu 10, F.Cu 4 |
| /U1D- | 3 | 2/2, 1, 6.7, B.Cu 1, F.Cu 6 | 2/2, 1, 8.9, B.Cu 1, F.Cu 7 |
| /U5D+ | 3 | 2/2, 1, 9.4, B.Cu 6, F.Cu 4 | 2/2, 3, 11.3, B.Cu 4, F.Cu 7 |
| Net-(U1-VBUS_SENSE) | 4 | 3/3, 0, 2.5, B.Cu 2 | 3/3, 0, 4.2, B.Cu 4 |
| /U2D- | 3 | 2/2, 1, 3.8, B.Cu 2, F.Cu 1 | 2/2, 1, 5.4, B.Cu 2, F.Cu 3 |
| /U3D+ | 3 | 2/2, 1, 11.5, B.Cu 2, F.Cu 10 | 2/2, 1, 13.0, B.Cu 2, F.Cu 11 |
| /XI | 2 | 1/1, 0, 1.9, B.Cu 2 | 1/1, 0, 3.5, B.Cu 3 |
| /D+ | 3 | 2/2, 1, 17.3, B.Cu 15, F.Cu 2 | 2/2, 3, 16.0, B.Cu 3, F.Cu 13 |
| /XO | 2 | 1/1, 0, 3.6, B.Cu 4 | 1/1, 0, 4.9, B.Cu 5 |
| /LED3 | 2 | 1/1, 0, 1.0, B.Cu 1 | 1/1, 0, 1.9, B.Cu 2 |
| /LED7 | 2 | 1/1, 0, 0.7, B.Cu 1 | 1/1, 0, 1.7, B.Cu 2 |
| /LED2 | 2 | 1/1, 0, 1.1, B.Cu 1 | 1/1, 0, 2.1, B.Cu 2 |
| /LED5 | 2 | 1/1, 0, 1.0, B.Cu 1 | 1/1, 0, 1.9, B.Cu 2 |
| /LED1 | 2 | 1/1, 0, 1.2, B.Cu 1 | 1/1, 0, 2.2, B.Cu 2 |
| /LED6 | 2 | 1/1, 0, 0.9, B.Cu 1 | 1/1, 0, 1.8, B.Cu 2 |
| Net-(U1-TEST1#) | 2 | 1/1, 0, 0.8, B.Cu 1 | 1/1, 0, 1.7, B.Cu 2 |
| Net-(U1-REXT) | 2 | 1/1, 0, 0.5, B.Cu 1 | 1/1, 0, 1.4, B.Cu 1 |
| Net-(U1-EXT_RST#) | 2 | 1/1, 0, 0.8, B.Cu 1 | 1/1, 0, 1.7, B.Cu 2 |
| Net-(U1-TEST3#) | 2 | 1/1, 0, 0.7, B.Cu 1 | 1/1, 0, 1.6, B.Cu 2 |
