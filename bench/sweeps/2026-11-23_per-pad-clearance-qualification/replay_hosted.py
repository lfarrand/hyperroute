# SPDX-License-Identifier: AGPL-3.0-or-later
"""Re-adjudicate the four saved arms of run 45246251063, without routing or importing sessions."""
import argparse
from pathlib import Path
import subprocess

import pcbnew
from matched_native import evaluate, read
from native_inputs import EvidenceMismatch
from retrieve_hosted import RUN, WORKFLOW
from replay_status import problem, publish
from native_contacts import classify, sha

MAIN = "5e8046bb4e5b0f4e67953258a3aa6b5fac5d1c3b"
PR100 = "bd89113bc375017f583d52527646d4d97a4b0837"
PR98 = "5d0fa82445ba9305a84554a79d1d2d0a1fcc6e86"
TREES = {"main": "ce862b714f264751380ea3796f2c4f5a0173ea0a", "alias": "b4590390c7220590faf1f1a3f5ab906cf4d50d34",
         "candidate": "4c6d77dde4837675fc6f730e4e508c518e06f85a", "integrated": "be4fb6de0108e824cc90a55e93dca9f33d09ce42"}
# GitHub artifact IDs and ZIP digests for this single, immutable source run.
ARCHIVES = {
    "main": (14855704247, "sha256:2edf3de2f434dd8f21eed73ca63c5f81efae36879f1f812c8e159268d1cc5514"),
    "alias": (14857109865, "sha256:a7fbb127d111258c09cb5fc522ddea1a16964632d4c6e99efade75889cc449d9"),
    "candidate": (14856553511, "sha256:598dd6681d5c20fc99b42ed694d0041e90cb04b82b11cceb609e719a96de66a6"),
    "integrated": (14857865958, "sha256:3f49532b381b80bea6aa481144c6a1b1e1d58260f39721c343826cf15e7c14af"),
}


def check_receipt(folder, side):
    if not folder.is_dir():
        raise EvidenceMismatch(folder, "source arm artifact directory missing")
    receipt = {"workflow-run": RUN, "workflow-commit": WORKFLOW, "scorer-commit": PR100, "tested-tree": TREES[side],
               "checkout": MAIN if side in ("main", "alias") else PR100}
    if side in ("alias", "integrated"):
        receipt["integrated-source"] = PR98
    elif (folder / "integrated-source.txt").exists():
        raise EvidenceMismatch(folder / "integrated-source.txt", "unexpected integration receipt")
    for key, expected in receipt.items():
        if (folder / (key + ".txt")).read_text().strip() != expected:
            raise EvidenceMismatch(folder / (key + ".txt"), f"wrong {key} receipt, expected {expected}")
    return receipt


def replay_board(folder, side, name, archive=None):
    out = folder / name
    required = ["result.json", "round-trip.json", name + ".route.json", name + ".dsn", name + ".ses",
                name + ".kicad_pcb", name + ".unrouted.drc.json", name + ".routed.kicad_pcb", name + ".routed.drc.json"]
    if name == "ulx3s":
        required.extend(f"reimport-{i}{ext}" for i in (1, 2) for ext in (".kicad_pcb", ".drc.json"))
    for filename in required:
        if not (out / filename).is_file():
            raise EvidenceMismatch(out / filename, "required native evidence file missing")
    if archive:
        for filename in required:
            if archive["files"].get(name + "/" + filename) != sha(out / filename):
                raise EvidenceMismatch(out / filename, "file SHA-256 differs from the original GitHub artifact")
            if filename.endswith(".kicad_pcb"):
                for ext in (".kicad_pro", ".kicad_dru"):
                    sidecar = (out / filename).with_suffix(ext)
                    original = archive["files"].get(name + "/" + sidecar.name)
                    if original != (sha(sidecar) if sidecar.exists() else None):
                        raise EvidenceMismatch(sidecar, "project/rule presence or hash differs from original archive")
    old = read(out / "result.json")
    row = read(out / "round-trip.json")
    expected_samples = {"original", "reimport-1", "reimport-2"} if name == "ulx3s" else {"original"}
    if set(old["samples"]) != expected_samples or old["side"] != side or old["kicad"] != pcbnew.Version():
        raise EvidenceMismatch(out / "result.json", "unexpected sample set, arm or KiCad version")
    if sha(Path("bench/corpus/krt") / (name + ".kicad_pcb")) != old["board_sha256"]:
        raise EvidenceMismatch(out / "result.json", "source board SHA-256 differs from pinned corpus")
    if read(out / (name + ".route.json")) != row["router"]:
        raise EvidenceMismatch(out / (name + ".route.json"), "route file disagrees with round-trip receipt")
    result = evaluate(name, side, out, row, saved=old)
    for k in ("board", "side", "ses_sha256", "dsn_sha256", "router_routed", "router_total", "expansions"):
        if result[k] != old[k]:
            raise EvidenceMismatch(out / "result.json", f"archived {k} differs from evidence")
    return dict(result, original_result_sha256=sha(out / "result.json"),
                round_trip_sha256=sha(out / "round-trip.json"), exe_sha256=old["exe_sha256"],
                input_provenance={"source": "pinned corpus and project/rule presence and hashes",
                                  "stripped_board": "trusted native reconstruction, full structure and physical pad definitions",
                                  "stripped_report": "Windows violation witnesses, settings and airwire count; originating arm airwire counts by net",
                                  "producer_input_hashes": "verified" if "native_inputs" in old else "absent in legacy receipt"})



