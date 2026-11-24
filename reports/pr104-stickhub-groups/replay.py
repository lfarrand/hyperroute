"""Replay archived StickHub routes with KiCad 10.0.8. No router is invoked.

Inputs: unpacked route-StickHub artifact, matching demo project, kicad-cli and output directory.
Each counterfactual starts from a fresh copy of the measured board. Distances are nanometres.
"""
import argparse
from collections import Counter, deque
import hashlib
import json
from pathlib import Path
import shutil
import re
import sys
import subprocess

import pcbnew as k

FACES = ((k.F_Cu, k.F_Mask), (k.B_Cu, k.B_Mask))
FOCUS = ("/U1D+", "/U4D-", "/U7D+")


def uid(item):
    return item.m_Uuid.AsString()


def pad_label(item):
    return item.GetParentFootprint().GetReference() + "-" + item.GetNumber()


def point(pos):
    return [pos.x, pos.y]


def pad_groups(board):
    board.BuildConnectivity()
    conn = board.GetConnectivity()
    result = {}
    seen = set()
    for pad in board.GetPads():
        if not pad.GetNetname() or uid(pad) in seen:
            continue
        group = {uid(pad): pad_label(pad)}
        for other in conn.GetConnectedItems(pad):
            if other.GetClass() == "PAD":
                assert other.GetNetname() == pad.GetNetname()
                group[uid(other)] = pad_label(other)
        seen.update(group)
        result.setdefault(pad.GetNetname(), []).append(sorted(group.items()))
    return {net: sorted(groups) for net, groups in result.items()}


def distances_from_u1(board, net):
    conn = board.GetConnectivity()
    pad = next(p for p in board.GetPads()
               if p.GetNetname() == net and p.GetParentFootprint().GetReference() == "U1")
    queue = deque([pad])
    hops = {uid(pad): 0}
    while queue:
        item = queue.popleft()
        for other in [*conn.GetConnectedTracks(item), *conn.GetConnectedPads(item)]:
            if uid(other) not in hops:
                hops[uid(other)] = hops[uid(item)] + 1
                queue.append(other)
    return hops


def masks(board):
    objects = [(it, None) for it in board.GetDrawings()]
    for fp in board.GetFootprints():
        objects.extend((it, fp) for it in fp.GraphicalItems())
    result = []
    for item, fp in objects:
        for cu, mask in FACES:
            if item.IsOnLayer(mask):
                result.append((item, fp, cu, mask, item.GetEffectiveShape(mask)))
    return result


def mask_gaps(board, openings, net):
    """First integer clearance where native shape collision occurs, rounded up to 1 nm."""
    nearest = {}
    for item in board.GetTracks():
        if item.GetNetname() != net:
            continue
        via = item.GetClass() == "PCB_VIA"
        for graphic, fp, cu, mask, shape in openings:
            if fp and fp.AllowSolderMaskBridges() or not item.IsOnLayer(cu):
                continue
            key = board.GetLayerName(cu) + (" via" if via else " track")
            radius_limit = nearest.get(key, {}).get("collision_threshold_nm", 75_000_000)
            copper = item.GetEffectiveShape(cu)
            if not shape.Collide(copper, radius_limit):
                continue
            lo, hi = -1, radius_limit
            while hi - lo > 1:
                mid = (hi + lo) // 2
                if shape.Collide(copper, mid):
                    hi = mid
                else:
                    lo = mid
            nearest[key] = dict(collision_threshold_nm=hi, copper=uid(item), mask=uid(graphic),
                                scope=fp.GetReference() if fp else "board")
    return nearest


def describe(item):
    return dict(uuid=uid(item), net=item.GetNetname(), kind=item.GetClass(), layer=item.GetLayerName(),
                start=point(item.GetStart()), end=point(item.GetEnd()))


def native_drc(cli, board_path):
    target = board_path.with_suffix(".drc.json")
    subprocess.run([cli, "pcb", "drc", "--format", "json", "--output", str(target), str(board_path)],
                   check=True, capture_output=True)
    return json.loads(target.read_text(encoding="utf-8"))


def make_board(root, name, source, project):
    folder = root / name
    folder.mkdir(parents=True, exist_ok=True)
    target = folder / "StickHub.kicad_pcb"
    shutil.copyfile(source, target)
    shutil.copyfile(project, target.with_suffix(".kicad_pro"))
    dru = project.with_suffix(".kicad_dru")
    if dru.exists():
        shutil.copyfile(dru, target.with_suffix(".kicad_dru"))
    return target


