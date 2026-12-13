# Hosted footprint-graphics comparison at 9b482fe

KiCad 10.0.8 completed all 12 round trips in [run 45255577512](https://github.com/lfarrand/hyperroute/actions/runs/45255577512). The three adjudicator unit tests passed. All 12 functional jobs failed their final comparison. Each board folder contains the job’s original result JSON, including the source, DSN, SES and copper hashes, signed differences with multiplicity, native contacts, and the exact control comparisons. The reference profiles remain in windows-views.json at the workflow commit.

| Board and arm | Router | KiCad | Gained / lost physical witnesses | Target track or via contacts |
|---|---:|---:|---:|---:|
| esp_prog control | 52/52 | 46/46 | 6 / 0 | 4 |
| esp_prog pad | 52/52 | 46/46 | 4 / 0 | 4 |
| esp_prog graphics | 51/52 | 45/46 | 0 / 0 | 0 |
| esp_prog combined | 51/52 | 45/46 | 0 / 0 | 0 |
| ulx3s control | 645/867 | 609/827 | 25 / 2 | 9 |
| ulx3s pad | 645/867 | 609/827 | 14 / 0 | 9 |
| ulx3s graphics | 631/867 | 595/827 | 3 / 0 | 0 |
| ulx3s combined | 628/867 | 592/827 | 0 / 0 | 0 |
| watchy control | 167/200 | 159/192 | 6 / 0 | 4 |
| watchy pad | 167/200 | 159/192 | 6 / 0 | 4 |
| watchy graphics | 165/200 | 157/192 | 0 / 0 | 0 |
| watchy combined | 165/200 | 157/192 | 0 / 0 | 0 |

In each unchanged control the native copper hash and target-contact multisets matched Windows. On esp_prog and watchy, some intersecting copper pairs were reported as a zero-distance clearance on one import and a short on another. On ulx3s, the three imports of the same control SES had 25/2, 20/0 and 20/0 gained/lost physical witnesses. Repeated imports retained the exact same copper and nine target contacts. The mask DRC could select different participating items at a shared aperture. Every sample and both directions are retained. No control profile was replaced or widened.

The graphics-only esp_prog route leaves U2-2 open. Its signed comparison also expects two original pad-clearance witnesses which that route no longer produces. Watchy leaves AE1-1 and AE1-2 open. All three are single-face pads enclosed in unassigned graphic copper. The earlier [case 1b reproduction](https://github.com/lfarrand/hyperroute/blob/d9d0042/bench/sweeps/2026-11-23_krt-drc-reproduction/README.md) identifies the native pad-to-graphic violation on the original boards. The previous connectivity floors count routes that entered this copper.

On ulx3s the graphics arm's three gained witnesses concern BAT1 pad 1, one GND via and one GND track. The combined arm removes all three but loses 17 native connections against control. The graphics arm loses 14. RP1-1 and RP1-2 have no legal grid terminal. RP2-2 appears in a boxed-in group on +2V5, and other +1V1 terminals are congested. The two RP1 pads alone do not explain the full loss.

The saved RP1 DSN admits off-grid landings. At DSN coordinates (152905, -95889) and (151655, -98829) µm, the respective centres are 17.05 and 18.46 µm inside the pad polygon. For a 200 µm track with 50 µm mask clearance and 10 µm margin, the mask clearance has 17.29 and 16.63 µm to spare. Both points also clear the named copper graphic. No point on the reported 100 µm grid inside either pad cleared both named graphics. These are local geometry checks on the archived DSN. Native round-trip evidence is required for any repaired route.

## Demo gates

Seven of the eight [required jobs](https://github.com/lfarrand/hyperroute/actions/runs/45255341376) passed. The failing roundtrip job ran its 19 graphic tests. The gate failed on pic_programmer expansions (+8.4%), StickHub connectivity (225 router against 231 and 218 native against 224), pic_programmer-rules expansions (+14.6%), and StickHub-rules expansions (+96.4%) and its wall-time guard. StickHub reported six missing connections on +1V8 and one each on /U2D- and /U5D-. Its report cites congestion and names no obstructed terminal.

The [eight-demo full gate](https://github.com/lfarrand/hyperroute/actions/runs/45255588094) independently failed on pic_programmer expansions and the two StickHub floors. All eight demos had zero new DRC violations. These hosted runs do not qualify PC timings or the two Windows benchmark series.
