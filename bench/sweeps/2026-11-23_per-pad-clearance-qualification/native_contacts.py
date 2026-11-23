# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare native DRC witnesses, resolving routed item UUIDs in their own KiCad board."""
from collections import Counter
import hashlib
import json
from pathlib import Path

import pcbnew


def key(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def difference(left, right):
    """Positive multiplicities in each direction; inputs can themselves be signed counters."""
    return {"only_left": dict(sorted((left - right).items())), "only_right": dict(sorted((right - left).items()))}


def copper(board):
    layers = list(board.GetEnabledLayers().CuStack())
    result = {}
    for item in board.GetTracks():
        net = item.GetNetname()
        if isinstance(item, pcbnew.PCB_VIA):
            widths = [(board.GetLayerName(layer), item.GetWidth(layer)) for layer in layers if item.IsOnLayer(layer)]
            shape = ["via", net, tuple(item.GetPosition()), item.GetViaType(), item.TopLayer(), item.BottomLayer(),
                     widths, item.GetDrillValue()]
        else:
            ends = sorted([tuple(item.GetStart()), tuple(item.GetEnd())])
            shape = [item.GetClass(), net, item.GetLayerName(), item.GetWidth(), ends]
            if isinstance(item, pcbnew.PCB_ARC):
                shape.append(tuple(item.GetMid()))
        uuid = item.m_Uuid.AsString()
        if uuid in result:
            raise ValueError(f"duplicate copper UUID {uuid}")
        result[uuid] = shape
    return result


# Fixed graphic IDs in the matched ulx3s board.
ULX3S_GRAPHICS = {"8cfecd9d-9572-4079-bdf0-46d8d38c332d", "6e004b07-eea2-4540-96a3-af1dd8c97c78"}


ESP_GRAPHICS = {"977551d5-4fec-461a-bbe5-47b5f15f9e0c"}


def graphic_contacts(board, geometry, name="ulx3s"):
    ids, expected_layer = {"ulx3s": (ULX3S_GRAPHICS, pcbnew.B_Cu),
                           "esp_prog": (ESP_GRAPHICS, pcbnew.F_Cu)}[name]
    graphics = {item.m_Uuid.AsString(): item for fp in board.GetFootprints() for item in fp.GraphicalItems()
                if item.m_Uuid.AsString() in ids}
    if graphics.keys() != ids:
        raise ValueError(f"{name}: unmatched control copper graphics")
    contacts = Counter()
    for uuid, graphic in graphics.items():
        layer = graphic.GetLayer()
        if layer != expected_layer:
            raise ValueError(f"{name}: graphic {uuid} changed layer")
        shape = graphic.GetEffectiveShape(layer)
        bounds = graphic.GetBoundingBox()
        for item in board.GetTracks():
            if item.IsOnLayer(layer) and bounds.Intersects(item.GetBoundingBox()):
                if shape.Collide(item.GetEffectiveShape(layer), 0):
                    contacts[key([uuid, geometry[item.m_Uuid.AsString()]])] += 1
    return dict(sorted(contacts.items()))


def report_views(violations, geometry):
    exact, aperture, shorts = Counter(), Counter(), Counter()
    for v in violations:
        items = v["items"]
        witnesses = []
        masks, others = [], []
        for item in items:
            uuid, desc = item["uuid"], item["description"]
            kind = desc.split(" ", 1)[0]
            if uuid in geometry:
                witnesses.append(geometry[uuid])
            else:
                if kind in ("Track", "Via", "Arc"):
                    raise ValueError(f"native DRC {kind} {uuid} missing in corresponding routed board")
                # Same input board: stable pad/graphic UUID and reported position.
                witnesses.append(["fixed", uuid, desc, item["pos"]["x"], item["pos"]["y"]])
            if desc.endswith((" on B.Mask", " on F.Mask")):
                masks.append(uuid)
            else:
                start, end = desc.find("["), desc.rfind("]")
                others.append((kind, desc[start+1:end] if 0 <= start < end else ""))
        pair = sorted(witnesses, key=key)
        physical = key([v["type"], v["description"], pair])
        exact[physical] += 1
        group = key([v["type"], sorted(masks), sorted(others)]) if v["type"] == "solder_mask_bridge" and masks else physical
        aperture[group] += 1
        if v["type"] == "shorting_items":
            shorts[key(pair)] += 1
    return {"physical": exact, "aperture_net": aperture}, shorts


def snapshot(before, after, stripped_board, routed_board, name="ulx3s"):
    base, _ = report_views(before, copper(pcbnew.LoadBoard(str(stripped_board))))
    board = pcbnew.LoadBoard(str(routed_board))
    routed = copper(board)
    result, shorts = report_views(after, routed)
    geometry = Counter(key(shape) for shape in routed.values())
    return {
        "copper_items": sum(geometry.values()),
        "graphic_contacts": graphic_contacts(board, routed, name),
        "copper_multiset_sha256": hashlib.sha256(key(sorted(geometry.items())).encode()).hexdigest(),
        "shorts": dict(sorted(shorts.items())),
        "views": {name: difference(base[name], result[name]) for name in result},
    }


def signed(view):
    net = Counter(view["only_right"])
    net.subtract(view["only_left"])
    return net


def assess(candidate, controls):
    comparisons = {}
    observed_shorts = Counter()
    for name, control in controls.items():
        observed_shorts |= Counter(control["shorts"])
        comparisons[name] = {
            "same_routed_copper": candidate["copper_multiset_sha256"] == control["copper_multiset_sha256"],
            "graphic_contacts": difference(Counter(control["graphic_contacts"]), Counter(candidate["graphic_contacts"])),
            "views": {k: difference(signed(control["views"][k]), signed(candidate["views"][k])) for k in candidate["views"]},
        }
    return {"compared_with_controls": comparisons,
            "unseen_physical_shorts": dict(Counter(candidate["shorts"]) - observed_shorts)}


def classify(sample, controls):
    """One entire reference import must account for every excess witness multiplicity."""
    if not controls:
        raise ValueError("missing native controls")
    detail = assess(sample, controls)
    accepted = []
    for name, comparison in detail["compared_with_controls"].items():
        # Both directions here were computed from signed (routed minus stripped)
        # counters. Restoring a stripped-only witness is a +1 relative to that import.
        views = comparison["views"]
        physical_excess = views["physical"]["only_right"]
        mask_excess = {k: n for k, n in views["aperture_net"]["only_right"].items()
                       if json.loads(k)[0] == "solder_mask_bridge"}
        if comparison["same_routed_copper"]:
            # Equal-copper imports may select a different track at the same aperture.
            # KiCad can also report an actual, measured graphic overlap as zero clearance
            # in place of a short on that exact pair. Consume each lost short only once.
            lost_shorts = Counter(controls[name]["shorts"]) - Counter(sample["shorts"])
            physical_excess = physical_excess.copy()
            for witness, count in list(physical_excess.items()):
                rule, desc, pair = json.loads(witness)
                if rule == "solder_mask_bridge":
                    del physical_excess[witness]
                elif rule == "clearance" and desc.endswith("actual 0.0000 mm)") and len(pair) == 2:
                    fixed = next((item for item in pair if item[0] == "fixed"), None)
                    trace = next((item for item in pair if item[0] != "fixed"), None)
                    if fixed and trace and key([fixed[1], trace]) in sample["graphic_contacts"]:
                        replaced = min(count, lost_shorts[key(pair)])
                        lost_shorts[key(pair)] -= replaced
                        physical_excess[witness] -= replaced
                        if not physical_excess[witness]:
                            del physical_excess[witness]
        short_excess = Counter(sample["shorts"]) - Counter(controls[name]["shorts"])
        comparison["excess_shorts"] = dict(short_excess)
        if not (physical_excess or mask_excess or
                comparison["graphic_contacts"]["only_right"] or short_excess):
            accepted.append(name)
    reasons = []
    if detail["unseen_physical_shorts"]:
        reasons.append("unseen physical short or increased multiplicity")
    if not accepted:
        reasons.append("physical or aperture/net witnesses exceed every complete control profile")
    return dict(detail, matching_controls=accepted, review=reasons)


def capture_controls():
    import argparse
    import sys
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("windows_boards", type=Path)
    parser.add_argument("reimports", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    sys.path.insert(0, str(root.parents[2] / "tools"))
    from kicad_roundtrip import violation_signature
    record = json.loads((root.parent / "2026-11-23_ulx3s-drc-reduction" / "ulx3s_drc_identities.json").read_text())
    review = record["review_reimports"]
    stripped = args.windows_boards / "ulx3s.kicad_pcb"
    base_report = args.windows_boards / "ulx3s.unrouted.drc.json"
    ses = args.windows_boards / "ulx3s.ses"
    if (pcbnew.Version(), sha(stripped), sha(base_report), sha(ses)) != (
            review["kicad_version"], review["stripped_sha256"], review["stripped_report_sha256"], review["ses_sha256"]):
        raise ValueError("KiCad version, source board, native report or SES differs from #96")
    before = json.loads(base_report.read_text(encoding="utf-8"))["violations"]
    controls = {}
    sources = [("windows", args.windows_boards / "ulx3s.routed.kicad_pcb",
                args.windows_boards / "ulx3s.routed.drc.json", review["saved_routed_report_sha256"], None)]
    for sample in review["samples"]:
        stem = "reimport-" + str(sample["sample"])
        sources.append((stem, args.reimports / (stem + ".kicad_pcb"), args.reimports / (stem + ".json"),
                        sample["report_sha256"], sample["routed_board_sha256"]))
    for name, board, report, report_hash, board_hash in sources:
        if sha(report) != report_hash or (board_hash and sha(board) != board_hash):
            raise ValueError(f"{name}: input hash differs from #96")
        after = json.loads(report.read_text(encoding="utf-8"))["violations"]
        control = snapshot(before, after, stripped, board)
        if controls and control["copper_multiset_sha256"] != controls["windows"]["copper_multiset_sha256"]:
            raise ValueError(f"{name}: different routed copper")
        counts = difference(Counter(map(violation_signature, before)), Counter(map(violation_signature, after)))
        controls[name] = dict(control, stripped_to_routed_uuid=counts,
                              stripped_total=len(before), routed_total=len(after),
                              new_count=sum(counts["only_right"].values()), gone_count=sum(counts["only_left"].values()),
                              board_sha256=sha(board), report_sha256=report_hash)
    args.output.write_text(json.dumps({"ses_sha256": sha(ses), "controls": controls}, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    capture_controls()
