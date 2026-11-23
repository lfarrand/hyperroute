# pic_programmer.routed: hyperroute against pcb-routing

| | hyperroute | pcb-routing |
|---|---|---|
| connections routed | 125/125 | 125/125 |
| unrouted, KiCad's count | 0 | 0 |
| unrouted, by this tool | 0 | 0 |
| vias | 9 | 3 |
| track (mm) | 1699 | 1911 |
| track segments | 311 | 327 |
| track per layer (mm) | bottom_layer 792, top_layer 907 | bottom_layer 1064, top_layer 847 |

## Connections left unrouted

None by either router.

## Where pcb-routing runs the connections hyperroute misses

No such connection.

## Vias by cause

| kind of net | cause | hyperroute | pcb-routing |
|---|---|---|---|
| signal | mid_route | 1 | 0 |
| signal | th_only | 8 | 3 |
| all | | 9 | 3 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | pcb-routing: vias (escape, mid-route) |
|---|---|---|---|
| /CLOCK-RB6 | signal | 3 (0, 0) th only | 0 |
| Net-(D4-A) | signal | 0 | 2 (0, 0) th only |
| /VPP{slash}MCLR | signal | 1 (0, 0) th only | 0 |
| /pic_sockets/VCC_PIC | signal | 1 (0, 1) | 0 |
| Net-(D2-A) | signal | 1 (0, 0) th only | 0 |
| Net-(D6-A) | signal | 1 (0, 0) th only | 0 |
| Net-(R13-Pad1) | signal | 1 (0, 0) th only | 0 |
| /DATA-RB7 | signal | 1 (0, 0) th only | 1 (0, 0) th only |

## Nets routed differently (34 of 111; first 34 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | pcb-routing: routed, vias, mm, layers |
|---|---|---|---|
| GND | 40 | 39/39, 0, 384.5, bottom_layer 54, top_layer 331 | 39/39, 0, 454.6, bottom_layer 177, top_layer 278 |
| /pic_sockets/VCC_PIC | 11 | 10/10, 1, 178.0, bottom_layer 158, top_layer 20 | 10/10, 0, 201.0, bottom_layer 181, top_layer 20 |
| VCC | 12 | 11/11, 0, 121.0, bottom_layer 36, top_layer 85 | 11/11, 0, 137.8, bottom_layer 64, top_layer 74 |
| Net-(D2-A) | 4 | 3/3, 1, 17.8, bottom_layer 11, top_layer 7 | 3/3, 0, 31.4, top_layer 31 |
| Net-(D6-A) | 4 | 3/3, 1, 48.7, bottom_layer 38, top_layer 10 | 3/3, 0, 37.5, bottom_layer 35, top_layer 3 |
| /DATA-RB7 | 7 | 6/6, 1, 198.3, bottom_layer 57, top_layer 141 | 6/6, 1, 208.2, bottom_layer 56, top_layer 152 |
| /CLOCK-RB6 | 6 | 5/5, 3, 178.4, bottom_layer 102, top_layer 77 | 5/5, 0, 187.8, bottom_layer 188 |
| VPP | 6 | 5/5, 0, 31.9, bottom_layer 14, top_layer 18 | 5/5, 0, 40.0, bottom_layer 10, top_layer 30 |
| /VPP{slash}MCLR | 5 | 4/4, 1, 152.2, bottom_layer 83, top_layer 69 | 4/4, 0, 159.2, bottom_layer 26, top_layer 133 |
| Net-(R8-Pad1) | 2 | 1/1, 0, 37.1, bottom_layer 37 | 1/1, 0, 43.9, bottom_layer 44 |
| Net-(D1-K) | 3 | 2/2, 0, 25.6, bottom_layer 21, top_layer 4 | 2/2, 0, 30.5, bottom_layer 24, top_layer 6 |
| Net-(Q2-B) | 4 | 3/3, 0, 16.9, top_layer 17 | 3/3, 0, 21.4, bottom_layer 7, top_layer 14 |
| Net-(Q2-C) | 4 | 3/3, 0, 25.8, bottom_layer 8, top_layer 18 | 3/3, 0, 30.0, top_layer 30 |
| Net-(D10-A) | 3 | 2/2, 0, 7.8, bottom_layer 4, top_layer 3 | 2/2, 0, 12.0, bottom_layer 6, top_layer 6 |
| /PC-DATA-IN | 2 | 1/1, 0, 46.3, bottom_layer 46 | 1/1, 0, 50.3, bottom_layer 50 |
| Net-(U4-Vc) | 3 | 2/2, 0, 6.9, top_layer 7 | 2/2, 0, 10.5, bottom_layer 10 |
| /PC-DATA-OUT | 3 | 2/2, 0, 5.4, bottom_layer 2, top_layer 4 | 2/2, 0, 8.6, bottom_layer 9 |
| /PC-CLOCK-OUT | 3 | 2/2, 0, 11.2, top_layer 11 | 2/2, 0, 14.3, bottom_layer 14 |
| /VPP_ON | 3 | 2/2, 0, 5.6, top_layer 6 | 2/2, 0, 8.6, top_layer 9 |
| Net-(D1-A) | 2 | 1/1, 0, 11.1, top_layer 11 | 1/1, 0, 13.4, bottom_layer 13 |
| Net-(D11-K) | 3 | 2/2, 0, 14.3, bottom_layer 9, top_layer 5 | 2/2, 0, 16.6, bottom_layer 17 |
| Net-(R12-Pad1) | 2 | 1/1, 0, 6.2, bottom_layer 6 | 1/1, 0, 8.3, bottom_layer 8 |
| Net-(R15-Pad1) | 2 | 1/1, 0, 14.1, top_layer 14 | 1/1, 0, 16.0, bottom_layer 16 |
| Net-(R16-Pad1) | 2 | 1/1, 0, 12.6, top_layer 13 | 1/1, 0, 14.5, bottom_layer 14 |
| Net-(D12-A) | 2 | 1/1, 0, 5.2, top_layer 5 | 1/1, 0, 6.9, bottom_layer 7 |
| Net-(D4-A) | 4 | 3/3, 0, 37.6, bottom_layer 29, top_layer 8 | 3/3, 2, 39.3, bottom_layer 32, top_layer 7 |
| Net-(D11-A) | 2 | 1/1, 0, 2.6, bottom_layer 3 | 1/1, 0, 4.2, top_layer 4 |
| Net-(C5-Pad1) | 2 | 1/1, 0, 3.9, top_layer 4 | 1/1, 0, 5.6, bottom_layer 6 |
| Net-(Q3-B) | 3 | 2/2, 0, 22.9, bottom_layer 13, top_layer 10 | 2/2, 0, 24.5, bottom_layer 24 |
| Net-(R13-Pad1) | 2 | 1/1, 1, 9.0, bottom_layer 6, top_layer 3 | 1/1, 0, 10.6, top_layer 11 |
| Net-(D8-A) | 2 | 1/1, 0, 2.9, top_layer 3 | 1/1, 0, 4.4, top_layer 4 |
| Net-(D9-A) | 2 | 1/1, 0, 2.9, top_layer 3 | 1/1, 0, 4.4, top_layer 4 |
| Net-(Q1-B) | 2 | 1/1, 0, 23.0, bottom_layer 23 | 1/1, 0, 23.4, bottom_layer 23 |
| Net-(U4-FB+) | 2 | 1/1, 0, 31.2, bottom_layer 31 | 1/1, 0, 31.5, top_layer 31 |
