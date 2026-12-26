# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Guide path selection, corridor preview, and departure reporting for the KiCad IPC plugin.

Implements Plan Item 278 cleanly with Python stdlib only so every step can be tested headlessly
and imported from a standalone release archive. Coordinates use KiCad millimetres (Y-down).

The plugin never converts a User.* graphic line into copper. It validates the selected net and
User.* graphic path, shows the exact corridor (centerline and half-width band matching Item 70's
GuideCorridorOptions) before the route starts, passes a temporary PCB copy to HyperRoute with
--guide-layer and --guide-mode, and reports when and why the routed copper leaves the corridor.
"""
import html
import math
import os
import shutil

SCHEMA_VERSION = 1
COORD_FRAME = "kicad_mm_y_down"
DEFAULT_HALF_WIDTH_MM = 0.5   # matches GuideCorridorOptions::half_width_um = 500.0
DEFAULT_HARD_LIMIT_MM = 1.0   # matches GuideCorridorOptions::hard_limit_um = 1000.0
ENDPOINT_SNAP_TOL_MM = 0.05   # matches GuideParseOptions::endpoint_snap_tol_um = 50.0
DEFAULT_ARC_SEGMENTS = 8      # matches GuideParseOptions::arc_segments = 8
VALID_GUIDE_MODES = ("soft", "hard")

_USER_LAYER_MAP = {
    "Dwgs.User": "User.Drawings",
    "User.Drawings": "User.Drawings",
    "Cmts.User": "User.Comments",
    "User.Comments": "User.Comments",
    "Eco1.User": "User.Eco1",
    "User.Eco1": "User.Eco1",
    "Eco2.User": "User.Eco2",
    "User.Eco2": "User.Eco2",
}
for _idx in range(1, 10):
    _name = "User.%d" % _idx
    _USER_LAYER_MAP[_name] = _name

_CANON_TO_ALIASES = {}
for _raw, _canon in _USER_LAYER_MAP.items():
    _CANON_TO_ALIASES.setdefault(_canon, set()).add(_raw)


class GuideSelectionError(ValueError):
    """Selection cannot form a valid guide path on a User.* layer."""


def _clean_zero(val):
    return 0.0 if abs(val) < 1e-12 else val


def _r3(val):
    return _clean_zero(round(float(val), 3))


def canonical_user_layer(name):
    """Normalize a KiCad User.* layer name, or return '' for any non-User.* layer."""
    if not isinstance(name, str):
        return ""
    return _USER_LAYER_MAP.get(name.strip(), "")


def is_user_guide_layer(name):
    """True when `name` is one of KiCad's User.* graphic guide layers."""
    return bool(canonical_user_layer(name))


def is_copper_layer_name(name):
    """True when `name` identifies a KiCad copper layer (F.Cu, B.Cu, In*.Cu, *.Cu)."""
    if not isinstance(name, str):
        return False
    s = name.strip()
    return s.endswith(".Cu")


def user_layer_aliases(canonical_layer):
    """Return all S-expression layer spellings for a canonical User.* layer."""
    canon = canonical_user_layer(canonical_layer)
    if not canon:
        return set()
    return set(_CANON_TO_ALIASES.get(canon, {canon}))


def guide_mode_from_extra(extra_args):
    """Read `--guide-mode` from extra router args (default 'soft')."""
    mode = "soft"
    items = list(extra_args or ())
    i = 0
    while i < len(items):
        tok = items[i]
        if tok == "--guide-mode" and i + 1 < len(items):
            cand = str(items[i + 1]).strip().lower()
            if cand not in VALID_GUIDE_MODES:
                raise GuideSelectionError(
                    "Invalid --guide-mode value %r. Use soft or hard." % (items[i + 1],)
                )
            mode = cand
            i += 2
            continue
        if tok.startswith("--guide-mode="):
            cand = tok.split("=", 1)[1].strip().lower()
            if cand not in VALID_GUIDE_MODES:
                raise GuideSelectionError("Invalid --guide-mode value %r. Use soft or hard." % (cand,))
            mode = cand
        i += 1
    return mode


# ---------------------------------------------------------------------------
# Polyline geometry, arc approximation, and segment chaining
# ---------------------------------------------------------------------------

def _dist(a, b):
    return math.hypot(b[0] - a[0], b[1] - a[1])


