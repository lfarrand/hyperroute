# Item 102. Synthetic bootstrap controls

These small circuits isolate the causes of the missing relations in the
[development check](../2026-12-19_item102-positive/README.md). They do not
change those designs or the item 175 labels.

## Predictions before inference

[The table](expected.tsv) separates design intent from the prediction for
the unchanged reader. Each row is one board. For `yes`, expect exactly
one relation for C1 and U1, with the specified supply and return, in that
order. For `no`, expect no relation. A different tuple, an extra relation
or a duplicate fails the check. For a series connection, the supply in
the design is the driver side of R1. An open path has no relation.

- **Phase.** U1 has a supply pin, a PHASE return and a separate SW output
  to L1. C1 connects the supply to PHASE. Change only the supply pin
  function or only the last part of the supply net name to BOOT. Either
  change should make the reader report C1. A change to the return pin
  function alone should not. With a neutral return name, even PHASE has
  no inductor on its net. Never substitute the SW output for PHASE.
- **Buck.** C1 connects BST to SW. In the series case, put 5.1 ohms
  between BST and C1. Keep the SW net and L1 the same. Expect a missed
  relation with the fitted resistor. In the tap control, move only
  C1 pad 1 back to BST. Leave the far end of R1 open. In the bare case,
  omit L1 from the direct circuit.
- **Do not populate (DNP).** Mark the specified parts with the KiCad
  footprint attribute. Test U1 and C1 separately on known direct paths.
  An absent L1 does not break the C1 connection. Compare the DNP L1
  with the omitted L1 to see if the reader uses its pads for topology.
- **Negative controls.** C1 connects a processor start pin to a GPIO.
  Neither pin supplies a gate driver. Predict one false positive when
  only the GPIO net name changes to MOTOR_PHASE. Move the GPIO to U2
  in the split case. No single part then has both pins.

The evidence column specifies how the reader should classify the return.
`name` and `topology` mean a switch node. `digital` means the default
digital role. These predictions describe the present method. They are
not requirements for a future classifier.

## Results on 19 December 2026

Commit `b10c8749a7afda2ddff371ee32cce754b3aae123` fixed the predictions
before the first run. All 20 reports agreed with the predictions. Each
pair of reports was identical. Against the circuit intent, the reader
found five relations, missed six and gave one false positive. It correctly
reported no relation in eight cases.

| Synthetic controls | Relations reported | Explanation |
|---|---|---|
| Six fitted PHASE cases | `phase_pin`, `phase_leaf` | Each has an exact BOOT input and a named PHASE return. |
| Direct, tap and fitted series | `direct`, `series_tap` | The reader requires C1 and BST on the same net. |
| Direct with L1 marked DNP or omitted | `direct_choke_dnp` | The reader still uses the DNP pads. |
| U1 or C1 marked DNP on four direct paths | None | Each flag excludes the part from the relation. |
| R1 marked DNP or all four parts marked DNP | None | The fitted series circuit also gave no relation. |
| Processor and split controls | `strap_phase` | This is a false positive. |

[Region inference](../../../src/region_infer.cpp) applies two separate
tests. First, the return must have the switch role. The name
`/A/CH_PHASE` is sufficient. With the neutral name `N2`, neither
`PHASE_24` nor `PHASE` is sufficient without an inductor on that net.
The inductor on `OUT_SW` cannot supply that evidence.

Second, `infer_bootstrap_relations` accepts BOOT, BST, VBST or VBOOT
as a complete pin function or a complete net name after the last slash.
It ignores letter case. Neither `BOOT_23` nor `CH_BOOT` passes. Changing
only `PHASE_24` to `PHASE` leaves that failure in place. These controls
explain the six development cases with named PHASE returns.

The reader compares net names at the two capacitor pads with two nets
on the same driver. It does not trace a path through R1. The tap and
series controls differ only at C1 pad 1. This explains the fitted series
miss. The open series path cannot show whether the reader checks the
resistor flag. The DNP tests on direct paths isolate the U1 and C1
checks. The L1 result shows that the topology test can use an unfitted
part. Do not infer the assembly state from a relation.

The processor control shows why the switch role alone is weak evidence.
The reader accepts a GPIO on `MOTOR_PHASE` and a BOOT start pin on
the same processor. The split control removes the relation. These
synthetic cases test specific causes. They give no estimate of accuracy
on independent designs, no placement limits and no physical validation.
Item 102 stays open.

## Repeat on Windows

Use the x64 Release [reader](../2026-12-19_item102-labels/infer.cpp)
and its [build instructions](../2026-12-19_item102-labels/README.md).
The reader and core sources at `9cc466fe` and `a5fcf164` are identical.
Run from the repository root. Set `$reader` to the built executable.

```powershell
$reader = 'D:/check102/infer.exe'
$kicad = 'C:/Program Files/KiCad/10.0/bin'
& "$kicad/kicad-cli.exe" version
& "$kicad/python.exe" -B bench/sweeps/2026-12-19_item102-phase/check.py $reader
```

The CLI and Python module both reported 10.0.9. The [check](check.py)
verifies the table hash. It writes one synthetic board at a time in a
temporary folder. KiCad reads back the pad numbers, nets, pin functions,
part values and DNP flags before inference. The reader receives only
the board path. The check compares both reports byte for byte and checks
the return role, evidence and full relation list. A changed prediction
stops the check. Review the circuit intent before you accept a change.
