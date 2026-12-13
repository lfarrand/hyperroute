# interf_u.routed: hyperroute against pcb-routing

| | hyperroute | pcb-routing |
|---|---|---|
| connections routed | 194/200 | 200/200 |
| unrouted, KiCad's count | 6 | 0 |
| unrouted, by this tool | 6 | 0 |
| vias | 67 | 84 |
| track (mm) | 4399 | 5120 |
| track segments | 894 | 886 |
| track per layer (mm) | bottom_copper 2296, top_copper 2103 | bottom_copper 2472, top_copper 2649 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| /DONE | U8-20 to U9-L11 | 36.5 | hyperroute | routed it |
| /MA15 | U5-31 to U9-F1 | 56.6 | hyperroute | routed it |
| /PC-A4 | BUS1-58 to U2-17 | 21.6 | hyperroute | routed it |
| /PC-A4 | U2-17 to U9-H3 | 54.6 | hyperroute | routed it |
| /PC-A8 | U2-4 to U9-H1 | 55.7 | hyperroute | routed it |
| /PC-A9 | U2-6 to U9-N7 | 56.3 | hyperroute | routed it |

hyperroute leaves 6; pcb-routing routes 6 of them.

pcb-routing leaves 0; hyperroute routes 0 of them.

## Where pcb-routing runs the connections hyperroute misses

**/DONE, U8-20 to U9-L11** (36.5 mm apart): pcb-routing uses 130.4 mm of track, 6 vias, on bottom_copper 93, top_copper 37.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /BIT7 | 4 | -0.300 | bottom_copper | 0, 16.8, bottom_copper 17 | 0, 17.7, top_copper 18 |
| /BUST+ | 3 | -0.400 | bottom_copper | 0, 16.1, bottom_copper 16 | 0, 17.7, top_copper 18 |
| /MATCHL | 3 | -0.400 | top_copper | 0, 30.9, top_copper 31 | 0, 41.4, bottom_copper 41 |
| GND | 3 | -0.526 | bottom_copper | 1, 355.9, bottom_copper 85, top_copper 271 | 2, 436.1, bottom_copper 230, top_copper 206 |
| /PC-A2 | 2 | -0.788 | bottom_copper | 2, 88.0, bottom_copper 30, top_copper 58 | 9, 257.3, bottom_copper 181, top_copper 77 |
| /PC-DB2 | 2 | -0.604 | top_copper | 0, 11.1, top_copper 11 | 0, 16.1, top_copper 16 |
| /PROG- | 2 | -0.400 | bottom_copper | 8, 235.7, bottom_copper 165, top_copper 71 | 0, 40.1, top_copper 40 |
| /PC-A1 | 1 | -0.192 | top_copper | 1, 86.2, bottom_copper 34, top_copper 52 | 3, 85.3, bottom_copper 9, top_copper 76 |
| /PC-A10 | 1 | -0.400 | bottom_copper | 3, 87.5, bottom_copper 75, top_copper 13 | 3, 84.8, bottom_copper 20, top_copper 65 |
| /PC-A3 | 1 | -0.400 | bottom_copper | 1, 101.6, bottom_copper 64, top_copper 37 | 5, 140.6, bottom_copper 75, top_copper 66 |
| /PC-A5 | 1 | -0.860 | top_copper | 6, 102.9, bottom_copper 19, top_copper 84 | 4, 147.9, bottom_copper 41, top_copper 107 |
| /PC-DB3 | 1 | -0.400 | top_copper | 0, 11.1, top_copper 11 | 0, 16.5, top_copper 17 |

**/MA15, U5-31 to U9-F1** (56.6 mm apart): pcb-routing uses 72.0 mm of track, 0 vias, on bottom_copper 72.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /MA13 | 4 | -0.400 | bottom_copper | 0, 50.9, bottom_copper 51 | 0, 50.5, top_copper 50 |
| /MA2 | 3 | -0.400 | bottom_copper | 2, 87.7, bottom_copper 81, top_copper 7 | 0, 39.6, top_copper 40 |
| /MA10 | 2 | -0.400 | bottom_copper | 2, 122.0, bottom_copper 93, top_copper 29 | 0, 60.1, top_copper 60 |
| /MD1 | 1 | -0.400 | bottom_copper | 3, 104.8, bottom_copper 35, top_copper 70 | 0, 37.7, bottom_copper 38 |

