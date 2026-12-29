"""Isolated synthetic experiment, outside the reviewed mixed-corpus workflow."""
import json
from pathlib import Path
import os
import ai_dpo_synthetic as gen
from bases import ROOT, sha

SPLITS = {
    "train": ["rc_low", "rc_high", "rc_band", "rlc_low", "rlc_high", "rlc_band",
              "inverting", "noninverting", "feedback"],
    "valid": ["ldo", "impedance"],
    "sealed_holdout": ["loaded_divider", "buck", "boost", "kelvin", "clamp", "clearance"]
}


def build():
    assert sorted(sum(SPLITS.values(), [])) == sorted(gen.FAMILIES)
    folder = ROOT / "circuits"
    folder.mkdir(exist_ok=True)
    result = dict(native_checks=0, generator=sha(Path(gen.__file__)),
                  router=sha(Path(os.environ["KR_ROUTER"])), splits={})
    seen, parameters = set(), {}
    for part, families in SPLITS.items():
        rows = []
        for family in families:
            seed = 1234
            for i in range(8 if part == "train" else 6):
                while True:
                    row = gen.circuit(family, seed, bool(i % 2))
                    seed += 1
                    if row["prompt"] not in seen:
                        break
                assert row["license"] == "Apache-2.0" and row["source_kind"] == "synthetic_verified"
                assert parameters.setdefault(gen._parameters(row["parameters"]), part) == part
                seen.add(row["prompt"])
                result["native_checks"] += int(bool(row["native"]))
                rows.append(row)
        path = folder / (part + ".jsonl")
        data = gen._lines(rows)
        if path.exists():
            assert data == path.read_bytes()
        else:
            path.write_bytes(data)
        result["splits"][part] = dict(families=families, n=len(rows), sha256=sha(path))
    print(result)
    (folder / "audit.json").write_text(json.dumps(result))


if __name__ == "__main__":
    build()
