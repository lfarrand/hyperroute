# SPDX-License-Identifier: AGPL-3.0-or-later
"""Re-adjudicate the four saved arms of run 45246251063, without routing or importing sessions."""
import argparse
import json
from pathlib import Path
import subprocess

import pcbnew
from matched_native import evaluate, read, save
from native_contacts import classify, sha

RUN = "45246251063"
WORKFLOW = "af2cb6cb45669fcd22b49aa8f6d4ac09cfea4504"
MAIN = "5e8046bb4e5b0f4e67953258a3aa6b5fac5d1c3b"
PR100 = "bd89113bc375017f583d52527646d4d97a4b0837"
PR98 = "5d0fa82445ba9305a84554a79d1d2d0a1fcc6e86"
TREES = {"main": "ce862b714f264751380ea3796f2c4f5a0173ea0a", "alias": "b4590390c7220590faf1f1a3f5ab906cf4d50d34",
         "candidate": "4c6d77dde4837675fc6f730e4e508c518e06f85a", "integrated": "be4fb6de0108e824cc90a55e93dca9f33d09ce42"}


def replay_arm(root, side):
    folder = root / ("pr100-conditional-land-" + side)
    receipt = {"workflow-run": RUN, "workflow-commit": WORKFLOW, "scorer-commit": PR100, "tested-tree": TREES[side],
               "checkout": MAIN if side in ("main", "alias") else PR100}
    if side in ("alias", "integrated"):
        receipt["integrated-source"] = PR98
    elif (folder / "integrated-source.txt").exists():
        raise ValueError(f"{side}: unexpected integration receipt")
    for key, expected in receipt.items():
        if (folder / (key + ".txt")).read_text().strip() != expected:
            raise ValueError(f"{side}: wrong {key} receipt")
    boards = {}
    for name in ("ulx3s", "esp_prog"):
        out = folder / name
        old = read(out / "result.json")
        row = read(out / "round-trip.json")
        expected_samples = {"original", "reimport-1", "reimport-2"} if name == "ulx3s" else {"original"}
        if set(old["samples"]) != expected_samples or old["side"] != side or old["kicad"] != pcbnew.Version():
            raise ValueError(f"{side}/{name}: unexpected sample set, arm or KiCad version")
        if sha(Path("bench/corpus/krt") / (name + ".kicad_pcb")) != old["board_sha256"]:
            raise ValueError(f"{side}/{name}: wrong source board")
        if read(out / (name + ".route.json")) != row["router"]:
            raise ValueError(f"{side}/{name}: route file disagrees with round-trip receipt")
        result = evaluate(name, side, out, row, saved=old)
        for k in ("board", "side", "ses_sha256", "dsn_sha256", "router_routed", "router_total", "expansions"):
            if result[k] != old[k]:
                raise ValueError(f"{side}/{name}: archived {k} differs")
        boards[name] = dict(result, original_result_sha256=sha(out / "result.json"),
                            round_trip_sha256=sha(out / "round-trip.json"), exe_sha256=old["exe_sha256"])
    return dict(receipt=receipt, boards=boards)


def compare_arms(base, target):
    controls = {k: v["snapshot"] for k, v in base["samples"].items()}
    samples = {k: classify(v["snapshot"], controls) for k, v in target["samples"].items()}
    return dict(native_routed_delta=target["samples"]["original"]["score"]["routed"] -
                                    base["samples"]["original"]["score"]["routed"],
                router_routed_delta=target["router_routed"] - base["router_routed"],
                expansion_delta=target["expansions"] - base["expansions"],
                same_ses=target["ses_sha256"] == base["ses_sha256"], samples=samples)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if pcbnew.Version() != "10.0.8":
        raise ValueError("KiCad 10.0.8 required")
    arms = {side: replay_arm(args.artifacts, side) for side in TREES}
    reasons = [f"{side}/{name}: {reason}" for side, arm in arms.items()
               for name, result in arm["boards"].items() for reason in result["review"]]
    contrasts = {}
    for left, right in (("main", "candidate"), ("alias", "integrated"), ("main", "alias"), ("candidate", "integrated")):
        label = left + "_to_" + right
        contrasts[label] = {}
        for name, target in arms[right]["boards"].items():
            diff = compare_arms(arms[left]["boards"][name], target)
            contrasts[label][name] = diff
            if diff["native_routed_delta"] < 0 or diff["router_routed_delta"] < 0:
                reasons.append(f"{label}/{name}: connectivity fell")
            for sample, comparison in diff["samples"].items():
                reasons.extend(f"{label}/{name}/{sample}: {reason}" for reason in comparison["review"])
    scorer = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    save(args.output, dict(source_run=RUN, original_workflow=WORKFLOW, scorer_commit=scorer, kicad=pcbnew.Version(),
                           arms=arms, contrasts=contrasts, review=reasons))
    for side, arm in arms.items():
        for name, board in arm["boards"].items():
            score = board["samples"]["original"]["score"]
            print(f"{side} {name}: KiCad {score['routed']}/{score['connections']}, "
                  f"router {board['router_routed']}/{board['router_total']}, expansions {board['expansions']}, "
                  f"DRC review {board['review']}")
    print(json.dumps(reasons, indent=2))
    return int(bool(reasons))


if __name__ == "__main__":
    raise SystemExit(main())