def _polyline_length(pts, closed=False):
    if len(pts) < 2:
        return 0.0
    total = sum(_dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
    if closed and len(pts) >= 3:
        total += _dist(pts[-1], pts[0])
    return total


def approximate_arc_3pt(p1, pm, p2, segments=DEFAULT_ARC_SEGMENTS):
    """Approximate a 3-point KiCad graphic arc as deterministic chord vertices in mm."""
    n = max(2, int(segments))
    x1, y1 = float(p1[0]), float(p1[1])
    x2, y2 = float(pm[0]), float(pm[1])
    x3, y3 = float(p2[0]), float(p2[1])
    det = 2.0 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2))
    if abs(det) < 1e-9:
        return [[x1, y1], [x2, y2], [x3, y3]]
    s1 = x1 * x1 + y1 * y1
    s2 = x2 * x2 + y2 * y2
    s3 = x3 * x3 + y3 * y3
    cx = (s1 * (y2 - y3) + s2 * (y3 - y1) + s3 * (y1 - y2)) / det
    cy = (s1 * (x3 - x2) + s2 * (x1 - x3) + s3 * (x2 - x1)) / det
    r = math.hypot(x1 - cx, y1 - cy)
    if r < 1e-6:
        return [[x1, y1], [x3, y3]]

    a1 = math.atan2(y1 - cy, x1 - cx)
    am = math.atan2(y2 - cy, x2 - cx)
    a3 = math.atan2(y3 - cy, x3 - cx)

    def _norm_pos(ang):
        two_pi = 2.0 * math.pi
        v = ang % two_pi
        return v

    ccw_m = _norm_pos(am - a1)
    ccw_3 = _norm_pos(a3 - a1)
    if ccw_m <= ccw_3:
        sweep = ccw_3
    else:
        sweep = ccw_3 - 2.0 * math.pi

    pts = [[x1, y1]]
    for k in range(1, n):
        ang = a1 + sweep * (float(k) / float(n))
        pts.append([cx + r * math.cos(ang), cy + r * math.sin(ang)])
    pts.append([x3, y3])
    return pts


def _point_key(pt):
    return (round(pt[0] * 1000.0), round(pt[1] * 1000.0))


def _extract_shape_pieces(shapes, arc_segments):
    pieces = []
    for sh in shapes:
        kind = str(sh.get("kind") or "").strip().lower()
        if kind == "line":
            pts = sh.get("points_mm")
            if pts is None and "start_mm" in sh and "end_mm" in sh:
                pts = [sh["start_mm"], sh["end_mm"]]
            if not pts or len(pts) < 2:
                raise GuideSelectionError("Selected graphic line does not have two endpoints.")
            clean = [[float(p[0]), float(p[1])] for p in pts]
            if _polyline_length(clean) > 1e-4:
                pieces.append((clean, False))
        elif kind == "arc":
            if "start_mm" in sh and "mid_mm" in sh and "end_mm" in sh:
                pts = approximate_arc_3pt(sh["start_mm"], sh["mid_mm"], sh["end_mm"], arc_segments)
            elif sh.get("points_mm") and len(sh["points_mm"]) >= 3:
                raw = sh["points_mm"]
                pts = approximate_arc_3pt(raw[0], raw[1], raw[2], arc_segments)
            else:
                raise GuideSelectionError("Selected graphic arc does not have start, mid, and end points.")
            if _polyline_length(pts) > 1e-4:
                pieces.append((pts, False))
        elif kind == "poly":
            pts = sh.get("points_mm") or []
            if len(pts) < 2:
                raise GuideSelectionError("Selected graphic polyline has fewer than two vertices.")
            clean = [[float(p[0]), float(p[1])] for p in pts]
            closed = bool(sh.get("closed", False))
            if _polyline_length(clean, closed=closed) > 1e-4:
                pieces.append((clean, closed))
        else:
            raise GuideSelectionError(
                "Selected graphic shape %r is not a line, arc, or polyline." % (kind or "unknown",)
            )
    return pieces


