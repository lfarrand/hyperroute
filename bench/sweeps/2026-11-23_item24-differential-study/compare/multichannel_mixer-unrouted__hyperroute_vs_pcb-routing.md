# multichannel_mixer-unrouted.routed: hyperroute against pcb-routing

| | hyperroute | pcb-routing |
|---|---|---|
| connections routed | 160/200 | 160/200 |
| unrouted, KiCad's count | 40 | 40 |
| unrouted, by this tool | 40 | 40 |
| vias | 34 | 16 |
| track (mm) | 1612 | 1939 |
| track segments | 396 | 497 |
| track per layer (mm) | B.Cu 962, F.Cu 650 | B.Cu 1508, F.Cu 431 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| +12V | C39-2 to IC3-8 | 59.8 | hyperroute | left it too |
| +12V | IC3-8 to C21-2 | 3.8 | hyperroute | left it too |
| +12V | C39-2 to IC3-8 | 59.8 | pcb-routing | left it too |
| +12V | IC3-8 to C21-2 | 3.8 | pcb-routing | left it too |
| GND | C39-1 to IC3-4 | 53.3 | hyperroute | left it too |
| GND | IC3-4 to C21-1 | 10.2 | hyperroute | left it too |
| GND | C21-1 to C20-1 | 32.2 | hyperroute | left it too |
| GND | C39-1 to IC3-4 | 53.3 | pcb-routing | left it too |
| GND | IC3-4 to C21-1 | 10.2 | pcb-routing | left it too |
| GND | C21-1 to C20-1 | 32.2 | pcb-routing | left it too |
| Net-(C14-Pad1) | C14-1 to R15-1 | 87.7 | hyperroute | left it too |
| Net-(C14-Pad1) | C14-1 to R15-1 | 87.7 | pcb-routing | left it too |
| Net-(C16-Pad1) | C16-1 to R17-2 | 15.1 | hyperroute | left it too |
| Net-(C16-Pad1) | C16-1 to RV5-3 | 84.3 | hyperroute | left it too |
| Net-(C16-Pad1) | C16-1 to R17-2 | 15.1 | pcb-routing | left it too |
| Net-(C16-Pad1) | C16-1 to RV5-3 | 84.3 | pcb-routing | left it too |
| Net-(C16-Pad2) | C16-2 to R20-1 | 2.5 | hyperroute | left it too |
| Net-(C16-Pad2) | C16-2 to RV5-1 | 82.3 | hyperroute | left it too |
| Net-(C16-Pad2) | C16-2 to R20-1 | 2.5 | pcb-routing | left it too |
| Net-(C16-Pad2) | C16-2 to RV5-1 | 82.3 | pcb-routing | left it too |
| Net-(C17-Pad1) | C17-1 to R18-2 | 4.3 | hyperroute | left it too |
| Net-(C17-Pad1) | R18-2 to RV6-3 | 85.3 | hyperroute | left it too |
| Net-(C17-Pad1) | C17-1 to R18-2 | 4.3 | pcb-routing | left it too |
| Net-(C17-Pad1) | R18-2 to RV6-3 | 85.3 | pcb-routing | left it too |
| Net-(C17-Pad2) | C17-2 to R21-1 | 9.4 | hyperroute | left it too |
| Net-(C17-Pad2) | C17-2 to RV6-1 | 86.8 | hyperroute | left it too |
| Net-(C17-Pad2) | C17-2 to R21-1 | 9.4 | pcb-routing | left it too |
| Net-(C17-Pad2) | C17-2 to RV6-1 | 86.8 | pcb-routing | left it too |
| Net-(C18-Pad1) | C18-1 to RV5-2 | 84.9 | hyperroute | left it too |
| Net-(C18-Pad1) | C18-1 to RV5-2 | 84.9 | pcb-routing | left it too |
| Net-(C19-Pad1) | C19-1 to RV7-2 | 85.0 | hyperroute | left it too |
| Net-(C19-Pad1) | C19-1 to RV7-2 | 85.0 | pcb-routing | left it too |
| Net-(C20-Pad2) | C20-2 to R24-1 | 3.7 | hyperroute | left it too |
| Net-(C20-Pad2) | C20-2 to R24-1 | 3.7 | pcb-routing | left it too |
| Net-(C22-Pad1) | C22-1 to R25-2 | 111.8 | hyperroute | left it too |
| Net-(C22-Pad1) | C22-1 to R25-2 | 111.8 | pcb-routing | left it too |
| Net-(IC3A-IN-) | C15-1 to R16-1 | 2.5 | hyperroute | left it too |
| Net-(IC3A-IN-) | C15-1 to IC3-2 | 2.6 | hyperroute | left it too |
| Net-(IC3A-IN-) | R16-1 to R15-2 | 5.0 | hyperroute | left it too |
| Net-(IC3A-IN-) | C15-1 to R16-1 | 2.5 | pcb-routing | left it too |
| Net-(IC3A-IN-) | C15-1 to IC3-2 | 2.6 | pcb-routing | left it too |
| Net-(IC3A-IN-) | R16-1 to R15-2 | 5.0 | pcb-routing | left it too |
| Net-(IC3A-OUT) | C15-2 to R16-2 | 2.5 | hyperroute | left it too |
| Net-(IC3A-OUT) | C15-2 to IC3-1 | 2.7 | hyperroute | left it too |
| Net-(IC3A-OUT) | IC3-1 to R18-1 | 19.6 | hyperroute | left it too |
| Net-(IC3A-OUT) | R18-1 to R17-1 | 2.6 | hyperroute | left it too |
| Net-(IC3A-OUT) | R17-1 to R19-2 | 33.1 | hyperroute | left it too |
| Net-(IC3A-OUT) | C15-2 to R16-2 | 2.5 | pcb-routing | left it too |
| Net-(IC3A-OUT) | C15-2 to IC3-1 | 2.7 | pcb-routing | left it too |
| Net-(IC3A-OUT) | IC3-1 to R18-1 | 19.6 | pcb-routing | left it too |
| Net-(IC3A-OUT) | R18-1 to R17-1 | 2.6 | pcb-routing | left it too |
| Net-(IC3A-OUT) | R17-1 to R19-2 | 33.1 | pcb-routing | left it too |
| Net-(IC3B-IN-) | C18-2 to C19-2 | 2.3 | hyperroute | left it too |
| Net-(IC3B-IN-) | C18-2 to R24-2 | 4.9 | hyperroute | left it too |
| Net-(IC3B-IN-) | R24-2 to R22-2 | 29.6 | hyperroute | left it too |
| Net-(IC3B-IN-) | R22-2 to IC3-6 | 5.2 | hyperroute | left it too |
| Net-(IC3B-IN-) | C18-2 to C19-2 | 2.3 | pcb-routing | left it too |
| Net-(IC3B-IN-) | C18-2 to R24-2 | 4.9 | pcb-routing | left it too |
| Net-(IC3B-IN-) | R24-2 to R22-2 | 29.6 | pcb-routing | left it too |
| Net-(IC3B-IN-) | R22-2 to IC3-6 | 5.2 | pcb-routing | left it too |
| Net-(IC3B-OUT) | IC3-7 to R21-2 | 28.9 | hyperroute | left it too |
| Net-(IC3B-OUT) | R21-2 to R20-2 | 2.9 | hyperroute | left it too |
| Net-(IC3B-OUT) | R20-2 to R23-1 | 18.0 | hyperroute | left it too |
| Net-(IC3B-OUT) | R23-1 to RV8-3 | 94.5 | hyperroute | left it too |
| Net-(IC3B-OUT) | IC3-7 to R21-2 | 28.9 | pcb-routing | left it too |
| Net-(IC3B-OUT) | R21-2 to R20-2 | 2.9 | pcb-routing | left it too |
| Net-(IC3B-OUT) | R20-2 to R23-1 | 18.0 | pcb-routing | left it too |
| Net-(IC3B-OUT) | R23-1 to RV8-3 | 94.5 | pcb-routing | left it too |
| Net-(R19-Pad1) | R19-1 to RV7-1 | 79.7 | hyperroute | left it too |
| Net-(R19-Pad1) | R19-1 to RV7-1 | 79.7 | pcb-routing | left it too |
| Net-(R22-Pad1) | R22-1 to RV6-2 | 85.0 | hyperroute | left it too |
| Net-(R22-Pad1) | R22-1 to RV6-2 | 85.0 | pcb-routing | left it too |
| Net-(R23-Pad2) | R23-2 to RV7-3 | 89.8 | hyperroute | left it too |
| Net-(R23-Pad2) | R23-2 to RV7-3 | 89.8 | pcb-routing | left it too |
| Net-(R25-Pad1) | R25-1 to RV8-1 | 82.5 | hyperroute | left it too |
| Net-(R25-Pad1) | R25-1 to RV8-1 | 82.5 | pcb-routing | left it too |
| vbias | IC5-3 to IC3-5 | 61.6 | hyperroute | left it too |
| vbias | IC3-5 to IC3-3 | 5.5 | hyperroute | left it too |
| vbias | IC5-3 to IC3-5 | 61.6 | pcb-routing | left it too |
| vbias | IC3-5 to IC3-3 | 5.5 | pcb-routing | left it too |

