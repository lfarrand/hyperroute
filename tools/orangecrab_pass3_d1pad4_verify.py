#!/usr/bin/env python3
"""Independent check of the pass-3 Net-(D1-Pad4) diagnostic (orangecrab_pass3_d1pad4_diag.py).

It reads only saved files and shares no code with the diagnostic:
  1. FID1's pad from the board file (position, diameter, local clearance).
  2. The six HR_PAD_V1 floors from the candidate DSN, and the via padstack.
  3. The control's pass-3 path (ctrl_pass3_nodes.txt), placed on the grid given in the
     control's ndjson dump; every via and segment is measured against every floored pad.
  4. The route reports against the archived ones: which fields differ, and whether any
     of them is a count that depends on the route rather than on thread scheduling.
  5. The vias of Net-(D1-Pad4) in each final session.

Usage: orangecrab_pass3_d1pad4_verify.py BOARD CAND_DSN WIN_ROOT HOSTED_EVIDENCE
"""

import json
import math
import re
import sys
from pathlib import Path

# Fields of the route report that change with timing or with the order the thread pool
# hands out tasks, not with the route: seconds, per-worker busy time, and pool_stolen
# (scheduler.hpp's tasks_stolen(), read only by the report in router.cpp).
SCHEDULING = re.compile(r"seconds|pool_stolen|^\.input$|^\.output$")


def flat(o, p=""):
    r = {}
    if isinstance(o, dict):
        for k, v in o.items():
            r.update(flat(v, f"{p}.{k}"))
    elif isinstance(o, list):
        for i, v in enumerate(o):
            r.update(flat(v, f"{p}[{i}]"))
    else:
        r[p] = o
    return r


def footprint(board: str, ref: str) -> str:
    i = board.find(f'"{ref}"')
    j = board.rfind("(footprint", 0, i)
    depth = 0
    for k in range(j, len(board)):
        depth += {"(": 1, ")": -1}.get(board[k], 0)
        if depth == 0:
            return board[j:k + 1]
    raise ValueError(ref)


def seg_dist(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    l2 = dx * dx + dy * dy
    t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l2))
    return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy)


def main(board_path, cand_dsn_path, win_root, hosted):
    win_root, hosted = Path(win_root), Path(hosted)
    out = []

    fp = footprint(Path(board_path).read_text(encoding="utf-8"), "FID1")
    at = re.search(r"\(layer \"(\w\.Cu)\"\)\s*\(uuid [^)]*\)\s*\(at ([\d.-]+) ([\d.-]+)", fp) or \
        re.search(r"\(layer \"(\w\.Cu)\"\)[\s\S]*?\(at ([\d.-]+) ([\d.-]+)", fp)
    pad = re.search(r"\(pad \"\" smd circle[\s\S]*?\(size ([\d.]+) [\d.]+\)[\s\S]*?\(clearance ([\d.]+)\)", fp)
    if at is None or pad is None:
        raise ValueError("FID1's layer, position or pad not found in the board file")
    fid = {"layer": at.group(1), "x": round(float(at.group(2)) * 1000), "y": -round(float(at.group(3)) * 1000),
           "r": float(pad.group(1)) * 500, "clearance": float(pad.group(2)) * 1000}
    out.append(f"FID1 from board: {fid}")

    dsn = Path(cand_dsn_path).read_text(encoding="utf-8")
    floors = [dict(floor=int(f), layer=int(l), r=int(d) / 2, x=int(x), y=int(y))
              for f, l, d, x, y in re.findall(r'"\((\d+) - \(circle (\d+) (\d+) (-?\d+) (-?\d+)\)\)"', dsn)]
    via_layers = re.findall(r"\(shape \(circle (\S+) 600\)\)", dsn.split('(padstack "Via[0-5]_600:300_um"')[1][:400])
    out.append(f"candidate DSN floors: {len(floors)}; via copper 600 um on {via_layers}")
    assert any(f["x"] == fid["x"] and f["y"] == fid["y"] and f["floor"] == fid["clearance"] for f in floors)

    ev = win_root / "evidence"
    grid = json.loads((ev / "ctrl_d1pad4_passes1to3.ndjson").read_text(encoding="utf-8").splitlines()[0])["grid"]
    ox, oy, g = grid["origin_x"], grid["origin_y"], grid["g"]
    nodes = [tuple(map(int, s.split())) for s in (ev / "ctrl_pass3_nodes.txt").read_text().split("\n") if s.strip()]
    xy = lambda n: (ox + n[1] * g, oy + n[2] * g)  # noqa: E731
    gaps = []
    for i in range(len(nodes) - 1):
        a, b = nodes[i], nodes[i + 1]
        for f in floors:
            if a[0] != b[0]:  # a through via: 600 um copper on every layer, so FID1 on B.Cu counts
                d = math.hypot(xy(a)[0] - f["x"], xy(a)[1] - f["y"]) - 300 - f["r"]
                gaps.append((d, f"via k={i} at {xy(a)} vs pad ({f['x']},{f['y']}) layer {f['layer']}", f))
            elif a[0] == f["layer"]:
                d = seg_dist((f["x"], f["y"]), xy(a), xy(b)) - grid["w_def"] / 2 - f["r"]
                gaps.append((d, f"segment k={i} on layer {a[0]} vs pad ({f['x']},{f['y']})", f))
    gaps.sort(key=lambda t: t[0])
    under = [t for t in gaps if t[0] < t[2]["floor"] + 10]
    out.append(f"control pass-3 path: {len(nodes)} nodes; elements within floor+10 um of a floored pad: {len(under)}")
    for d, what, f in gaps[:3]:
        out.append(f"  {d:.6f} um  {what}  (floor {f['floor']}, with margin {f['floor'] + 10})")

    pairs = [("ctrl_capture", "arm_d_pr100_bin_on_control_dsn"), ("cand_capture_eval", "arm_c_pr100_3cc3823"),
             ("ctrl_eval", "arm_d_pr100_bin_on_control_dsn")]
    for mine, arm in pairs:
        a = json.loads((win_root / "out" / mine / "orangecrab_ext_pll.route.json").read_text(encoding="utf-8"))
        b = json.loads((hosted / arm / "orangecrab_ext_pll.route.json").read_text(encoding="utf-8"))
        fa, fb = flat(a), flat(b)
        diff = sorted(k for k in set(fa) | set(fb) if fa.get(k) != fb.get(k))
        route_dependent = [k for k in diff if not SCHEDULING.search(k)]
        stolen = [k for k in diff if k.endswith("pool_stolen")]
        out.append(f"{mine} vs hosted {arm}: expansions {a['expansions']} vs {b['expansions']}; "
                   f"{len(diff)} of {len(fa)} fields differ; pool_stolen in {len(stolen)} phases; "
                   f"route-dependent fields that differ: {route_dependent}")

    for mine in ("ctrl_capture", "cand_capture_eval"):
        s = (win_root / "out" / mine / "orangecrab_ext_pll.ses").read_text(encoding="utf-8")
        i = s.find('(net "Net-(D1-Pad4)"')
        j = s.find("(net ", i + 5)
        vias = [(int(x) / 10, int(y) / 10) for x, y in re.findall(r"\(via \S+ (-?\d+) (-?\d+)\)", s[i:j])]
        fgap = [round(math.hypot(x - fid["x"], y - fid["y"]) - 300 - fid["r"], 3) for x, y in vias]
        out.append(f"final {mine} Net-(D1-Pad4) vias (um): {vias}; copper gap to FID1: {fgap}")

    print("\n".join(out))
    return 0 if len(under) == 1 else 1


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:5]))
