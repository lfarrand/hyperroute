"""Compare grid-search, SES and native KiCad copper in integer nanometres."""
import hashlib
import json
import math
from collections import Counter


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def fingerprint(copper):
    return digest(sorted((k, count) for k, count in copper.items() if count))


def segment(copper, layer, width, a, b):
    """Canonical interval events allow KiCad to split a straight segment without changing copper."""
    if b < a:
        a, b = b, a
    dx, dy = b[0] - a[0], b[1] - a[1]
    divisor = math.gcd(dx, dy)
    if not divisor:
        return
    dx, dy = dx // divisor, dy // divisor
    line = ("wire", layer, width, dx, dy, a[0] * dy - a[1] * dx)
    copper[(*line, *a)] += 1
    copper[(*line, *b)] -= 1


def trace_copper(row, scale):
    """Build physical primitives directly from the saved ordered search, before SES emission."""
    trace = row["trace"]
    a_pad, a_tree, b_pad, b_tree = trace["endpoint_membership"]
    if not ((a_pad and b_tree) or (b_pad and a_tree)):
        raise ValueError("search path does not join this pad terminal to a tree terminal")
    nodes = trace["nodes"]
    layers = row["layers"]
    unit = 1000 // scale
    if 1000 % scale or len(nodes) < 2:
        raise ValueError("unsupported resolution or empty candidate")
    result = Counter()
    start = nodes[0]
    previous = None
    for i, (a, b) in enumerate(zip(nodes, nodes[1:])):
        gx, gy, layer, x, y, width, junction = a
        dx, dy = b[0] - gx, b[1] - gy
        if layer != b[2]:
            if (x, y) != tuple(b[3:5]) or dx or dy or width:
                raise ValueError("displaced layer transition in search trace")
            _, top, bottom, diameter, drill = row["via"]
            result["via", layers[top], layers[bottom], diameter, drill, x * unit, -y * unit] += 1
            start, previous = b, None
            continue
        if width <= 0 or (dx, dy) == (0, 0):
            raise ValueError("invalid track step in search trace")
        direction = (dx, dy, width)
        if previous is not None and (previous != direction or junction):
            segment(result, layers[layer], previous[2] * unit,
                    (start[3] * unit, -start[4] * unit), (x * unit, -y * unit))
            start = a
        previous = direction
        if i + 2 == len(nodes) or b[2] != nodes[i + 2][2]:
            segment(result, layers[layer], width * unit, (start[3] * unit, -start[4] * unit),
                    (b[3] * unit, -b[4] * unit))
    return result


def ses_delta(copper, row, scale):
    unit = 1000 // scale
    result = Counter()
    for (net, primitive), count in copper.items():
        if net != row["net"]:
            raise ValueError("wrong net in trial copper")
        if primitive[0] == "via":
            _, name, x, y = primitive
            via, top, bottom, diameter, drill = row["via"]
            if name != via:
                raise ValueError("wrong via stack in session")
            layers = row["layers"]
            result["via", layers[top], layers[bottom], diameter, drill, int(x) * unit, -int(y) * unit] += count
        else:
            _, layer, width, *points = primitive
            coords = [(int(x) * unit, -int(y) * unit) for x, y in zip(points[::2], points[1::2])]
            for _ in range(count):
                for a, b in zip(coords, coords[1:]):
                    segment(result, layer, int(width) * unit, a, b)
    return result


def native_copper(pcbnew, board_path, net):
    board = pcbnew.LoadBoard(str(board_path))
    result = Counter()
    for t in board.GetTracks():
        if t.GetNetname() != net:
            continue
        if t.GetClass() == "PCB_VIA":
            p, top, bottom = t.GetPosition(), t.TopLayer(), t.BottomLayer()
            result["via", board.GetLayerName(top), board.GetLayerName(bottom), t.GetWidth(top),
                   t.GetDrillValue(), p.x, p.y] += 1
        elif t.GetClass() == "PCB_TRACK":
            a, b = t.GetStart(), t.GetEnd()
            segment(result, board.GetLayerName(t.GetLayer()), t.GetWidth(), (a.x, a.y), (b.x, b.y))
        else:
            raise ValueError(f"unexpected imported {t.GetClass()} on {net}")
    return result


def checked_import(before, after, expected):
    delta = after.copy()
    delta.subtract(before)
    if fingerprint(delta) != fingerprint(expected):
        raise ValueError("native import differs from the candidate geometry")
    return {"before": fingerprint(before), "after": fingerprint(after), "delta": fingerprint(delta)}


def session_copper(data):
    """Read each emitted copper primitive with its owning net from the historical SES."""
    from kicad_roundtrip import sexpr_parse
    session, = sexpr_parse(data)
    routes, = (node for node in session if isinstance(node, list) and node[0] == "routes")
    resolution, = (node for node in routes if isinstance(node, list) and node[0] == "resolution")
    if resolution[1] != "um" or int(resolution[2]) <= 0:
        raise ValueError("unexpected session units")
    network, = (node for node in routes if isinstance(node, list) and node[0] == "network_out")
    items = Counter()
    for kind, name, *copper in network[1:]:
        if kind != "net":
            raise ValueError("unexpected network_out entry")
        for entry in copper:
            if entry[0] == "wire" and len(entry) == 2 and entry[1][0] == "path":
                primitive = tuple(entry[1])
            elif entry[0] == "via" and len(entry) == 4:
                primitive = tuple(entry)
            else:
                raise ValueError(f"unexpected copper in {name}")
            items[name, primitive] += 1
    return int(resolution[2]), items
