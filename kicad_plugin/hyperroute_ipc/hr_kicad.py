# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Everything the IPC plugin asks of KiCad, through `kicad-python` (kipy).

LiveBoard wraps the board open in the PCB editor: where it is saved, what is selected, saving
a copy, applying a set of changes as one commit (one undo step) and selecting a pad. hr_core
talks to this class only, so its flow is tested with a stand-in.

Footprints are read as raw protobuf messages: kicad-python 0.8.0 cannot unwrap every item
inside a KiCad 10.0.8 footprint (it raises on kiapi.board.types.ReferencePoint), so
`board.get_footprints()` and a selection holding a footprint fail on ordinary boards.
"""
import os
import re

# Existing copper comes back from KiCad's DSN export rounded to about six significant digits:
# up to 0.5 um away from where the board has it. Removals are matched with this tolerance.
MATCH_TOL_NM = 1000
_SEXPR_TOKEN = re.compile(r'\s*(?:(\()|(\))|"((?:\\.|[^"\\])*)"|([^\s()"]+))')


def _parse_sexpr_lists(text):
    """Parse top-level and nested S-expression lists from KiCad .kicad_pcb text."""
    root = []
    stack = [root]
    for m in _SEXPR_TOKEN.finditer(text or ""):
        if m.group(1):
            node = []
            stack[-1].append(node)
            stack.append(node)
        elif m.group(2):
            if len(stack) > 1:
                stack.pop()
        elif m.group(3) is not None:
            stack[-1].append(m.group(3).replace('\\"', '"').replace("\\\\", "\\"))
        else:
            stack[-1].append(m.group(4))
    return root


def _mm_to_nm(val):
    return int(round(float(val) * 1_000_000.0))


def _sexpr_child(node, head):
    for item in node[1:]:
        if isinstance(item, list) and item and item[0] == head:
            return item
    return None


def _net_table_from_sexpr(top_nodes):
    nets = {}
    for node in top_nodes:
        if isinstance(node, list) and len(node) >= 3 and node[0] == "net":
            try:
                nets[int(node[1])] = str(node[2])
            except (ValueError, TypeError):
                pass
    return nets


def extract_native_zones(pcb_text):
    """Extract copper (non-rule-area) zone definitions from native .kicad_pcb text."""
    trees = _parse_sexpr_lists(pcb_text)
    if not trees or not isinstance(trees[0], list) or not trees[0] or trees[0][0] != "kicad_pcb":
        return []
    body = trees[0][1:]
    net_by_id = _net_table_from_sexpr(body)
    zones = []
    for node in body:
        if not isinstance(node, list) or not node or node[0] != "zone":
            continue
        if _sexpr_child(node, "keepout") is not None:
            continue
        net_name = ""
        nn = _sexpr_child(node, "net_name")
        if nn and len(nn) >= 2:
            net_name = str(nn[1])
        else:
            ni = _sexpr_child(node, "net")
            if ni and len(ni) >= 2:
                try:
                    net_name = net_by_id.get(int(ni[1]), "") if net_by_id else str(ni[1])
                except (ValueError, TypeError):
                    net_name = str(ni[1])
        layers = []
        ln = _sexpr_child(node, "layer")
        if ln and len(ln) >= 2:
            layers = [str(ln[1])]
        else:
            ls = _sexpr_child(node, "layers")
            if ls and len(ls) >= 2:
                layers = [str(x) for x in ls[1:] if isinstance(x, str)]
        poly = _sexpr_child(node, "polygon")
        pts = _sexpr_child(poly, "pts") if poly else None
        outline = []
        if pts:
            for pt in pts[1:]:
                if isinstance(pt, list) and len(pt) >= 3 and pt[0] == "xy":
                    outline.append([_mm_to_nm(pt[1]), _mm_to_nm(pt[2])])
        if not net_name or not layers or len(outline) < 3:
            continue
        pr = _sexpr_child(node, "priority")
        priority = int(pr[1]) if (pr and len(pr) >= 2) else 0
        mt = _sexpr_child(node, "min_thickness")
        min_thickness = _mm_to_nm(mt[1]) if (mt and len(mt) >= 2) else None
        cp = _sexpr_child(node, "connect_pads")
        clearance = None
        pad_connection = "thermal"
        if cp:
            for tok in cp[1:]:
                if isinstance(tok, str):
                    if tok == "yes":
                        pad_connection = "solid"
                    elif tok == "no":
                        pad_connection = "none"
                    elif tok == "thru_hole_only":
                        pad_connection = "thru_hole_only"
                elif isinstance(tok, list) and len(tok) >= 2 and tok[0] == "clearance":
                    clearance = _mm_to_nm(tok[1])
        nm = _sexpr_child(node, "name")
        zone_name = str(nm[1]) if (nm and len(nm) >= 2) else ""
        zones.append({
            "kind": "zone",
            "net": net_name,
            "layers": layers,
            "outline": outline,
            "priority": priority,
            "min_thickness": min_thickness,
            "clearance": clearance,
            "pad_connection": pad_connection,
            "name": zone_name,
        })
    return zones


def _zone_connection_styles():
    from kipy.board_types import ZoneConnectionStyle
    return {"solid": ZoneConnectionStyle.ZCS_FULL, "thermal": ZoneConnectionStyle.ZCS_THERMAL,
            "none": ZoneConnectionStyle.ZCS_NONE, "thru_hole_only": ZoneConnectionStyle.ZCS_PTH_THERMAL}


def _zone_rules(zone):
    connection = getattr(zone, "connection", None)
    if connection is None:
        pad_connection = zone.pad_connection
    else:
        style = connection.zone_connection
        # Keep distinct IPC values if the native file has no equivalent.
        pad_connection = next((name for name, value in _zone_connection_styles().items() if value == style), style)
    return {"priority": zone.priority, "clearance": zone.clearance,
            "min_thickness": zone.min_thickness, "pad_connection": pad_connection}


def _zone_signature(z):
    layers = tuple(z.get("layers") or ([z["layer"]] if z.get("layer") else []))
    outline = tuple((int(pt[0]), int(pt[1])) for pt in (z.get("outline") or ()))
    return (
        str(z.get("net") or ""),
        layers,
        outline,
        int(z.get("priority") or 0),
        str(z.get("pad_connection") or "thermal"),
        z.get("clearance"),
        z.get("min_thickness"),
        z.get("name"),
    )


def diff_native_zones(before_pcb_text, after_pcb_text):
    """Return {'add': [...], 'remove': [...]} copper zone changes between two .kicad_pcb texts."""
    before = extract_native_zones(before_pcb_text)
    after = extract_native_zones(after_pcb_text)
    remaining_before = {}
    for z in before:
        sig = _zone_signature(z)
        remaining_before.setdefault(sig, []).append(z)
    added = []
    for z in after:
        sig = _zone_signature(z)
        bucket = remaining_before.get(sig)
        if bucket:
            bucket.pop(0)
        else:
            added.append(z)
    removed = [z for bucket in remaining_before.values() for z in bucket]
    return {"add": added, "remove": removed}


def extract_native_segments(pcb_text, *, nets=None):
    """Extract track segments from native .kicad_pcb text (optionally filtered to `nets`)."""
    trees = _parse_sexpr_lists(pcb_text)
    if not trees or not isinstance(trees[0], list) or not trees[0] or trees[0][0] != "kicad_pcb":
        return []
    body = trees[0][1:]
    net_by_id = _net_table_from_sexpr(body)
    allowed = set(nets) if nets is not None else None
    out = []
    for node in body:
        if not isinstance(node, list) or not node or node[0] != "segment":
            continue
        st = _sexpr_child(node, "start")
        en = _sexpr_child(node, "end")
        wd = _sexpr_child(node, "width")
        ly = _sexpr_child(node, "layer")
        nt = _sexpr_child(node, "net")
        if not (st and en and wd and ly and nt and len(st) >= 3 and len(en) >= 3):
            continue
        try:
            net_name = net_by_id.get(int(nt[1]), "") if net_by_id else str(nt[1])
        except (ValueError, TypeError):
            net_name = str(nt[1])
        if allowed is not None and net_name not in allowed:
            continue
        out.append({
            "kind": "track",
            "net": net_name,
            "layer": str(ly[1]),
            "width": _mm_to_nm(wd[1]),
            "start": [_mm_to_nm(st[1]), _mm_to_nm(st[2])],
            "end": [_mm_to_nm(en[1]), _mm_to_nm(en[2])],
        })
    return out


def diff_native_segments(before_pcb_text, after_pcb_text, *, nets=None):
    """Return {'add': [...], 'remove': [...], 'skipped': []} track changes between two .kicad_pcb texts."""
    before = extract_native_segments(before_pcb_text, nets=nets)
    after = extract_native_segments(after_pcb_text, nets=nets)

    def _sig(seg):
        a = (int(seg["start"][0]), int(seg["start"][1]))
        b = (int(seg["end"][0]), int(seg["end"][1]))
        p0, p1 = (a, b) if a <= b else (b, a)
        return (seg["net"], seg["layer"], int(seg["width"]), p0, p1)

    buckets = {}
    for seg in before:
        buckets.setdefault(_sig(seg), []).append(seg)
    added = []
    for seg in after:
        b = buckets.get(_sig(seg))
        if b:
            b.pop(0)
        else:
            added.append(seg)
    removed = [seg for b in buckets.values() for seg in b]
    return {"add": added, "remove": removed, "skipped": []}


def connect(timeout_ms=30000):
    """A connection to the running KiCad. KiCad gives a plugin it starts the socket and token
    in KICAD_API_SOCKET and KICAD_API_TOKEN; kipy reads them."""
    import kipy
    return kipy.KiCad(timeout_ms=timeout_ms)


def _type_name(any_message):
    return any_message.type_url.rsplit(".", 1)[-1]


def _tol(v):
    """How far KiCad's DSN export may move a length v (nm) by rounding it to about six
    significant digits: half a step of the sixth digit is at most 5e-6 of v. Never under
    MATCH_TOL_NM."""
    return max(MATCH_TOL_NM, 5e-6 * abs(v))


def _close(a, b):
    return abs(a - b) <= _tol(max(abs(a), abs(b)))


def _near(a, b):
    return _close(a[0], b[0]) and _close(a[1], b[1])


def _xy(v):
    return (v.x, v.y)


def _exported(pad, board_types_pb2):
    """Whether KiCad's DSN export writes this pad as a pin (specctra_export.cpp, makeIMAGE):
    not when it has no copper layer, nor when it is a round keepout, a circle on every copper
    layer whose hole is at least its size (a plain mounting hole)."""
    from kipy.util import board_layer
    stack = pad.pad_stack
    if not any(board_layer.is_copper_layer(layer) for layer in stack.layers):
        return False
    shapes = list(stack.copper_layers)
    if shapes and all(c.shape == board_types_pb2.PSS_CIRCLE and stack.drill.diameter.x_nm >= c.size.x_nm
                      for c in shapes):
        return False
    return True


def _via_span(v):
    """A via's layer span, as far as the object tells it, for telling stacked vias apart."""
    try:
        return (v.padstack.drill.start_layer, v.padstack.drill.end_layer, v.type)
    except Exception:
        return None