def chain_graphic_shapes(shapes, *, snap_tol_mm=ENDPOINT_SNAP_TOL_MM, arc_segments=DEFAULT_ARC_SEGMENTS):
    """Chain selected User.* line, arc, and polyline items into one ordered path in mm."""
    pieces = _extract_shape_pieces(shapes, arc_segments)
    if not pieces:
        raise GuideSelectionError("Selected guide path has zero length.")

    # Single explicit polygon/polyline stays as given.
    if len(pieces) == 1 and pieces[0][1]:
        pts, closed = pieces[0]
        return [[_r3(p[0]), _r3(p[1])] for p in pts], closed, _r3(_polyline_length(pts, closed=closed))

    open_pieces = []
    for pts, closed in pieces:
        if closed:
            raise GuideSelectionError(
                "Selected guide combines a closed polygon with other lines. Select one open guide path."
            )
        p_copy = list(pts)
        if _point_key(p_copy[-1]) < _point_key(p_copy[0]):
            p_copy.reverse()
        open_pieces.append(p_copy)

    open_pieces.sort(key=lambda seq: tuple(_point_key(p) for p in seq))

    verts = []

    def _find_or_add_vertex(pt):
        for vi, vp in enumerate(verts):
            if _dist(vp, pt) <= snap_tol_mm + 1e-9:
                return vi
        verts.append(pt)
        return len(verts) - 1

    edges = []
    for idx, pts in enumerate(open_pieces):
        u = _find_or_add_vertex(pts[0])
        v = _find_or_add_vertex(pts[-1])
        edges.append((u, v, idx))

    inc = [[] for _ in range(len(verts))]
    for ei, (u, v, _) in enumerate(edges):
        inc[u].append(ei)
        if v != u:
            inc[v].append(ei)

    used = [False] * len(edges)
    chains = []

    def _trace(start_v):
        while True:
            first_e = None
            for ei in inc[start_v]:
                if not used[ei]:
                    first_e = ei
                    break
            if first_e is None:
                break
            chain = []
            cur_v = start_v
            cur_e = first_e
            while cur_e is not None:
                used[cur_e] = True
                u, v, pidx = edges[cur_e]
                pts = open_pieces[pidx]
                forward = (u == cur_v)
                seq = pts if forward else list(reversed(pts))
                for pt in seq:
                    if not chain or _dist(chain[-1], pt) > 1e-4:
                        chain.append(pt)
                cur_v = v if forward else u
                if cur_v == start_v:
                    break
                unused = [ei for ei in inc[cur_v] if not used[ei]]
                cur_e = unused[0] if len(unused) == 1 else None
            if len(chain) >= 2:
                is_closed = len(chain) >= 3 and _dist(chain[0], chain[-1]) <= snap_tol_mm + 1e-9
                if is_closed:
                    chain.pop()
                elif _point_key(chain[-1]) < _point_key(chain[0]):
                    chain.reverse()
                chains.append((chain, is_closed))

    v_order = sorted(range(len(verts)), key=lambda vi: _point_key(verts[vi]))
    for vi in v_order:
        if len(inc[vi]) != 2:
            _trace(vi)
    for vi in v_order:
        _trace(vi)

    if not chains:
        raise GuideSelectionError("Selected guide path has zero length.")
    if len(chains) > 1:
        raise GuideSelectionError(
            "Selected graphic lines do not form one connected path (%d separate pieces). "
            "Connect their endpoints within %.2f mm or select one path."
            % (len(chains), snap_tol_mm)
        )

    pts, closed = chains[0]
    length_mm = _polyline_length(pts, closed=closed)
    if length_mm <= 1e-4:
        raise GuideSelectionError("Selected guide path has zero length.")
    return [[_r3(p[0]), _r3(p[1])] for p in pts], closed, _r3(length_mm)


def validate_guide_selection(
    selected_nets,
    selected_graphics,
    *,
    mode="soft",
    half_width_mm=DEFAULT_HALF_WIDTH_MM,
    hard_limit_mm=DEFAULT_HARD_LIMIT_MM,
):
    """Validate selected net and User.* graphic shapes and return a canonical guide dict."""
    nets = sorted({str(n).strip() for n in (selected_nets or ()) if str(n).strip()})
    if not nets:
        raise GuideSelectionError(
            "Select a net (a pad, track, via, zone, or part) and one or more graphic lines on a User.* layer."
        )
    if len(nets) > 1:
        raise GuideSelectionError(
            "Select only one net for the guide path (found %d nets: %s)."
            % (len(nets), ", ".join(nets[:5]))
        )

    graphics = list(selected_graphics or ())
    if not graphics:
        raise GuideSelectionError(
            "Select one or more graphic lines on a User.* layer to define the guide path."
        )

    if mode not in VALID_GUIDE_MODES:
        raise GuideSelectionError("Invalid guide mode %r. Use soft or hard." % (mode,))
    hw = float(half_width_mm)
    hl = float(hard_limit_mm)
    if not math.isfinite(hw) or hw <= 0.0:
        raise GuideSelectionError("Corridor half-width must be positive.")
    if not math.isfinite(hl) or hl < hw:
        raise GuideSelectionError("Hard corridor limit must be >= half-width.")

    layers = set()
    graphic_ids = []
    for sh in graphics:
        raw_layer = str(sh.get("layer") or "").strip()
        if sh.get("is_copper") or is_copper_layer_name(raw_layer):
            raise GuideSelectionError(
                "Selected graphic line is on copper layer %s. Draw guide paths on a User.* layer "
                "(for example User.Drawings); the plugin never converts a guide line into copper."
                % (raw_layer or "copper",)
            )
        canon = canonical_user_layer(raw_layer)
        if not canon:
            raise GuideSelectionError(
                "Selected graphic line is on layer %s, which is not a User.* guide layer. "
                "Use User.Drawings, User.Comments, User.Eco1, User.Eco2, or User.1 to User.9."
                % (raw_layer or "unknown",)
            )
        layers.add(canon)
        if sh.get("id"):
            graphic_ids.append(str(sh["id"]))

    if len(layers) > 1:
        raise GuideSelectionError(
            "Selected graphic lines are on different layers (%s). Keep one guide path on a single User.* layer."
            % (", ".join(sorted(layers)),)
        )

    points_mm, closed, total_length_mm = chain_graphic_shapes(graphics)
    layer = next(iter(layers))
    seg_count = len(points_mm) if closed else max(0, len(points_mm) - 1)
    return {
        "schema_version": SCHEMA_VERSION,
        "coord_frame": COORD_FRAME,
        "net": nets[0],
        "layer": layer,
        "mode": mode,
        "half_width_mm": _r3(hw),
        "hard_limit_mm": _r3(hl),
        "points_mm": points_mm,
        "closed": closed,
        "total_length_mm": total_length_mm,
        "segment_count": seg_count,
        "graphic_ids": sorted(set(graphic_ids)),
    }