**/PC-A4, BUS1-58 to U2-17** (21.6 mm apart): pcb-routing uses 27.6 mm of track, 2 vias, on bottom_copper 5, top_copper 23.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PC-A5 | 4 | -0.400 | top_copper | 6, 102.9, bottom_copper 19, top_copper 84 | 4, 147.9, bottom_copper 41, top_copper 107 |
| /PC-A6 | 3 | -0.265 | bottom_copper, top_copper | 2, 99.5, bottom_copper 78, top_copper 21 | 6, 123.0, bottom_copper 42, top_copper 81 |
| /PC-A3 | 2 | -0.400 | top_copper | 1, 101.6, bottom_copper 64, top_copper 37 | 5, 140.6, bottom_copper 75, top_copper 66 |
| /MATCHL | 1 | -0.400 | top_copper | 0, 30.9, top_copper 31 | 0, 41.4, bottom_copper 41 |
| /PC-A0 | 1 | -0.156 | top_copper | 3, 111.3, bottom_copper 18, top_copper 94 | 2, 97.1, bottom_copper 28, top_copper 70 |
| /PC-A1 | 1 | -0.400 | top_copper | 1, 86.2, bottom_copper 34, top_copper 52 | 3, 85.3, bottom_copper 9, top_copper 76 |

**/PC-A4, U2-17 to U9-H3** (54.6 mm apart): pcb-routing uses 81.1 mm of track, 3 vias, on bottom_copper 30, top_copper 51.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PC-A7 | 12 | -0.400 | bottom_copper, top_copper | 3, 70.2, bottom_copper 38, top_copper 32 | 3, 83.4, bottom_copper 57, top_copper 27 |
| /PROG- | 3 | -0.795 | top_copper | 8, 235.7, bottom_copper 165, top_copper 71 | 0, 40.1, top_copper 40 |
| GND | 3 | -0.450 | bottom_copper, top_copper | 1, 355.9, bottom_copper 85, top_copper 271 | 2, 436.1, bottom_copper 230, top_copper 206 |
| /PC-A0 | 2 | -0.400 | top_copper | 3, 111.3, bottom_copper 18, top_copper 94 | 2, 97.1, bottom_copper 28, top_copper 70 |
| /PC-A3 | 2 | -0.400 | top_copper | 1, 101.6, bottom_copper 64, top_copper 37 | 5, 140.6, bottom_copper 75, top_copper 66 |
| /8MH-OUT | 1 | -0.400 | bottom_copper | 0, 14.2, bottom_copper 14 | 0, 16.2, top_copper 16 |
| /MATCHL | 1 | -0.890 | top_copper | 0, 30.9, top_copper 31 | 0, 41.4, bottom_copper 41 |
| /PC-A1 | 1 | -0.400 | top_copper | 1, 86.2, bottom_copper 34, top_copper 52 | 3, 85.3, bottom_copper 9, top_copper 76 |

**/PC-A8, U2-4 to U9-H1** (55.7 mm apart): pcb-routing uses 99.2 mm of track, 1 vias, on bottom_copper 31, top_copper 68.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /MA10 | 2 | -0.592 | bottom_copper | 2, 122.0, bottom_copper 93, top_copper 29 | 0, 60.1, top_copper 60 |
| GND | 2 | -0.450 | top_copper | 1, 355.9, bottom_copper 85, top_copper 271 | 2, 436.1, bottom_copper 230, top_copper 206 |
| /PC-A0 | 1 | -0.400 | top_copper | 3, 111.3, bottom_copper 18, top_copper 94 | 2, 97.1, bottom_copper 28, top_copper 70 |
| /PC-A1 | 1 | -0.400 | top_copper | 1, 86.2, bottom_copper 34, top_copper 52 | 3, 85.3, bottom_copper 9, top_copper 76 |
| /PC-A3 | 1 | -0.400 | top_copper | 1, 101.6, bottom_copper 64, top_copper 37 | 5, 140.6, bottom_copper 75, top_copper 66 |
| /PC-A5 | 1 | -0.400 | top_copper | 6, 102.9, bottom_copper 19, top_copper 84 | 4, 147.9, bottom_copper 41, top_copper 107 |
| VCC | 1 | -0.450 | top_copper | 5, 278.9, bottom_copper 128, top_copper 151 | 4, 347.6, bottom_copper 228, top_copper 120 |

