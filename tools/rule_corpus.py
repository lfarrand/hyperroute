#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build the rule-fidelity corpus: copies of KiCad boards with net classes and custom rules
that the DSN alone can't carry, so a round trip shows whether every rule survives.

Usage:
  python3 tools/rule_corpus.py OUTDIR BOARD.kicad_pcb...     # prints the variant boards' paths
  python3 tools/rule_corpus.py OUTDIR --demos

Each variant BOARD-rules.kicad_pcb gets, in its project and custom rules:
  * a POWER class (kept if the board has one, else added for its busiest non-ground net) with
    a wide track, and a custom track_width minimum at that width: KiCad's DRC then flags any
    POWER track narrower than its class (neck-down included);
  * an HV class for two two-pad nets, with a custom clearance of HV_CLEARANCE_MM to every other
    class: KiCad's DRC flags any copper that comes closer. The DSN export carries neither
    custom rule; tools/kicad_roundtrip.py has to pass them to the router.
The originals are never modified. Net choice is deterministic (sorted by name).
"""
import json
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

HV_CLEARANCE_MM = 1.5
POWER_WIDTH_MM = 0.8
DEMO_BOARDS = ["pic_programmer/pic_programmer", "interf_u/interf_u", "stickhub/StickHub",
               "complex_hierarchy/complex_hierarchy"]
GROUND = ("GND", "GNDA", "GNDD", "VSS", "AGND", "DGND", "/GND", "EARTH")


def is_ground(name):
    return name.upper().lstrip("/").split("/")[-1] in {g.lstrip("/") for g in GROUND}


def choose_nets(pad_counts, power_patterns):
    """(power_net or None, [hv nets]) from {net: pad count}. A board with POWER patterns keeps
    them; otherwise the busiest non-ground net becomes POWER. HV gets the first two two-pad
    nets by name that aren't power."""
    names = sorted(n for n in pad_counts if n)
    power = None
    if not power_patterns:
        candidates = [n for n in names if not is_ground(n) and pad_counts[n] >= 3]
        if candidates:
            power = max(candidates, key=lambda n: (pad_counts[n], n))
    taken = set(power_patterns) | ({power} if power else set())
    hv = [n for n in names if pad_counts[n] == 2 and n not in taken and not is_ground(n)][:2]
    return power, hv


def make_project(pro, power_net, hv_nets):
    """Return the project dict with POWER and HV classes and their patterns."""
    ns = pro.setdefault("net_settings", {})
    classes = ns.setdefault("classes", [])
    default = next((c for c in classes if c.get("name") == "Default"), None) or {
        "name": "Default", "clearance": 0.2, "track_width": 0.25, "via_diameter": 0.8, "via_drill": 0.4}
    patterns = ns.setdefault("netclass_patterns", [])
    by_name = {c.get("name"): c for c in classes}
    if "POWER" not in by_name:
        classes.append(dict(default, name="POWER", track_width=POWER_WIDTH_MM, priority=0))
    else:
        by_name["POWER"]["track_width"] = max(by_name["POWER"].get("track_width", 0), POWER_WIDTH_MM)
    if power_net:
        patterns.append({"netclass": "POWER", "pattern": power_net})
    classes.append(dict(default, name="HV", priority=0))
    for n in hv_nets:
        patterns.append({"netclass": "HV", "pattern": n})
    return pro


def dru_text():
    return ("(version 1)\n"
            "(rule \"HV clearance\"\n"
            "  (condition \"A.NetClass == 'HV' && B.NetClass != 'HV'\")\n"
            "  (constraint clearance (min %gmm)))\n"
            "(rule \"POWER width\"\n"
            "  (condition \"A.NetClass == 'POWER'\")\n"
            "  (constraint track_width (min %gmm)))\n") % (HV_CLEARANCE_MM, POWER_WIDTH_MM)


def pad_counts(pcbnew, board):
    counts = {}
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            name = pad.GetNetname()
            if name:
                counts[name] = counts.get(name, 0) + 1
    return counts


def make_variant(board_path, outdir, pcbnew=None):
    """Write the variant; return (path, {"power": net, "hv": [nets]})."""
    if pcbnew is None:
        import pcbnew  # noqa: F811
    stem = os.path.splitext(os.path.basename(board_path))[0]
    os.makedirs(outdir, exist_ok=True)
    dst = os.path.join(outdir, stem + "-rules.kicad_pcb")
    shutil.copyfile(board_path, dst)
    src_pro = os.path.splitext(board_path)[0] + ".kicad_pro"
    pro = {}
    if os.path.exists(src_pro):
        with open(src_pro, encoding="utf-8") as f:
            pro = json.load(f)
    ns = pro.get("net_settings", {})
    power_patterns = [p["pattern"] for p in ns.get("netclass_patterns", []) if p.get("netclass") == "POWER"]
    board = pcbnew.LoadBoard(board_path)
    power, hv = choose_nets(pad_counts(pcbnew, board), power_patterns)
    with open(os.path.splitext(dst)[0] + ".kicad_pro", "w", encoding="utf-8") as f:
        json.dump(make_project(pro, power, hv), f, indent=2)
    with open(os.path.splitext(dst)[0] + ".kicad_dru", "w", encoding="utf-8") as f:
        f.write(dru_text())
    return dst, {"power": power or power_patterns, "hv": hv}


def demo_paths():
    import bench
    roots = [os.path.dirname(os.path.dirname(p)) for p in bench.demo_boards()[:1]]
    if not roots:
        return []
    return [os.path.join(roots[0], d + ".kicad_pcb") for d in DEMO_BOARDS
            if os.path.exists(os.path.join(roots[0], d + ".kicad_pcb"))]


def main(argv):
    if len(argv) < 3 or argv[1] in ("-h", "--help"):
        print(__doc__)
        return 0 if len(argv) > 1 and argv[1] in ("-h", "--help") else 64
    outdir = argv[1]
    boards = demo_paths() if argv[2:] == ["--demos"] else argv[2:]
    if not boards:
        print("no boards found", file=sys.stderr)
        return 1
    for b in boards:
        path, chosen = make_variant(b, outdir)
        print(path)
        print("  %s" % json.dumps(chosen), file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
