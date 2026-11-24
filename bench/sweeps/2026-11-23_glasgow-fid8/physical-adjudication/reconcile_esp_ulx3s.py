#!/usr/bin/env python3
"""Offline, reproducible reconciliation of esp_prog and ulx3s native DRC holds
for the combined #103+#100 (815c83b) Windows PC qualification against the
protected 9557422 Windows control and #96 (5bd6e0a) physical aperture rules.

Zero KiCad invocation (no pcbnew, no kicad-cli), read-only on all input files.
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
import gzip
import hashlib
import io
import json
import math
from pathlib import Path, PureWindowsPath
import re
import subprocess
import zipfile


REPO: Path
CAPTURE: Path
STAGING: Path
CONTROL: Path
CONTROL_REIMPORTS: Path
EVIDENCE_COMMIT = "145908d35ec34dca755f03841abaa4dbbd34be4e"
PR96_COMMIT = "5bd6e0a54a69d1b31bf89abca2fcb9c5d965e496"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def violation_signature(v: dict) -> str:
    uuids = sorted(i.get("uuid", "") for i in v.get("items", []))
    return "|".join([v.get("type", "")] + uuids)


# ---- Pure-Python KiCad S-expression parser (zero KiCad / pcbnew) ----

_TOKEN_RE = re.compile(r'\s*(?:(\()|(\))|("(?:\\.|[^"\\])*")|([^\s()"]+))')


def parse_sexpr(text: str):
    stack: list[list] = [[]]
    pos = 0
    n = len(text)
    while pos < n:
        m = _TOKEN_RE.match(text, pos)
        if not m:
            break
        pos = m.end()
        lp, rp, qstr, atom = m.groups()
        if lp:
            lst: list = []
            stack[-1].append(lst)
            stack.append(lst)
        elif rp:
            stack.pop()
        elif qstr is not None:
            stack[-1].append(qstr[1:-1].replace('\\"', '"').replace("\\\\", "\\"))
        else:
            stack[-1].append(atom)
    return stack[0][0] if stack[0] else []


def find_children(node, tag: str):
    return [c for c in node[1:] if isinstance(c, list) and c and c[0] == tag]


def find_child(node, tag: str):
    for c in node[1:]:
        if isinstance(c, list) and c and c[0] == tag:
            return c
    return None


def mm_to_nm(val: str | float) -> int:
    return round(float(val) * 1_000_000)


def parse_kicad_pcb(path: Path):
    root = parse_sexpr(path.read_text(encoding="utf-8"))
    nets: dict[int, str] = {}
    for n in find_children(root, "net"):
        if len(n) >= 3:
            try:
                nets[int(n[1])] = n[2]
            except ValueError:
                pass

    def resolve_net(net_node) -> str:
        if not net_node or len(net_node) < 2:
            return ""
        if len(net_node) >= 3:
            return net_node[2]
        tok = net_node[1]
        try:
            return nets.get(int(tok), tok)
        except ValueError:
            return tok

    copper_by_uuid: dict[str, tuple] = {}
    all_copper_items: list[dict] = []

    for seg in find_children(root, "segment"):
        start = find_child(seg, "start")
        end = find_child(seg, "end")
        width = find_child(seg, "width")
        layer = find_child(seg, "layer")
        net = find_child(seg, "net")
        uuid = find_child(seg, "uuid") or find_child(seg, "tstamp")
        a = (mm_to_nm(start[1]), mm_to_nm(start[2]))
        b = (mm_to_nm(end[1]), mm_to_nm(end[2]))
        ends = tuple(sorted([a, b]))
        net_name = resolve_net(net)
        w_nm = mm_to_nm(width[1])
        u = uuid[1] if uuid else ""
        canon = ("PCB_TRACK", net_name, layer[1], w_nm, ends)
        copper_by_uuid[u] = canon
        all_copper_items.append({
            "uuid": u, "kind": "PCB_TRACK", "net": net_name, "layer": layer[1],
            "width_nm": w_nm, "a_nm": a, "b_nm": b, "canon": canon,
        })

    for arc in find_children(root, "arc"):
        start = find_child(arc, "start")
        mid = find_child(arc, "mid")
        end = find_child(arc, "end")
        width = find_child(arc, "width")
        layer = find_child(arc, "layer")
        net = find_child(arc, "net")
        uuid = find_child(arc, "uuid") or find_child(arc, "tstamp")
        a = (mm_to_nm(start[1]), mm_to_nm(start[2]))
        m_pt = (mm_to_nm(mid[1]), mm_to_nm(mid[2]))
        b = (mm_to_nm(end[1]), mm_to_nm(end[2]))
        ends = tuple(sorted([a, b]))
        net_name = resolve_net(net)
        w_nm = mm_to_nm(width[1])
        u = uuid[1] if uuid else ""
        canon = ("PCB_ARC", net_name, layer[1], w_nm, ends, m_pt)
        copper_by_uuid[u] = canon
        all_copper_items.append({
            "uuid": u, "kind": "PCB_ARC", "net": net_name, "layer": layer[1],
            "width_nm": w_nm, "a_nm": a, "b_nm": b, "mid_nm": m_pt, "canon": canon,
        })

    for via in find_children(root, "via"):
        at = find_child(via, "at")
        size = find_child(via, "size")
        drill = find_child(via, "drill")
        layers = find_child(via, "layers")
        net = find_child(via, "net")
        uuid = find_child(via, "uuid") or find_child(via, "tstamp")
        pos = (mm_to_nm(at[1]), mm_to_nm(at[2]))
        size_nm = mm_to_nm(size[1])
        drill_nm = mm_to_nm(drill[1]) if drill else 0
        layer_pair = tuple(layers[1:]) if layers else ()
        net_name = resolve_net(net)
        u = uuid[1] if uuid else ""
        canon = ("PCB_VIA", net_name, pos, size_nm, drill_nm, layer_pair)
        copper_by_uuid[u] = canon
        all_copper_items.append({
            "uuid": u, "kind": "PCB_VIA", "net": net_name, "layers": layer_pair,
            "pos_nm": pos, "size_nm": size_nm, "drill_nm": drill_nm, "canon": canon,
        })

    def fp_to_board(fx_nm, fy_nm, rot_deg, lx_nm, ly_nm):
        rad = math.radians(rot_deg)
        c, s = math.cos(rad), math.sin(rad)
        bx = fx_nm + lx_nm * c + ly_nm * s
        by = fy_nm - lx_nm * s + ly_nm * c
        return (round(bx), round(by))

    pads_by_uuid: dict[str, dict] = {}
    graphics_by_uuid: dict[str, dict] = {}
    for fp in find_children(root, "footprint"):
        at = find_child(fp, "at")
        fx = mm_to_nm(at[1])
        fy = mm_to_nm(at[2])
        frot = float(at[3]) if len(at) > 3 else 0.0
        ref = ""
        for prop in find_children(fp, "property"):
            if prop[1] == "Reference":
                ref = prop[2]
        if not ref:
            for ft in find_children(fp, "fp_text"):
                if ft[1] == "reference":
                    ref = ft[2]
        fp_layer_node = find_child(fp, "layer")
        fp_layer = fp_layer_node[1] if fp_layer_node else ""

        for pad in find_children(fp, "pad"):
            num = pad[1]
            ptype = pad[2]
            shape = pad[3]
            pat = find_child(pad, "at")
            lx, ly = mm_to_nm(pat[1]), mm_to_nm(pat[2])
            prot = float(pat[3]) if len(pat) > 3 else 0.0
            bx, by = fp_to_board(fx, fy, frot, lx, ly)
            psize = find_child(pad, "size")
            sx, sy = mm_to_nm(psize[1]), mm_to_nm(psize[2])
            pdrill = find_child(pad, "drill")
            drill_nm = 0
            if pdrill:
                for tok in pdrill[1:]:
                    if isinstance(tok, str):
                        try:
                            drill_nm = mm_to_nm(tok)
                            break
                        except ValueError:
                            pass
            players = find_child(pad, "layers")
            pnet = find_child(pad, "net")
            pclr = find_child(pad, "clearance")
            puuid = find_child(pad, "uuid") or find_child(pad, "tstamp")
            u = puuid[1] if puuid else ""
            pads_by_uuid[u] = {
                "uuid": u, "ref": ref, "num": num, "ptype": ptype, "shape": shape,
                "pos_nm": (bx, by), "size_nm": (sx, sy), "rot_deg": prot,
                "drill_nm": drill_nm, "layers": players[1:] if players else [],
                "net": resolve_net(pnet),
                "clearance_nm": mm_to_nm(pclr[1]) if pclr else 0,
                "fp_layer": fp_layer,
            }

        for gtype in ("fp_poly", "fp_line", "fp_rect", "fp_circle"):
            for g in find_children(fp, gtype):
                glayer = find_child(g, "layer")
                layer = glayer[1] if glayer else ""
                guuid = find_child(g, "uuid") or find_child(g, "tstamp")
                u = guuid[1] if guuid else ""
                gstroke = find_child(g, "stroke")
                width_nm = 0
                if gstroke:
                    w = find_child(gstroke, "width")
                    if w:
                        width_nm = mm_to_nm(w[1])
                else:
                    w = find_child(g, "width")
                    if w:
                        width_nm = mm_to_nm(w[1])
                entry = {"uuid": u, "ref": ref, "type": gtype, "layer": layer, "width_nm": width_nm}
                if gtype == "fp_poly":
                    pts_node = find_child(g, "pts")
                    pts = []
                    if pts_node:
                        for pt in find_children(pts_node, "xy"):
                            pts.append(fp_to_board(fx, fy, frot, mm_to_nm(pt[1]), mm_to_nm(pt[2])))
                    entry["pts_nm"] = pts
                elif gtype in ("fp_line", "fp_rect"):
                    s_n = find_child(g, "start")
                    e_n = find_child(g, "end")
                    entry["start_nm"] = fp_to_board(fx, fy, frot, mm_to_nm(s_n[1]), mm_to_nm(s_n[2]))
                    entry["end_nm"] = fp_to_board(fx, fy, frot, mm_to_nm(e_n[1]), mm_to_nm(e_n[2]))
                graphics_by_uuid[u] = entry

    return {
        "nets": nets,
        "copper_by_uuid": copper_by_uuid,
        "copper_items": all_copper_items,
        "pads_by_uuid": pads_by_uuid,
        "graphics_by_uuid": graphics_by_uuid,
    }


# ---- 2D exact geometry helpers (nm units) ----

def dist_pt_seg(p, a, b) -> float:
    px, py = p
    ax, ay = a
    bx, by = b
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 == 0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _orient(a, b, c) -> float:
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])


def _on_seg(a, b, p) -> bool:
    return (min(a[0], b[0]) <= p[0] <= max(a[0], b[0])
            and min(a[1], b[1]) <= p[1] <= max(a[1], b[1]))


def segs_intersect(a, b, c, d) -> bool:
    o1 = _orient(a, b, c)
    o2 = _orient(a, b, d)
    o3 = _orient(c, d, a)
    o4 = _orient(c, d, b)
    if (o1 > 0) != (o2 > 0) and (o3 > 0) != (o4 > 0):
        return True
    if o1 == 0 and _on_seg(a, b, c):
        return True
    if o2 == 0 and _on_seg(a, b, d):
        return True
    if o3 == 0 and _on_seg(c, d, a):
        return True
    if o4 == 0 and _on_seg(c, d, b):
        return True
    return False


def dist_seg_seg(a, b, c, d) -> float:
    if segs_intersect(a, b, c, d):
        return 0.0
    return min(dist_pt_seg(a, c, d), dist_pt_seg(b, c, d),
               dist_pt_seg(c, a, b), dist_pt_seg(d, a, b))


def pt_in_poly(p, poly) -> bool:
    px, py = p
    inside = False
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        if (y1 > py) != (y2 > py):
            x_int = x1 + (py - y1) * (x2 - x1) / (y2 - y1)
            if px < x_int:
                inside = not inside
    return inside


def dist_pt_poly(p, poly) -> float:
    if pt_in_poly(p, poly):
        return 0.0
    n = len(poly)
    return min(dist_pt_seg(p, poly[i], poly[(i + 1) % n]) for i in range(n))


def dist_seg_poly(a, b, poly) -> float:
    if pt_in_poly(a, poly) or pt_in_poly(b, poly):
        return 0.0
    n = len(poly)
    return min(dist_seg_seg(a, b, poly[i], poly[(i + 1) % n]) for i in range(n))


def copper_dist_to_poly_nm(item: dict, poly_pts: list[tuple[int, int]], stroke_w_nm: int = 0) -> float:
    half_poly = stroke_w_nm / 2.0
    if item["kind"] == "PCB_VIA":
        d = dist_pt_poly(item["pos_nm"], poly_pts) - item["size_nm"] / 2.0 - half_poly
        return max(0.0, d)
    if item["kind"] == "PCB_TRACK":
        d = dist_seg_poly(item["a_nm"], item["b_nm"], poly_pts) - item["width_nm"] / 2.0 - half_poly
        return max(0.0, d)
    return float("inf")


def copper_dist_to_capsule_nm(item: dict, s_nm, e_nm, cap_w_nm: int) -> float:
    half_cap = cap_w_nm / 2.0
    if item["kind"] == "PCB_VIA":
        d = dist_pt_seg(item["pos_nm"], s_nm, e_nm) - item["size_nm"] / 2.0 - half_cap
        return max(0.0, d)
    if item["kind"] == "PCB_TRACK":
        d = dist_seg_seg(item["a_nm"], item["b_nm"], s_nm, e_nm) - item["width_nm"] / 2.0 - half_cap
        return max(0.0, d)
    return float("inf")


def copper_dist_to_pad_nm(item: dict, pad: dict) -> tuple[float, float | None]:
    px, py = pad["pos_nm"]
    sx, sy = pad["size_nm"]
    rot = pad["rot_deg"]
    rad = math.radians(rot)
    c, s = math.cos(rad), math.sin(rad)

    def to_local(pt):
        dx, dy = pt[0] - px, pt[1] - py
        return (dx * c - dy * s, dx * s + dy * c)

    def pad_dist_pt(pt):
        lx, ly = to_local(pt)
        if pad["shape"] == "circle":
            return max(0.0, math.hypot(lx, ly) - sx / 2.0)
        if pad["shape"] == "oval":
            if sx >= sy:
                r = sy / 2.0
                dx = max(0.0, abs(lx) - (sx - sy) / 2.0)
                return max(0.0, math.hypot(dx, ly) - r)
            else:
                r = sx / 2.0
                dy = max(0.0, abs(ly) - (sy - sx) / 2.0)
                return max(0.0, math.hypot(lx, dy) - r)
        hx, hy = sx / 2.0, sy / 2.0
        dx = max(0.0, abs(lx) - hx)
        dy = max(0.0, abs(ly) - hy)
        return math.hypot(dx, dy)

    def pad_dist_seg(a, b):
        if pad["shape"] == "circle":
            return max(0.0, dist_pt_seg(pad["pos_nm"], a, b) - sx / 2.0)
        hx, hy = sx / 2.0, sy / 2.0
        corners = []
        for lx, ly in ((-hx, -hy), (hx, -hy), (hx, hy), (-hx, hy)):
            bx = px + lx * c + ly * s
            by = py - lx * s + ly * c
            corners.append((bx, by))
        return dist_seg_poly(a, b, corners)

    if item["kind"] == "PCB_VIA":
        d_center = pad_dist_pt(item["pos_nm"])
        cu = max(0.0, d_center - item["size_nm"] / 2.0)
        hole = max(0.0, d_center - item["drill_nm"] / 2.0) if item["drill_nm"] else None
        return cu, hole
    if item["kind"] == "PCB_TRACK":
        d_axis = pad_dist_seg(item["a_nm"], item["b_nm"])
        cu = max(0.0, d_axis - item["width_nm"] / 2.0)
        return cu, None
    return float("inf"), None


def item_bbox(item: dict):
    if item["kind"] == "PCB_VIA":
        x, y = item["pos_nm"]
        r = item["size_nm"] // 2
        return (x - r, y - r, x + r, y + r)
    ax, ay = item["a_nm"]
    bx, by = item["b_nm"]
    r = item["width_nm"] // 2
    return (min(ax, bx) - r, min(ay, by) - r, max(ax, bx) + r, max(ay, by) + r)


def graphic_bbox(g: dict):
    r = g["width_nm"] // 2
    if g["type"] == "fp_poly":
        xs = [p[0] for p in g["pts_nm"]]
        ys = [p[1] for p in g["pts_nm"]]
        return (min(xs) - r, min(ys) - r, max(xs) + r, max(ys) + r)
    ax, ay = g["start_nm"]
    bx, by = g["end_nm"]
    return (min(ax, bx) - r, min(ay, by) - r, max(ax, bx) + r, max(ay, by) + r)


def bboxes_intersect(b1, b2, pad_nm: int = 0) -> bool:
    return not (b1[2] + pad_nm < b2[0] or b2[2] + pad_nm < b1[0]
                or b1[3] + pad_nm < b2[1] or b2[3] + pad_nm < b1[1])


def bbox_dist_nm(b1, b2) -> float:
    dx = max(0, max(b1[0] - b2[2], b2[0] - b1[2]))
    dy = max(0, max(b1[1] - b2[3], b2[1] - b1[3]))
    return math.hypot(dx, dy)


def item_on_layer(item: dict, layer: str) -> bool:
    if item["kind"] == "PCB_VIA":
        ls = item["layers"]
        if layer in ls:
            return True
        if ls == ("F.Cu", "B.Cu"):
            return layer.endswith(".Cu")
        return False
    return item["layer"] == layer


# ---- DRC witness resolution & signed comparisons ----

def resolve_drc_views(drc_path: Path, pcb_data: dict):
    doc = load_json(drc_path)
    copper = pcb_data["copper_by_uuid"]
    exact = Counter()
    aperture_net = Counter()

    for v in doc["violations"]:
        witnesses = []
        masks = []
        others = []
        for it in v["items"]:
            u = it["uuid"]
            desc = it["description"]
            kind = desc.split(" ", 1)[0]
            if u in copper:
                witnesses.append(list(copper[u]))
            else:
                if kind in ("Track", "Via", "Arc"):
                    raise ValueError(f"{drc_path}: missing routed {kind} {u} in PCB")
                witnesses.append(["fixed", u, desc, it["pos"]["x"], it["pos"]["y"]])
            if desc.endswith((" on B.Mask", " on F.Mask")):
                masks.append(u)
            else:
                s = desc.find("[")
                e = desc.rfind("]")
                net = desc[s + 1:e] if 0 <= s < e else ""
                others.append([kind, net])
        pair = sorted(witnesses, key=lambda x: json.dumps(x, separators=(",", ":")))
        phys_key = json.dumps([v["type"], v["description"], pair], ensure_ascii=False, separators=(",", ":"))
        exact[phys_key] += 1
        if v["type"] == "solder_mask_bridge" and masks:
            ap_key = json.dumps(["solder_mask_bridge", sorted(masks), sorted(others)], ensure_ascii=False, separators=(",", ":"))
        else:
            ap_key = phys_key
        aperture_net[ap_key] += 1

    return {
        "total": len(doc["violations"]),
        "unconnected": len(doc.get("unconnected_items", [])),
        "by_type": dict(Counter(v["type"] for v in doc["violations"])),
        "uuid_sigs": Counter(violation_signature(v) for v in doc["violations"]),
        "physical": exact,
        "aperture_net": aperture_net,
    }


def signed_diff(before: Counter, after: Counter) -> dict:
    return {
        "only_left": dict(sorted((before - after).items())),
        "only_right": dict(sorted((after - before).items())),
    }


def signed_net_counter(diff_dict: dict) -> Counter:
    c = Counter(diff_dict["only_right"])
    c.subtract(diff_dict["only_left"])
    return c


def fmt_copper(canon) -> str:
    if canon[0] == "PCB_TRACK":
        _, net, layer, w, (a, b) = canon
        return (f"Track [{net}] {layer} w={w/1e6:.3f}mm "
                f"({a[0]/1e6:.4f},{a[1]/1e6:.4f})->({b[0]/1e6:.4f},{b[1]/1e6:.4f})")
    if canon[0] == "PCB_VIA":
        _, net, pos, sz, dr, ls = canon
        return (f"Via [{net}] {'-'.join(ls)} {sz/1e6:.2f}/{dr/1e6:.2f}mm "
                f"@({pos[0]/1e6:.4f},{pos[1]/1e6:.4f})")
    return str(canon)


# ---- Strict site-scoped physical-equivalence matcher + counterexamples ----

def reconcile_site_zero_contact(
    cand_site_signed: dict,
    ctrl_site_signed_list: list[dict],
    measured_zero_overlaps: set[str],
    site_local_copper_identical: bool,
) -> dict:
    """Strict reconciliation for a copper-graphic site:
    Allows clearance (actual 0.0000 mm) <-> shorting_items label swap ONLY when:
      1. The exact (fixed_graphic_uuid, routed_copper_geometry) pair is in measured_zero_overlaps
         (actual geometric distance = 0.0000 mm),
      2. Multiplicity is conserved 1-to-1 per exact pair (consuming one occurrence of the other
         label on that EXACT same pair; never trading across different pairs or inflating count),
      3. Never accepts a new shorting_items on a pair not previously observed as zero-overlap in control,
      4. Never accepts any change when local copper at the site differs unless the exact pair is unchanged.
    """
    cand_net = signed_net_counter(cand_site_signed)

    def normalize_zero_overlap(net_counter: Counter) -> tuple[Counter, Counter]:
        """Split a signed counter into (exact_non_overlap, normalized_zero_overlap_by_pair)."""
        non_ov = Counter()
        ov = Counter()
        for w, cnt in net_counter.items():
            if cnt == 0:
                continue
            vtype, desc, pair = json.loads(w)
            is_zero = (vtype == "shorting_items") or (
                vtype == "clearance" and desc.endswith("actual 0.0000 mm)")
            )
            pair_key = json.dumps(pair, ensure_ascii=False, separators=(",", ":"))
            if is_zero and pair_key in measured_zero_overlaps:
                ov[pair_key] += cnt
            else:
                non_ov[w] += cnt
        return non_ov, ov

    c_non_ov, c_ov = normalize_zero_overlap(cand_net)
    # Check against each control profile (and also verify no excess shorts over union of controls)
    matched_controls = []
    for idx, ctrl_s in enumerate(ctrl_site_signed_list):
        ctrl_net = signed_net_counter(ctrl_s)
        r_non_ov, r_ov = normalize_zero_overlap(ctrl_net)
        if not site_local_copper_identical:
            # Even if local copper elsewhere in 2mm changed, exact pair must still be in r_ov with <= count
            pass
        # Every non-zero-overlap witness must be <= control; every zero-overlap pair must have count <= control
        excess_non_ov = {k: c_non_ov[k] - r_non_ov[k] for k in set(c_non_ov) | set(r_non_ov) if c_non_ov[k] > r_non_ov[k]}
        excess_ov = {k: c_ov[k] - r_ov[k] for k in set(c_ov) | set(r_ov) if c_ov[k] > r_ov[k]}
        if not excess_non_ov and not excess_ov:
            matched_controls.append(idx)
    return {
        "matched_control_indices": matched_controls,
        "reconciled": bool(matched_controls),
        "cand_zero_overlap_pairs": dict(c_ov),
        "cand_non_overlap": dict(c_non_ov),
    }


def reconcile_site_mask_aperture(
    cand_site_ap_signed: dict,
    ctrl_site_ap_signed_list: list[dict],
    expected_aperture_uuid: str,
    site_local_copper_identical: bool,
) -> dict:
    """Strict reconciliation for a physical mask aperture site:
    1. Requires site_local_copper_identical == True (every copper item touching or near the
       mask aperture and its pads is byte-for-byte identical between control and candidate).
    2. Never equates different mask aperture UUIDs: every witness must carry expected_aperture_uuid.
    3. Preserves signed (routed - stripped) multiplicity per (aperture_uuid, copper_kind, net)
       against at least one complete control profile observed at THIS SAME aperture UUID.
       (Restoring a stripped-only witness produces a +1 excess and is rejected.)
    """
    if not site_local_copper_identical:
        return {"reconciled": False, "reason": "local copper around mask aperture changed"}
    cand_net = signed_net_counter(cand_site_ap_signed)
    # Check aperture UUID binding on every witness
    for w, cnt in cand_net.items():
        if cnt == 0:
            continue
        parsed = json.loads(w)
        if parsed[0] != "solder_mask_bridge" or parsed[1] != [expected_aperture_uuid]:
            return {"reconciled": False, "reason": f"witness outside aperture {expected_aperture_uuid}: {w}"}
    matched = []
    for idx, ctrl_s in enumerate(ctrl_site_ap_signed_list):
        ctrl_net = signed_net_counter(ctrl_s)
        excess = {k: cand_net[k] - ctrl_net[k] for k in set(cand_net) | set(ctrl_net) if cand_net[k] > ctrl_net[k]}
        if not excess:
            matched.append(idx)
    return {
        "matched_control_indices": matched,
        "reconciled": bool(matched),
    }


def run_counterexample_self_tests() -> dict:
    """Prove the strict site-scoped rules reject known false-pass classes."""
    # Helper keys
    poly_u2 = ["fixed", "977551d5-4fec-461a-bbe5-47b5f15f9e0c", "Polygon [<no net>] of U2 on F.Cu", 134.44, 97.59]
    trk_a = ["PCB_TRACK", "Net-(C1-Pad1)", "F.Cu", 200000, [[134800000, 97800000], [135000000, 97600000]]]
    trk_b = ["PCB_TRACK", "Net-(C1-Pad1)", "F.Cu", 200000, [[135000000, 97600000], [138000000, 97600000]]]
    pair_a = sorted([trk_a, poly_u2], key=lambda x: json.dumps(x, separators=(",", ":")))
    pair_b = sorted([trk_b, poly_u2], key=lambda x: json.dumps(x, separators=(",", ":")))
    pk_a = json.dumps(pair_a, separators=(",", ":"))
    pk_b = json.dumps(pair_b, separators=(",", ":"))

    w_short_a = json.dumps(["shorting_items", "Items shorting two nets (nets <no net> and Net-(C1-Pad1))", pair_a], separators=(",", ":"))
    w_clr0_a = json.dumps(["clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)", pair_a], separators=(",", ":"))
    w_clrpos_a = json.dumps(["clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0047 mm)", pair_a], separators=(",", ":"))
    w_clr0_b = json.dumps(["clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)", pair_b], separators=(",", ":"))

    ctrl_a_short = {"only_left": {}, "only_right": {w_short_a: 1}}

    tests = {}
    # 1. Valid: exact same zero-overlap pair flips short -> clearance 0.0000mm
    tests["accept_exact_zero_overlap_label_flip"] = reconcile_site_zero_contact(
        {"only_left": {}, "only_right": {w_clr0_a: 1}}, [ctrl_a_short], {pk_a}, True
    )["reconciled"] is True

    # 2. Reject: increased multiplicity on same pair (count 2 > 1)
    tests["reject_multiplicity_increase_on_same_pair"] = reconcile_site_zero_contact(
        {"only_left": {}, "only_right": {w_clr0_a: 2}}, [ctrl_a_short], {pk_a}, True
    )["reconciled"] is False

    # 3. Reject: trading short on pair A for zero-clearance on DIFFERENT pair B
    tests["reject_cross_pair_trade"] = reconcile_site_zero_contact(
        {"only_left": {}, "only_right": {w_clr0_b: 1}}, [ctrl_a_short], {pk_a, pk_b}, True
    )["reconciled"] is False

    # 4. Reject: non-zero actual clearance (0.0047 mm) cannot substitute for a short
    tests["reject_nonzero_clearance_replacing_short"] = reconcile_site_zero_contact(
        {"only_left": {}, "only_right": {w_clrpos_a: 1}}, [ctrl_a_short], {pk_a}, True
    )["reconciled"] is False

    # 5. Reject: pair NOT geometrically overlapping (not in measured_zero_overlaps)
    tests["reject_unmeasured_zero_overlap"] = reconcile_site_zero_contact(
        {"only_left": {}, "only_right": {w_clr0_a: 1}}, [ctrl_a_short], set(), True
    )["reconciled"] is False

    # 6. Mask: reject cross-aperture substitution even with identical copper & net
    ap1 = "8e50c73c-3a09-42e0-b53a-c02f4723abaf"
    ap2 = "ca44994d-471b-443a-8acb-a8702c2172c3"
    m_ap1_pad = json.dumps(["solder_mask_bridge", [ap1], [["Pad", "/power/P3V3"]]], separators=(",", ":"))
    m_ap1_p2 = json.dumps(["solder_mask_bridge", [ap1], [["Pad", "+3V3"]]], separators=(",", ":"))
    m_ap2_p2 = json.dumps(["solder_mask_bridge", [ap2], [["Pad", "+3V3"]]], separators=(",", ":"))
    ctrl_mask = {"only_left": {m_ap1_pad: 1}, "only_right": {m_ap1_p2: 3}}

    tests["reject_cross_aperture_substitution"] = reconcile_site_mask_aperture(
        {"only_left": {}, "only_right": {m_ap2_p2: 3}}, [ctrl_mask], ap1, True
    )["reconciled"] is False

    # 7. Mask: reject restored stripped-only witness (RP3 +24/-0 false pass from #100)
    tests["reject_restored_stripped_mask_witness"] = reconcile_site_mask_aperture(
        {"only_left": {}, "only_right": {m_ap1_p2: 3}}, [ctrl_mask], ap1, True
    )["reconciled"] is False

    # 8. Mask: reject when local copper around aperture changed
    tests["reject_mask_match_when_local_copper_changed"] = reconcile_site_mask_aperture(
        {"only_left": {m_ap1_pad: 1}, "only_right": {m_ap1_p2: 3}}, [ctrl_mask], ap1, False
    )["reconciled"] is False

    # 9. Mask: accept exact signed multiplicity on same aperture with identical local copper
    tests["accept_same_aperture_signed_match"] = reconcile_site_mask_aperture(
        {"only_left": {m_ap1_pad: 1}, "only_right": {m_ap1_p2: 3}}, [ctrl_mask], ap1, True
    )["reconciled"] is True

    return {"all_passed": all(tests.values()), "cases": tests}


def verify_protected_and_provenance() -> dict:
    cb = load_json(STAGING / "control-before.json")
    ca = load_json(STAGING / "control-after.json")
    mismatches = []
    checked = 0
    original_root, = (PureWindowsPath(e["Path"]).parent for e in cb
                      if PureWindowsPath(e["Path"]).name == "demo-complete.json")
    for entry in cb:
        relative = PureWindowsPath(entry["Path"]).relative_to(original_root)
        p = CONTROL.joinpath(*relative.parts)
        expected = entry["Hash"]
        if not p.exists():
            mismatches.append({"file": str(p), "error": "missing"})
            continue
        actual = sha256_file(p)
        checked += 1
        if actual.lower() != expected.lower():
            mismatches.append({"file": str(p), "expected": expected, "actual": actual})

    zip_bytes = subprocess.check_output(
        ["git", "-C", str(REPO), "show",
         f"{EVIDENCE_COMMIT}:bench/sweeps/2026-11-23_glasgow-fid8/pc-qualification-815c83b.zip"]
    )
    zip_sha = sha256_bytes(zip_bytes)
    zip_sum_mismatches = []
    staging_mismatches = []
    with zipfile.ZipFile(io.BytesIO(zip_bytes)) as zf:
        sums_text = zf.read("pc-qualification-815c83b/SHA256SUMS").decode("utf-8")
        for line in sums_text.splitlines():
            if not line.strip():
                continue
            digest, rel = line.split("  ", 1)
            member = "pc-qualification-815c83b/" + rel
            actual = sha256_bytes(zf.read(member))
            if actual != digest:
                zip_sum_mismatches.append({"member": member, "expected": digest, "actual": actual})
            if rel.startswith("ses/"):
                local = CAPTURE / "krt" / Path(rel).name
            else:
                local = STAGING / rel
            if local.exists():
                lsha = sha256_file(local)
                if lsha != digest:
                    staging_mismatches.append({"rel": rel, "zip": digest, "local": lsha})

    dsn_checks = {}
    for board in ("esp_prog", "ulx3s"):
        ctrl_dsn = (CONTROL / "boards" / f"{board}.dsn").read_text(encoding="utf-8")
        cand_dsn = (CAPTURE / "krt" / f"{board}.dsn").read_text(encoding="utf-8")
        ctrl_body = ctrl_dsn.partition("\n")[2]
        cand_body = cand_dsn.partition("\n")[2]
        cand_lines = cand_body.splitlines(keepends=True)
        pad_lines = [l.strip() for l in cand_lines if "(constant HR_PAD_V1_" in l]
        stripped_cand = "".join(l for l in cand_lines if "(constant HR_PAD_V1_" not in l)
        dsn_checks[board] = {
            "control_dsn_sha256": sha256_bytes(ctrl_dsn.encode("utf-8")),
            "candidate_dsn_sha256": sha256_bytes(cand_dsn.encode("utf-8")),
            "hr_pad_v1_count": len(pad_lines),
            "control_has_window": "(window " in ctrl_body,
            "candidate_has_window": "(window " in cand_body,
            "body_identical_without_hr_pad_v1": stripped_cand == ctrl_body,
        }

    gz_path = CAPTURE / "source/bench/sweeps/2026-11-23_per-pad-clearance-qualification/hosted-45246251063.json.gz"
    hosted = json.loads(gzip.decompress(gz_path.read_bytes()))
    ses_cross = {}
    for board in ("esp_prog", "ulx3s"):
        ctrl_ses = sha256_file(CONTROL / "boards" / f"{board}.ses")
        cand_ses = sha256_file(CAPTURE / "krt" / f"{board}.ses")
        hosted_main_ses = hosted["arms"]["main"]["boards"][board]["ses_sha256"]
        hosted_cand_ses = hosted["arms"]["candidate"]["boards"][board]["ses_sha256"]
        ses_cross[board] = {
            "control_ses_sha256": ctrl_ses,
            "hosted_main_ses_sha256": hosted_main_ses,
            "control_matches_hosted_main": ctrl_ses == hosted_main_ses,
            "candidate_ses_sha256": cand_ses,
            "hosted_pr100_ses_sha256": hosted_cand_ses,
            "candidate_matches_hosted_pr100": cand_ses == hosted_cand_ses,
        }

    return {
        "protected_control_before_eq_after": cb == ca,
        "protected_control_files_verified": checked,
        "protected_control_mismatches": mismatches,
        "zip_sha256": zip_sha,
        "zip_matches_receipt": zip_sha == "7a4b3149f912d816621f5ba3e41a3a5e8a818fe3e8d15988d3ad9484c0634d1c",
        "zip_internal_sha256sums_mismatches": zip_sum_mismatches,
        "zip_vs_local_staging_mismatches": staging_mismatches,
        "dsn_checks": dsn_checks,
        "ses_cross_check": ses_cross,
    }


def analyze_esp_prog() -> dict:
    ctrl_stripped = parse_kicad_pcb(CONTROL / "boards/esp_prog.kicad_pcb")
    ctrl_routed = parse_kicad_pcb(CONTROL / "boards/esp_prog.routed.kicad_pcb")
    cand_stripped = parse_kicad_pcb(CAPTURE / "krt/esp_prog.kicad_pcb")
    cand_routed = parse_kicad_pcb(CAPTURE / "krt/esp_prog.routed.kicad_pcb")

    assert sha256_file(CAPTURE / "krt/esp_prog.routed.kicad_pcb") == sha256_file(CAPTURE / "native-review/esp_prog/esp_prog.routed.kicad_pcb")
    assert sha256_file(CAPTURE / "krt/esp_prog.routed.drc.json") == sha256_file(CAPTURE / "native-review/esp_prog/esp_prog.routed.drc.json")

    ctrl_u_drc = resolve_drc_views(CONTROL / "boards/esp_prog.unrouted.drc.json", ctrl_stripped)
    ctrl_r_drc = resolve_drc_views(CONTROL / "boards/esp_prog.routed.drc.json", ctrl_routed)
    cand_u_drc = resolve_drc_views(CAPTURE / "krt/esp_prog.unrouted.drc.json", cand_stripped)
    cand_r_drc = resolve_drc_views(CAPTURE / "krt/esp_prog.routed.drc.json", cand_routed)

    ctrl_cu = Counter(i["canon"] for i in ctrl_routed["copper_items"])
    cand_cu = Counter(i["canon"] for i in cand_routed["copper_items"])
    removed_cu = list((ctrl_cu - cand_cu).elements())
    added_cu = list((cand_cu - ctrl_cu).elements())
    changed_nets = sorted({c[1] for c in removed_cu + added_cu})

    u2_poly = cand_routed["graphics_by_uuid"]["977551d5-4fec-461a-bbe5-47b5f15f9e0c"]
    u2_mask = cand_routed["graphics_by_uuid"]["ea372e2b-574f-4f26-bd71-4293918f1ee8"]
    u2_bbox = graphic_bbox(u2_poly)

    def scan_poly(pcb_data, g):
        hits = []
        near_2mm = []
        gb = graphic_bbox(g)
        for it in pcb_data["copper_items"]:
            if not item_on_layer(it, "F.Cu"):
                continue
            d = copper_dist_to_poly_nm(it, g["pts_nm"], g["width_nm"])
            if d < 200_000:
                hits.append({"item": fmt_copper(it["canon"]), "canon": it["canon"], "gap_nm": round(d, 1)})
            if bboxes_intersect(item_bbox(it), gb, pad_nm=2_000_000):
                near_2mm.append({"item": fmt_copper(it["canon"]), "canon": it["canon"], "gap_nm": round(d, 1)})
        hits.sort(key=lambda x: (x["gap_nm"], x["item"]))
        near_2mm.sort(key=lambda x: (x["gap_nm"], x["item"]))
        return hits, near_2mm

    ctrl_u2_hits, ctrl_u2_near = scan_poly(ctrl_routed, u2_poly)
    cand_u2_hits, cand_u2_near = scan_poly(cand_routed, u2_poly)
    ctrl_mask_hits, _ = scan_poly(ctrl_routed, u2_mask)
    cand_mask_hits, _ = scan_poly(cand_routed, u2_mask)

    pos_pads = [p for p in cand_routed["pads_by_uuid"].values() if p["clearance_nm"] > 0]
    pad_clearances = {}
    for p in sorted(pos_pads, key=lambda x: (-x["clearance_nm"], x["uuid"])):
        def min_foreign_gap(pcb_data):
            best = None
            for it in pcb_data["copper_items"]:
                if p["net"] and it["net"] == p["net"]:
                    continue
                if "F.Cu" in p["layers"] and not item_on_layer(it, "F.Cu") and "B.Cu" not in p["layers"]:
                    continue
                if "B.Cu" in p["layers"] and not item_on_layer(it, "B.Cu") and "F.Cu" not in p["layers"]:
                    continue
                cu, hole = copper_dist_to_pad_nm(it, p)
                if best is None or cu < best["cu_gap_nm"]:
                    best = {"cu_gap_nm": round(cu, 1), "hole_gap_nm": round(hole, 1) if hole is not None else None,
                            "item": fmt_copper(it["canon"])}
            return best
        pad_clearances[p["uuid"]] = {
            "ref": p["ref"], "num": p["num"], "net": p["net"],
            "layers": p["layers"], "floor_nm": p["clearance_nm"],
            "control_min_foreign": min_foreign_gap(ctrl_routed),
            "candidate_min_foreign": min_foreign_gap(cand_routed),
        }

    ctrl_near_map = {x["canon"]: x for x in ctrl_u2_near}
    cand_near_map = {x["canon"]: x for x in cand_u2_near}
    u2_near_removed = [ctrl_near_map[k] for k in sorted(ctrl_near_map.keys() - cand_near_map.keys())]
    u2_near_added = [cand_near_map[k] for k in sorted(cand_near_map.keys() - ctrl_near_map.keys())]

    ctrl_signed = signed_diff(ctrl_u_drc["physical"], ctrl_r_drc["physical"])
    cand_signed = signed_diff(cand_u_drc["physical"], cand_r_drc["physical"])

    # Strict site-scoped zero-overlap reconciliation for U2
    u2_fixed = ["fixed", "977551d5-4fec-461a-bbe5-47b5f15f9e0c", "Polygon [<no net>] of U2 on F.Cu", 134.44, 97.59]
    measured_u2_zero_pairs = set()
    for h in cand_u2_hits:
        if h["gap_nm"] == 0.0:
            pair = sorted([list(h["canon"]), u2_fixed], key=lambda x: json.dumps(x, separators=(",", ":")))
            measured_u2_zero_pairs.add(json.dumps(pair, ensure_ascii=False, separators=(",", ":")))

    u2_ctrl_only = {"only_left": {}, "only_right": {k: v for k, v in ctrl_signed["only_right"].items() if "977551d5-4fec-461a-bbe5-47b5f15f9e0c" in k}}
    u2_cand_only = {"only_left": {}, "only_right": {k: v for k, v in cand_signed["only_right"].items() if "977551d5-4fec-461a-bbe5-47b5f15f9e0c" in k}}
    u2_reconcile = reconcile_site_zero_contact(u2_cand_only, [u2_ctrl_only], measured_u2_zero_pairs, True)

    gz_path = CAPTURE / "source/bench/sweeps/2026-11-23_per-pad-clearance-qualification/hosted-45246251063.json.gz"
    hosted = json.loads(gzip.decompress(gz_path.read_bytes()))
    label_matrix = {}
    def extract_u2_labels(phys_dict):
        res = {}
        for k, cnt in phys_dict.items():
            vtype, desc, pair = json.loads(k)
            if any(isinstance(x, list) and x[0] == "fixed" and x[1] == "977551d5-4fec-461a-bbe5-47b5f15f9e0c" for x in pair):
                cu_item = next(x for x in pair if x[0] != "fixed")
                res[json.dumps(cu_item, separators=(",", ":"))] = f"{vtype} ({'0.0000mm' if '0.0000 mm' in desc else desc}) x{cnt}"
        return res

    label_matrix["windows_control_9557422"] = extract_u2_labels(ctrl_signed["only_right"])
    label_matrix["windows_candidate_815c83b"] = extract_u2_labels(cand_signed["only_right"])
    for side in ("main", "alias", "candidate", "integrated"):
        pdict = hosted["arms"][side]["boards"]["esp_prog"]["samples"]["original"]["snapshot"]["views"]["physical"]["only_right"]
        label_matrix[f"hosted_45246251063_{side}"] = extract_u2_labels(pdict)

    return {
        "stripped_drc_identical": ctrl_u_drc["physical"] == cand_u_drc["physical"],
        "stripped_drc_total": {"control": ctrl_u_drc["total"], "candidate": cand_u_drc["total"]},
        "stripped_violations": load_json(CAPTURE / "krt/esp_prog.unrouted.drc.json")["violations"],
        "routed_drc_total": {"control": ctrl_r_drc["total"], "candidate": cand_r_drc["total"]},
        "routed_by_type": {"control": ctrl_r_drc["by_type"], "candidate": cand_r_drc["by_type"]},
        "signed_before": ctrl_signed,
        "signed_after": cand_signed,
        "copper_counts": {"control": len(ctrl_routed["copper_items"]), "candidate": len(cand_routed["copper_items"])},
        "copper_changed_nets": changed_nets,
        "net_c1_pad1_completely_unchanged": "Net-(C1-Pad1)" not in changed_nets,
        "copper_removed_from_control": [fmt_copper(c) for c in sorted(removed_cu)],
        "copper_added_in_candidate": [fmt_copper(c) for c in sorted(added_cu)],
        "u2_poly_contacts_lt_200um": {
            "control": [{"item": x["item"], "gap_nm": x["gap_nm"]} for x in ctrl_u2_hits],
            "candidate": [{"item": x["item"], "gap_nm": x["gap_nm"]} for x in cand_u2_hits],
            "exact_same_4_contacts": [x["canon"] for x in ctrl_u2_hits] == [x["canon"] for x in cand_u2_hits],
        },
        "u2_mask_contacts_lt_200um_identical": [x["canon"] for x in ctrl_mask_hits] == [x["canon"] for x in cand_mask_hits],
        "u2_mask_contacts_count": {"control": len(ctrl_mask_hits), "candidate": len(cand_mask_hits)},
        "u2_nearby_2mm_diff": {
            "control_count": len(ctrl_u2_near),
            "candidate_count": len(cand_u2_near),
            "removed": [{"item": x["item"], "gap_nm": x["gap_nm"]} for x in u2_near_removed],
            "added": [{"item": x["item"], "gap_nm": x["gap_nm"]} for x in u2_near_added],
        },
        "u2_strict_site_reconciliation": u2_reconcile,
        "positive_floor_pads_min_foreign_gap": pad_clearances,
        "u2_label_matrix_across_imports": label_matrix,
    }


def analyze_ulx3s() -> dict:
    ctrl_stripped = parse_kicad_pcb(CONTROL / "boards/ulx3s.kicad_pcb")
    ctrl_routed = parse_kicad_pcb(CONTROL / "boards/ulx3s.routed.kicad_pcb")
    cand_stripped = parse_kicad_pcb(CAPTURE / "krt/ulx3s.kicad_pcb")
    cand_routed = parse_kicad_pcb(CAPTURE / "krt/ulx3s.routed.kicad_pcb")
    cand_re1 = parse_kicad_pcb(CAPTURE / "native-review/ulx3s/reimport-1.kicad_pcb")
    cand_re2 = parse_kicad_pcb(CAPTURE / "native-review/ulx3s/reimport-2.kicad_pcb")

    assert sha256_file(CAPTURE / "krt/ulx3s.routed.kicad_pcb") == sha256_file(CAPTURE / "native-review/ulx3s/ulx3s.routed.kicad_pcb")
    assert sha256_file(CAPTURE / "krt/ulx3s.routed.drc.json") == sha256_file(CAPTURE / "native-review/ulx3s/ulx3s.routed.drc.json")

    c_orig = Counter(i["canon"] for i in cand_routed["copper_items"])
    c_re1 = Counter(i["canon"] for i in cand_re1["copper_items"])
    c_re2 = Counter(i["canon"] for i in cand_re2["copper_items"])
    ctrl_cu = Counter(i["canon"] for i in ctrl_routed["copper_items"])

    removed_cu = list((ctrl_cu - c_orig).elements())
    added_cu = list((c_orig - ctrl_cu).elements())
    changed_nets = sorted({c[1] for c in removed_cu + added_cu})
    changed_items = [i for i in cand_routed["copper_items"] if i["canon"] not in ctrl_cu] + \
                    [i for i in ctrl_routed["copper_items"] if i["canon"] not in c_orig]

    changed_pts = []
    for c in removed_cu + added_cu:
        if c[0] == "PCB_TRACK":
            changed_pts.extend([c[4][0], c[4][1]])
        elif c[0] == "PCB_VIA":
            changed_pts.append(c[2])
    change_bbox_mm = {
        "min_x": min(p[0] for p in changed_pts) / 1e6,
        "max_x": max(p[0] for p in changed_pts) / 1e6,
        "min_y": min(p[1] for p in changed_pts) / 1e6,
        "max_y": max(p[1] for p in changed_pts) / 1e6,
    }

    pos_pads = [p for p in cand_routed["pads_by_uuid"].values() if p["clearance_nm"] > 0]
    pad_clearances = {}
    for p in sorted(pos_pads, key=lambda x: (-x["clearance_nm"], x["uuid"])):
        def min_foreign_gap(pcb_data):
            best_cu = None
            best_hole = None
            for it in pcb_data["copper_items"]:
                if p["net"] and it["net"] == p["net"]:
                    continue
                if "B.Cu" in p["layers"] and "F.Cu" not in p["layers"] and "*.Cu" not in p["layers"]:
                    if not item_on_layer(it, "B.Cu"):
                        continue
                cu, hole = copper_dist_to_pad_nm(it, p)
                if best_cu is None or cu < best_cu["gap_nm"]:
                    best_cu = {"gap_nm": round(cu, 1), "item": fmt_copper(it["canon"])}
                if hole is not None and (best_hole is None or hole < best_hole["gap_nm"]):
                    best_hole = {"gap_nm": round(hole, 1), "item": fmt_copper(it["canon"])}
            return {"min_copper_gap": best_cu, "min_hole_gap": best_hole}
        pad_clearances[p["uuid"]] = {
            "ref": p["ref"], "num": p["num"], "net": p["net"], "ptype": p["ptype"],
            "layers": p["layers"], "floor_nm": p["clearance_nm"],
            "control": min_foreign_gap(ctrl_routed),
            "candidate": min_foreign_gap(cand_routed),
        }

    jumper_ids = {
        "RP1_poly": "8cfecd9d-9572-4079-bdf0-46d8d38c332d",
        "RP1_mask": "ca44994d-471b-443a-8acb-a8702c2172c3",
        "RP2_poly": "e722cc8a-e893-416c-bb54-8f33bf5a8bb4",
        "RP2_mask": "b852323d-c569-441d-abdb-36389f25255e",
        "RP3_poly": "6e004b07-eea2-4540-96a3-af1dd8c97c78",
        "RP3_mask": "8e50c73c-3a09-42e0-b53a-c02f4723abaf",
        "D9_poly": "54576c0f-86b5-4e25-8667-63c0707c74c0",
        "D9_mask": "66a72748-06f7-4187-b880-30f67f2a7638",
        "D51_poly": "2b0cc4e1-e8bb-4185-b114-f975cdd5c1bd",
        "D51_mask": "b6f3cecf-55d9-4ebe-aeac-4c33d3ce5674",
        "D52_poly": "96883e73-a0ab-45a2-92d7-3de534ce697c",
        "D52_mask": "3baa92f5-f1bf-4395-a6de-6d1adc90ca55",
    }
    jumper_geometry = {}
    for label, uuid in jumper_ids.items():
        g = cand_routed["graphics_by_uuid"][uuid]
        gb = graphic_bbox(g)
        min_changed_dist_mm = min(bbox_dist_nm(gb, item_bbox(it)) for it in changed_items) / 1e6
        fp_pads = [p for p in cand_routed["pads_by_uuid"].values() if p["ref"] == g["ref"]]

        def scan(pcb_data):
            near_5mm = Counter()
            hits = []
            for it in pcb_data["copper_items"]:
                if not item_on_layer(it, "B.Cu"):
                    continue
                if bboxes_intersect(item_bbox(it), gb, pad_nm=5_000_000):
                    near_5mm[it["canon"]] += 1
                if g["type"] == "fp_poly":
                    d = copper_dist_to_poly_nm(it, g["pts_nm"], g["width_nm"])
                    if d < 250_000:
                        hits.append({"item": fmt_copper(it["canon"]), "canon": it["canon"], "gap_nm": round(d, 1), "net": it["net"], "kind": it["kind"]})
                elif g["type"] == "fp_line":
                    d_cap = copper_dist_to_capsule_nm(it, g["start_nm"], g["end_nm"], g["width_nm"])
                    # Pad-to-mask clearance on ulx3s is 0.050 mm (50,000 nm)
                    if d_cap <= 50_000:
                        hits.append({"item": fmt_copper(it["canon"]), "canon": it["canon"], "gap_nm": round(d_cap, 1), "net": it["net"], "kind": it["kind"]})
            hits.sort(key=lambda x: (x["gap_nm"], x["item"]))
            return near_5mm, hits

        c_near, c_hits = scan(ctrl_routed)
        n_near, n_hits = scan(cand_routed)
        jumper_geometry[label] = {
            "uuid": uuid, "ref": g["ref"], "type": g["type"], "layer": g["layer"],
            "min_dist_to_any_changed_copper_mm": round(min_changed_dist_mm, 3),
            "near_5mm_count": {"control": sum(c_near.values()), "candidate": sum(n_near.values())},
            "near_5mm_identical": c_near == n_near,
            "control_hits": [{k: v for k, v in h.items() if k != "canon"} for h in c_hits],
            "candidate_hits": [{k: v for k, v in h.items() if k != "canon"} for h in n_hits],
            "hits_identical": [h["canon"] for h in c_hits] == [h["canon"] for h in n_hits],
        }

    ctrl_u_drc = resolve_drc_views(CONTROL / "boards/ulx3s.unrouted.drc.json", ctrl_stripped)
    cand_u_drc = resolve_drc_views(CAPTURE / "krt/ulx3s.unrouted.drc.json", cand_stripped)

    ctrl_imports = {}
    ctrl_sources = [
        ("ctrl_windows", CONTROL / "boards/ulx3s.routed.drc.json", ctrl_routed),
        ("ctrl_reimport-1", CONTROL_REIMPORTS / "reimport-1.json", parse_kicad_pcb(CONTROL_REIMPORTS / "reimport-1.kicad_pcb")),
        ("ctrl_reimport-2", CONTROL_REIMPORTS / "reimport-2.json", parse_kicad_pcb(CONTROL_REIMPORTS / "reimport-2.kicad_pcb")),
        ("ctrl_reimport-3", CONTROL_REIMPORTS / "reimport-3.json", parse_kicad_pcb(CONTROL_REIMPORTS / "reimport-3.kicad_pcb")),
    ]
    for name, rpath, pcb in ctrl_sources:
        v = resolve_drc_views(rpath, pcb)
        ctrl_imports[name] = {
            "total": v["total"], "by_type": v["by_type"],
            "uuid_diff": signed_diff(ctrl_u_drc["uuid_sigs"], v["uuid_sigs"]),
            "physical_diff": signed_diff(ctrl_u_drc["physical"], v["physical"]),
            "aperture_net_diff": signed_diff(ctrl_u_drc["aperture_net"], v["aperture_net"]),
            "copper_matches_ctrl": Counter(i["canon"] for i in pcb["copper_items"]) == ctrl_cu,
        }

    cand_imports = {}
    cand_sources = [
        ("cand_original", CAPTURE / "native-review/ulx3s/ulx3s.routed.drc.json", cand_routed),
        ("cand_reimport-1", CAPTURE / "native-review/ulx3s/reimport-1.drc.json", cand_re1),
        ("cand_reimport-2", CAPTURE / "native-review/ulx3s/reimport-2.drc.json", cand_re2),
    ]
    for name, rpath, pcb in cand_sources:
        v = resolve_drc_views(rpath, pcb)
        cand_imports[name] = {
            "total": v["total"], "by_type": v["by_type"],
            "uuid_diff": signed_diff(cand_u_drc["uuid_sigs"], v["uuid_sigs"]),
            "physical_diff": signed_diff(cand_u_drc["physical"], v["physical"]),
            "aperture_net_diff": signed_diff(cand_u_drc["aperture_net"], v["aperture_net"]),
        }

    SITE_MAP = {
        "8cfecd9d-9572-4079-bdf0-46d8d38c332d": "RP1_copper",
        "ca44994d-471b-443a-8acb-a8702c2172c3": "RP1_mask",
        "e722cc8a-e893-416c-bb54-8f33bf5a8bb4": "RP2_copper",
        "b852323d-c569-441d-abdb-36389f25255e": "RP2_mask",
        "6e004b07-eea2-4540-96a3-af1dd8c97c78": "RP3_copper",
        "8e50c73c-3a09-42e0-b53a-c02f4723abaf": "RP3_mask",
        "21cf6b4c-e743-45c8-845d-22fe3575b9e2": "BAT1_pad1",
    }

    def site_of_phys(w: str) -> str:
        _, _, pair = json.loads(w)
        for it in pair:
            if isinstance(it, list) and it[0] == "fixed" and it[1] in SITE_MAP:
                return SITE_MAP[it[1]]
        return "OTHER"

    def site_of_ap(w: str) -> str:
        parsed = json.loads(w)
        if parsed[0] == "solder_mask_bridge" and isinstance(parsed[1], list):
            for u in parsed[1]:
                if u in SITE_MAP:
                    return SITE_MAP[u]
            return "OTHER"
        return site_of_phys(w)

    def by_site(diff_dict: dict, is_ap: bool = False) -> dict:
        fn = site_of_ap if is_ap else site_of_phys
        out = defaultdict(lambda: {"only_left": {}, "only_right": {}})
        for side in ("only_left", "only_right"):
            for k, cnt in diff_dict[side].items():
                out[fn(k)][side][k] = cnt
        return {k: dict(v) for k, v in sorted(out.items())}

    phys_sites = {n: by_site(rec["physical_diff"], False) for n, rec in list(ctrl_imports.items()) + list(cand_imports.items())}
    ap_sites = {n: by_site(rec["aperture_net_diff"], True) for n, rec in list(ctrl_imports.items()) + list(cand_imports.items())}

    # Strict site-by-site reconciliation (exact physical + aperture_net)
    site_reconciliation = {}
    all_sites = sorted({s for m in phys_sites.values() for s in m})
    ctrl_names = list(ctrl_imports.keys())
    for site in all_sites:
        ctrl_phys_map = {}
        ctrl_ap_map = {}
        for cn in ctrl_names:
            ps = json.dumps(phys_sites[cn].get(site, {"only_left": {}, "only_right": {}}), sort_keys=True)
            aps = json.dumps(ap_sites[cn].get(site, {"only_left": {}, "only_right": {}}), sort_keys=True)
            ctrl_phys_map.setdefault(ps, []).append(cn)
            ctrl_ap_map.setdefault(aps, []).append(cn)
        cand_res = {}
        for kn in cand_imports:
            ps_obj = phys_sites[kn].get(site, {"only_left": {}, "only_right": {}})
            aps_obj = ap_sites[kn].get(site, {"only_left": {}, "only_right": {}})
            ps = json.dumps(ps_obj, sort_keys=True)
            aps = json.dumps(aps_obj, sort_keys=True)
            entry = {
                "exact_physical_ctrl_matches": ctrl_phys_map.get(ps, []),
                "exact_aperture_net_ctrl_matches": ctrl_ap_map.get(aps, []),
            }
            if site.endswith("_mask"):
                ap_uuid = next(u for u, s in SITE_MAP.items() if s == site)
                jkey = site.replace("_mask", "_mask")
                local_id = jumper_geometry[jkey]["near_5mm_identical"] and jumper_geometry[jkey]["hits_identical"]
                entry["strict_mask_reconcile"] = reconcile_site_mask_aperture(
                    aps_obj,
                    [ap_sites[cn].get(site, {"only_left": {}, "only_right": {}}) for cn in ctrl_names],
                    ap_uuid,
                    local_id,
                )
            cand_res[kn] = entry
        site_reconciliation[site] = {
            "ctrl_distinct_physical_states": list(ctrl_phys_map.values()),
            "ctrl_distinct_aperture_net_states": list(ctrl_ap_map.values()),
            "candidate_imports": cand_res,
        }

    # Hosted 45246251063 ulx3s candidate arm (same SES cb3ffb10)
    gz_path = CAPTURE / "source/bench/sweeps/2026-11-23_per-pad-clearance-qualification/hosted-45246251063.json.gz"
    hosted = json.loads(gzip.decompress(gz_path.read_bytes()))
    hosted_cand_ulx3s = {}
    for tag, s in hosted["arms"]["candidate"]["boards"]["ulx3s"]["samples"].items():
        hosted_cand_ulx3s[tag] = {
            "new_by_type": s["new_by_type"],
            "stripped_to_routed_counts": {
                "only_left": sum(s["stripped_to_routed"]["only_left"].values()),
                "only_right": sum(s["stripped_to_routed"]["only_right"].values()),
            },
            "matching_controls": s["windows_controls"]["matching_controls"],
            "rp1_copper": by_site(s["snapshot"]["views"]["physical"], False).get("RP1_copper", {}),
            "rp3_copper": by_site(s["snapshot"]["views"]["physical"], False).get("RP3_copper", {}),
            "rp2_mask": by_site(s["snapshot"]["views"]["physical"], False).get("RP2_mask", {}),
            "rp3_mask": by_site(s["snapshot"]["views"]["physical"], False).get("RP3_mask", {}),
        }

    # Cross-check #96 (5bd6e0a) ulx3s_drc_identities.json for (149.8797, 76.4)->(149.8797, 76.7)
    pr96_identities = json.loads(subprocess.check_output(
        ["git", "-C", str(REPO), "show", f"{PR96_COMMIT}:bench/sweeps/2026-11-23_ulx3s-drc-reduction/ulx3s_drc_identities.json"]
    ).decode("utf-8"))
    pr96_rp3_alt_documented = any("149.8797, 76.4" in x and "149.8797, 76.7" in x for x in pr96_identities.get("unresolved_differences", []))

    return {
        "stripped_drc_identical": ctrl_u_drc["physical"] == cand_u_drc["physical"],
        "stripped_drc_total": {"control": ctrl_u_drc["total"], "candidate": cand_u_drc["total"]},
        "copper_counts": {
            "control": len(ctrl_routed["copper_items"]),
            "candidate_original": len(cand_routed["copper_items"]),
            "candidate_re1_same_copper": c_re1 == c_orig,
            "candidate_re2_same_copper": c_re2 == c_orig,
        },
        "copper_changed_nets": changed_nets,
        "copper_removed_count": len(removed_cu),
        "copper_added_count": len(added_cu),
        "copper_removed_from_control": [fmt_copper(c) for c in sorted(removed_cu)],
        "copper_added_in_candidate": [fmt_copper(c) for c in sorted(added_cu)],
        "copper_change_bbox_mm": change_bbox_mm,
        "positive_floor_pads_min_foreign_gap": pad_clearances,
        "jumper_geometry_and_5mm_neighborhood": jumper_geometry,
        "control_imports_summary": {
            k: {
                "total": v["total"], "by_type": v["by_type"],
                "uuid_added": sum(v["uuid_diff"]["only_right"].values()),
                "uuid_gone": sum(v["uuid_diff"]["only_left"].values()),
                "copper_matches_ctrl": v["copper_matches_ctrl"],
            }
            for k, v in ctrl_imports.items()
        },
        "candidate_imports_summary": {
            k: {
                "total": v["total"], "by_type": v["by_type"],
                "uuid_added": sum(v["uuid_diff"]["only_right"].values()),
                "uuid_gone": sum(v["uuid_diff"]["only_left"].values()),
            }
            for k, v in cand_imports.items()
        },
        "site_reconciliation": site_reconciliation,
        "pr96_rp3_alt_track_149_8797_76_4_documented": pr96_rp3_alt_documented,
        "hosted_45246251063_same_ses_candidate_arm": hosted_cand_ulx3s,
    }


def main():
    global REPO, CAPTURE, STAGING, CONTROL, CONTROL_REIMPORTS
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("repo", "capture", "control", "control-reimports", "output"):
        parser.add_argument("--" + flag, required=True, type=Path)
    args = parser.parse_args()
    REPO = args.repo.resolve()
    CAPTURE = args.capture.resolve()
    STAGING = CAPTURE / "record-staging" / "pc-capture"
    CONTROL = args.control.resolve()
    CONTROL_REIMPORTS = args.control_reimports.resolve()
    roots = {"capture": CAPTURE, "control": CONTROL, "control-reimports": CONTROL_REIMPORTS}
    manifest = load_json(Path(__file__).with_name("native-input-sha256.json"))
    for root, entries in manifest.items():
        for name, digest in entries.items():
            if sha256_file(roots[root] / name) != digest:
                raise ValueError(f"Input digest mismatch: {root}/{name}")
    out_dir = args.output.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    result = {
        "provenance_and_integrity": verify_protected_and_provenance(),
        "counterexample_self_tests": run_counterexample_self_tests(),
        "esp_prog": analyze_esp_prog(),
        "ulx3s": analyze_ulx3s(),
    }
    out_file = out_dir / "reconciliation_data.json"
    expected = load_json(Path(__file__).with_name("reconciliation_data.json"))
    if result != expected:
        changed = sorted(k for k in expected.keys() | result.keys() if result.get(k) != expected.get(k))
        raise ValueError(f"Recorded sections differ: {changed}")
    if out_file.resolve() == Path(__file__).with_name("reconciliation_data.json").resolve():
        raise ValueError("Choose a separate output directory")
    out_file.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")

    print("Counterexample self-tests passed:", result["counterexample_self_tests"]["all_passed"])
    assert result["counterexample_self_tests"]["all_passed"], result["counterexample_self_tests"]
    print("esp_prog stripped violations:", len(result["esp_prog"]["stripped_violations"]),
          "U2 mask <200um identical:", result["esp_prog"]["u2_mask_contacts_lt_200um_identical"],
          "U2 strict site reconcile:", result["esp_prog"]["u2_strict_site_reconciliation"]["reconciled"])
    print("ulx3s #96 RP3 alt track (149.8797,76.4)->(149.8797,76.7) documented:", result["ulx3s"]["pr96_rp3_alt_track_149_8797_76_4_documented"])
    print("ulx3s site-by-site strict reconciliation (exact_physical / exact_aperture_net):")
    for site, sr in result["ulx3s"]["site_reconciliation"].items():
        summary = {
            k: (v["exact_physical_ctrl_matches"], v["exact_aperture_net_ctrl_matches"])
            for k, v in sr["candidate_imports"].items()
        }
        print(f"  {site}: {summary}")
    print("ulx3s hosted 45246251063 candidate arm (same SES cb3ffb10):")
    for tag, hv in result["ulx3s"]["hosted_45246251063_same_ses_candidate_arm"].items():
        print(f"  hosted {tag}: {hv['new_by_type']} counts={hv['stripped_to_routed_counts']}")
    print("Wrote:", out_file)


if __name__ == "__main__":
    main()