**/PC-A9, U2-6 to U9-N7** (56.3 mm apart): pcb-routing uses 76.9 mm of track, 0 vias, on bottom_copper 77.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PC-IOR | 2 | -0.641 | bottom_copper | 1, 10.8, bottom_copper 7, top_copper 4 | 0, 15.0, bottom_copper 15 |
| /D0 | 1 | -0.400 | bottom_copper | 0, 38.6, bottom_copper 39 | 1, 41.3, bottom_copper 9, top_copper 33 |
| /DIR | 1 | -0.400 | bottom_copper | 0, 29.6, bottom_copper 30 | 1, 30.0, bottom_copper 7, top_copper 23 |
| /PC-A10 | 1 | -0.265 | bottom_copper | 3, 87.5, bottom_copper 75, top_copper 13 | 3, 84.8, bottom_copper 20, top_copper 65 |
| /PC-A2 | 1 | -0.400 | bottom_copper | 2, 88.0, bottom_copper 30, top_copper 58 | 9, 257.3, bottom_copper 181, top_copper 77 |
| /PC-A5 | 1 | -0.400 | bottom_copper | 6, 102.9, bottom_copper 19, top_copper 84 | 4, 147.9, bottom_copper 41, top_copper 107 |
| /PC-A7 | 1 | -0.400 | bottom_copper | 3, 70.2, bottom_copper 38, top_copper 32 | 3, 83.4, bottom_copper 57, top_copper 27 |
| /PC-A8 | 1 | 0.053 | bottom_copper | 1, 13.9, bottom_copper 5, top_copper 9 | 2, 117.4, bottom_copper 42, top_copper 75 |
| /PC-AEN | 1 | 0.109 | bottom_copper | 1, 99.0, bottom_copper 32, top_copper 67 | 3, 106.4, bottom_copper 52, top_copper 55 |
| /PC-IOW | 1 | -0.400 | bottom_copper | 0, 10.1, bottom_copper 10 | 1, 15.0, bottom_copper 8, top_copper 7 |
| GND | 1 | -0.450 | bottom_copper | 1, 355.9, bottom_copper 85, top_copper 271 | 2, 436.1, bottom_copper 230, top_copper 206 |


## Vias by cause