hyperroute leaves 40; pcb-routing routes 0 of them.

pcb-routing leaves 40; hyperroute routes 0 of them.

## Where pcb-routing runs the connections hyperroute misses

No such connection.

## Vias by cause

| kind of net | cause | hyperroute | pcb-routing |
|---|---|---|---|
| signal | escape | 17 | 12 |
| signal | mid_route | 16 | 4 |
| signal | th_only | 1 | 0 |
| all | | 34 | 16 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | pcb-routing: vias (escape, mid-route) |
|---|---|---|---|
| vbias | signal | 8 (6, 2) | 3 (2, 1) |
| Net-(IC4A-OUT) | signal | 4 (1, 3) | 0 |
| +12V | signal | 1 (1, 0) | 4 (4, 0) |
| Net-(C25-Pad1) | signal | 2 (0, 2) | 0 |
| Net-(IC2B-IN-) | signal | 2 (1, 1) | 0 |
| Net-(IC5A-OUT) | signal | 2 (1, 1) | 0 |
| Net-(IC5B-IN-) | signal | 2 (0, 2) | 0 |
| /CH1/OUT | signal | 1 (0, 1) | 0 |
| GND | signal | 4 (3, 1) | 5 (4, 1) |
| Net-(C34-Pad1) | signal | 1 (0, 1) | 0 |
| Net-(C4-Pad2) | signal | 1 (0, 0) th only | 0 |
| Net-(C40-Pad1) | signal | 1 (1, 0) | 0 |
| Net-(C7-Pad1) | signal | 1 (0, 1) | 0 |
| Net-(C13-Pad1) | signal | 1 (1, 0) | 1 (1, 0) |
| Net-(C31-Pad1) | signal | 1 (1, 0) | 1 (0, 1) |
| Net-(IC2A-OUT) | signal | 2 (1, 1) | 2 (1, 1) |

