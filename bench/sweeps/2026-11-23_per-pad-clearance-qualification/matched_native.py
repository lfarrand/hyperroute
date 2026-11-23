# SPDX-License-Identifier: AGPL-3.0-or-later
"""Score matched KiCad 10.0.8 imports for the two per-pad clearance boards in CI."""
from collections import Counter
import json
from pathlib import Path
import sys

import pcbnew
from native_contacts import assess, difference, sha, snapshot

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


def mask(witness):
    return json.loads(witness)[0] == "solder_mask_bridge"


def classify(sample, controls):
    detail = assess(sample, controls)
    reasons = []
    if detail["unseen_physical_shorts"]:
        reasons.append("unseen physical short or increased multiplicity")
    if detail["compared_with_controls"]["windows"]["graphic_contacts"]["only_right"]:
        reasons.append("new copper overlap on the RP1/RP3 B.Cu polygons")
    # A candidate can remove old faults. Every added physical witness outside the
    # archived controls still needs inspection, even if a different fault was removed.
    additions = Counter(sample["views"]["physical"]["only_right"])
    known = Counter()
    for control in controls.values():
        known |= Counter(control["views"]["physical"]["only_right"])
    same_copper = any(r["same_routed_copper"] for r in detail["compared_with_controls"].values())
    excess = {k: n for k, n in (additions - known).items() if not mask(k) or not same_copper}
    if excess:
        reasons.append("new physical witness or increased multiplicity")
    # An equal-copper import may select another segment at the same aperture. Retain
    # every full witness in detail, and require a recorded aperture/net multiplicity profile.
    def mask_counts(view):
        return Counter({k: n for k, n in view["views"]["aperture_net"]["only_right"].items() if mask(k)})
    if all(mask_counts(sample) - mask_counts(c) for c in controls.values()):
        reasons.append("unseen combination of mask apertures, copper kinds, nets or multiplicities")
    return dict(detail, excess_physical_witnesses=excess, review=reasons)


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
    if row.get("error") or row["timed_out"] or row["router_exit"] not in (0, 2) or row["router"]["stopped_early"]:
        raise ValueError("incomplete round trip")
    controls = read(HERE / "ulx3s-controls.json")["controls"]
    target, other, expected = PADS[name]
    is_control = side in ("main", "alias")
    stripped = out / (name + ".kicad_pcb")
    routed = out / (name + ".routed.kicad_pcb")
    ses = out / (name + ".ses")
    before = read(row["unrouted_baseline"]["report"])["violations"]
    report = row["drc"]["report"]
    score = row["score"]
    reasons = []
    if len(before) != {"esp_prog": 1, "ulx3s": 283}[name]:
        reasons.append("stripped DRC control changed")
    snapshots = {}
    results = {}
    for index in range(3 if name == "ulx3s" else 1):
        tag = "original" if index == 0 else f"reimport-{index}"
        if index:
            routed = out / (tag + ".kicad_pcb")
            rt.import_ses(str(stripped), str(ses), str(routed))
            report = rt.drc(str(routed))["report"]
            score, _ = rt.scored(str(stripped), str(routed), False, False, row["router"])
        after = read(report)["violations"]
        remaining = Counter(map(rt.violation_signature, before))
        added = []
        for v in after:
            sig = rt.violation_signature(v)
            if remaining[sig]:
                remaining[sig] -= 1
            else:
                added.append(v)
        def hits(uuid):
            return dict(Counter(v["type"] for v in added if any(i["uuid"] == uuid for i in v["items"])))
        record = dict(score=score, target_hits=hits(target), second_pad_hits=hits(other),
                      stripped_to_routed=difference(Counter(map(rt.violation_signature, before)),
                                                    Counter(map(rt.violation_signature, after))),
                      report_sha256=sha(report), board_sha256=sha(routed),
                      new_by_type=dict(Counter(v["type"] for v in added)))
        if not connectivity_ok(name, score, row["router"]):
            reasons.append(tag + ": native or router connection floor/total")
        if hits(other) or hits(target) != (expected if is_control else {}):
            reasons.append(tag + ": physical pad witness mismatch")
        if name == "ulx3s":
            sample = snapshot(before, after, stripped, routed)
            record["snapshot"] = sample
            record["windows_controls"] = classify(sample, controls)
            reasons.extend(tag + ": " + s for s in record["windows_controls"]["review"])
            if snapshots:
                record["same_session"] = assess(sample, snapshots)
                if not record["same_session"]["compared_with_controls"]["original"]["same_routed_copper"]:
                    reasons.append(tag + ": identical SES produced different routed copper")
            snapshots[tag] = sample
        elif len(added) > 6 or (is_control and len(added) != 6):
            reasons.append(tag + ": esp_prog native count")
        results[tag] = record
    result = dict(board=name, side=side, kicad=pcbnew.Version(), board_sha256=sha(src),
                  exe_sha256=sha(exe), dsn_sha256=sha(out / (name + ".dsn")), ses_sha256=sha(ses),
                  router_routed=row["router"]["connections_routed"], router_total=row["router"]["connections"],
                  expansions=row["router"]["expansions"], samples=results, review=reasons)
    save(out / "result.json", result)
    print(f"{name} {side}: {len(results)} native samples, {result['router_routed']}/{result['router_total']} router; "
          f"{score['routed']}/{score['connections']} KiCad; {result['expansions']} expansions; review {reasons}")
    return int(bool(reasons))


if __name__ == "__main__":
    sys.exit(measure(sys.argv[1], sys.argv[2]))
