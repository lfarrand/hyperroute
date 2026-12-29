# Item 589. Offline Core ML check on an M1 Max

On 29 December 2026, both synthetic projects matched the portable CPU control in
all eight configurations. All 32 answers passed verification. There were zero
refusals on the original model. Each project kept its own resistor references.
The project and library files, session hashes and reference verdicts stayed unchanged.

## Host and scope

- MacBookPro18,2, Apple M1 Max, arm64, 8 performance and 2 efficiency cores, 64 GiB.
  macOS 27.3.1 (26C91), Darwin 27.3.0. Command Line Tools, macOS SDK 26.2
  (25C56), Apple clang 17.0.0. Full Xcode was absent.
- Base commit `2aabd609fec1310cdcc5c96ef9829025c93110ea` with the helper changes
  in this branch. [Results](results.json) include source hashes, package versions,
  per-process peak resident bytes, model pins and artifact digests.
- The Mac was in use on AC power with power mode 0. This was a functional check.
  Decision 48 does not permit a Core ML speed claim.
- The test used the item 587 trigram model and synthetic divider projects B and C.
  The session and route report are fixture files. No board was routed.
  Native checks on macOS 15 and 26 remain open. The deployment target was macOS 15.

## Measurements

Each project converted the same weights to two `mlprogram` packages and compiled
each package to a private `.mlmodelc` directory. The input and output were
float32 tensors of shape [1, 15] and [1, 14]. Each prediction process checked
the compiled digest, then decoded the prompts without and with an example.
The comparison checked each answer against the verified CPU answer.

| Weights | Requested units | Package bytes | Compiled bytes | Peak prediction RSS, B / C (bytes) | Verified, B + C |
|---|---|---:|---:|---:|---:|
| float32 | CPU_ONLY | 2616 | 2473 | 105234432 / 105431040 | 4/4 |
| float32 | CPU_AND_GPU | 2616 | 2473 | 106201088 / 105955328 | 4/4 |
| float32 | CPU_AND_NE | 2616 | 2473 | 107249664 / 106823680 | 4/4 |
| float32 | ALL | 2616 | 2473 | 108314624 / 108134400 | 4/4 |
| float16 | CPU_ONLY | 2562 | 2414 | 105332736 / 105676800 | 4/4 |
| float16 | CPU_AND_GPU | 2562 | 2414 | 106741760 / 106545152 | 4/4 |
| float16 | CPU_AND_NE | 2562 | 2414 | 107429888 / 107511808 | 4/4 |
| float16 | ALL | 2562 | 2414 | 108167168 / 108544000 | 4/4 |

RSS includes the interpreter and libraries. Sizes sum file bytes. Independent
builds had different digests. Each run used the digest from its own compilation.
In the JSON, each row uses the build for its weight precision and the compute
plan named by `compute_plan_id`. All three matrices returned the same plans.

Core ML listed the CPU, GPU and Neural Engine as available. The plan preferred
the CPU for every linear and cast operation. It listed Neural Engine support
only for the float16 linear operation with `CPU_AND_NE` or `ALL`. Placement of
constants was unknown. Actual execution devices remain unknown without a trace.

## Offline and failure checks

The default Python 3.15.3 lacked coremltools. The initial offline install found
no cached wheel. Setup downloaded wheels into an isolated Python 3.12.14
environment before validation. No runtime dependency changed.

The parent and children ran under a macOS sandbox that denied network access.
Each helper used a fresh interpreter. The two comparisons ran concurrently with
separate temporary folders and no prebuilt model. System caches were left intact.
The Python audit counts were zero. The unified log showed zero network denials
with the sandbox tag during capture. A separate file denial confirmed that the
log recorded tags. These checks cover the sandboxed processes. They cannot
attribute work by independent system services.

- The default interpreter reported the missing package. Blocking the native
  binding alone left the Python wrappers callable. The original probe reported
  availability. The new probe rejected the missing native device support.
- Changing one bit in the compiled float32 weights caused `Corrupt compiled cache`
  before prediction.
- A separate negative control used counts 2049 and 2048 for competing tokens.
  All four float32 rows kept both answers. Each float16 row lost one answer
  after rounding. The comparison returned `unknown`, kept the evidence and
  released neither answer. These eight rows are separate from the table.
- The unsupported operation test injects a converter error. The original
  model had no unsupported operation on this host.

## Repeat the check

Run from the repository root. Install the wheels once before the offline run.
Use the versions in [results.json](results.json) to reproduce the environment.

```sh
uv venv --python 3.12 ../item-589-venv
uv pip install --python ../item-589-venv/bin/python --only-binary :all: \
  coremltools==8.3.0 numpy==1.26.4
profile='(version 1)(allow default)(deny network* (with message "item589-coreml-m1max"))'
KR_REQUIRE_COREML=1 sandbox-exec -p "$profile" ../item-589-venv/bin/python3 \
  -m unittest tests/python/test_local_circuit_coreml.py
/usr/bin/log show --last 5m --style compact --predicate \
  'subsystem == "com.apple.sandbox.reporting" AND eventMessage CONTAINS "item589-coreml-m1max"'
```

<details>
<summary>Capture both concurrent project reports before grouping identical plans</summary>

```sh
sandbox-exec -p "$profile" ../item-589-venv/bin/python3 -B - <<'PY'
import json, sys
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, "tests/python")
from test_local_circuit_coreml import Comparison, ml, snapshot, cm, divider, write_project

test = Comparison()
test.setUp()
case = test.case

def run(project, reader, selection, other):
    def authority():
        return dict(route_hashes={p.name: ml.cpu._digest(p.read_bytes())
                                  for p in project.glob("default.*")},
                    verdicts=json.loads((project / "facts.json").read_bytes())["checks"])

    before = snapshot(project, case.library)
    initial = authority()
    control = ml.cpu.explain_selection(reader, *selection, model=case.model)
    report = ml.compare(reader, *selection, model=case.model, authoritative=authority)
    assert report["status"] == "verified", report.get("reason", report["host"])
    assert len(report["variants"]) == 8
    assert all(report[a] == control[a] for a in ml.ARMS)
    assert report["with_example"]["facts"]["divider"]["upper"] == selection[2][0]
    assert other not in str(report)
    assert before == snapshot(project, case.library) and initial == authority()
    assert report["authority_sha256"] == ml.cpu._digest(ml._json(initial))
    return dict(project=project.name, authority=initial, files_unchanged=True,
                cpu_answer_sha256={a: ml.cpu._digest(ml._json(control[a])) for a in ml.ARMS},
                **{k: report[k] for k in ("status", "host", "authority_sha256",
                                          "control_verified", "variants")})

try:
    second = case.b.parent / "C"
    write_project(second, divider("R40", "R41", "U3", "high", "tap", "low"))
    reader = cm.CircuitMemory(case.library, second, allow_read=["lab"])
    with ThreadPoolExecutor(2) as pool:
        b = pool.submit(run, case.b, case.reader, case.selection, "R40")
        c = pool.submit(run, second, reader, ("facts.json", "design.sch", ["R40", "R41"]), "R99")
        print(json.dumps([b.result(), c.result()], indent=2))
finally:
    test.doCleanups()
PY
```

</details>
