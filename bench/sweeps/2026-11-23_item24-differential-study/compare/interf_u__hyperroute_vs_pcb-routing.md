# interf_u.routed: hyperroute against pcb-routing

| | hyperroute | pcb-routing |
|---|---|---|
| connections routed | 198/200 | 200/200 |
| unrouted, KiCad's count | 2 | 0 |
| unrouted, by this tool | 2 | 0 |
| vias | 77 | 84 |
| track (mm) | 4863 | 5120 |
| track segments | 1028 | 886 |
| track per layer (mm) | bottom_copper 2751, top_copper 2112 | bottom_copper 2472, top_copper 2649 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| /DONE | U8-20 to U9-L11 | 36.5 | hyperroute | routed it |
| /MA10 | U5-23 to U9-C9 | 54.6 | hyperroute | routed it |

hyperroute leaves 2; pcb-routing routes 2 of them.

pcb-routing leaves 0; hyperroute routes 0 of them.

## Where pcb-routing runs the connections hyperroute misses

**/DONE, U8-20 to U9-L11** (36.5 mm apart): pcb-routing uses 130.4 mm of track, 6 vias, on bottom_copper 93, top_copper 37.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /PC-A2 | 6 | -0.400 | bottom_copper | 7, 144.3, bottom_copper 112, top_copper 32 | 9, 257.3, bottom_copper 181, top_copper 77 |
| /PC-AEN | 5 | -0.704 | bottom_copper, top_copper | 4, 327.1, bottom_copper 277, top_copper 50 | 3, 106.4, bottom_copper 52, top_copper 55 |
| /BIT7 | 4 | -0.300 | bottom_copper | 0, 16.8, bottom_copper 17 | 0, 17.7, top_copper 18 |
| GND | 4 | -0.450 | top_copper | 1, 371.9, bottom_copper 84, top_copper 288 | 2, 436.1, bottom_copper 230, top_copper 206 |
| /BUST+ | 3 | -0.400 | bottom_copper | 0, 16.1, bottom_copper 16 | 0, 17.7, top_copper 18 |
| /D1 | 3 | -0.872 | bottom_copper | 2, 43.1, bottom_copper 22, top_copper 21 | 0, 19.8, top_copper 20 |
| /PC-A0 | 2 | -0.400 | bottom_copper | 1, 79.6, bottom_copper 34, top_copper 45 | 2, 97.1, bottom_copper 28, top_copper 70 |
| /PC-A1 | 2 | -0.400 | bottom_copper | 1, 74.8, bottom_copper 31, top_copper 43 | 3, 85.3, bottom_copper 9, top_copper 76 |
| /PC-DB2 | 2 | -0.604 | top_copper | 0, 11.1, top_copper 11 | 0, 16.1, top_copper 16 |
| /MATCHL | 1 | -0.400 | bottom_copper | 2, 61.8, bottom_copper 32, top_copper 30 | 0, 41.4, bottom_copper 41 |
| /PC-A10 | 1 | -0.330 | bottom_copper | 2, 79.2, bottom_copper 48, top_copper 31 | 3, 84.8, bottom_copper 20, top_copper 65 |
| /PC-A3 | 1 | -0.400 | bottom_copper | 4, 115.8, bottom_copper 68, top_copper 48 | 5, 140.6, bottom_copper 75, top_copper 66 |
| /PC-A9 | 1 | -0.539 | bottom_copper | 2, 73.8, bottom_copper 33, top_copper 40 | 1, 84.0, bottom_copper 77, top_copper 7 |
| /PC-DB3 | 1 | -0.400 | top_copper | 0, 11.1, top_copper 11 | 0, 16.5, top_copper 17 |

**/MA10, U5-23 to U9-C9** (54.6 mm apart): pcb-routing uses 60.1 mm of track, 0 vias, on top_copper 60.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | pcb-routing: vias, mm, layers |
|---|---|---|---|---|---|
| /OE- | 8 | -0.400 | top_copper | 0, 58.6, top_copper 59 | 0, 60.1, bottom_copper 60 |
| /MA0 | 4 | -0.400 | top_copper | 0, 56.8, top_copper 57 | 2, 62.1, bottom_copper 47, top_copper 15 |
| /WR- | 3 | -0.717 | top_copper | 2, 81.3, bottom_copper 28, top_copper 54 | 0, 98.2, top_copper 98 |
| /CS1- | 2 | -0.400 | top_copper | 0, 54.4, top_copper 54 | 1, 58.7, bottom_copper 54, top_copper 5 |
| GND | 2 | -0.450 | top_copper | 1, 371.9, bottom_copper 84, top_copper 288 | 2, 436.1, bottom_copper 230, top_copper 206 |


## Vias by cause