def inspect_board(board_path, output):
    board = k.LoadBoard(str(board_path))
    groups = pad_groups(board)
    ds = board.GetDesignSettings()
    openings = masks(board)
    result = dict(groups=groups, tracks=len(list(board.GetTracks())),
                  settings=dict(front_tented=ds.m_TentViasFront, back_tented=ds.m_TentViasBack,
                                mask_to_copper_nm=ds.m_SolderMaskToCopperClearance,
                                mask_web_nm=ds.m_SolderMaskMinWidth, mask_expansion_nm=ds.m_SolderMaskExpansion,
                                min_copper_clearance_nm=ds.GetSmallestClearanceValue()), apertures=[], nets={})
    for item, fp, cu, mask, shape in openings:
        pads = [p for p in board.GetPads() if p.CanFlashLayer(cu) and
                shape.Collide(p.GetEffectiveShape(cu, k.FLASHING_ALWAYS_FLASHED), 0)]
        contacts = sorted({t.GetNetname() for t in board.GetTracks()
                           if t.IsOnLayer(cu) and shape.Collide(t.GetEffectiveShape(cu), 0)})
        result["apertures"].append(dict(uuid=uid(item), scope=fp.GetReference() if fp else "board",
                                        side=board.GetLayerName(mask), ignored=bool(fp and fp.AllowSolderMaskBridges()),
                                        exposed_pads=sorted({(pad_label(p), p.GetNetname()) for p in pads}),
                                        routed_nets=contacts,
                                        nets_with_route_margin=sorted({t.GetNetname() for t in board.GetTracks()
                                            if t.IsOnLayer(cu) and shape.Collide(t.GetEffectiveShape(cu), 10_000)})))
    vias = [v for v in board.GetTracks() if v.GetClass() == "PCB_VIA"]
    result["vias"] = dict(total=len(vias), tented_both=sum(v.IsTented(k.F_Mask) and v.IsTented(k.B_Mask)
                                                          for v in vias))
    for net in FOCUS:
        hops = distances_from_u1(board, net)
        result["nets"][net] = dict(mask_gaps=mask_gaps(board, openings, net),
                                   copper={uid(t): dict(original=describe(t), hops_from_U1=hops.get(uid(t)))
                                           for t in board.GetTracks() if t.GetNetname() == net})
    output.write_text(json.dumps(result), encoding="utf-8")


# The artifact is KiCad's canonical native writer output. Match top-level copper
# records only and verify their complete count against pcbnew before using them.
COPPER = re.compile(r"^\t\((?:segment|via|arc)\n.*?^\t\)\n", re.MULTILINE | re.DOTALL)


def track_id(block):
    return re.search(r'\(uuid "([^"]+)"\)', block)[1]


def replay(args, source, blocks, base_inventory, net, label, retain, extra_net=None):
    target = make_board(args.out, net[1:].replace("+", "p").replace("-", "m") + "-" + label, source, args.project)
    originals = base_inventory["nets"][net]["copper"]
    kept = COPPER.sub(lambda m: m[0] if retain(m[0]) else "", target.read_text(encoding="utf-8"))
    assert kept.rstrip().endswith(")")
    added = [item for item in blocks if track_id(item) in originals]
    assert len(added) == len(originals)
    if extra_net:
        added.extend(block for block in blocks if f'(net "{extra_net}")' in block)
    target.write_text(kept.rstrip()[:-1] + "".join(added) + ")\n", encoding="utf-8")
    report = native_drc(args.cli, target)
    violations = []
    for entry in report["violations"]:
        restored = [originals[it["uuid"]] for it in entry["items"] if it["uuid"] in originals]
        if restored:
            violations.append(dict(type=entry["type"], description=entry["description"],
                                   items=entry["items"], restored=restored))
    violations.sort(key=lambda row: (min(i["hops_from_U1"] for i in row["restored"]), row["type"]))
    return dict(target_unconnected=[r for r in report["unconnected_items"]
                                    if any("[" + net + "]" in it["description"] for it in r["items"])],
                restored_count=len(added), violations=violations,
                all_drc_counts=dict(Counter(x["type"] for x in report["violations"])),
                total_open=len(report["unconnected_items"]),
                other_pair_violations=[r for r in report["violations"] if extra_net and any(
                    "[" + extra_net + "]" in i["description"] for i in r["items"])])


