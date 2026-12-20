# pic_programmer.routed: hyperroute against fastroute

| | hyperroute | fastroute |
|---|---|---|
| connections routed | 125/125 | 125/125 |
| unrouted, KiCad's count | 0 | 0 |
| unrouted, by this tool | 0 | 0 |
| vias | 9 | 0 |
| track (mm) | 1699 | 2103 |
| track segments | 311 | 426 |
| track per layer (mm) | bottom_layer 792, top_layer 907 | bottom_layer 1364, top_layer 739 |

## Connections left unrouted

None by either router.

## Where fastroute runs the connections hyperroute misses

No such connection.

## Vias by cause

| kind of net | cause | hyperroute | fastroute |
|---|---|---|---|
| signal | mid_route | 1 | 0 |
| signal | th_only | 8 | 0 |
| all | | 9 | 0 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | fastroute: vias (escape, mid-route) |
|---|---|---|---|
| /CLOCK-RB6 | signal | 3 (0, 0) th only | 0 |
| /DATA-RB7 | signal | 1 (0, 0) th only | 0 |
| /VPP{slash}MCLR | signal | 1 (0, 0) th only | 0 |
| /pic_sockets/VCC_PIC | signal | 1 (0, 1) | 0 |
| Net-(D2-A) | signal | 1 (0, 0) th only | 0 |
| Net-(D6-A) | signal | 1 (0, 0) th only | 0 |
| Net-(R13-Pad1) | signal | 1 (0, 0) th only | 0 |

## Nets routed differently (34 of 111; first 34 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | fastroute: routed, vias, mm, layers |
|---|---|---|---|
| GND | 40 | 39/39, 0, 384.5, bottom_layer 54, top_layer 331 | 39/39, 0, 551.8, bottom_layer 329, top_layer 223 |
| /pic_sockets/VCC_PIC | 11 | 10/10, 1, 178.0, bottom_layer 158, top_layer 20 | 10/10, 0, 235.1, bottom_layer 156, top_layer 79 |
| /DATA-RB7 | 7 | 6/6, 1, 198.3, bottom_layer 57, top_layer 141 | 6/6, 0, 229.6, bottom_layer 166, top_layer 64 |
| VCC | 12 | 11/11, 0, 121.0, bottom_layer 36, top_layer 85 | 11/11, 0, 147.9, bottom_layer 95, top_layer 52 |
| Net-(R8-Pad1) | 2 | 1/1, 0, 37.1, bottom_layer 37 | 1/1, 0, 58.4, bottom_layer 58 |
| /CLOCK-RB6 | 6 | 5/5, 3, 178.4, bottom_layer 102, top_layer 77 | 5/5, 0, 192.0, bottom_layer 108, top_layer 84 |
| /VPP{slash}MCLR | 5 | 4/4, 1, 152.2, bottom_layer 83, top_layer 69 | 4/4, 0, 164.4, bottom_layer 94, top_layer 70 |
| VPP | 6 | 5/5, 0, 31.9, bottom_layer 14, top_layer 18 | 5/5, 0, 40.0, bottom_layer 40 |
| Net-(D2-A) | 4 | 3/3, 1, 17.8, bottom_layer 11, top_layer 7 | 3/3, 0, 25.4, bottom_layer 14, top_layer 12 |
| Net-(D1-K) | 3 | 2/2, 0, 25.6, bottom_layer 21, top_layer 4 | 2/2, 0, 30.5, bottom_layer 24, top_layer 6 |
| Net-(Q2-C) | 4 | 3/3, 0, 25.8, bottom_layer 8, top_layer 18 | 3/3, 0, 30.5, bottom_layer 10, top_layer 21 |
| Net-(Q2-B) | 4 | 3/3, 0, 16.9, top_layer 17 | 3/3, 0, 21.4, bottom_layer 14, top_layer 7 |
| Net-(D10-A) | 3 | 2/2, 0, 7.8, bottom_layer 4, top_layer 3 | 2/2, 0, 12.0, bottom_layer 6, top_layer 6 |
| Net-(U4-Vc) | 3 | 2/2, 0, 6.9, top_layer 7 | 2/2, 0, 10.5, bottom_layer 10 |
| /PC-DATA-OUT | 3 | 2/2, 0, 5.4, bottom_layer 2, top_layer 4 | 2/2, 0, 8.6, bottom_layer 3, top_layer 5 |
| /PC-CLOCK-OUT | 3 | 2/2, 0, 11.2, top_layer 11 | 2/2, 0, 14.4, bottom_layer 14 |
| /VPP_ON | 3 | 2/2, 0, 5.6, top_layer 6 | 2/2, 0, 8.6, bottom_layer 4, top_layer 5 |
| Net-(Q3-B) | 3 | 2/2, 0, 22.9, bottom_layer 13, top_layer 10 | 2/2, 0, 25.8, bottom_layer 26 |
| Net-(R13-Pad1) | 2 | 1/1, 1, 9.0, bottom_layer 6, top_layer 3 | 1/1, 0, 11.9, bottom_layer 12 |
| Net-(R12-Pad1) | 2 | 1/1, 0, 6.2, bottom_layer 6 | 1/1, 0, 9.1, bottom_layer 9 |
| Net-(D4-A) | 4 | 3/3, 0, 37.6, bottom_layer 29, top_layer 8 | 3/3, 0, 35.1, bottom_layer 23, top_layer 12 |
| Net-(D11-K) | 3 | 2/2, 0, 14.3, bottom_layer 9, top_layer 5 | 2/2, 0, 16.8, bottom_layer 10, top_layer 6 |
| Net-(D1-A) | 2 | 1/1, 0, 11.1, top_layer 11 | 1/1, 0, 13.4, bottom_layer 13 |
| Net-(D6-A) | 4 | 3/3, 1, 48.7, bottom_layer 38, top_layer 10 | 3/3, 0, 50.8, bottom_layer 25, top_layer 25 |
| Net-(Q1-B) | 2 | 1/1, 0, 23.0, bottom_layer 23 | 1/1, 0, 24.9, bottom_layer 25 |
| Net-(R15-Pad1) | 2 | 1/1, 0, 14.1, top_layer 14 | 1/1, 0, 16.0, bottom_layer 16 |
| Net-(R16-Pad1) | 2 | 1/1, 0, 12.6, top_layer 13 | 1/1, 0, 14.5, bottom_layer 14 |
| Net-(D12-A) | 2 | 1/1, 0, 5.2, top_layer 5 | 1/1, 0, 6.9, bottom_layer 7 |
| Net-(C5-Pad1) | 2 | 1/1, 0, 3.9, top_layer 4 | 1/1, 0, 5.6, top_layer 6 |
| Net-(D11-A) | 2 | 1/1, 0, 2.6, bottom_layer 3 | 1/1, 0, 4.2, bottom_layer 4 |
| Net-(D8-A) | 2 | 1/1, 0, 2.9, top_layer 3 | 1/1, 0, 4.4, top_layer 4 |
| Net-(D9-A) | 2 | 1/1, 0, 2.9, top_layer 3 | 1/1, 0, 4.4, top_layer 4 |
| Net-(U4-FB+) | 2 | 1/1, 0, 31.2, bottom_layer 31 | 1/1, 0, 32.5, bottom_layer 32 |
| /PC-DATA-IN | 2 | 1/1, 0, 46.3, bottom_layer 46 | 1/1, 0, 45.4, top_layer 45 |