| kind of net | cause | hyperroute | pcb-routing |
|---|---|---|---|
| signal | mid_route | 30 | 56 |
| signal | th_only | 37 | 28 |
| all | | 67 | 84 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | pcb-routing: vias (escape, mid-route) |
|---|---|---|---|
| /PROG- | signal | 8 (0, 0) th only | 0 |
| /PC-A2 | signal | 2 (0, 2) | 9 (0, 9) |
| /DONE | signal | 0 | 6 (0, 0) th only |
| /ENBBUF | signal | 5 (0, 0) th only | 0 |
| /PC-A4 | signal | 0 | 5 (0, 5) |
| /PC-A3 | signal | 1 (0, 1) | 5 (0, 5) |
| /PC-A6 | signal | 2 (0, 2) | 6 (0, 6) |
| /MD1 | signal | 3 (0, 0) th only | 0 |
| /CLKLCA | signal | 2 (0, 0) th only | 0 |
| /LED1 | signal | 2 (0, 0) th only | 0 |
| /MA0 | signal | 0 | 2 (0, 0) th only |
| /MA10 | signal | 2 (0, 0) th only | 0 |
| /MA16 | signal | 2 (0, 0) th only | 0 |
| /MA2 | signal | 2 (0, 0) th only | 0 |
| /PC-A1 | signal | 1 (0, 1) | 3 (0, 3) |
| /PC-A5 | signal | 6 (0, 6) | 4 (0, 4) |
| /PC-AEN | signal | 1 (0, 1) | 3 (0, 3) |
| /PC-RD | signal | 0 | 2 (0, 0) th only |
| /PC-RST | signal | 0 | 2 (0, 2) |
| /BIT0 | signal | 0 | 1 (0, 0) th only |
| /CS1- | signal | 0 | 1 (0, 0) th only |
| /D0 | signal | 0 | 1 (0, 0) th only |
| /DIR | signal | 0 | 1 (0, 0) th only |
| /MA11 | signal | 0 | 1 (0, 0) th only |
| /MA3 | signal | 1 (0, 0) th only | 2 (0, 0) th only |
| /MA8 | signal | 0 | 1 (0, 0) th only |
| /MA9 | signal | 1 (0, 0) th only | 0 |
| /MD0 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /MD2 | signal | 1 (0, 0) th only | 0 |
| /MD4 | signal | 0 | 1 (0, 0) th only |
| /PC-A0 | signal | 3 (0, 3) | 2 (0, 2) |
| /PC-A11 | signal | 0 | 1 (0, 1) |
| /PC-A8 | signal | 1 (0, 1) | 2 (0, 2) |
| /PC-A9 | signal | 0 | 1 (0, 1) |
| /PC-IOR | signal | 1 (0, 1) | 0 |
| /PC-IOW | signal | 0 | 1 (0, 1) |
| /REF11 | signal | 0 | 1 (0, 0) th only |
| /REF8 | signal | 0 | 1 (0, 0) th only |
| GND | signal | 1 (0, 1) | 2 (0, 2) |
| VCC | signal | 5 (0, 5) | 4 (0, 4) |