| kind of net | cause | hyperroute | pcb-routing |
|---|---|---|---|
| signal | mid_route | 35 | 56 |
| signal | th_only | 42 | 28 |
| all | | 77 | 84 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | pcb-routing: vias (escape, mid-route) |
|---|---|---|---|
| /DONE | signal | 0 | 6 (0, 0) th only |
| /PC-A6 | signal | 1 (0, 1) | 6 (0, 6) |
| /MA2 | signal | 4 (0, 0) th only | 0 |
| /MA15 | signal | 3 (0, 0) th only | 0 |
| /PC-A4 | signal | 2 (0, 2) | 5 (0, 5) |
| /PC-A5 | signal | 1 (0, 1) | 4 (0, 4) |
| /PC-A7 | signal | 0 | 3 (0, 3) |
| /PROG- | signal | 3 (0, 0) th only | 0 |
| VCC | signal | 7 (0, 7) | 4 (0, 4) |
| /D1 | signal | 2 (0, 0) th only | 0 |
| /LED1 | signal | 2 (0, 0) th only | 0 |
| /MA0 | signal | 0 | 2 (0, 0) th only |
| /MA13 | signal | 2 (0, 0) th only | 0 |
| /MA16 | signal | 2 (0, 0) th only | 0 |
| /MA3 | signal | 0 | 2 (0, 0) th only |
| /MA5 | signal | 1 (0, 0) th only | 3 (0, 0) th only |
| /MATCHL | signal | 2 (0, 0) th only | 0 |
| /MD0 | signal | 3 (0, 0) th only | 1 (0, 0) th only |
| /MD1 | signal | 2 (0, 0) th only | 0 |
| /MD2 | signal | 2 (0, 0) th only | 0 |
| /PC-A1 | signal | 1 (0, 1) | 3 (0, 3) |
| /PC-A2 | signal | 7 (0, 7) | 9 (0, 9) |
| /PC-RST | signal | 0 | 2 (0, 2) |
| /WR- | signal | 2 (0, 0) th only | 0 |
| /BIT0 | signal | 0 | 1 (0, 0) th only |
| /CS1- | signal | 0 | 1 (0, 0) th only |
| /D0 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /DIR | signal | 0 | 1 (0, 0) th only |
| /ENBBUF | signal | 1 (0, 0) th only | 0 |
| /MA11 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /MA14 | signal | 1 (0, 0) th only | 0 |
| /MA7 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /MA8 | signal | 0 | 1 (0, 0) th only |
| /MD4 | signal | 0 | 1 (0, 0) th only |
| /PC-A0 | signal | 1 (0, 1) | 2 (0, 2) |
| /PC-A10 | signal | 2 (0, 2) | 3 (0, 3) |
| /PC-A11 | signal | 0 | 1 (0, 1) |
| /PC-A3 | signal | 4 (0, 4) | 5 (0, 5) |
| /PC-A9 | signal | 2 (0, 2) | 1 (0, 1) |
| /PC-AEN | signal | 4 (0, 4) | 3 (0, 3) |

