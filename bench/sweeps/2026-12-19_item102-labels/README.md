# Item 102. Check placement classes against the frozen item 175 labels

19 December 2026. **Keep item 102 open.** The [results](results.md) give each
board, each labelled switch and all 104 disagreements. They test selected
circuit roles. They do not qualify a layout or establish electrical performance.

## Item 47 sample

Use the five boards in `tests/test_region_infer.cpp`. Keep each board in the
split that item 175 assigned to it.

- Calibration (`esp_prog`, `splitflap_driver`) matched 2/19 parts, 1/7 regions
  and 31/56 nets. The ESP regulator U2 was digital instead of power. All 16
  motor board parts had mixed domains. The classifier found all 24 switched
  loads. It also called all 24 logic inputs switches. Both names contain the
  token `PHASE`. It called the latch input digital instead of control.
- Verification (`fb_t2q_human`, `glasgow_revC`, `ulx3s`) matched 13/13 parts,
  7/7 regions and 11/11 nets. All three switch labels are the ULX3S nets
  already in the item 102 development fixtures. The other eight labels are
  negative switch examples. Thus this split has no new positive switch example
  on these five boards.

The earlier fixtures also checked `/CLOCK_IN` on the motor board. Its frozen
role is clock or high speed. The other five negative fixture nets have no
frozen role. Do not add those five to the scores.

## All 29 boards

Calibration matched 34/58 parts, 8/24 regions and 48/78 nets. Verification
matched 49/66 parts, 23/35 regions and 49/54 nets. Of the 104 disagreements,
41 concern parts, 28 concern regions and 35 concern nets. The only differences
from the item 175 disagreement list are the three ULX3S switch nets and the
three corresponding regions. All six now match. The four `fb_t2q` boards
share a design. The two programmer boards also share a circuit.

Compare only labelled anchors. The scorer excludes unknown and ambiguous
roles. It treats missing predictions as misses. A region must contain all
its labelled members in one block of the correct kind, with no labelled
member of another region. A part needs a unique assignment and block evidence.
The switch columns test a binary decision. The net column requires the exact
role. A wrong non-switch role can still give a correct binary decision.

### Check the switch connections

I read the original pads with KiCad 10.0.9 `pcbnew`. The table gives the
connected terminals. The results file gives the classifier evidence.

| Split | Board | Connection | Switch matches |
|---|---|---|---|
| Calibration | pic_programmer | U4.8 (Vsw_8), L1.1, D10.2 (anode) | 0/1 |
| Calibration | flat_hierarchy | U4.8 (Vsw), L1.1, D10.2 (anode) | 1/1 by topology |
| Calibration | orangecrab_ext_pll | U1, U2 and U7 each use D3, D4, E3 and E4 to drive L1.1, L2.1 and L3.1 respectively | 0/3 |
| Verification | rp2350_fpga_eensy_prePlane | U7.7 to L2.1 and U6.48 to L1.2 | 2/2 by net name |
| Verification | ulx3s | U3.3 to L1.1, U4.3 to L2.1 and U5.3 to L3.1 | 3/3 by topology |

The FAN53541 and TLV62569 boards have no switch pin functions on these pads.
The programmer inputs differ in the pin function suffix. The classifier
checks the exact function `VSW`. On `splitflap_driver`, I checked connector
pins 1 to 4 for each of the six channels against the specified TPL7407L
drivers. The 24 control nets connect 74HC595 outputs to those drivers.
Keep switched motor loads separate from converter outputs.

The only two additional verification converter nets have explicit switch
names. They cannot verify unnamed-node inference. No board produced a
bootstrap relation. The labels specify no bootstrap capacitor and driver
pairs, so this result cannot establish bootstrap accuracy. The labels also
give no placement limits. The six measurements still have synthetic tests
only in this check. Obtain independent examples and limits before acceptance.
Do not use these verification results to tune the classifier.

## Repeat the offline check

Use item 102 code at `105b4705aee7b24a1f33bca5500999a21a4ae189` (handoff
`efacb9300103a75e5107ff8889e25889e35b9922` plus main
`45cd6f567db40713e75d40b4d59ea4ed312948ec`). The evidence commit adds only
this record, its helpers and the plan update. The label file has the same
Git blob `396e4ec6bdbd10eae0316fa2e2c22e595bce8d12` at the freeze
`a9afbf8766e44fffd9b8f71647d8dccb119a78a3` and at delivery
`e29e132d3647eb93af1d22b1fcce4eaa8bce951d`. Both branches used the same KRT
tree. The item 102 code predates the freeze. No classifier or label changed.

Use a native x64 Visual Studio 2026 developer shell and a Release build of
`kr_core`. Use Python 3.10 or later. Both the KiCad CLI and the Python module
reported 10.0.9. From the repository root, set the two external paths below.
The commands require the item 175 delivery object in the Git database.
Extract only the scorer and data. No item 175 code goes into the classifier.

```powershell
$build = 'D:/build'
$out = 'D:/check102'
$record = 'bench/sweeps/2026-12-19_item102-labels'
$labels = 'e29e132d3647eb93af1d22b1fcce4eaa8bce951d'
New-Item -ItemType Directory -Force $out
git archive --output="$out/inputs.tar" $labels tools/region_agreement.py bench/region_labels/labels.json
tar -xf "$out/inputs.tar" -C $out
Copy-Item "$out/tools/region_agreement.py","$out/bench/region_labels/labels.json" $out
cl /nologo /std:c++20 /EHsc /O2 /MD /utf-8 /permissive- /Iinclude /I"$build/generated" "$record/infer.cpp" /Fo"$out/infer.obj" /Fe"$out/infer.exe" "$build/Release/kr_core.lib" ws2_32.lib
python "$record/replay.py" "$out/infer.exe" "C:/Program Files/KiCad/10.0/share/kicad/demos" $out "$out/results.md"
git diff --no-index -- "$record/results.md" "$out/results.md"
```

The [reader](infer.cpp) takes only a board path. It reads companion rules
and adds default current and power estimates. It does not place or route.
The [replay](replay.py) checks the hashes of the labels, scorer, boards and
companion files. It requires two byte-identical reports per board before
it applies the frozen scoring function. No speed or DRC claim follows.
