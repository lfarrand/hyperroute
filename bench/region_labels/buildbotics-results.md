# Buildbotics motor verification, 19 December 2026

**The item 96 control trial did not activate. Keep motor qualification open.**
The production classifier already separated the four power groups by sheet.
The trial found zero paths. The two complete JSON reports were equal, including
the placement rules. Neither report identified a motor output as a switching node.

| Check | Production | Control trial |
|---|---:|---:|
| Part domain | 33/33 | 33/33 |
| Exact group of labelled parts | 4/5 | 4/5 |
| Net role | 4/28 | 4/28 |
| Control nets only | 4/12 | 4/12 |
| Motor outputs only | 0/16 | 0/16 |

Use the [frozen scoring rules](README.md) for both reports. The last two rows
divide the 28 nets by role. Keep this design separate from the 29-board split.
The part score exceeds the proposed 90% target on these selected parts.
The original verification score stays at 49/66 parts.

## Why the trial did not transfer

The [unchanged path check](https://github.com/lfarrand/hyperroute/blob/1a811032aa264425994ff455efb4684d3604dc61/tests/motor_trial.hpp#L27-L74)
rejects duplicate references before it looks for a motor. Four mounting holes
share `REF**`. The probe supplies no floorplan hints. No path reaches the input
rename step. The probe omits the optional load groups and combined trial.

The circuit also differs from the calibration design. The check requires a
five-pad `Motor` connector with +12 V on pin 5, a TPL7407L and a 74HC595.
Here each 43045-0402 connector has four pins. A DRV8711DCP controls external
MOSFETs. Each output connects the driver, a MOSFET pair and the connector.
It has three parts instead of the two that the path check requires.
We kept all references, labels, rules and thresholds unchanged.

## All disagreements

There are no part errors. Each of the four `MotorDriver0` to `MotorDriver3`
sheets forms one power group. All six labelled parts in each group match.
Each group has 24 parts. The score ignores the 18 other parts in each group.

**One group error.** The expected digital group contains U3 and U17 through U24.
The report puts U3 in `Microprocessor`. It puts the eight buffers in eight
separate digital groups. In order from U17 to U24, the sheet names are
`3to5_3`, `3to5_4`, `3to5_5`, `3to5_6`, `3to5_7`, `3to5_8`, `3to5_9` and
`3to5_10`. The domain matches for each part. The nine groups fail the
single-group check.

**24 net errors.** Both reports give every net below the role `digital_signal`
with the evidence `default digital signal`. The first two nets in each row
need `control_or_enable`. The last four need `switching_node`.

| Channel | STEP and DIR | Outputs in connector pin order |
|---|---|---|
| 0 | `/Microprocessor/step_0`, `/Microprocessor/dir_0` | `Net-(Q1A-S1)`, `Net-(Q2A-D1)`, `Net-(Q3A-S1)`, `Net-(Q4A-D1)` |
| 1 | `/Microprocessor/step_1`, `/Microprocessor/dir_1` | `Net-(Q12A-S1)`, `Net-(Q14A-D1)`, `Net-(Q11A-S1)`, `Net-(Q13A-D1)` |
| 2 | `/Microprocessor/step_2`, `/Microprocessor/dir_2` | `Net-(Q16A-S1)`, `Net-(Q18A-D1)`, `Net-(Q15A-S1)`, `Net-(Q17A-D1)` |
| 3 | `/Microprocessor/step_3`, `/Microprocessor/dir_3` | `Net-(Q20A-S1)`, `Net-(Q22A-D1)`, `Net-(Q19A-S1)`, `Net-(Q21A-D1)` |

The four `/Microprocessor/cs_0` through `/Microprocessor/cs_3` nets match.
The [control tokens](https://github.com/lfarrand/hyperroute/blob/1a811032aa264425994ff455efb4684d3604dc61/src/region_infer.cpp#L453-L466)
include CS. They omit STEP and DIR. The [switching node check](https://github.com/lfarrand/hyperroute/blob/1a811032aa264425994ff455efb4684d3604dc61/src/region_infer.cpp#L672-L700)
requires an inductor. No inductor connects to these output nets.

## Uncertainty and limits

- The source has zero unknown and zero ambiguous labels. No labelled part,
  group or net was unclassified. Count the 24 default roles as errors.
- Of 305 parts and 243 nets, 272 parts and 215 nets have no label.
  Only the four mounting holes have no region evidence. They have no label.
- Each motor group has a power ratio of 0.6742 and a digital ratio of 0.3258.
  The latter is 0.0242 below the [mixed threshold](https://github.com/lfarrand/hyperroute/blob/1a811032aa264425994ff455efb4684d3604dc61/src/region_infer.cpp#L2229-L2232).
  These ratios give the relative evidence for a domain. They do not give
  the probability of a correct prediction.
- The four channels repeat one circuit. They give one independent design.
  They cannot establish accuracy on unseen designs or on shared drivers.
  An independent case that activates the frozen rule is still necessary.
  This offline check gives no routing, placement or hardware validation.

## Evidence and replay

Use the [labels](buildbotics.json) and scorer from
`d9fc1ed58724ead6e05f9aa2df2a96395fcc809c`. We checked the pad connections
again before scoring. All 16 outputs, both gate paths per output and all 12
controls matched. The probe received only the board path. We used labels only for scoring
and to check the input.

Use the `buildbotics-controller` PCB and project from the
[Zap25 manifest](https://github.com/Koppar-AI/autorouter-bench/blob/ac4b16dadfe6750e19af892acbb10242c1d2c8e9/boards/manifest-zap25.json)
(Buildbotics LLC, CERN-OHL-S-2.0). Both files matched the
[published SHA-256 values](https://github.com/Koppar-AI/autorouter-bench/blob/ac4b16dadfe6750e19af892acbb10242c1d2c8e9/boards/checksums.json).
Keep both files in an empty external folder. Use no custom rule file.

On native Windows, build only the [standalone probe](https://github.com/lfarrand/hyperroute/blob/1a811032aa264425994ff455efb4684d3604dc61/bench/sweeps/2026-12-19_item96-solver-accuracy/README.md#repeat-the-offline-check)
at `1a811032aa264425994ff455efb4684d3604dc61`. Use the source list and
`cl` command there. Stop before the split runs. We used Visual Studio 2026
x64, Python 3.15.3 and the native reader. KiCad CLI and pcbnew reported 10.0.9.

Put `motor_probe.exe` beside the two files. Extract `tools` and
`bench/region_labels` there with `git archive` at the label commit.
Run this Python code in that folder. Each run gave the same raw SHA-256,
`550e343ebf94c336b5777e2b7ceb2deddad6160b214d4f9833b2483adcfe2003`.

```python
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

def checked(path, expected):
    data = Path(path).read_bytes()
    if sha256(data).hexdigest() != expected:
        raise ValueError(f"Wrong SHA-256 for {path}")
    return data

labels = checked("bench/region_labels/buildbotics.json",
                 "a3dfec30c4066331d88938947f7de6fe1166e8ac20d7170c3153504af2a1afcc")
checked("tools/region_agreement.py",
        "c80f14dcb048ef81cdad2da4856adde561253a6a159c8dba2e7aa70ad32c56d9")
sys.path.insert(0, str(Path("tools").resolve()))
from region_agreement import score

case = json.loads(labels)
pcb = Path("BuildboticsController.kicad_pcb")
checked(pcb, case["source"]["sha256"])
checked(pcb.with_suffix(".kicad_pro"),
        "6dd508f57b0c30c4292c3c54513029ec2f0f4b0f4e6c09f52f5b653c35a91c8e")
if pcb.with_suffix(".kicad_dru").exists():
    raise ValueError("Unexpected custom rules")
cmd = [Path("motor_probe.exe").resolve(), pcb.resolve()]
raw = subprocess.check_output(cmd)
if raw != subprocess.check_output(cmd):
    raise ValueError("The reports differ between runs")
print(sha256(raw).hexdigest())
reports = json.loads(raw)
if set(reports) != {"baseline", "controls"} or reports["baseline"] != reports["controls"]:
    raise ValueError("The path or report result changed")
for arm, report in reports.items():
    counts, misses = score(case, report)
    print(arm, dict(counts))
    print(*misses, sep="\n")
```