## Nets routed differently (110 of 173; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | pcb-routing: routed, vias, mm, layers |
|---|---|---|---|
| /DONE | 2 | 0/1, 0, 0.0, none | 1/1, 6, 130.7, bottom_copper 93, top_copper 37 |
| /MA10 | 2 | 0/1, 0, 0.0, none | 1/1, 0, 60.1, top_copper 60 |
| /PC-AEN | 3 | 2/2, 4, 327.1, bottom_copper 277, top_copper 50 | 2/2, 3, 106.4, bottom_copper 52, top_copper 55 |
| /PC-A2 | 3 | 2/2, 7, 144.3, bottom_copper 112, top_copper 32 | 2/2, 9, 257.3, bottom_copper 181, top_copper 77 |
| /MA16 | 2 | 1/1, 2, 153.2, bottom_copper 136, top_copper 17 | 1/1, 0, 76.8, top_copper 77 |
| /PC-A5 | 3 | 2/2, 1, 75.5, bottom_copper 63, top_copper 12 | 2/2, 4, 147.9, bottom_copper 41, top_copper 107 |
| GND | 42 | 41/41, 1, 371.9, bottom_copper 84, top_copper 288 | 41/41, 2, 436.1, bottom_copper 230, top_copper 206 |
| /MA2 | 2 | 1/1, 4, 96.2, bottom_copper 63, top_copper 33 | 1/1, 0, 39.6, top_copper 40 |
| /PC-A6 | 3 | 2/2, 1, 71.3, bottom_copper 42, top_copper 30 | 2/2, 6, 123.0, bottom_copper 42, top_copper 81 |
| /PC-A8 | 3 | 2/2, 2, 72.7, bottom_copper 61, top_copper 12 | 2/2, 2, 117.4, bottom_copper 42, top_copper 75 |
| /MA3 | 2 | 1/1, 0, 82.3, top_copper 82 | 1/1, 2, 41.2, bottom_copper 16, top_copper 25 |
| /MD1 | 2 | 1/1, 2, 75.4, bottom_copper 30, top_copper 45 | 1/1, 0, 37.7, bottom_copper 38 |
| /PC-A3 | 3 | 2/2, 4, 115.8, bottom_copper 68, top_copper 48 | 2/2, 5, 140.6, bottom_copper 75, top_copper 66 |
| /PROG- | 2 | 1/1, 3, 64.3, bottom_copper 31, top_copper 33 | 1/1, 0, 40.1, top_copper 40 |
| /D1 | 2 | 1/1, 2, 43.1, bottom_copper 22, top_copper 21 | 1/1, 0, 19.8, top_copper 20 |
| /PC-A4 | 3 | 2/2, 2, 120.3, bottom_copper 83, top_copper 37 | 2/2, 5, 98.6, bottom_copper 35, top_copper 64 |
| /ENBBUF | 2 | 1/1, 1, 54.1, bottom_copper 9, top_copper 45 | 1/1, 0, 33.5, top_copper 34 |
| /MATCHL | 2 | 1/1, 2, 61.8, bottom_copper 32, top_copper 30 | 1/1, 0, 41.4, bottom_copper 41 |
| /PC-RST | 3 | 2/2, 0, 26.4, bottom_copper 26 | 2/2, 2, 46.0, bottom_copper 40, top_copper 6 |
| /PC-A7 | 3 | 2/2, 0, 65.0, bottom_copper 46, top_copper 19 | 2/2, 3, 83.4, bottom_copper 57, top_copper 27 |
| /PC-A0 | 3 | 2/2, 1, 79.6, bottom_copper 34, top_copper 45 | 2/2, 2, 97.1, bottom_copper 28, top_copper 70 |
| /WR- | 2 | 1/1, 2, 81.3, bottom_copper 28, top_copper 54 | 1/1, 0, 98.2, top_copper 98 |
| /MA5 | 2 | 1/1, 1, 97.4, bottom_copper 13, top_copper 84 | 1/1, 3, 113.7, bottom_copper 80, top_copper 34 |
| /MD4 | 2 | 1/1, 0, 38.0, bottom_copper 38 | 1/1, 1, 53.8, bottom_copper 8, top_copper 45 |
| /REF11 | 3 | 2/2, 2, 36.6, bottom_copper 25, top_copper 12 | 2/2, 1, 22.7, bottom_copper 12, top_copper 10 |
| /MA8 | 2 | 1/1, 0, 61.7, bottom_copper 62 | 1/1, 1, 74.0, bottom_copper 27, top_copper 47 |
| /MA11 | 2 | 1/1, 2, 57.4, bottom_copper 50, top_copper 7 | 1/1, 1, 46.4, bottom_copper 14, top_copper 33 |
| /PC-A1 | 3 | 2/2, 1, 74.8, bottom_copper 31, top_copper 43 | 2/2, 3, 85.3, bottom_copper 9, top_copper 76 |
| /MD2 | 2 | 1/1, 2, 47.7, bottom_copper 34, top_copper 14 | 1/1, 0, 37.3, bottom_copper 37 |
| /PC-A9 | 3 | 2/2, 2, 73.8, bottom_copper 33, top_copper 40 | 2/2, 1, 84.0, bottom_copper 77, top_copper 7 |
| VCC | 23 | 22/22, 7, 357.5, bottom_copper 132, top_copper 225 | 22/22, 4, 347.6, bottom_copper 228, top_copper 120 |
| /MA15 | 2 | 1/1, 3, 81.0, bottom_copper 32, top_copper 49 | 1/1, 0, 72.0, bottom_copper 72 |
| /MD7 | 2 | 1/1, 0, 59.1, bottom_copper 59 | 1/1, 0, 50.5, top_copper 50 |
| Net-(U9-P{slash}A3) | 4 | 3/3, 0, 25.8, top_copper 26 | 3/3, 0, 34.1, bottom_copper 26, top_copper 8 |
| /PC-A11 | 2 | 1/1, 0, 12.5, top_copper 12 | 1/1, 1, 20.4, bottom_copper 10, top_copper 10 |
| /MD0 | 2 | 1/1, 3, 50.0, bottom_copper 8, top_copper 42 | 1/1, 1, 42.2, bottom_copper 18, top_copper 24 |
| /REF5 | 3 | 2/2, 0, 15.4, bottom_copper 12, top_copper 3 | 2/2, 0, 22.2, bottom_copper 17, top_copper 5 |
| /D0 | 3 | 2/2, 2, 47.0, bottom_copper 32, top_copper 15 | 2/2, 1, 41.3, bottom_copper 9, top_copper 33 |
| /PC-A10 | 3 | 2/2, 2, 79.2, bottom_copper 48, top_copper 31 | 2/2, 3, 84.8, bottom_copper 20, top_copper 65 |
| /PC-DB3 | 2 | 1/1, 0, 11.1, top_copper 11 | 1/1, 0, 16.5, top_copper 17 |