## Nets routed differently (63 of 80; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | pcb-routing: routed, vias, mm, layers |
|---|---|---|---|
| GND | 28 | 24/27, 4, 301.2, B.Cu 139, F.Cu 163 | 24/27, 5, 361.1, B.Cu 265, F.Cu 96 |
| vbias | 12 | 9/11, 8, 110.7, B.Cu 88, F.Cu 22 | 9/11, 3, 129.9, B.Cu 105, F.Cu 24 |
| /CH1/OUT | 6 | 5/5, 1, 102.6, B.Cu 30, F.Cu 72 | 5/5, 0, 118.4, B.Cu 52, F.Cu 66 |
| +12V | 12 | 9/11, 1, 103.5, B.Cu 90, F.Cu 13 | 9/11, 4, 118.8, B.Cu 45, F.Cu 74 |
| Net-(IC2A-OUT) | 6 | 5/5, 2, 55.7, B.Cu 40, F.Cu 16 | 5/5, 2, 68.2, B.Cu 64, F.Cu 4 |
| Net-(IC5A-OUT) | 6 | 5/5, 2, 54.0, B.Cu 38, F.Cu 16 | 5/5, 0, 66.3, B.Cu 66 |
| Net-(IC4A-OUT) | 6 | 5/5, 4, 55.7, B.Cu 8, F.Cu 47 | 5/5, 0, 66.7, B.Cu 67 |
| Net-(IC1B-IN+) | 4 | 3/3, 0, 7.2, B.Cu 7 | 3/3, 0, 16.4, B.Cu 16 |
| Net-(IC2A-IN-) | 4 | 3/3, 0, 5.8, B.Cu 6 | 3/3, 0, 14.6, B.Cu 15 |
| Net-(IC4A-IN-) | 4 | 3/3, 0, 5.8, B.Cu 6 | 3/3, 0, 14.6, B.Cu 15 |
| Net-(IC5A-IN-) | 4 | 3/3, 0, 5.8, B.Cu 6 | 3/3, 0, 14.6, B.Cu 15 |
| Net-(IC2B-IN-) | 5 | 4/4, 2, 39.1, B.Cu 16, F.Cu 23 | 4/4, 0, 46.2, B.Cu 46 |
| Net-(C31-Pad1) | 2 | 1/1, 1, 69.3, B.Cu 0, F.Cu 69 | 1/1, 1, 76.2, B.Cu 44, F.Cu 32 |
| Net-(R12-Pad2) | 2 | 1/1, 0, 4.2, B.Cu 4 | 1/1, 0, 10.8, B.Cu 11 |
| Net-(IC5B-IN-) | 5 | 4/4, 2, 40.8, B.Cu 29, F.Cu 12 | 4/4, 0, 46.0, B.Cu 46 |
| Net-(C26-Pad2) | 3 | 2/2, 0, 12.3, B.Cu 12 | 2/2, 0, 16.9, B.Cu 17 |
| Net-(C35-Pad2) | 3 | 2/2, 0, 12.3, B.Cu 12 | 2/2, 0, 16.9, B.Cu 17 |
| Net-(C8-Pad2) | 3 | 2/2, 0, 12.3, B.Cu 12 | 2/2, 0, 16.9, B.Cu 17 |
| Net-(IC4B-IN-) | 5 | 4/4, 0, 41.9, B.Cu 42 | 4/4, 0, 46.0, B.Cu 46 |
| Net-(C26-Pad1) | 3 | 2/2, 0, 3.7, B.Cu 4 | 2/2, 0, 7.8, B.Cu 8 |
| Net-(C35-Pad1) | 3 | 2/2, 0, 3.7, B.Cu 4 | 2/2, 0, 7.8, B.Cu 8 |
| Net-(C8-Pad1) | 3 | 2/2, 0, 3.7, B.Cu 4 | 2/2, 0, 7.8, B.Cu 8 |
| Net-(C34-Pad1) | 3 | 2/2, 1, 11.7, B.Cu 3, F.Cu 9 | 2/2, 0, 15.5, B.Cu 16 |
| Net-(C7-Pad1) | 3 | 2/2, 1, 11.8, B.Cu 4, F.Cu 8 | 2/2, 0, 15.5, B.Cu 16 |
| Net-(IC5B-OUT) | 5 | 4/4, 0, 68.6, B.Cu 69 | 4/4, 0, 72.2, B.Cu 72 |
| Net-(C25-Pad1) | 3 | 2/2, 2, 12.1, B.Cu 5, F.Cu 7 | 2/2, 0, 15.5, B.Cu 16 |
| Net-(R14-Pad1) | 3 | 2/2, 0, 2.0, B.Cu 1, F.Cu 1 | 2/2, 0, 5.1, B.Cu 3, F.Cu 2 |
| Net-(R36-Pad1) | 3 | 2/2, 0, 2.0, B.Cu 1, F.Cu 1 | 2/2, 0, 5.1, B.Cu 3, F.Cu 2 |
| Net-(R47-Pad1) | 3 | 2/2, 0, 2.0, B.Cu 1, F.Cu 1 | 2/2, 0, 5.1, B.Cu 3, F.Cu 2 |
| Net-(IC2B-OUT) | 5 | 4/4, 0, 68.6, B.Cu 69 | 4/4, 0, 71.6, B.Cu 72 |
| Net-(IC1A-OUT) | 3 | 2/2, 0, 3.0, B.Cu 3 | 2/2, 0, 6.0, B.Cu 6 |
| Net-(IC4B-OUT) | 5 | 4/4, 0, 68.7, B.Cu 69 | 4/4, 0, 71.6, B.Cu 72 |
| Net-(C25-Pad2) | 3 | 2/2, 0, 2.2, B.Cu 2 | 2/2, 0, 5.1, B.Cu 5 |
| Net-(C34-Pad2) | 3 | 2/2, 0, 2.2, B.Cu 2 | 2/2, 0, 5.1, B.Cu 5 |
| Net-(C7-Pad2) | 3 | 2/2, 0, 2.2, B.Cu 2 | 2/2, 0, 5.1, B.Cu 5 |
| Net-(C40-Pad1) | 2 | 1/1, 1, 69.3, B.Cu 0, F.Cu 69 | 1/1, 0, 71.9, B.Cu 72 |
| Net-(C14-Pad2) | 2 | 1/1, 0, 12.7, B.Cu 13 | 1/1, 0, 15.1, B.Cu 15 |
| Net-(C23-Pad2) | 2 | 1/1, 0, 12.7, B.Cu 13 | 1/1, 0, 15.1, B.Cu 15 |
| Net-(C32-Pad2) | 2 | 1/1, 0, 12.7, F.Cu 13 | 1/1, 0, 15.1, F.Cu 15 |
| Net-(C5-Pad2) | 2 | 1/1, 0, 12.7, B.Cu 13 | 1/1, 0, 15.1, B.Cu 15 |
