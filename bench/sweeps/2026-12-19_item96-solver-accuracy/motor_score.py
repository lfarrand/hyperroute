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
        raise ValueError(f"Item 175 hash mismatch: {path}")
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
    parser.add_argument("split", choices=("calibration", "verification", "fixture"))
    args = parser.parse_args()
    cases = json.loads(frozen(args.frozen / "bench/region_labels/labels.json",
                              "654710cdfd350ba5c8cf78a18477d92587711657f8dcfb85d764fd50143ee3e1"))
    tools = args.frozen / "tools"
    frozen(tools / "region_agreement.py", "c80f14dcb048ef81cdad2da4856adde561253a6a159c8dba2e7aa70ad32c56d9")
    sys.path.insert(0, str(tools))
    from region_agreement import score

    if args.split == "fixture":
        labels = args.frozen / "bench/region_labels"
        case = json.loads(frozen(labels / "motor_hbridge.json",
                                 "95fff82a8524b7054d6baab4459b95e98ebed8c7f9d78f13781f2b03be722dc9"))
        board = labels / Path(case["file"]).name
        frozen(board, "ad0b6e96efaa2c61546c286fd2b35a625be3f45d7d692004b51ade484a3ed446")
        result = json.loads(subprocess.check_output([args.probe.resolve(), board, "--fixture-inputs"]))
        if result.get("paths") or result["controls"] != result["baseline"]:
            raise ValueError("The four-phase detector changed the independent fixture")
        inputs = {net for channel in case["channels"].values() for net in channel["controls"]}
        roles = {n["name"]: n["role"] for n in result["baseline"]["nets"]}
        roles.update(dict.fromkeys(inputs, "control_or_enable"))
        if roles != {n["name"]: n["role"] for n in result["fixture"]["nets"]}:
            raise ValueError("Unexpected change to fixture net roles")
        print("fixture   parts regions nets")
        for arm, expected in (("baseline", "13/13 3/3 8/14"), ("controls", "13/13 3/3 8/14"),
                              ("fixture", "13/13 3/3 11/14")):
            counts, errors = score(case, result[arm])
            print(board.name, arm, fractions(counts))
            if fractions(counts) != expected:
                raise ValueError(f"{arm}: {errors}")
            if arm == "fixture":
                for error in errors:
                    print(" ", error)
        return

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
