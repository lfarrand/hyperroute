# interf_u.routed: hyperroute against fastroute

| | hyperroute | fastroute |
|---|---|---|
| connections routed | 198/200 | 200/200 |
| unrouted, KiCad's count | 2 | 0 |
| unrouted, by this tool | 2 | 0 |
| vias | 77 | 45 |
| track (mm) | 4863 | 4961 |
| track segments | 1028 | 1094 |
| track per layer (mm) | bottom_copper 2751, top_copper 2112 | bottom_copper 2181, top_copper 2780 |

## Connections left unrouted

| net | pads | apart (mm) | left by | the other router |
|---|---|---|---|---|
| /DONE | U8-20 to U9-L11 | 36.5 | hyperroute | routed it |
| /MA10 | U5-23 to U9-C9 | 54.6 | hyperroute | routed it |

hyperroute leaves 2; fastroute routes 2 of them.

fastroute leaves 0; hyperroute routes 0 of them.

## Where fastroute runs the connections hyperroute misses

**/DONE, U8-20 to U9-L11** (36.5 mm apart): fastroute uses 54.0 mm of track, 0 vias, on top_copper 54.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /PC-A0 | 4 | -0.350 | top_copper | 1, 79.6, bottom_copper 34, top_copper 45 | 2, 103.2, bottom_copper 18, top_copper 85 |
| /PC-AEN | 3 | -0.400 | top_copper | 4, 327.1, bottom_copper 277, top_copper 50 | 2, 109.0, bottom_copper 61, top_copper 48 |
| /PC-A1 | 2 | -0.350 | top_copper | 1, 74.8, bottom_copper 31, top_copper 43 | 2, 90.5, bottom_copper 33, top_copper 57 |
| /PC-A10 | 2 | -0.548 | top_copper | 2, 79.2, bottom_copper 48, top_copper 31 | 3, 96.7, bottom_copper 62, top_copper 35 |
| /PC-A2 | 2 | -0.243 | top_copper | 7, 144.3, bottom_copper 112, top_copper 32 | 3, 85.8, bottom_copper 16, top_copper 70 |
| /PC-A9 | 2 | -0.350 | top_copper | 2, 73.8, bottom_copper 33, top_copper 40 | 4, 90.2, bottom_copper 23, top_copper 67 |
| /PC-WR | 2 | -0.350 | top_copper | 0, 25.0, bottom_copper 2, top_copper 23 | 1, 34.9, bottom_copper 12, top_copper 22 |
| /PROG- | 2 | -0.350 | top_copper | 3, 64.3, bottom_copper 31, top_copper 33 | 0, 39.3, top_copper 39 |
| /D1 | 1 | -0.400 | top_copper | 2, 43.1, bottom_copper 22, top_copper 21 | 0, 20.3, bottom_copper 20 |
| /PC-RD | 1 | -0.350 | top_copper | 1, 33.1, bottom_copper 4, top_copper 29 | 0, 54.9, bottom_copper 55 |

**/MA10, U5-23 to U9-C9** (54.6 mm apart): fastroute uses 71.2 mm of track, 0 vias, on top_copper 71.

| net of hyperroute on that path | its items there | nearest (mm) | layers there | hyperroute: vias, mm, layers | fastroute: vias, mm, layers |
|---|---|---|---|---|---|
| /MA0 | 6 | -0.400 | top_copper | 0, 56.8, top_copper 57 | 0, 96.6, bottom_copper 97 |
| /MA5 | 1 | -0.400 | top_copper | 1, 97.4, bottom_copper 13, top_copper 84 | 0, 131.9, bottom_copper 132 |
| /MD1 | 1 | -0.400 | top_copper | 2, 75.4, bottom_copper 30, top_copper 45 | 0, 70.3, bottom_copper 70 |
| /WR- | 1 | -0.400 | top_copper | 2, 81.3, bottom_copper 28, top_copper 54 | 0, 86.0, top_copper 86 |


## Vias by cause

| kind of net | cause | hyperroute | fastroute |
|---|---|---|---|
| signal | mid_route | 35 | 36 |
| signal | th_only | 42 | 9 |
| all | | 77 | 45 |

Nets with the largest difference in vias (first 40):

