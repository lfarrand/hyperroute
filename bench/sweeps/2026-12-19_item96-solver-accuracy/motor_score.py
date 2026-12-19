#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Score a standalone item 96 experiment with item 175's frozen anchors and scorer."""

import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]


def frozen(path, digest):
    data = path.read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f"Expected item 175 at e29e132d: {path}")
    return data


def check_paths(case, paths):
    expected = []
    for channel, (plug, *drivers) in case.get("channels", {}).items():
        for pin, driver in enumerate(drivers, 1):
            suffix = channel + "_PHASE_" + "ABCD"[pin - 1]
            expected.append([plug, pin, driver, "/MOTOR_" + suffix, "/OUT_" + suffix])
    if sorted(paths) != sorted(expected):
        raise ValueError(f"Motor path mismatch: {case['file']}: {paths}")


def fractions(counts):
    return " ".join(f"{counts[key + '_ok']}/{counts[key]}" for key in ("part", "region", "net"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("probe", type=Path)
    parser.add_argument("frozen", type=Path)
    parser.add_argument("demos", type=Path)
    parser.add_argument("split", choices=("calibration", "verification"))
    args = parser.parse_args()
    cases = json.loads(frozen(args.frozen / "bench/region_labels/labels.json",
                              "654710cdfd350ba5c8cf78a18477d92587711657f8dcfb85d764fd50143ee3e1"))
    tools = args.frozen / "tools"
    frozen(tools / "region_agreement.py", "c80f14dcb048ef81cdad2da4856adde561253a6a159c8dba2e7aa70ad32c56d9")
    sys.path.insert(0, str(tools))
    from region_agreement import score

    roots = {"demos": args.demos, "krt": ROOT / "bench/corpus/krt"}
    totals = {arm: Counter() for arm in ("baseline", "controls", "groups", "both")}
    print(args.split, "  parts regions nets")
    for case in cases:
        if case["split"] != args.split:
            continue
        suite, name = case["file"].split("/", 1)
        # Only the board goes to the probe. The labels stay in this process.
        data = subprocess.check_output([args.probe.resolve(), roots[suite] / name])
        result = json.loads(data)
        paths = result.get("paths", [])
        check_paths(case, paths)
        base_nets = result["baseline"]["nets"]
        controls = {p[3] for p in paths}
        trial_nets = result["controls"]["nets"]
        if [n["name"] for n in trial_nets] != [n["name"] for n in base_nets]:
            raise ValueError(f"Trial changed the net order: {name}")
        for old, new in zip(base_nets, trial_nets):
            role = "control_or_enable" if old["name"] in controls else old["role"]
            if new["role"] != role:
                raise ValueError(f"Unexpected role: {name} {new['name']}")
        if not paths and result["baseline"] != result["controls"]:
            raise ValueError(f"Unexplained change: {name}")
        if not paths:
            result["groups"] = result["baseline"]
            result["both"] = result["controls"]
        for arm, total in totals.items():
            counts, errors = score(case, result[arm])
            total.update(counts)
            if paths or arm == "baseline":
                print(name, arm, fractions(counts))
            if paths and arm == "controls":
                print("matched paths", len(paths))
                for plug, pin, driver, control, output in sorted(paths):
                    print(" ", plug, pin, driver, control, output)
                for error in errors:
                    print(" ", error)
    for arm, total in totals.items():
        print("total", arm, fractions(total))


if __name__ == "__main__":
    main()