# ---------------------------------------------------------------------------
# Polyline projection & corridor ribbon geometry (pre-route preview)
# ---------------------------------------------------------------------------

def project_point_to_polyline(pt, poly, closed=False):
    """Return `(dist_mm, along_mm, nearest_pt_mm)` for `pt` against `poly`."""
    if not poly:
        return 0.0, 0.0, [0.0, 0.0]
    if len(poly) == 1:
        return _dist(pt, poly[0]), 0.0, [float(poly[0][0]), float(poly[0][1])]
    best_d = float("inf")
    best_along = 0.0
    best_q = [float(poly[0][0]), float(poly[0][1])]
    seg_count = len(poly) if closed else (len(poly) - 1)
    accum = 0.0
    px, py = float(pt[0]), float(pt[1])
    for i in range(seg_count):
        ax, ay = float(poly[i][0]), float(poly[i][1])
        bx, by = float(poly[(i + 1) % len(poly)][0]), float(poly[(i + 1) % len(poly)][1])
        dx, dy = bx - ax, by - ay
        len2 = dx * dx + dy * dy
        seg_len = math.sqrt(len2)
        t = 0.0 if len2 <= 1e-12 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / len2))
        qx, qy = ax + dx * t, ay + dy * t
        d = math.hypot(px - qx, py - qy)
        if d + 1e-9 < best_d:
            best_d = d
            best_along = accum + t * seg_len
            best_q = [qx, qy]
        accum += seg_len
    return best_d, best_along, best_q