| net | kind | hyperroute: vias (escape, mid-route) | fastroute: vias (escape, mid-route) |
|---|---|---|---|
| VCC | signal | 7 (0, 7) | 1 (0, 1) |
| /MA2 | signal | 4 (0, 0) th only | 0 |
| /PC-A2 | signal | 7 (0, 7) | 3 (0, 3) |
| /PC-A3 | signal | 4 (0, 4) | 0 |
| /MA15 | signal | 3 (0, 0) th only | 0 |
| /MD0 | signal | 3 (0, 0) th only | 0 |
| /PROG- | signal | 3 (0, 0) th only | 0 |
| /D1 | signal | 2 (0, 0) th only | 0 |
| /MA11 | signal | 2 (0, 0) th only | 0 |
| /MA16 | signal | 2 (0, 0) th only | 0 |
| /MA7 | signal | 2 (0, 0) th only | 0 |
| /MATCHL | signal | 2 (0, 0) th only | 0 |
| /MD1 | signal | 2 (0, 0) th only | 0 |
| /PC-A11 | signal | 0 | 2 (0, 2) |
| /PC-A5 | signal | 1 (0, 1) | 3 (0, 3) |
| /PC-A7 | signal | 0 | 2 (0, 2) |
| /PC-A9 | signal | 2 (0, 2) | 4 (0, 4) |
| /PC-AEN | signal | 4 (0, 4) | 2 (0, 2) |
| /REF11 | signal | 2 (0, 0) th only | 0 |
| /WR- | signal | 2 (0, 0) th only | 0 |
| /D0 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /LED1 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /MA1 | signal | 1 (0, 0) th only | 0 |
| /MA13 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /MA3 | signal | 0 | 1 (0, 0) th only |
| /MA5 | signal | 1 (0, 0) th only | 0 |
| /MD2 | signal | 2 (0, 0) th only | 1 (0, 0) th only |
| /PC-A0 | signal | 1 (0, 1) | 2 (0, 2) |
| /PC-A1 | signal | 1 (0, 1) | 2 (0, 2) |
| /PC-A10 | signal | 2 (0, 2) | 3 (0, 3) |
| /PC-A4 | signal | 2 (0, 2) | 1 (0, 1) |
| /PC-A6 | signal | 1 (0, 1) | 2 (0, 2) |
| /PC-A8 | signal | 2 (0, 2) | 3 (0, 3) |
| /PC-DB0 | signal | 0 | 1 (0, 1) |
| /PC-DB1 | signal | 0 | 1 (0, 1) |
| /PC-DB2 | signal | 0 | 1 (0, 1) |
| /PC-DB3 | signal | 0 | 1 (0, 1) |
| /PC-IOW | signal | 0 | 1 (0, 1) |
| /PC-RD | signal | 1 (0, 0) th only | 0 |
| /PC-RST | signal | 0 | 1 (0, 1) |

## Nets routed differently (110 of 173; first 40 by difference)

