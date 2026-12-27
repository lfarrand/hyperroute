# Public power boards (item 255)

These three motor controllers form the `power-boards` series.
The original copper is the reference for each board.
The series is separate from the 29 boards in the regression checks.

## Source and license notice

[mjbots/moteus at 5d9c6693123a68a71894b2b1acdaa12868313307](https://github.com/mjbots/moteus/tree/5d9c6693123a68a71894b2b1acdaa12868313307)
supplies all three designs.
The [license statement](https://github.com/mjbots/moteus/blob/5d9c6693123a68a71894b2b1acdaa12868313307/README.md#license)
applies to all files unless the source specifies a different license.
We found no exception for these files.
The [Apache License 2.0](LICENSE) applies to the board and project files.
mjbots Robotic Systems LLC owns the “mjbots” and “moteus” trademarks.

We copied the files without changes and kept the source paths.
The [manifest](corpus.json) gives the SHA-256 of each board, project and license file.
No project contains a custom rule file or a custom creepage constraint.
The format column gives the KiCad file version from the board header.

| Board | Project | Format | Copper layers | Zones with nets |
|---|---|---|---:|---:|
| [c1](hw/c1/moteus_c1.kicad_pcb) | [c1](hw/c1/moteus_c1.kicad_pro) | 20221018 | 4 | 51 |
| [r5](hw/r5/moteus_r5.kicad_pcb) | [r5](hw/r5/moteus_r5.kicad_pro) | 20241229 | 4 | 82 |
| [x1](hw/x1/moteus_x1.kicad_pcb) | [x1](hw/x1/moteus_x1.kicad_pro) | 20240108 | 6 | 101 |

## Electrical limits from the designer

The [specifications](https://github.com/mjbots/moteus/blob/5d9c6693123a68a71894b2b1acdaa12868313307/README.md#specifications)
give the values below for the original designs.
The three current columns give phase current.
Do not use these values as proof that a new route can carry the load.

| Board | Input | Peak electrical power | Uncooled | Cooled | Peak |
|---|---|---|---:|---:|---:|
| c1 | 10–51 V | 250 W at 28 V | 5 A | 14 A | 20 A |
| r5 | 10–34 V | 600 W at 26 V | 15 A | 42 A | 100 A |
| x1 | 10–54 V | 1000 W at 36 V | 25 A | 62 A | 120 A |

## Original copper

KiCad 10.0.9 checked the saved copper without a zone refill on 26 December 2026.
The manifest gives the counts for each DRC category.
The active counts exclude the two columns for exclusions.
The library warnings depend on the local footprint libraries.

| Board | Active errors | Active warnings | Excluded errors | Excluded warnings | Open connections |
|---|---:|---:|---:|---:|---:|
| c1 | 18 | 40 | 0 | 0 | 0 |
| r5 | 5 | 35 | 59 | 2 | 0 |
| x1 | 3 | 45 | 5 | 0 | 0 |

The read-only HyperRoute audit at `8df7a18c` returned `drc-failed` (exit code 3) on each original board.
Its verdict gave 70 violations on c1, 52 on r5 and 214 on x1.
These counts use the internal checks of HyperRoute.
The audit did not check impedance or the distance from copper to a V-cut.
The input and output hashes were equal on each board.

## First record

The [first record](../../history/power-boards/0001_2026-12-26_item-255-public-power-boards_8df7a18.json) uses one worker on Lee's PC.
The PC was in use. Do not use these times to compare speed.
The `parallel` column gives the percentage of negotiation expansions in batches of several nets.
It does not measure the effect of more threads on speed.

Two runs gave the same session bytes, expansion counts, via counts and KiCad scores.
The native audit returned `incomplete` (exit code 2) on each routed copy.
KiCad found no new DRC errors after a zone refill.
The stripped and routed copies each had four active errors on c1, three on r5 and two on x1.

| Board | KiCad connections | Expansions | Session SHA-256 |
|---|---:|---:|---|
| c1 | 110/220 | 20,711,635 | `3f480bce4491ced30efa065c732d8c58db6efa245f36284b8f650d9027f24bef` |
| r5 | 108/214 | 24,772,273 | `37c744023332a06f0f0fbb25c63140c956ab2de2f0f525feaf9856915958964e` |
| x1 | 132/263 | 34,719,419 | `53fe85a80e2ad8ff2edac378ddaeb469d08f7e7c1055fa5626bc00e68682d58f` |

## Procedure

Use KiCad 10.0.9 and its Python module.
Start in the repository root.
Check the manifest before you run the router.
Use a copy for the original DRC and audit so that KiCad can write local preferences.

```sh
python3 tools/corpus.py show bench/corpus/power
work=$(mktemp -d)
cp -R bench/corpus/power "$work/power"
for board in "$work"/power/hw/*/*.kicad_pcb; do
    kicad-cli pcb drc --format json --severity-all -o "$board.drc.json" "$board"
    build/hyperroute --pcb-in "$board" --audit-json "$board.audit.json"
done
python3 tools/bench.py --boards "$work/power" --router build/hyperroute \
    --out "$work/routes" --json "$work/run.json" -- --threads 1
```

The benchmark removes tracks and vias from a copy.
It keeps the pours and skips their nets during routing.
It uses the rules of each project.
KiCad refills the zones on the stripped copy and on the routed copy.
The count of new errors compares these two copies.
The designer comparison uses the original copper.
