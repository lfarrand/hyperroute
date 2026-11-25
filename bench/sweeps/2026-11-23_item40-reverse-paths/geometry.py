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


def nominal_via(row, x, y):
    """The historical emitter uses a centered circle of one diameter throughout the span."""
    _, top, bottom, diameter, drill = row["via"]
    layers = row["layers"]
    if not 0 <= top <= bottom < len(layers) or not 0 < drill <= diameter:
        raise ValueError("invalid emitted via")
    annuli = tuple((layer, diameter) for layer in layers[top:bottom + 1])
    return ("via", layers[top], layers[bottom], annuli, drill, layers[top], layers[bottom], x, y)


def native_via(pcbnew, board, via, copper_layers):
    """Read the effective circular land on each copper layer, and the primary drilled span."""
    name = board.GetLayerName
    top, bottom = via.TopLayer(), via.BottomLayer()
    start, end = via.GetPrimaryDrillStartLayer(), via.GetPrimaryDrillEndLayer()
    stack = via.Padstack()
    hole = via.GetPrimaryDrillSize()
    drill = via.GetDrillValue()
    if (via.GetPrimaryDrillShape() != pcbnew.PAD_DRILL_SHAPE_CIRCLE or hole.x != hole.y
            or (hole.x > 0 and hole.x != drill) or drill <= 0 or start not in copper_layers or end not in copper_layers
            or via.GetSecondaryDrillSize() is not None or via.GetTertiaryDrillSize() is not None
            or stack.UnconnectedLayerMode() != pcbnew.UNCONNECTED_LAYER_MODE_KEEP_ALL):
        raise ValueError("unsupported via hole or conditional annulus")
    annuli = []
    for layer in copper_layers:
        if not via.IsOnLayer(layer):
            continue
        offset, size = stack.Offset(layer), stack.Size(layer)
        width = via.GetWidth(layer)
        if (not via.FlashLayer(layer) or via.IsBackdrilledOrPostMachined(layer)
                or stack.Shape(layer) != pcbnew.PAD_SHAPE_CIRCLE or offset.x or offset.y
                or size.x != width or size.y != width or width <= 0):
            raise ValueError("unsupported native via land geometry")
        annuli.append((name(layer), width))
    if not annuli or annuli[0][0] != name(top) or annuli[-1][0] != name(bottom):
        raise ValueError("inconsistent native via layer span")
    pos = via.GetPosition()
    return ("via", name(top), name(bottom), tuple(annuli), drill, name(start), name(end), pos.x, pos.y)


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
            result[nominal_via(row, x * unit, -y * unit)] += 1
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
            if name != row["via"][0]:
                raise ValueError("wrong via stack in session")
            result[nominal_via(row, int(x) * unit, -int(y) * unit)] += count
        else:
            _, layer, width, *points = primitive
            coords = [(int(x) * unit, -int(y) * unit) for x, y in zip(points[::2], points[1::2])]
            for _ in range(count):
                for a, b in zip(coords, coords[1:]):
                    segment(result, layer, int(width) * unit, a, b)
    return result


def native_copper(pcbnew, board_path):
    """All routed copper, including unnamed nets, and everything else in the native board."""
    from kicad_roundtrip import sexpr_parse
    board = pcbnew.LoadBoard(str(board_path))
    copper_layers = list(board.GetEnabledLayers().CuStack())
    by_net = {}
    for t in board.GetTracks():
        net = t.GetNetname()
        result = by_net.setdefault(net, Counter())
        if t.GetClass() == "PCB_VIA":
            result[native_via(pcbnew, board, t, copper_layers)] += 1
        elif t.GetClass() == "PCB_TRACK":
            a, b = t.GetStart(), t.GetEnd()
            segment(result, board.GetLayerName(t.GetLayer()), t.GetWidth(), (a.x, a.y), (b.x, b.y))
        elif t.GetClass() == "PCB_ARC":
            pts = tuple((p.x, p.y) for p in (t.GetStart(), t.GetMid(), t.GetEnd()))
            result["arc", board.GetLayerName(t.GetLayer()), t.GetWidth(), min(pts, pts[::-1])] += 1
        else:
            raise ValueError(f"unexpected imported {t.GetClass()} on {net}")
    routed = Counter({(net, *k): count for net, items in by_net.items() for k, count in items.items() if count})
    native, = sexpr_parse(board_path.read_text(encoding="utf-8"))
    if native[0] != "kicad_pcb":
        raise ValueError("missing native board")
    # SES import assigns fresh UUIDs to routes. Their physical copper is compared above.
    # The rest includes pad stacks, footprint placement, zones, graphics and board rules.
    static = [node for node in native[1:] if node[0] not in {"segment", "arc", "via"}]
    return routed, digest(static)


def checked_import(before, after, expected, net):
    baseline, static_before = before
    trial, static_after = after
    delta = trial.copy()
    delta.subtract(baseline)
    named = Counter({(net, *k): v for k, v in expected.items()})
    if static_before != static_after or fingerprint(delta) != fingerprint(named):
        raise ValueError("native import differs from the candidate geometry on the complete board")
    return {"before": fingerprint(baseline), "after": fingerprint(trial), "delta": fingerprint(expected),
            "board_delta": fingerprint(named), "static_board": static_before}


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
