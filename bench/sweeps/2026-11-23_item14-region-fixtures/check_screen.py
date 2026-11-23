"""Verify the two-board hosted screen against step 18's original control archive.

Run with Python 3, STEP24.zip STEP18-control.zip. Reads the saved KiCad pad islands,
native scores, DRC, DSN, SES and phase reports. Returns nonzero on an invariant failure.
"""
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
from session_copper import UNIT_NM, resolution, session_items

EDGES = {
    "interf_u": [("/DONE", "U8-20", "U9-L11"), ("/MA10", "U5-23", "U9-C9")],
    "StickHub": [("+1V8", "U1-25", "U1-28"), ("+1V8", "U1-28", "C13-1")],
}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def segments(items):
    result = Counter()
    for item in items:
        if item[0] == "wire":
            for a, b in zip(item[3], item[3][1:]):
                result[("segment", item[1], item[2], *sorted([a, b]))] += 1
        else:
            require(item[0] == "via", "unknown SES shape")
            result[item] += 1
    return result


def verify_outside(before, after, notes):
    regions = []
    for line in notes:
        if " accepted," in line:
            members, coords = line.split(" blockers ", 1)[1].split(" box_um ")
            regions.append((set(members.split()), list(map(float, coords.split()))))
    if not regions:
        require(before == after, "losing regional pass changed the SES bytes")
        return []
    a, libs = session_items(before.decode())
    b, new_libs = session_items(after.decode())
    unit, value = resolution(before.decode())
    require(resolution(after.decode()) == (unit, value) and libs == new_libs, "SES units or padstacks moved")
    um = UNIT_NM[unit] / (1000 * value)
    changed = []
    for net in sorted(set(a) | set(b)):
        old, new = segments(a.get(net, [])), segments(b.get(net, []))
        if old == new:
            continue
        changed.append(net)
        for item in (old - new) + (new - old):
            points = item[3:] if item[0] == "segment" else [item[2:4]]
            # Allow half a session coordinate unit of quantization at a grid boundary.
            require(any(net in members and all(box[0] - um/2 <= x * um <= box[2] + um/2
                        and box[1] - um/2 <= y * um <= box[3] + um/2 for x, y in points)
                        for members, box in regions), f"{net}: changed copper outside the region")
    return changed


def verify_islands(before, after):
    require(set(before) == set(after), "different native nets")
    for net, groups in before.items():
        old = [frozenset(map(tuple, group)) for group in groups]
        new = [frozenset(map(tuple, group)) for group in after[net]]
        require(set().union(*old) == set().union(*new), f"{net}: pad inventory changed")
        require(all(any(group <= island for island in new) for group in old),
                f"{net}: formerly connected pads became disconnected")


def edge_state(islands, edges):
    result = {}
    for net, a, b in edges:
        groups = [{ref + "-" + pin for ref, pin, _, _ in g} for g in islands[net]]
        for pad in (a, b):
            require(sum(pad in g for g in groups) == 1, f"{net}: ambiguous/missing {pad}")
        result[f"{net} {a} {b}"] = any(a in g and b in g for g in groups)
    return result


def audit(raw, previous):
    result = {"step24_sha256": sha(Path(raw.filename).read_bytes()),
              "step18_sha256": sha(Path(previous.filename).read_bytes()), "boards": {}}
    for board, edges in EDGES.items():
        def blob(arm, ext):
            return raw.read(f"{arm}/{board}.{ext}")

        def record(arm, ext):
            return json.loads(blob(arm, ext))

        def row(arm):
            return next(r for r in json.loads(raw.read(arm + ".json")) if r["board"] == board)

        old_ses = previous.read("capture/" + board + ".ses")
        old_dsn = previous.read("capture/" + board + ".dsn").split(b"\n", 1)[1]
        control = blob("control", "ses")
        require(old_ses == control, board + ": filed control SES mismatch")
        base_islands = record("control", "islands.json")
        require(not any(edge_state(base_islands, edges).values()), board + ": filed edge already joined")
        summary = {"control_ses_sha256": sha(control), "dsn_body_sha256": sha(old_dsn), "arms": {}}
        result["boards"][board] = summary
        for arm in ("control", "one", "four"):
            r, score = record(arm, "route.json"), row(arm)
            require(blob(arm, "dsn").split(b"\n", 1)[1] == old_dsn, board + ": DSN body mismatch")
            require(not score["new_violations"] and not r["nets_dropped_by_verifier"] and
                    not r["stopped_early"] and not score["timed_out"], board + ": legality/early exit")
            islands = record(arm, "islands.json")
            verify_islands(base_islands, islands)
            notes = [v for v in r["notes"] if v.startswith("region repair ")]
            charged = sum(p["expansions"] for p in r["phases"] if p["phase"] == "region repair")
            phase_work = sum(p["expansions"] for p in r["phases"] if p["phase"] not in ("export", "region repair"))
            first = record("one", "route.json")
            if arm != "control":
                require(r["workers"] == (1 if arm == "one" else 4), board + ": incorrect worker count")
                require(blob("one", "ses") == blob(arm, "ses") and islands == record("one", "islands.json")
                        and r["expansions"] == first["expansions"] and notes == [
                            note for note in first["notes"] if note.startswith("region repair ")],
                        board + ": worker determinism failed")
                require(notes and charged > 0 and charged <= phase_work // 5, board + ": work envelope")
                pairs = [re.search(r"(\d+)/(\d+) expansions", line).groups() for line in notes]
                require(sum(int(spent) for spent, _ in pairs) == charged and
                        all(int(spent) <= int(quota) for spent, quota in pairs), board + ": quota accounting")
            changed = verify_outside(control, blob(arm, "ses"), notes)
            summary["arms"][arm] = {"workers": r["workers"], "kicad": score["score"],
                "new_drc": len(score["new_violations"]), "reported_routed": r["connections_routed"],
                "nets_checked": len(islands), "changed_copper_nets": changed,
                "ses_sha256": sha(blob(arm, "ses")), "regional_work": charged,
                "routing_work": phase_work + charged, "total_with_explanations": r["expansions"],
                "notes": notes, "edges_connected": edge_state(islands, edges),
                "unrouted": r["unrouted_details"]}
        require(summary["arms"]["control"]["kicad"]["routed"] == {"interf_u": 198, "StickHub": 224}[board], board + ": native control")
    return result


if __name__ == "__main__":
    with ZipFile(sys.argv[1]) as screen, ZipFile(sys.argv[2]) as baseline:
        print(json.dumps(audit(screen, baseline), indent=2))