def compare_arms(base, target):
    controls = {k: v["snapshot"] for k, v in base["samples"].items()}
    samples = {k: classify(v["snapshot"], controls) for k, v in target["samples"].items()}
    return dict(native_routed_delta=target["samples"]["original"]["score"]["routed"] -
                                    base["samples"]["original"]["score"]["routed"],
                router_routed_delta=target["router_routed"] - base["router_routed"],
                expansion_delta=target["expansions"] - base["expansions"],
                same_ses=target["ses_sha256"] == base["ses_sha256"], samples=samples)


def adjudicate(root, scorer, retrieval_error=None, verified_archives=False):
    result = dict(source_run=RUN, original_workflow=WORKFLOW, scorer_commit=scorer, kicad=pcbnew.Version(),
                  arms={}, contrasts={}, review=[], evidence_errors=[])
    errors = result["evidence_errors"]
    if retrieval_error:
        errors.append(problem("retrieval", retrieval_error, file="retrieval.log"))
    if pcbnew.Version() != "10.0.8":
        errors.append(problem("setup", f"KiCad 10.0.8 required, found {pcbnew.Version()}"))
        return result

    for side in TREES:
        folder = root / ("pr100-conditional-land-" + side)
        archive = None
        github_archive = None
        try:
            receipt = check_receipt(folder, side)
            if verified_archives:
                manifest = folder.with_suffix(".json")
                archive = read(manifest)
                artifact_id, digest = ARCHIVES[side]
                expected = {"run": RUN, "commit": WORKFLOW, "name": folder.name, "id": artifact_id, "digest": digest}
                if not isinstance(archive, dict) or not isinstance(archive.get("files"), dict):
                    raise EvidenceMismatch(manifest, "original GitHub artifact manifest requires a file hash map")
                for key, value in expected.items():
                    if type(archive.get(key)) is not type(value) or archive[key] != value:
                        raise EvidenceMismatch(manifest, f"missing or wrong original GitHub artifact {key}")
                github_archive = {"id": artifact_id, "digest": digest}
                for key in receipt:
                    file = folder / (key + ".txt")
                    if sha(file) != archive["files"].get(file.name):
                        raise EvidenceMismatch(file, "receipt differs from original GitHub artifact")
        except (OSError, ValueError, TypeError, KeyError) as exc:
            errors.append(problem("receipt", exc, arm=side, file=getattr(exc, "filename", None) or folder))
            continue
        boards = {}
        result["arms"][side] = dict(receipt=receipt, boards=boards, github_archive=github_archive)
        for name in ("ulx3s", "esp_prog"):
            try:
                boards[name] = replay_board(folder, side, name, archive)
            # Native loading, receipt parsing and scoring can each fail. This is the
            # board boundary: record any failure and still evaluate the other inputs.
            except (Exception, SystemExit) as exc:
                errors.append(problem("native evidence", exc, arm=side, board=name,
                                      file=getattr(exc, "filename", None) or folder / name))
            else:
                result["review"].extend(f"{side}/{name}: {reason}" for reason in boards[name]["review"])
    for left, right in (("main", "candidate"), ("alias", "integrated"), ("main", "alias"), ("candidate", "integrated")):
        label = left + "_to_" + right
        results = {}
        result["contrasts"][label] = results
        for name in ("ulx3s", "esp_prog"):
            pair = [result["arms"].get(side, {}).get("boards", {}).get(name) for side in (left, right)]
            if any(b is None for b in pair):
                results[name] = {"unavailable_arms": [side for side, b in zip((left, right), pair) if b is None]}
                continue
            diff = compare_arms(*pair)
            results[name] = diff
            if diff["native_routed_delta"] < 0 or diff["router_routed_delta"] < 0:
                result["review"].append(f"{label}/{name}: connectivity fell")
            for tag, comparison in diff["samples"].items():
                result["review"].extend(f"{label}/{name}/{tag}: {reason}" for reason in comparison["review"])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--retrieval-error", type=Path)
    parser.add_argument("--verified-archives", action="store_true", help="require original GitHub artifact manifests")
    args = parser.parse_args()
    scorer = "unavailable"
    try:
        scorer = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
        message = args.retrieval_error.read_text(errors="replace")[-1600:] if args.retrieval_error else None
        result = adjudicate(args.artifacts, scorer, message, args.verified_archives)
    except (Exception, SystemExit) as exc:
        result = dict(source_run=RUN, original_workflow=WORKFLOW, scorer_commit=scorer, arms={}, contrasts={},
                      review=[], evidence_errors=[problem("adjudication", exc, file=getattr(exc, "filename", None))])
    return publish(result, args.output)


if __name__ == "__main__":
    raise SystemExit(main())
