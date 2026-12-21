# Item 152. Package selection and mixer placement, 20 December 2026

The test used the manual cache from item 176, commit
`fb45f31f60f8ad117e4e908ff69181d28e8dcba9`, file
`bench/part-data/2026-12-19/checked.json` (Git blob `a70cca73f59f97b794dfab39d533b76554a7f6a5`).
The cache gives no operating loads. The test kept all source powers at zero.
It checks model selection and placement when load data is absent.
It gives no measured temperatures or evidence of accuracy under load.

## Which parts have a path to the board?

The item 176 census identified four boards with thermal references in the
29-board set. The [results](results.csv) give the full footprint name, ratings
and pad count for each reference on those four boards. Blank means absent.

| Saved board | Thermal references | Both θJB and θJC | Junction and case | Footprint fallback |
| --- | ---: | ---: | ---: | ---: |
| StickHub | 3 | 0 | 0 | 3 |
| multichannel_mixer-unrouted | 5 | 5 | 4 | 1 |
| glasgow_revC | 23 | 21 | 21 | 2 |
| lvds_converter_dualclk | 3 | 3 | 3 | 0 |
| Total | 34 | 29 | 28 | 6 |

- StickHub D24, D25 and U1 and Glasgow U14 and U31 have neither resistance.
  No cache hit had only one resistance.
- The five TL072CD parts on the unrouted mixer have θJB of 91.4 °C/W
  and θJC of 88.2 °C/W. IC1, IC2, IC4 and IC5 each have eight pads on the
  board. IC3 starts at x = 39.58 mm. The board starts at x = 89.46 mm.
  All eight IC3 pads are outside the board. The model can change after a move.
- No eligible pad has an explicit exposed-pad marker. On Glasgow U8 the
  footprint name includes `1EP`. The four instances of pin 7 have function
  `GND`. Three are on the mounting face. The solver can use these three
  and the other six pads. The name alone does not select pin 7.

The [probe](probe.cpp) uses the loop's cache merge and the native pad shapes.
It keeps the outline and cutouts. It removes tracks, vias, pours and pads
of other parts for the pad test. The count includes positive finite pad areas
on the mounting face with centres inside the board. The solver independently
checks contact by grid cell. The counts predicted the model for all 34 sources.
The probe supplies a zero-watt source for each thermal reference to inspect
the result. A footprint fallback at zero watts deposits no heat.

Removing θJB or all pads gave 34 footprint fallbacks in each control.
Removing only θJC kept 28 junctions and closed every case path.
All reported rises and heat flows were zero. The controls changed copies
in memory. The cache and boards stayed unchanged.

## What changed on the item 49 mixer?

The test compared `45cd6f567db40713e75d40b4d59ea4ed312948ec` before item 152
with `e71c6f2c886f8202bafbf6ddda65f41feb0473b1`. Both gave the figures below.
HPWL is weighted half-perimeter wirelength in µm. It is a placement estimate.
The hashes are the thermal placement state hashes in decimal.

| Mixer input | Movable of 114 | Saved HPWL | Candidate HPWL | Saved hash | Candidate hash | Courtyard overlaps |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Unrouted | 19 | 3349640 | 2062235 | 15191259598535640238 | 7029646282545117093 | 34 |
| Routed file | 0 | 2076345 | 2076345 | 1354919908304577979 | 1354919908304577979 | 45 |

The routed file is an extra control. Its TL072CD footprints use the library
`multichannel_mixer` instead of `ICs And Semiconductors SMD`. The full cache
key does not match. No rating was transferred by part number alone.

Each run used the missing-part classification, locked the other parts and
used a 600 µm outline margin. It used the board stackup and 50% copper fill
per layer. There was no project rule file, region or current inference,
floorplan or power override. With no movable parts the placer stays off.

The zero-power path matched the item 46 placer for each position, angle,
side and HPWL. The test also ran the full thermal correction separately
on the saved poses. The unrouted file gave the same four junctions as
the pad test. Removing θJB gave none. Removing θJC kept all four without
case nodes. The thermal penalty and peak rise stayed zero. Removing all
part data gave the same scores. Both revisions gave identical hashes and
legality results with the cache and without part data.

**Acceptance stays open.** The unrouted candidate failed placement.
The routed file had no moves and still failed the placer legality check.
The placer checked courtyards. KiCad DRC did not run. No power board with
independently known currents was available for this comparison. The loaded
item 49 comparisons still need legal placements, routing, refill, current
checks and DRC. No route, live fixture or speed test ran.

## Repeat the offline check

Use native Windows, KiCad 10.0.9 demo files and MSVC x64 (19.52.37032 here).
Use an external directory. Extract the cache from the commit above and use
the same probe for both revisions. Set `$src` and `$build` to the source
and matching build paths. Link to the static core. The probe includes the
loop source for coordinate conversions and the earlier private merge function.
The current revision uses `placement_part_thermal_specs`. Do not compile the loop twice.
For the earlier revision add `/DBEFORE` and pass only the two mixer paths.
The earlier check here compiled the three earlier translation units with
their matching headers and reused the unchanged core objects.

```powershell
cl /nologo /EHsc /std:c++20 /utf-8 /MD /DNDEBUG /permissive- `
  "/I$src/include" "/I$src/src" "/I$build/generated" probe.cpp `
  "$build/kr_core.lib" ws2_32.lib advapi32.lib /Fe:probe.exe
$demos = "C:/Program Files/KiCad/10.0/share/kicad/demos"
./probe.exe checked.json "$demos/stickhub/StickHub.kicad_pcb" `
  "$demos/multichannel/multichannel_mixer-unrouted.kicad_pcb" `
  "$demos/multichannel/multichannel_mixer.kicad_pcb" `
  "$src/bench/corpus/krt/glasgow_revC.kicad_pcb" `
  "$src/bench/corpus/krt/lvds_converter_dualclk.kicad_pcb"
```

The raw Git blob IDs of the inputs in command order are
`2152095aa7fb7e3421764ae087f991c6f5dd4ea4`,
`4452caa3bb3b14dfb672fd75e89474b744fb7291`,
`4d2948e3168751e002910233f5d080c0fc6314b7`,
`f501d7f896d9a1dbe4107fd31ec43d133dae037d` and
`d3bb4a7268159868437860ac0f2530fb2b3a2afe`.

Compare standard output with the CSV and diagnostics with the mixer table.
Placement modes 0 to 3 use the cache, remove θJB, remove θJC and remove
all part data, respectively. The earlier revision runs modes 0 and 3.
A zero exit means the controls agreed. It does not certify either placement.