| net | pads | hyperroute: routed, vias, mm, layers | fastroute: routed, vias, mm, layers |
|---|---|---|---|
| /MA10 | 2 | 0/1, 0, 0.0, none | 1/1, 0, 71.2, top_copper 71 |
| /DONE | 2 | 0/1, 0, 0.0, none | 1/1, 0, 55.4, top_copper 55 |
| /PC-AEN | 3 | 2/2, 4, 327.1, bottom_copper 277, top_copper 50 | 2/2, 2, 109.0, bottom_copper 61, top_copper 48 |
| /MA16 | 2 | 1/1, 2, 153.2, bottom_copper 136, top_copper 17 | 1/1, 0, 77.2, top_copper 77 |
| GND | 42 | 41/41, 1, 371.9, bottom_copper 84, top_copper 288 | 41/41, 0, 430.9, bottom_copper 269, top_copper 162 |
| /PC-A2 | 3 | 2/2, 7, 144.3, bottom_copper 112, top_copper 32 | 2/2, 3, 85.8, bottom_copper 16, top_copper 70 |
| /MA2 | 2 | 1/1, 4, 96.2, bottom_copper 63, top_copper 33 | 1/1, 0, 40.7, top_copper 41 |
| /MD2 | 2 | 1/1, 2, 47.7, bottom_copper 34, top_copper 14 | 1/1, 1, 100.7, bottom_copper 74, top_copper 27 |
| /PC-A5 | 3 | 2/2, 1, 75.5, bottom_copper 63, top_copper 12 | 2/2, 3, 127.4, bottom_copper 12, top_copper 116 |
| /MA0 | 2 | 1/1, 0, 56.8, top_copper 57 | 1/1, 0, 96.6, bottom_copper 97 |
| /MA3 | 2 | 1/1, 0, 82.3, top_copper 82 | 1/1, 1, 44.0, bottom_copper 5, top_copper 39 |
| /MA5 | 2 | 1/1, 1, 97.4, bottom_copper 13, top_copper 84 | 1/1, 0, 131.9, bottom_copper 132 |
| /PC-A3 | 3 | 2/2, 4, 115.8, bottom_copper 68, top_copper 48 | 2/2, 0, 82.5, bottom_copper 40, top_copper 42 |
| VCC | 23 | 22/22, 7, 357.5, bottom_copper 132, top_copper 225 | 22/22, 1, 324.6, bottom_copper 208, top_copper 117 |
| /MATCHL | 2 | 1/1, 2, 61.8, bottom_copper 32, top_copper 30 | 1/1, 0, 32.1, top_copper 32 |
| /MA14 | 2 | 1/1, 1, 51.9, bottom_copper 33, top_copper 19 | 1/1, 1, 80.1, bottom_copper 50, top_copper 30 |
| /MA12 | 2 | 1/1, 0, 57.1, bottom_copper 57 | 1/1, 0, 84.8, top_copper 85 |
| /MA8 | 2 | 1/1, 0, 61.7, bottom_copper 62 | 1/1, 0, 88.1, top_copper 88 |
| /PROG- | 2 | 1/1, 3, 64.3, bottom_copper 31, top_copper 33 | 1/1, 0, 39.3, top_copper 39 |
| /PC-A0 | 3 | 2/2, 1, 79.6, bottom_copper 34, top_copper 45 | 2/2, 2, 103.2, bottom_copper 18, top_copper 85 |
| /PC-RST | 3 | 2/2, 0, 26.4, bottom_copper 26 | 2/2, 1, 49.6, bottom_copper 35, top_copper 15 |
| /D1 | 2 | 1/1, 2, 43.1, bottom_copper 22, top_copper 21 | 1/1, 0, 20.3, bottom_copper 20 |
| /ENBBUF | 2 | 1/1, 1, 54.1, bottom_copper 9, top_copper 45 | 1/1, 1, 32.4, bottom_copper 12, top_copper 20 |
| /PC-RD | 3 | 2/2, 1, 33.1, bottom_copper 4, top_copper 29 | 2/2, 0, 54.9, bottom_copper 55 |
| /REF11 | 3 | 2/2, 2, 36.6, bottom_copper 25, top_copper 12 | 2/2, 0, 17.6, bottom_copper 18 |
| /PC-A10 | 3 | 2/2, 2, 79.2, bottom_copper 48, top_copper 31 | 2/2, 3, 96.7, bottom_copper 62, top_copper 35 |
| /PC-A11 | 2 | 1/1, 0, 12.5, top_copper 12 | 1/1, 2, 29.9, bottom_copper 9, top_copper 21 |
| /PC-A9 | 3 | 2/2, 2, 73.8, bottom_copper 33, top_copper 40 | 2/2, 4, 90.2, bottom_copper 23, top_copper 67 |
| /PC-A1 | 3 | 2/2, 1, 74.8, bottom_copper 31, top_copper 43 | 2/2, 2, 90.5, bottom_copper 33, top_copper 57 |
| /LED1 | 2 | 1/1, 2, 69.2, bottom_copper 65, top_copper 4 | 1/1, 1, 55.4, bottom_copper 51, top_copper 5 |
| /MA15 | 2 | 1/1, 3, 81.0, bottom_copper 32, top_copper 49 | 1/1, 0, 68.2, top_copper 68 |
| /PC-A8 | 3 | 2/2, 2, 72.7, bottom_copper 61, top_copper 12 | 2/2, 3, 83.2, bottom_copper 61, top_copper 22 |
| /PC-WR | 3 | 2/2, 0, 25.0, bottom_copper 2, top_copper 23 | 2/2, 1, 34.9, bottom_copper 12, top_copper 22 |
| /MD0 | 2 | 1/1, 3, 50.0, bottom_copper 8, top_copper 42 | 1/1, 0, 41.0, top_copper 41 |
| /PC-A7 | 3 | 2/2, 0, 65.0, bottom_copper 46, top_copper 19 | 2/2, 2, 73.6, bottom_copper 56, top_copper 17 |
| /BIT0 | 2 | 1/1, 0, 10.7, bottom_copper 11 | 1/1, 0, 18.8, bottom_copper 19 |
| /PC-DB4 | 2 | 1/1, 0, 11.1, top_copper 11 | 1/1, 0, 18.6, top_copper 19 |
| /PC-DB5 | 2 | 1/1, 0, 11.1, top_copper 11 | 1/1, 0, 16.6, top_copper 17 |
| /CS1- | 2 | 1/1, 0, 54.4, top_copper 54 | 1/1, 0, 59.7, top_copper 60 |
| /MD1 | 2 | 1/1, 2, 75.4, bottom_copper 30, top_copper 45 | 1/1, 0, 70.3, bottom_copper 70 |