def bend_control(args):
    # The +5V diagonal ends in a horizontal run. Delay its diagonal by one
    # 71.4 um grid step to increase its separation from the restored minus via.
    source = args.out / "U1Dp-old-pair-in-head" / "StickHub.kicad_pcb"
    target = make_board(args.out, "U1Dp-pair-shift-5V-bend", source, args.project)
    text = target.read_text(encoding="utf-8")
    diag_id = "c19dea49-87df-4cf7-a563-3a2cc9f10115"
    next_id = "a7932b18-5527-411b-806b-19daae568616"
    diag, = [m for m in COPPER.findall(text) if track_id(m) == diag_id]
    following, = [m for m in COPPER.findall(text) if track_id(m) == next_id]
    a, b = "152.5067 99.5357", "152.9353 99.9643"
    a1, b1 = "152.5781 99.5357", "153.0067 99.9643"
    assert f"(start {a})" in diag and f"(end {b})" in diag and f"(start {b})" in following
    assert '(net "+5V")' in diag and '(net "+5V")' in following
    lead = diag.replace(b, a1).replace(diag_id, "dab30edf-bb5c-4ceb-bc90-599dc0aee729")
    shifted = text.replace(diag, lead + diag.replace(a, a1).replace(b, b1))
    shifted = shifted.replace(following, following.replace(b, b1))
    target.write_text(shifted, encoding="utf-8")
    return target

def compare_bend(args):
    target = bend_control(args)
    baseline_path = args.out / "head-5df8d9e" / "StickHub.kicad_pcb"
    control = native_drc(args.cli, baseline_path)
    candidate = native_drc(args.cli, target)
    def signatures(report):
        return Counter((v["type"], v["description"], tuple(sorted(it["uuid"] for it in v["items"])))
                       for v in report["violations"])
    diffs = signatures(candidate) - signatures(control), signatures(control) - signatures(candidate)
    return dict(open_pairs=[[i["description"] for i in r["items"]] for r in candidate["unconnected_items"]],
                control_violations=dict(Counter(v["type"] for v in control["violations"])),
                candidate_violations=dict(Counter(v["type"] for v in candidate["violations"])),
                gained=list(diffs[0].elements()), lost=list(diffs[1].elements()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("artifact", "project", "cli", "out"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    assert k.Version().startswith("10.0.8")
    args.out.mkdir(parents=True, exist_ok=True)
    arms = ["base", "head-5df8d9e"]
    files = [args.artifact / (arm + ".routed.kicad_pcb") for arm in arms]
    inventories = []
    for arm, source in zip(arms, files):
        board = make_board(args.out, arm, source, args.project)
        inventory = board.with_suffix(".inventory.json")
        subprocess.run([sys.executable, __file__, "--inspect", str(board), str(inventory)], check=True,
                       stdout=subprocess.DEVNULL)
        inventories.append(json.loads(inventory.read_text(encoding="utf-8")))
    base, head = inventories
    all_blocks = [COPPER.findall(f.read_text(encoding="utf-8")) for f in files]
    assert [len(blocks) for blocks in all_blocks] == [arm["tracks"] for arm in inventories]
    assert base["settings"] == head["settings"]
    before, after = base["groups"], head["groups"]
    assert before.keys() == after.keys()
    result = dict(kicad=k.Version(), sha256={f.name: hashlib.sha256(f.read_bytes()).hexdigest()
                                            for f in [*files, args.project]},
                  settings=head["settings"], native_pad_nets=len(before), changed_pad_groups={},
                  unchanged_1v8=before["+1V8"] == after["+1V8"], nets={})
    for net in before:
        if before[net] != after[net]:
            result["changed_pad_groups"][net] = {
                arm: [[label for _, label in group] for group in matrix[net]]
                for arm, matrix in (("protected", before), ("head", after))}
    result["1v8_groups"] = [[label for _, label in group] for group in before["+1V8"]]
    result["apertures"] = {arm: data["apertures"] for arm, data in zip(arms, inventories)}
    result["vias"] = {arm: data["vias"] for arm, data in zip(arms, inventories)}
    for net in FOCUS:
        head_same_net = head["nets"][net]["copper"]
        def run_case(label, retain):
            return replay(args, files[1], all_blocks[0], base, net, label, retain)
        findings = dict(protected_mask_gaps=base["nets"][net]["mask_gaps"],
                        alone=run_case("alone", lambda block: False),
                        in_head=run_case("in-head", lambda block: track_id(block) not in head_same_net))
        if net == "/U1D+":
            # Keep the aggressor's net anchored. KiCad can reassign the net of an isolated via.
            minus = "/U1D-"
            minus_token = f'(net "{minus}")'
            findings["with_head_minus_only"] = run_case("head-minus-only", lambda block: minus_token in block)
            findings["old_pair_in_head"] = replay(
                args, files[1], all_blocks[0], base, net, "old-pair-in-head",
                lambda block: track_id(block) not in head_same_net and minus_token not in block, extra_net=minus)
        result["nets"][net] = findings
    result["bend_control"] = compare_bend(args)
    (args.out / "replay.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--inspect":
        inspect_board(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        main()