## Nets routed differently (110 of 173; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | pcb-routing: routed, vias, mm, layers |
|---|---|---|---|
| /PC-A4 | 3 | 0/2, 0, 0.0, none | 2/2, 5, 98.6, bottom_copper 35, top_copper 64 |
| /DONE | 2 | 0/1, 0, 0.0, none | 1/1, 6, 130.7, bottom_copper 93, top_copper 37 |
| /PC-A8 | 3 | 1/2, 1, 13.9, bottom_copper 5, top_copper 9 | 2/2, 2, 117.4, bottom_copper 42, top_copper 75 |
| /MA15 | 2 | 0/1, 0, 0.0, none | 1/1, 0, 72.0, bottom_copper 72 |
| /PC-A9 | 3 | 1/2, 0, 12.2, top_copper 12 | 2/2, 1, 84.0, bottom_copper 77, top_copper 7 |
| /PROG- | 2 | 1/1, 8, 235.7, bottom_copper 165, top_copper 71 | 1/1, 0, 40.1, top_copper 40 |
| /PC-A2 | 3 | 2/2, 2, 88.0, bottom_copper 30, top_copper 58 | 2/2, 9, 257.3, bottom_copper 181, top_copper 77 |
| GND | 42 | 41/41, 1, 355.9, bottom_copper 85, top_copper 271 | 41/41, 2, 436.1, bottom_copper 230, top_copper 206 |
| VCC | 23 | 22/22, 5, 278.9, bottom_copper 128, top_copper 151 | 22/22, 4, 347.6, bottom_copper 228, top_copper 120 |
| /MD1 | 2 | 1/1, 3, 104.8, bottom_copper 35, top_copper 70 | 1/1, 0, 37.7, bottom_copper 38 |
| /MA10 | 2 | 1/1, 2, 122.0, bottom_copper 93, top_copper 29 | 1/1, 0, 60.1, top_copper 60 |
| /MA16 | 2 | 1/1, 2, 127.0, bottom_copper 4, top_copper 123 | 1/1, 0, 76.8, top_copper 77 |
| /MA2 | 2 | 1/1, 2, 87.7, bottom_copper 81, top_copper 7 | 1/1, 0, 39.6, top_copper 40 |
| /PC-A5 | 3 | 2/2, 6, 102.9, bottom_copper 19, top_copper 84 | 2/2, 4, 147.9, bottom_copper 41, top_copper 107 |
| /PC-A3 | 3 | 2/2, 1, 101.6, bottom_copper 64, top_copper 37 | 2/2, 5, 140.6, bottom_copper 75, top_copper 66 |
| /MA5 | 2 | 1/1, 3, 78.5, bottom_copper 49, top_copper 30 | 1/1, 3, 113.7, bottom_copper 80, top_copper 34 |
| /PC-A6 | 3 | 2/2, 2, 99.5, bottom_copper 78, top_copper 21 | 2/2, 6, 123.0, bottom_copper 42, top_copper 81 |
| /ENBBUF | 2 | 1/1, 5, 55.4, bottom_copper 24, top_copper 31 | 1/1, 0, 33.5, top_copper 34 |
| /PC-RST | 3 | 2/2, 0, 26.4, bottom_copper 26 | 2/2, 2, 46.0, bottom_copper 40, top_copper 6 |
| /MD4 | 2 | 1/1, 0, 38.0, bottom_copper 38 | 1/1, 1, 53.8, bottom_copper 8, top_copper 45 |
| /WR- | 2 | 1/1, 0, 83.5, top_copper 84 | 1/1, 0, 98.2, top_copper 98 |
| /PC-A0 | 3 | 2/2, 3, 111.3, bottom_copper 18, top_copper 94 | 2/2, 2, 97.1, bottom_copper 28, top_copper 70 |
| /PC-A7 | 3 | 2/2, 3, 70.2, bottom_copper 38, top_copper 32 | 2/2, 3, 83.4, bottom_copper 57, top_copper 27 |
| /MA8 | 2 | 1/1, 0, 61.7, bottom_copper 62 | 1/1, 1, 74.0, bottom_copper 27, top_copper 47 |
| /CLKLCA | 3 | 2/2, 2, 26.5, bottom_copper 21, top_copper 5 | 2/2, 0, 15.2, bottom_copper 15 |
| /MATCHL | 2 | 1/1, 0, 30.9, top_copper 31 | 1/1, 0, 41.4, bottom_copper 41 |
| /MD7 | 2 | 1/1, 0, 59.1, bottom_copper 59 | 1/1, 0, 50.5, top_copper 50 |
| /PC-RD | 3 | 2/2, 0, 28.4, top_copper 28 | 2/2, 2, 37.0, bottom_copper 30, top_copper 7 |
| Net-(U9-P{slash}A3) | 4 | 3/3, 0, 25.8, bottom_copper 21, top_copper 5 | 3/3, 0, 34.1, bottom_copper 26, top_copper 8 |
| /PC-A11 | 2 | 1/1, 0, 12.2, top_copper 12 | 1/1, 1, 20.4, bottom_copper 10, top_copper 10 |
| /REF11 | 3 | 2/2, 0, 14.6, bottom_copper 11, top_copper 4 | 2/2, 1, 22.7, bottom_copper 12, top_copper 10 |
| /MD2 | 2 | 1/1, 1, 44.7, bottom_copper 10, top_copper 34 | 1/1, 0, 37.3, bottom_copper 37 |
| /PC-AEN | 3 | 2/2, 1, 99.0, bottom_copper 32, top_copper 67 | 2/2, 3, 106.4, bottom_copper 52, top_copper 55 |
| /REF8 | 3 | 2/2, 0, 14.4, bottom_copper 11, top_copper 3 | 2/2, 1, 21.8, bottom_copper 7, top_copper 15 |
| /MA7 | 2 | 1/1, 1, 60.1, bottom_copper 14, top_copper 46 | 1/1, 1, 54.5, bottom_copper 11, top_copper 43 |
| /PC-DB3 | 2 | 1/1, 0, 11.1, top_copper 11 | 1/1, 0, 16.5, top_copper 17 |
| /PC-DB7 | 2 | 1/1, 0, 11.1, top_copper 11 | 1/1, 0, 16.5, top_copper 16 |
| /PC-IOW | 2 | 1/1, 0, 10.1, bottom_copper 10 | 1/1, 1, 15.0, bottom_copper 8, top_copper 7 |
| /PC-DB1 | 2 | 1/1, 0, 11.1, top_copper 11 | 1/1, 0, 16.1, top_copper 16 |
| /PC-DB5 | 2 | 1/1, 0, 11.1, top_copper 11 | 1/1, 0, 16.1, top_copper 16 |
