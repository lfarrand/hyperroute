# Item 102. Check bootstrap capacitors on public development boards

19 December 2026. Use the six Antmicro designs from
[item 132](https://github.com/lfarrand/hyperroute/tree/7f4b27e7545a1665fb8010314788f09b36f25c02/bench/corpus/large).
The [source list](https://github.com/lfarrand/hyperroute/blob/7f4b27e7545a1665fb8010314788f09b36f25c02/bench/corpus/large/large-sources.json)
gives the Apache-2.0 licence, source revision and file hashes for each design.
The local item 133 upstream files contained no board for this check.

## Expected connections

I used KiCad 10.0.9 to read pad functions and net membership from the
original boards. I recorded [the connections](expected.tsv) before I ran
the region reader. The pin functions and the circuit identify the capacitor.
A net name alone is insufficient.

- **Direct, 15 cases on five boards.** One capacitor pad shares a net with
  the BOOT or BST pin of a converter. The other pad shares a net with the
  SW pin of the same converter and an inductor. Require the exact capacitor,
  driver, supply net and switch net. Count each capacitor once. A plus sign
  joins two SW pins on the same net.
- **Phase return, six cases on the Jetson board.** Each SiC437A has a
  100 nF capacitor from BOOT pin 23 to PHASE pin 24. The inductor connects
  to SW pins 5 to 9 on a different net. Keep PHASE and SW separate.
- **Series resistor, two cases.** On the LPDDR4 board, U13.18 connects
  through R115 to C191.1. On the DDR4 board, U2.18 connects through R35
  to C35.1. Each resistor is 5.1 ohms. Each capacitor returns to pin 17
  (SW) of its converter. The capacitor and BST do not share a net.

Score only the direct cases. Report the other two groups separately.
Keep all other connections unlabelled. Several converters use the same
circuit. These are development examples. They cannot establish accuracy
on new designs or limits for component placement.

## Results

I recorded the connections in commit `c6261b6a8cfb06759ebd033255e930101c356926`.
The unchanged reader matched all 15 direct cases. It reported no other
bootstrap relation. The two reports for each board were identical.

| Antmicro design | Direct matches | Other circuits with no relation |
|---|---|---|
| Jetson AGX Thor baseboard | No direct case | Six PHASE returns |
| Kintex 410T devboard | 1 of 1 | None |
| LPDDR4 test board | 6 of 6 | One series circuit marked DNP |
| PolarFire SoM | 1 of 1 | None |
| RDIMM DDR4 tester | 5 of 5 | One series circuit |
| RDIMM DDR5 tester | 2 of 2 | None |

For 13 direct cases, the reader used the switch net name. For C215 and
C216 on the DDR5 tester, it used the connection between the inductor and
the switch. The net names are `Net-(C215-Pad2)` and `Net-(C216-Pad2)`.
Each MP8796B has two SW pins on that net. These examples test switch
detection without a switch name. The driver pin functions are available.

The reader gave all six PHASE nets the switch role. The supply check in
[infer_bootstrap_relations](../../../src/region_infer.cpp) requires an
exact pin function or net name after the last slash. Neither `BOOT_23`
nor the six names that end in `_BOOT` meet that test. The reader also
requires a direct connection to the supply. It cannot follow R35 to C35.
KiCad marks U13, R115, C191 and L8 on the LPDDR4 board as do not populate
(DNP). Do not use that circuit to assess detection through a resistor.

Keep item 102 open. This check gives no independent placement limits.
It does not change the 29-board results or test physical boards.

## Repeat the check on Windows

Use the x64 Release [reader](../2026-12-19_item102-labels/infer.cpp)
from `9cc466fe544862c575000eb442e55665c40f0d88`. The [build instructions](../2026-12-19_item102-labels/README.md)
give the cl command. Only the reader and its core library are necessary.
Use a new output folder and the item 132 Git object below. Run these
commands from the repository root.

```powershell
$reader = 'D:/check102/infer.exe'
$out = 'D:/check102/positive'
$source = '7f4b27e7545a1665fb8010314788f09b36f25c02'
$kicad = 'C:/Program Files/KiCad/10.0/bin'
New-Item -ItemType Directory $out
git archive --output="$out/inputs.tar" $source bench/corpus/large
tar -xf "$out/inputs.tar" -C $out
& "$kicad/kicad-cli.exe" version
& "$kicad/python.exe" -B bench/sweeps/2026-12-19_item102-positive/check.py $reader "$out/bench/corpus/large"
```

The CLI and Python module both reported 10.0.9. The [check](check.py)
verifies the hashes, pad connections and DNP flags before inference.
Only the board path goes to the reader. The check compares two reports
per board and prints the switch evidence. It stops if the list of
relations changes. Review a new relation before you assign a label.