class LiveBoard:
    def __init__(self, kicad):
        self.kicad = kicad
        self.board = kicad.get_board()
        self._footprints = None
        self.last_viewport_result = None

    # --- where it is -------------------------------------------------------------------

    def path(self):
        """The board's file path, or None when it has never been saved."""
        name = self.board.name
        folder = self.board.get_project().path
        if not name or not folder:
            return None
        return os.path.join(folder, name)

    def save_copy(self, path):
        """Save the board as it stands in the editor to `path`, with its project file. The
        user's own file is not written and the editor keeps its document."""
        self.board.save_as(path, overwrite=True, include_project=True)

    def kicad_binary(self, name):
        """KiCad's path for one of its programs (kicad-cli), or None."""
        try:
            return self.kicad.get_kicad_binary_path(name) or None
        except Exception:
            return None

    def has_pours(self):
        try:
            return any(not z.is_rule_area() for z in self.board.get_zones())
        except Exception:  # a zone kipy cannot read must not stop a route
            return False

    # --- raw items ---------------------------------------------------------------------

    def _raw(self, command, response):
        command.header.document.CopyFrom(self.board.document)
        return self.board.client.send(command, response).items

    def footprints(self):
        """[{"ref", "id", "pads": [{"number", "id", "net"}]}] of every footprint, read once."""
        if self._footprints is None:
            from kipy.proto.board import board_types_pb2
            from kipy.proto.common.commands import editor_commands_pb2
            from kipy.proto.common.types import KiCadObjectType
            command = editor_commands_pb2.GetItems()
            command.types.append(KiCadObjectType.KOT_PCB_FOOTPRINT)
            out = []
            for item in self._raw(command, editor_commands_pb2.GetItemsResponse):
                fp = board_types_pb2.FootprintInstance()
                item.Unpack(fp)
                out.append(self._footprint(fp, board_types_pb2))
            self._footprints = out
        return self._footprints

    @staticmethod
    def _footprint(fp, board_types_pb2):
        """A footprint's reference, id and pads. Each pad's "name" is what KiCad's DSN export,
        and so the router's report, calls it: the number, or for a repeated number "N@1",
        "N@2"... in pad order (the first keeps the plain number; an empty number always gets
        the suffix). Pads the export leaves out (_exported) take no name and shift no count."""
        pads, seen = [], {}
        for inner in fp.definition.items:
            if _type_name(inner) == "Pad":
                pad = board_types_pb2.Pad()
                inner.Unpack(pad)
                name = None
                if _exported(pad, board_types_pb2):
                    if pad.number and pad.number not in seen:
                        seen[pad.number] = 0
                        name = pad.number
                    else:
                        seen[pad.number] = seen.get(pad.number, 0) + 1
                        name = "%s@%d" % (pad.number, seen[pad.number])
                pads.append({"number": pad.number, "name": name, "id": pad.id.value, "net": pad.net.name})
        return {"ref": fp.reference_field.text.text.text, "id": fp.id.value, "pads": pads}

    def fingerprint(self):
        """A digest of the board items the route depends on: footprints with their pads,
        tracks, arcs, vias, zone outlines and settings, graphic shapes (the board edge among
        them), and board text and text boxes (the export makes copper text an obstacle). The
        net class of every net is in it too. The custom rules and Board Setup's other limits are
        not: KiCad's API does not give them. Taken before the copy is saved and again before the result is applied, so
        a result routed on a board the user has since edited is not applied to it (the plugin
        runs in its own process: its dialog does not stop editing in KiCad). A zone's fill is
        left out, so refilling pours while routing runs does not count as a change."""
        import hashlib
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2
        from kipy.proto.common.types import KiCadObjectType
        command = editor_commands_pb2.GetItems()
        for kind in (KiCadObjectType.KOT_PCB_FOOTPRINT, KiCadObjectType.KOT_PCB_TRACE, KiCadObjectType.KOT_PCB_ARC,
                     KiCadObjectType.KOT_PCB_VIA, KiCadObjectType.KOT_PCB_ZONE, KiCadObjectType.KOT_PCB_SHAPE,
                     KiCadObjectType.KOT_PCB_TEXT, KiCadObjectType.KOT_PCB_TEXTBOX):
            command.types.append(kind)
        parts = []
        for item in self._raw(command, editor_commands_pb2.GetItemsResponse):
            body = item.value
            if _type_name(item) == "Zone":
                zone = board_types_pb2.Zone()
                item.Unpack(zone)
                zone.ClearField("filled")
                zone.ClearField("filled_polygons")
                body = zone.SerializeToString(deterministic=True)
            parts.append(hashlib.sha256(item.type_url.encode() + b"\0" + body).digest())
        try:  # each net's class (clearance, widths): a change in Board Setup counts too
            classes = self.board.get_netclass_for_nets(list(self.board.get_nets()))
            for net in sorted(classes):
                parts.append(hashlib.sha256(b"netclass\0" + net.encode() + b"\0" +
                                            classes[net]._proto.SerializeToString(deterministic=True)).digest())
        except Exception:  # an API without it: compare the items alone, the same way both times
            parts.append(b"no net classes")
        return hashlib.sha256(b"".join(sorted(parts))).hexdigest()

    def selection(self):
        """({net names}, {references}) of what is selected: the nets of selected tracks, vias,
        pads and zones, and of every pad of a selected footprint; the references of selected
        footprints and of the footprints selected pads belong to."""
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2
        nets, refs = set(), set()
        pad_owner = None
        for item in self._raw(editor_commands_pb2.GetSelection(), editor_commands_pb2.SelectionResponse):
            kind = _type_name(item)
            if kind == "FootprintInstance":
                fp = board_types_pb2.FootprintInstance()
                item.Unpack(fp)
                info = self._footprint(fp, board_types_pb2)
                refs.add(info["ref"])
                nets.update(p["net"] for p in info["pads"])
            elif kind in ("Track", "Arc", "Via", "Pad", "Zone"):
                message = getattr(board_types_pb2, kind)()
                item.Unpack(message)
                nets.add(message.copper_settings.net.name if kind == "Zone" else message.net.name)
                if kind == "Pad":
                    if pad_owner is None:
                        pad_owner = {p["id"]: f["ref"] for f in self.footprints() for p in f["pads"]}
                    refs.add(pad_owner.get(message.id.value, ""))
        nets.discard("")
        refs.discard("")
        return nets, refs

    # --- changes -----------------------------------------------------------------------

    def layers_by_name(self):
        """{layer name as the DSN writes it: layer id} for the enabled copper layers."""
        from kipy.util import board_layer
        out = {}
        for layer in self.board.get_enabled_layers():
            if board_layer.is_copper_layer(layer):
                out[self.board.get_layer_name(layer)] = layer
        return out

    def supports_native_zone_commit(self):
        """True when this KiCad IPC host and kicad-python support creating native copper zones
        inside a single board commit/undo transaction."""
        for host in (self.board, self.kicad):
            flag = getattr(host, "supports_zone_commit", None)
            if flag is not None:
                if not bool(flag):
                    return False
        for req in ("begin_commit", "create_items", "push_commit", "drop_commit"):
            if not callable(getattr(self.board, req, None)):
                return False
        try:
            from kipy.board_types import Zone
            z = Zone()
        except Exception:
            return False
        return hasattr(z, "layers") or hasattr(z, "outline") or hasattr(z, "net")

    def _zone_outline_points(self, item):
        pts = item.get("outline")
        if pts is not None:
            return [(int(round(p[0])), int(round(p[1]))) for p in pts]
        pts_mm = item.get("outline_mm")
        if pts_mm is not None:
            return [(_mm_to_nm(p[0]), _mm_to_nm(p[1])) for p in pts_mm]
        return []

    def _build_kipy_zone(self, item, net, resolved_layers, pts):
        from kipy.board_types import Zone
        z = Zone()
        z.net = net
        if hasattr(z, "layers"):
            z.layers = list(resolved_layers)
        if hasattr(z, "priority") and item.get("priority") is not None:
            z.priority = int(item["priority"])
        if hasattr(z, "min_thickness") and item.get("min_thickness") is not None:
            z.min_thickness = int(item["min_thickness"])
        if hasattr(z, "clearance") and item.get("clearance") is not None:
            z.clearance = int(item["clearance"])
        if hasattr(z, "name") and item.get("name"):
            z.name = str(item["name"])
        pad_conn = item.get("pad_connection")
        if pad_conn and getattr(z, "connection", None) is not None:
            z.connection.zone_connection = _zone_connection_styles()[pad_conn]
        elif pad_conn and hasattr(z, "pad_connection"):
            z.pad_connection = pad_conn
        try:
            from kipy.geometry import PolyLine, PolyLineNode, PolygonWithHoles
            poly = PolyLine()
            poly.closed = True
            for x_nm, y_nm in pts:
                poly.append(PolyLineNode.from_xy(x_nm, y_nm))
            outline = PolygonWithHoles()
            outline.outline = poly
            z.outline = outline
        except Exception:
            if hasattr(z, "outline"):
                z.outline = list(pts)
        return z

    @staticmethod
    def _existing_zone_points(zone):
        outline = getattr(zone, "outline", None)
        if outline is None:
            return []
        if isinstance(outline, (list, tuple)):
            return [(int(p[0]), int(p[1])) for p in outline]
        outer = getattr(outline, "outline", None)
        nodes = getattr(outer, "nodes", None) if outer is not None else None
        if nodes is None and outer is not None:
            try:
                nodes = list(outer)
            except TypeError:
                nodes = None
        if not nodes:
            return []
        pts = []
        for nd in nodes:
            pt = getattr(nd, "point", nd)
            if hasattr(pt, "x") and hasattr(pt, "y"):
                pts.append((int(pt.x), int(pt.y)))
            elif isinstance(pt, (list, tuple)) and len(pt) >= 2:
                pts.append((int(pt[0]), int(pt[1])))
        return pts

    def plan(self, changes):
        """Turn session_copper.changes() (plus optional native copper zone changes) into what
        to do on this board: (items to create, items to remove, notes). Nothing is changed yet.

        A track, via or zone the session/plan removed is looked up among the board's own by net,
        layer, place and geometry, within the DSN's rounding (_tol). If one cannot be found, or
        several different ones match, ValueError is raised and nothing is changed.

        The same holds for copper the router added that cannot be made here (a net or layer
        the board does not have, a via whose size the session does not give, or a native zone
        on an older IPC host that does not support zone creation): an exception is raised and
        nothing is changed. Items the session itself could not read (changes["skipped"]) stay notes."""
        from kipy.board_types import Track, Via
        from kipy.geometry import Vector2
        notes = list(changes.get("skipped", []))
        layers = self.layers_by_name()
        folded = {name.casefold(): layer for name, layer in layers.items()}
        nets = {n.name: n for n in self.board.get_nets()}

        def layer_of(name):
            return layers.get(name, folded.get(name.casefold()))

        add_items = list(changes.get("add") or ())
        remove_items = list(changes.get("remove") or ())
        if (any(it.get("kind") == "zone" for it in add_items + remove_items)
                and not self.supports_native_zone_commit()):
            raise NotImplementedError(
                "this KiCad IPC host does not support native zone changes in one commit"
            )

        create = []
        missing = []
        for item in add_items:
            net = nets.get(item["net"])
            if net is None:
                missing.append("net %s is not on the board" % item["net"])
                continue
            if item["kind"] == "track":
                layer = layer_of(item["layer"])
                if layer is None:
                    missing.append("a track of %s on unknown layer %s" % (item["net"], item["layer"]))
                    continue
                t = Track()
                t.start = Vector2.from_xy(*item["start"])
                t.end = Vector2.from_xy(*item["end"])
                t.width = item["width"]
                t.layer = layer
                t.net = net
                create.append(t)
            elif item["kind"] == "zone":
                raw_layers = item.get("layers") or ([item["layer"]] if item.get("layer") else [])
                resolved_layers = []
                bad_layers = []
                for lname in raw_layers:
                    lid = layer_of(lname)
                    if lid is None:
                        bad_layers.append(lname)
                    else:
                        resolved_layers.append(lid)
                if not resolved_layers or bad_layers:
                    missing.append("a zone of %s on unknown layer %s"
                                   % (item["net"], ", ".join(bad_layers) or "(none)"))
                    continue
                pts = self._zone_outline_points(item)
                if len(pts) < 3:
                    missing.append("a zone of %s with fewer than 3 outline points" % item["net"])
                    continue
                create.append(self._build_kipy_zone(item, net, resolved_layers, pts))
            else:
                if item["diameter"] is None or item["drill"] is None:
                    missing.append("a via of %s whose size the session does not give (%s)"
                                   % (item["net"], item["padstack"]))
                    continue
                v = Via()
                v.position = Vector2.from_xy(*item["pos"])
                v.diameter = item["diameter"]
                v.drill_diameter = item["drill"]
                v.net = net
                create.append(v)

        if missing:
            raise ValueError("the router added copper that cannot be made on this board: " + "; ".join(missing))

        remove = []
        if remove_items:
            has_non_zone_removals = any(it.get("kind") != "zone" for it in remove_items)
            has_zone_removals = any(it.get("kind") == "zone" for it in remove_items)
            tracks = [t for t in self.board.get_tracks() if type(t).__name__ == "Track"] if has_non_zone_removals else []
            vias = list(self.board.get_vias()) if has_non_zone_removals else []
            zones = [z for z in self.board.get_zones() if not z.is_rule_area()] if has_zone_removals else []
            taken = set()
            problems = []
            for item in remove_items:
                if item["kind"] == "track":
                    layer = layer_of(item["layer"])
                    a, b = tuple(item["start"]), tuple(item["end"])
                    found = [t for t in tracks
                             if t.id.value not in taken and t.net.name == item["net"] and t.layer == layer
                             and (item.get("width") is None or _close(t.width, item["width"]))
                             and ((_near(_xy(t.start), a) and _near(_xy(t.end), b))
                                  or (_near(_xy(t.start), b) and _near(_xy(t.end), a)))]
                    # identical tracks are interchangeable: any of them is the one
                    kinds = {(t.width, frozenset((_xy(t.start), _xy(t.end)))) for t in found}
                    where = item["start"]
                elif item["kind"] == "zone":
                    want_id = item.get("id")
                    want_layers = {
                        layer_of(ln)
                        for ln in (item.get("layers") or ([item["layer"]] if item.get("layer") else []))
                    }
                    want_pts = self._zone_outline_points(item)
                    found = []
                    kinds = set()
                    for z in zones:
                        zid = getattr(getattr(z, "id", None), "value", None)
                        if zid is not None and zid in taken:
                            continue
                        if want_id is not None and zid != want_id:
                            continue
                        znet = getattr(getattr(z, "net", None), "name", None)
                        if znet != item["net"]:
                            continue
                        zlayers = set(getattr(z, "layers", ()) or ())
                        if want_layers and zlayers != want_layers:
                            continue
                        zpts = self._existing_zone_points(z)
                        if want_pts and (len(zpts) != len(want_pts)
                                         or not all(_near(a, b) for a, b in zip(zpts, want_pts))):
                            continue
                        rules = _zone_rules(z)
                        if any(item.get(key) is not None and item[key] != value for key, value in rules.items()):
                            continue
                        found.append(z)
                        kinds.add((znet, frozenset(zlayers), tuple(zpts), tuple(rules.items())))
                    where = want_pts[0] if want_pts else (0, 0)
                else:
                    found = [v for v in vias
                             if v.id.value not in taken and v.net.name == item["net"]
                             and _near(_xy(v.position), tuple(item["pos"]))
                             and (item.get("diameter") is None or _close(v.diameter, item["diameter"]))
                             and (item.get("drill") is None or _close(v.drill_diameter, item["drill"]))]
                    kinds = {(v.diameter, v.drill_diameter, _via_span(v)) for v in found}
                    where = item["pos"]
                if not found:
                    problems.append("no %s of %s found at (%.3f, %.3f) mm"
                                    % (item["kind"], item["net"], where[0] / 1e6, where[1] / 1e6))
                elif len(kinds) > 1:
                    problems.append("%d different %ss of %s at (%.3f, %.3f) mm match; which one to remove "
                                    "is not clear" % (len(kinds), item["kind"], item["net"], where[0] / 1e6, where[1] / 1e6))
                else:
                    fid = getattr(getattr(found[0], "id", None), "value", None)
                    if fid is not None:
                        taken.add(fid)
                    remove.append(found[0])
            if problems:
                raise ValueError("the router removed copper that is not on the board as it was exported: "
                                 + "; ".join(problems))
        return create, remove, notes

    def apply(self, create, remove, message):
        """Remove and create the items as one commit: one step in the editor's undo history.
        If anything fails the commit is dropped and the board is as it was; the error is
        raised. Returns (created, removed)."""
        if not create and not remove:
            return 0, 0
        commit = self.board.begin_commit()
        try:
            if remove:
                self.board.remove_items(remove)
            if create:
                self.board.create_items(create)
            self.board.push_commit(commit, message)
        except Exception as e:
            try:
                self.board.drop_commit(commit)
            except Exception as drop:
                e.rollback_error = drop  # the first error is the one raised; the caller warns
            raise
        return len(create), len(remove)

    # --- selecting a pad ---------------------------------------------------------------

    def pad_id(self, name):
        """The id of the pad a router report calls `name` ("U3-14": reference, dash, pad name
        as the DSN export gives it, "U3-MP@1" for a repeated number), or None. Either part may
        hold a dash, so every split is tried."""
        pads = {(f["ref"], p["name"]): p["id"] for f in self.footprints() for p in f["pads"] if p["name"] is not None}
        for i, c in enumerate(name):
            if c == "-" and (name[:i], name[i + 1:]) in pads:
                return pads[(name[:i], name[i + 1:])]
        return None

    def select_pad(self, name):
        """Make the pad the only selected item. False when the board has no such pad."""
        pad = self.pad_id(name)
        if pad is None:
            return False
        return self.select_pad_by_uuid(pad)

    def select_pad_by_uuid(self, pad_uuid):
        """Make the pad identified by KiCad UUID `pad_uuid` the only selected item."""
        if not isinstance(pad_uuid, str) or not pad_uuid.strip():
            return False
        from kipy.proto.common.commands import editor_commands_pb2
        from kipy.proto.common.types import KIID
        self.board.clear_selection()
        command = editor_commands_pb2.AddToSelection()
        command.items.append(KIID(value=pad_uuid.strip()))
        self._raw(command, editor_commands_pb2.SelectionResponse)
        return True

    def pan_and_zoom(self, viewport_target):
        """Pan and zoom the KiCad editor viewport when `kicad-python` exposes a camera RPC,
        falling back cleanly without raising when the installed IPC version does not."""
        if not isinstance(viewport_target, dict) or not viewport_target:
            res = {"supported": False, "method": None, "layer_switched": False, "reason": "no viewport target"}
            self.last_viewport_result = res
            return res

        layer_switched = False
        layer_name = viewport_target.get("layer")
        if layer_name and callable(getattr(self.board, "set_active_layer", None)):
            layers = self.layers_by_name()
            folded = {k.casefold(): v for k, v in layers.items()}
            lid = layers.get(layer_name, folded.get(str(layer_name).casefold()))
            if lid is not None:
                try:
                    self.board.set_active_layer(lid)
                    layer_switched = True
                except Exception:
                    layer_switched = False

        bbox = viewport_target.get("zoom_bbox_mm")
        center = viewport_target.get("center_mm")
        for host in (self.board, self.kicad):
            if bbox and callable(getattr(host, "zoom_to_box", None)):
                host.zoom_to_box(
                    _mm_to_nm(bbox["x_min_mm"]),
                    _mm_to_nm(bbox["y_min_mm"]),
                    _mm_to_nm(bbox["x_max_mm"]),
                    _mm_to_nm(bbox["y_max_mm"]),
                )
                res = {"supported": True, "method": "zoom_to_box", "layer_switched": layer_switched}
                self.last_viewport_result = res
                return res
            if callable(getattr(host, "set_viewport", None)):
                payload = {
                    "layer": layer_name,
                    "center_nm": (
                        [_mm_to_nm(center["x_mm"]), _mm_to_nm(center["y_mm"])]
                        if isinstance(center, dict)
                        else None
                    ),
                    "zoom_bbox_nm": (
                        {
                            "x_min_nm": _mm_to_nm(bbox["x_min_mm"]),
                            "y_min_nm": _mm_to_nm(bbox["y_min_mm"]),
                            "x_max_nm": _mm_to_nm(bbox["x_max_mm"]),
                            "y_max_nm": _mm_to_nm(bbox["y_max_mm"]),
                        }
                        if isinstance(bbox, dict)
                        else None
                    ),
                }
                host.set_viewport(payload)
                res = {"supported": True, "method": "set_viewport", "layer_switched": layer_switched}
                self.last_viewport_result = res
                return res
            if center and callable(getattr(host, "pan_to", None)):
                host.pan_to(_mm_to_nm(center["x_mm"]), _mm_to_nm(center["y_mm"]))
                res = {"supported": True, "method": "pan_to", "layer_switched": layer_switched}
                self.last_viewport_result = res
                return res

        res = {
            "supported": False,
            "method": None,
            "layer_switched": layer_switched,
            "reason": "kicad-python does not expose viewport pan/zoom RPC",
        }
        self.last_viewport_result = res
        return res

    def focus_finding(self, resolved_pad, viewport_target=None, finding=None):
        """Select the resolved pad (by UUID when available, else by DSN label) and attempt
        viewport pan/zoom to `viewport_target`."""
        selected = False
        if isinstance(resolved_pad, dict):
            pad_uuid = resolved_pad.get("pad_uuid") or resolved_pad.get("id")
            if pad_uuid:
                selected = self.select_pad_by_uuid(pad_uuid)
            if not selected:
                label = resolved_pad.get("label") or resolved_pad.get("pad_id")
                if label:
                    selected = self.select_pad(label)
        elif isinstance(resolved_pad, str) and resolved_pad:
            selected = self.select_pad(resolved_pad)

        target = viewport_target
        if target is None and isinstance(finding, dict):
            target = finding.get("viewport_target")
        if target is not None:
            self.pan_and_zoom(target)
        return selected