def _unit_normal(a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    length = math.hypot(dx, dy)
    if length <= 1e-9:
        return (0.0, 0.0)
    return (-dy / length, dx / length)


def build_corridor_ribbon(points_mm, half_width_mm, closed=False):
    """Build a closed 2D ribbon polygon around `points_mm` at exact distance `half_width_mm`."""
    pts = [[float(p[0]), float(p[1])] for p in (points_mm or ())]
    hw = max(0.0, float(half_width_mm))
    if len(pts) < 2 or hw <= 0.0:
        return []

    left = []
    right = []
    n = len(pts)
    for i in range(n):
        if i == 0:
            nx, ny = _unit_normal(pts[0], pts[1])
            left.append([_r3(pts[0][0] + nx * hw), _r3(pts[0][1] + ny * hw)])
            right.append([_r3(pts[0][0] - nx * hw), _r3(pts[0][1] - ny * hw)])
        elif i == n - 1:
            nx, ny = _unit_normal(pts[n - 2], pts[n - 1])
            left.append([_r3(pts[i][0] + nx * hw), _r3(pts[i][1] + ny * hw)])
            right.append([_r3(pts[i][0] - nx * hw), _r3(pts[i][1] - ny * hw)])
        else:
            n0x, n0y = _unit_normal(pts[i - 1], pts[i])
            n1x, n1y = _unit_normal(pts[i], pts[i + 1])
            mx, my = n0x + n1x, n0y + n1y
            mlen = math.hypot(mx, my)
            if mlen <= 1e-6:
                left.append([_r3(pts[i][0] + n0x * hw), _r3(pts[i][1] + n0y * hw)])
                right.append([_r3(pts[i][0] - n0x * hw), _r3(pts[i][1] - n0y * hw)])
            else:
                ux, uy = mx / mlen, my / mlen
                dot = max(0.35, ux * n0x + uy * n0y)  # clamp miter length at sharp bends
                scale = min(hw / dot, hw * 2.0)
                left.append([_r3(pts[i][0] + ux * scale), _r3(pts[i][1] + uy * scale)])
                right.append([_r3(pts[i][0] - ux * scale), _r3(pts[i][1] - uy * scale)])

    # Add simple semicircular end caps (3 points each) on open paths.
    if not closed:
        def _cap(center, start_pt, end_pt):
            a0 = math.atan2(start_pt[1] - center[1], start_pt[0] - center[0])
            a1 = math.atan2(end_pt[1] - center[1], end_pt[0] - center[0])
            da = (a1 - a0) % (2.0 * math.pi)
            if da > math.pi:
                da -= 2.0 * math.pi
            out = []
            for k in (1, 2):
                ang = a0 + da * (k / 3.0)
                out.append([_r3(center[0] + hw * math.cos(ang)), _r3(center[1] + hw * math.sin(ang))])
            return out

        end_cap = _cap(pts[-1], left[-1], right[-1])
        start_cap = _cap(pts[0], right[0], left[0])
        return left + end_cap + list(reversed(right)) + start_cap
    return left + list(reversed(right))


def build_corridor_preview(guide, *, board_name="", pads=(), existing_tracks=(), bounds_mm=None):
    """Build the pre-route corridor preview model shown before the router runs."""
    pts = list(guide["points_mm"])
    hw = float(guide["half_width_mm"])
    hl = float(guide["hard_limit_mm"])
    closed = bool(guide.get("closed", False))
    corridor_poly = build_corridor_ribbon(pts, hw, closed=closed)
    hard_poly = build_corridor_ribbon(pts, hl, closed=closed) if guide["mode"] == "hard" else []

    xs = [p[0] for p in pts] + [p[0] for p in corridor_poly] + [p[0] for p in hard_poly]
    ys = [p[1] for p in pts] + [p[1] for p in corridor_poly] + [p[1] for p in hard_poly]
    norm_pads = []
    for p in (pads or ()):
        if p.get("x_mm") is not None and p.get("y_mm") is not None:
            px, py = _r3(p["x_mm"]), _r3(p["y_mm"])
            xs.append(px)
            ys.append(py)
            norm_pads.append({
                "label": str(p.get("label") or ""),
                "net": str(p.get("net") or ""),
                "x_mm": px,
                "y_mm": py,
            })
    norm_tracks = []
    for t in (existing_tracks or ()):
        if t.get("start_mm") and t.get("end_mm"):
            sx, sy = _r3(t["start_mm"][0]), _r3(t["start_mm"][1])
            ex, ey = _r3(t["end_mm"][0]), _r3(t["end_mm"][1])
            xs.extend((sx, ex))
            ys.extend((sy, ey))
            norm_tracks.append({"start_mm": [sx, sy], "end_mm": [ex, ey], "net": str(t.get("net") or "")})

    if bounds_mm is None:
        if xs and ys:
            pad = max(1.0, hw * 2.0)
            bounds_mm = {
                "x_min_mm": _r3(min(xs) - pad),
                "y_min_mm": _r3(min(ys) - pad),
                "x_max_mm": _r3(max(xs) + pad),
                "y_max_mm": _r3(max(ys) + pad),
            }
        else:
            bounds_mm = {"x_min_mm": 0.0, "y_min_mm": 0.0, "x_max_mm": 10.0, "y_max_mm": 10.0}

    return {
        "schema_version": SCHEMA_VERSION,
        "coord_frame": COORD_FRAME,
        "board": str(board_name or ""),
        "net": guide["net"],
        "guide_layer": guide["layer"],
        "mode": guide["mode"],
        "half_width_mm": _r3(hw),
        "hard_limit_mm": _r3(hl),
        "total_length_mm": _r3(guide["total_length_mm"]),
        "segment_count": int(guide["segment_count"]),
        "closed": closed,
        "centerline_mm": pts,
        "corridor_polygon_mm": corridor_poly,
        "hard_polygon_mm": hard_poly,
        "pads": norm_pads,
        "existing_tracks": norm_tracks,
        "bounds_mm": bounds_mm,
        "graphic_ids": list(guide.get("graphic_ids") or ()),
    }


def format_corridor_preview_text(preview):
    """Plain ASD-STE100 summary of the guide corridor before the route starts."""
    lines = [
        "Guide corridor preview (before routing)",
        "Net: %s" % preview["net"],
        "Guide layer: %s (%d segment(s), %.3f mm)"
        % (preview["guide_layer"], preview["segment_count"], preview["total_length_mm"]),
        "Corridor half-width: +/-%.3f mm (mode: %s%s)"
        % (
            preview["half_width_mm"],
            preview["mode"],
            (", hard limit +/-%.3f mm" % preview["hard_limit_mm"]) if preview["mode"] == "hard" else "",
        ),
        "The guide line stays on %s and is never converted to copper." % preview["guide_layer"],
    ]
    return "\n".join(lines)


def render_corridor_preview_svg(preview, width=800, height=600):
    """Render a deterministic SVG of the pre-route guide corridor (centerline and half-width band)."""
    b = preview["bounds_mm"]
    span_x = max(b["x_max_mm"] - b["x_min_mm"], 2.0)
    span_y = max(b["y_max_mm"] - b["y_min_mm"], 2.0)
    vx0, vy0 = b["x_min_mm"], b["y_min_mm"]
    pad_r = max(0.25, min(span_x, span_y) * 0.02)
    lines = [
        '<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" '
        'viewBox="%.3f %.3f %.3f %.3f" data-net="%s" data-guide-layer="%s">'
        % (
            int(width),
            int(height),
            vx0,
            vy0,
            span_x,
            span_y,
            html.escape(preview["net"]),
            html.escape(preview["guide_layer"]),
        ),
        '<rect x="%.3f" y="%.3f" width="%.3f" height="%.3f" fill="#16181d"/>' % (vx0, vy0, span_x, span_y),
    ]
    for t in preview["existing_tracks"]:
        lines.append(
            '<line class="existing-track" x1="%.3f" y1="%.3f" x2="%.3f" y2="%.3f" '
            'stroke="#475569" stroke-width="0.200" stroke-linecap="round"/>'
            % (t["start_mm"][0], t["start_mm"][1], t["end_mm"][0], t["end_mm"][1])
        )
    if preview["hard_polygon_mm"]:
        pts_s = " ".join("%.3f,%.3f" % (p[0], p[1]) for p in preview["hard_polygon_mm"])
        lines.append(
            '<polygon class="guide-hard-limit" points="%s" fill="#f59e0b" fill-opacity="0.12" '
            'stroke="#f59e0b" stroke-width="0.120" stroke-dasharray="0.5,0.3"/>' % pts_s
        )
    if preview["corridor_polygon_mm"]:
        pts_s = " ".join("%.3f,%.3f" % (p[0], p[1]) for p in preview["corridor_polygon_mm"])
        lines.append(
            '<polygon class="guide-corridor-band" points="%s" fill="#22d3ee" fill-opacity="0.22" '
            'stroke="#22d3ee" stroke-width="0.140"/>' % pts_s
        )
    if preview["centerline_mm"]:
        pts_s = " ".join("%.3f,%.3f" % (p[0], p[1]) for p in preview["centerline_mm"])
        tag = "polygon" if preview.get("closed") else "polyline"
        lines.append(
            '<%s class="guide-centerline" points="%s" fill="none" stroke="#38bdf8" '
            'stroke-width="0.180" stroke-dasharray="0.6,0.4"/>' % (tag, pts_s)
        )
    for p in preview["pads"]:
        is_target = p["net"] == preview["net"]
        fill = "#22c55e" if is_target else "#94a3b8"
        r = pad_r * (1.4 if is_target else 1.0)
        lines.append(
            '<circle class="%s" cx="%.3f" cy="%.3f" r="%.3f" fill="%s"/>'
            % ("target-pad" if is_target else "other-pad", p["x_mm"], p["y_mm"], r, fill)
        )
    lines.append("</svg>")
    return "\n".join(lines)


class GuideCorridorPreviewController:
    """Headless state controller for the pre-route guide corridor preview."""

    def __init__(self, preview):
        self.preview = preview
        self.status = "open"

    def start(self):
        self.status = "start"
        return self.status

    def cancel(self):
        self.status = "cancelled"
        return self.status

    def format_summary(self):
        return format_corridor_preview_text(self.preview)

    def svg(self, width=800, height=600):
        return render_corridor_preview_svg(self.preview, width=width, height=height)


# ---------------------------------------------------------------------------
# Temporary router PCB copy carrying only the selected User.* guide path
# ---------------------------------------------------------------------------

def _top_level_children_spans(text):
    """Find `(head, start_idx, end_idx)` for each direct child S-expression of the root list."""
    n = len(text)
    i = 0
    while i < n and text[i] != "(":
        i += 1
    if i >= n:
        return [], n
    depth = 0
    in_str = False
    esc = False
    spans = []
    child_start = None
    root_close = n
    while i < n:
        ch = text[i]
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
            elif ch == "(":
                depth += 1
                if depth == 2:
                    child_start = i
            elif ch == ")":
                if depth == 2 and child_start is not None:
                    sub = text[child_start:i + 1]
                    toks = sub[1:].lstrip().split(None, 1)
                    head = toks[0].rstrip(")") if toks else ""
                    spans.append((head, child_start, i + 1))
                    child_start = None
                elif depth == 1:
                    root_close = i
                    break
                depth -= 1
        i += 1
    return spans, root_close


def _sexpr_layer_of(chunk):
    """Return the first `(layer ...)` atom/string inside a top-level graphic S-expression."""
    idx = chunk.find("(layer")
    if idx < 0:
        return ""
    rest = chunk[idx + 6:].lstrip()
    if not rest:
        return ""
    if rest[0] == '"':
        out = []
        i = 1
        while i < len(rest):
            if rest[i] == "\\" and i + 1 < len(rest):
                out.append(rest[i + 1])
                i += 2
            elif rest[i] == '"':
                break
            else:
                out.append(rest[i])
                i += 1
        return "".join(out)
    end = 0
    while end < len(rest) and rest[end] not in " \t\r\n)":
        end += 1
    return rest[:end]


def _quote_sexpr_str(value):
    escaped = str(value).replace("\\", "\\\\").replace('"', '\\"')
    return '"%s"' % escaped


def write_guide_pcb(source_pcb_path, out_pcb_path, guide):
    """Write a temporary PCB copy for `--pcb-in` holding only the selected guide on its User.* layer.

    `source_pcb_path` is never modified. Unselected drawings on the same User.* layer are removed
    only in this temporary copy, and an explicit `net:<NET>` text tag attaches the guide polyline
    to the exact selected net. Companion `.kicad_pro` and `.kicad_dru` files are copied alongside.
    """
    with open(source_pcb_path, encoding="utf-8") as f:
        text = f.read()

    aliases = user_layer_aliases(guide["layer"])
    spans, root_close = _top_level_children_spans(text)
    remove_ranges = []
    for head, st, en in spans:
        if head in ("gr_line", "gr_arc", "gr_poly", "gr_text"):
            if _sexpr_layer_of(text[st:en]) in aliases:
                remove_ranges.append((st, en))

    parts = []
    cursor = 0
    for st, en in remove_ranges:
        parts.append(text[cursor:st])
        cursor = en
    parts.append(text[cursor:root_close])

    pts = guide["points_mm"]
    closed = bool(guide.get("closed", False))
    layer_q = _quote_sexpr_str(guide["layer"])
    seg_count = len(pts) if closed else (len(pts) - 1)
    guide_lines = ["\n"]
    for i in range(seg_count):
        a = pts[i]
        b = pts[(i + 1) % len(pts)]
        guide_lines.append(
            "\t(gr_line (start %.4f %.4f) (end %.4f %.4f) "
            "(stroke (width 0.15) (type solid)) (layer %s))\n"
            % (a[0], a[1], b[0], b[1], layer_q)
        )
    mid = pts[len(pts) // 2]
    guide_lines.append(
        "\t(gr_text %s (at %.4f %.4f 0) (layer %s))\n"
        % (_quote_sexpr_str("net:" + guide["net"]), mid[0], mid[1], layer_q)
    )
    parts.append("".join(guide_lines))
    parts.append(text[root_close:])

    os.makedirs(os.path.dirname(os.path.abspath(out_pcb_path)), exist_ok=True)
    with open(out_pcb_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(parts))

    src_stem = os.path.splitext(source_pcb_path)[0]
    dst_stem = os.path.splitext(out_pcb_path)[0]
    for ext in (".kicad_pro", ".kicad_dru"):
        if os.path.exists(src_stem + ext) and os.path.abspath(src_stem + ext) != os.path.abspath(dst_stem + ext):
            shutil.copyfile(src_stem + ext, dst_stem + ext)
    return out_pcb_path


# ---------------------------------------------------------------------------
# Post-route corridor departure report extraction & formatting
# ---------------------------------------------------------------------------

def _fallback_departure_report(guide, changes):
    """Compute corridor deviations from session track additions when the router report omits them."""
    pts = guide["points_mm"]
    closed = bool(guide.get("closed", False))
    hw = float(guide["half_width_mm"])
    hl = float(guide["hard_limit_mm"])
    net = guide["net"]

    max_dev = 0.0
    sum_dev = 0.0
    samples = 0
    within_hard = True
    departures = []

    for item in (changes or {}).get("add") or ():
        if item.get("kind") != "track" or item.get("net") != net:
            continue
        ax, ay = item["start"][0] / 1e6, item["start"][1] / 1e6
        bx, by = item["end"][0] / 1e6, item["end"][1] / 1e6
        seg_len = math.hypot(bx - ax, by - ay)
        steps = max(1, int(math.ceil(seg_len / 0.2)))
        active = None
        for s in range(steps + 1):
            frac = float(s) / float(steps)
            px, py = ax + (bx - ax) * frac, ay + (by - ay) * frac
            d, _, near = project_point_to_polyline([px, py], pts, closed=closed)
            max_dev = max(max_dev, d)
            sum_dev += d
            samples += 1
            if guide["mode"] == "hard" and d > hl + 0.001:
                within_hard = False
            if d > hw + 0.001:
                if active is None:
                    active = {
                        "layer": str(item.get("layer") or "F.Cu"),
                        "start_mm": [_r3(px), _r3(py)],
                        "peak_mm": [_r3(px), _r3(py)],
                        "end_mm": [_r3(px), _r3(py)],
                        "guide_nearest_mm": [_r3(near[0]), _r3(near[1])],
                        "max_deviation_mm": _r3(d),
                        "corridor_half_width_mm": _r3(hw),
                        "excess_mm": _r3(d - hw),
                        "cause": "corridor_width_exceeded",
                        "blockers": [],
                    }
                else:
                    active["end_mm"] = [_r3(px), _r3(py)]
                    if d > active["max_deviation_mm"] + 1e-6:
                        active["max_deviation_mm"] = _r3(d)
                        active["excess_mm"] = _r3(d - hw)
                        active["peak_mm"] = [_r3(px), _r3(py)]
                        active["guide_nearest_mm"] = [_r3(near[0]), _r3(near[1])]
            elif active is not None:
                active["detail"] = (
                    "Route left corridor by %.3f mm (deviation %.3f mm > half-width %.3f mm) "
                    "at (%.3f, %.3f) mm on %s: route exceeded corridor half-width."
                    % (
                        active["excess_mm"],
                        active["max_deviation_mm"],
                        active["corridor_half_width_mm"],
                        active["peak_mm"][0],
                        active["peak_mm"][1],
                        active["layer"],
                    )
                )
                departures.append(active)
                active = None
        if active is not None:
            active["detail"] = (
                "Route left corridor by %.3f mm (deviation %.3f mm > half-width %.3f mm) "
                "at (%.3f, %.3f) mm on %s: route exceeded corridor half-width."
                % (
                    active["excess_mm"],
                    active["max_deviation_mm"],
                    active["corridor_half_width_mm"],
                    active["peak_mm"][0],
                    active["peak_mm"][1],
                    active["layer"],
                )
            )
            departures.append(active)

    return {
        "source": "session_diff",
        "coord_frame": COORD_FRAME,
        "net": net,
        "guide_layer": guide["layer"],
        "mode": guide["mode"],
        "half_width_mm": _r3(hw),
        "hard_limit_mm": _r3(hl),
        "max_deviation_mm": _r3(max_dev),
        "mean_deviation_mm": _r3(sum_dev / samples) if samples else 0.0,
        "wire_samples_checked": samples,
        "stayed_in_corridor": len(departures) == 0,
        "within_hard_limit": within_hard,
        "departures": departures,
    }


def extract_guide_departure_report(route_report, guide, *, changes=None):
    """Return the normalized corridor departure report for `guide` from `.route.json` or session diff."""
    reports = (route_report or {}).get("guide_corridor_reports") or ()
    for entry in reports:
        if entry.get("net") == guide["net"]:
            return {
                "source": "router",
                "coord_frame": str(entry.get("coord_frame") or COORD_FRAME),
                "net": str(entry["net"]),
                "guide_layer": str(entry.get("guide_layer") or guide["layer"]),
                "mode": str(entry.get("mode") or guide["mode"]),
                "half_width_mm": _r3(entry.get("half_width_mm", guide["half_width_mm"])),
                "hard_limit_mm": _r3(entry.get("hard_limit_mm", guide["hard_limit_mm"])),
                "max_deviation_mm": _r3(entry.get("max_deviation_mm", 0.0)),
                "mean_deviation_mm": _r3(entry.get("mean_deviation_mm", 0.0)),
                "wire_samples_checked": int(entry.get("wire_samples_checked", 0)),
                "stayed_in_corridor": bool(entry.get("stayed_in_corridor", True)),
                "within_hard_limit": bool(entry.get("within_hard_limit", True)),
                "departures": list(entry.get("departures") or ()),
            }
    return _fallback_departure_report(guide, changes)


def format_departure_report_text(dep_report):
    """Plain ASD-STE100 summary of corridor adherence and any corridor departures."""
    if not dep_report:
        return ""
    net = dep_report["net"]
    layer = dep_report["guide_layer"]
    hw = dep_report["half_width_mm"]
    max_dev = dep_report["max_deviation_mm"]
    departures = dep_report.get("departures") or ()
    lines = []
    if dep_report.get("stayed_in_corridor") and not departures:
        lines.append(
            "Guide corridor: net %s stayed inside the +/-%.3f mm corridor on %s (max deviation %.3f mm)."
            % (net, hw, layer, max_dev)
        )
    else:
        lines.append(
            "Guide corridor: net %s left the +/-%.3f mm corridor on %s (%d departure(s), max deviation %.3f mm):"
            % (net, hw, layer, len(departures), max_dev)
        )
        for ev in departures[:10]:
            detail = ev.get("detail")
            if not detail:
                peak = ev.get("peak_mm") or [0.0, 0.0]
                detail = "Left corridor by %.3f mm at (%.3f, %.3f) mm (%s)." % (
                    ev.get("excess_mm", 0.0),
                    peak[0],
                    peak[1],
                    ev.get("cause", "corridor_width_exceeded"),
                )
            lines.append("  - " + detail)
        if len(departures) > 10:
            lines.append("  ... and %d more departure(s)" % (len(departures) - 10))
    lines.append("Guide line stayed on %s and was not converted to copper." % layer)
    return "\n".join(lines)
