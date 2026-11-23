# SPDX-License-Identifier: AGPL-3.0-or-later
"""Score matched KiCad 10.0.8 imports for the two per-pad clearance boards in CI."""
from collections import Counter
import hashlib
import json
from pathlib import Path
import sys

import pcbnew
from native_contacts import assess, classify, difference, sha, snapshot

# The checked-out variant provides both the executable and its own export/import bridge.
ROOT = Path.cwd()
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as rt

HERE = Path(__file__).resolve().parent
FLOORS = {"esp_prog": (46, 46, 52, 52), "ulx3s": (609, 827, 645, 867)}
PADS = {
    "esp_prog": ("a66154ca-f352-4c46-85cc-f8f40e022877", "2d155a1a-f657-42da-b8d5-213c35dcb349",
                 {"clearance": 2}),
    "ulx3s": ("21cf6b4c-e743-45c8-845d-22fe3575b9e2", "a2d75067-fbca-4c65-865e-f568533b472c",
              {"clearance": 4, "hole_clearance": 2}),
}


def connectivity_ok(name, score, router):
    native_floor, native_total, router_floor, router_total = FLOORS[name]
    return (score["connections"] == native_total and score["routed"] >= native_floor
            and router["connections"] == router_total and router["connections_routed"] >= router_floor)


def read(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def save(path, obj):
    path.write_text(json.dumps(obj, indent=2) + "\n", encoding="utf-8")


def measure(name, side):
    out = ROOT / "evidence" / name
    src = ROOT / "bench/corpus/krt" / (name + ".kicad_pcb")
    exe = ROOT / "build/hyperroute"
    row = rt.run(str(src), str(out), str(exe), ["--large-pages"], keep_pours=False)
    return score_roundtrip(name, side, out, src, exe, row)


def score_roundtrip(name, side, out, src, exe, row):
    save(out / "round-trip.json", row)
    result = evaluate(name, side, out, row)
    result.update(kicad=pcbnew.Version(), board_sha256=sha(src), exe_sha256=sha(exe))
    save(out / "result.json", result)
    print(f"{name} {side}: {result['router_routed']}/{result['router_total']} router, review {result['review']}")
    return int(bool(result["review"]))


def evaluate(name, side, out, row, saved=None):
    """Adjudicate a live run or the original, paired board/report files in its hosted artifact."""
    if row.get("error") or row["timed_out"] or row["router_exit"] not in (0, 2) or row["router"]["stopped_early"]:
        raise ValueError("incomplete round trip")
    if name != row["board"] or side not in {"main", "alias", "candidate", "integrated"}:
        raise ValueError("invalid board or source arm")
    controls = read(HERE / (name + "-controls.json"))["controls"]
    inventory = next(b for b in read(HERE / "inventory.json")["boards"] if b["board"] == name)
    target, other, expected = PADS[name]
    stripped = out / (name + ".kicad_pcb")
    ses = out / (name + ".ses")
    before = read(out / (name + ".unrouted.drc.json"))["violations"]
    before_counts = Counter(map(rt.violation_signature, before))
    baseline_hash = hashlib.sha256(json.dumps(sorted(before_counts.elements()), ensure_ascii=False,
                                              separators=(",", ":")).encode("utf-8")).hexdigest()
    if (baseline_hash != inventory["baseline"]["stripped_signatures_sha256"]
            or before_counts != Counter(row["unrouted_baseline"]["signatures"])):
        raise ValueError("stripped native signatures differ from controls")
    reasons, samples = [], {}
    for index in range(3 if name == "ulx3s" else 1):
        tag = "original" if index == 0 else f"reimport-{index}"
        routed = out / ((name + ".routed" if index == 0 else tag) + ".kicad_pcb")
        report = routed.with_suffix(".drc.json")
        if index and saved is None:
            rt.import_ses(str(stripped), str(ses), str(routed))
            rt.drc(str(routed), str(report))
        score = row["score"]
        if index or saved is not None:
            score, _ = rt.scored(str(stripped), str(routed), False, False, row["router"])
        after = read(report)["violations"]
        remaining = before_counts.copy()
        added = []
        for v in after:
            sig = rt.violation_signature(v)
            if remaining[sig]:
                remaining[sig] -= 1
            else:
                added.append(v)
        if index == 0 and Counter(map(rt.violation_signature, added)) != Counter(row["new_violations"]):
            raise ValueError("saved original DRC evidence disagrees with the benchmark row")
        def hits(uuid):
            return dict(Counter(v["type"] for v in added if any(i["uuid"] == uuid for i in v["items"])))
        sample = snapshot(before, after, stripped, routed, name)
        verdict = classify(sample, controls)
        record = dict(score=score, target_hits=hits(target), second_pad_hits=hits(other), snapshot=sample,
                      windows_controls=verdict, stripped_to_routed=difference(
                          before_counts, Counter(map(rt.violation_signature, after))),
                      report_sha256=sha(report), board_sha256=sha(routed),
                      new_by_type=dict(Counter(v["type"] for v in added)))
        reasons.extend(tag + ": " + reason for reason in verdict["review"])
        if not connectivity_ok(name, score, row["router"]):
            reasons.append(tag + ": native or router connection floor/total")
        if hits(other) or hits(target) != (expected if side in {"main", "alias"} else {}):
            reasons.append(tag + ": physical pad witness mismatch")
        if index:
            record["same_session"] = assess(sample, {k: v["snapshot"] for k, v in samples.items()})
            if not record["same_session"]["compared_with_controls"]["original"]["same_routed_copper"]:
                reasons.append(tag + ": identical SES produced different routed copper")
        if saved is not None:
            original = saved["samples"][tag]
            for field in ("board_sha256", "report_sha256", "score", "new_by_type", "stripped_to_routed"):
                if record[field] != original[field]:
                    raise ValueError(f"{name} {tag}: archived {field} differs from paired evidence")
        samples[tag] = record
    return dict(board=name, side=side, ses_sha256=sha(ses), dsn_sha256=sha(out / (name + ".dsn")),
                router_routed=row["router"]["connections_routed"], router_total=row["router"]["connections"],
                expansions=row["router"]["expansions"], samples=samples, review=reasons)


if __name__ == "__main__":
    sys.exit(measure(sys.argv[1], sys.argv[2]))
