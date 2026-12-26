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
import copy
import hashlib
import json
import os

# Existing copper comes back from KiCad's DSN export rounded to about six significant digits:
# up to 0.5 um away from where the board has it. Removals are matched with this tolerance.
MATCH_TOL_NM = 1000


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


_VIA_TYPE_NAMES = {
    1: "through",
    2: "blind_buried",
    3: "micro",
    4: "blind",
    5: "buried",
}


def _via_type_name(v):
    """Return the via type name for a kipy Via."""
    return _VIA_TYPE_NAMES.get(int(getattr(v, "type", 0)), "unknown")


def _canonical_layer_name(layer, board=None):
    """Return the canonical KiCad copper layer name for a kipy layer id."""
    from kipy.util import board_layer
    name = board_layer.canonical_name(layer)
    if name:
        return str(name)
    return str(board.get_layer_name(layer)) if board is not None else ""


def _board_anchor_digest(footprint_ids, pad_ids, edge_cut_ids):
    """Return a deterministic SHA-256 digest of persisted non-copper board UUIDs."""
    payload = {
        "edge_cuts": sorted({str(u) for u in edge_cut_ids if u}),
        "footprints": sorted({str(u) for u in footprint_ids if u}),
        "pads": sorted({str(u) for u in pad_ids if u}),
    }
    raw = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(raw).hexdigest(), payload


def _copper_record_from_item(item, *, layer_name_fn, default_span=(), copper_order=()):
    """Read a Track or Via object from kipy into a plain provenance dict, or None."""
    kind_name = type(item).__name__
    if kind_name not in ("Track", "Via"):
        return None
    id_obj = getattr(item, "id", None)
    uid = str(getattr(id_obj, "value", "") or "")
    net_obj = getattr(item, "net", None)
    net = str(getattr(net_obj, "name", "") or "")
    locked = bool(getattr(item, "locked", False))

    if kind_name == "Track":
        sx, sy = int(item.start.x), int(item.start.y)
        ex, ey = int(item.end.x), int(item.end.y)
        if (sx, sy) > (ex, ey):
            sx, sy, ex, ey = ex, ey, sx, sy
        return {
            "kind": "track",
            "id": uid,
            "net": net,
            "layer": str(layer_name_fn(item.layer) or ""),
            "start": [sx, sy],
            "end": [ex, ey],
            "width": int(item.width),
            "locked": locked,
        }

    px, py = int(item.position.x), int(item.position.y)
    dia = int(item.diameter) if item.padstack.copper_layers else None
    drill = int(item.drill_diameter)
    via_type = _via_type_name(item)
    sl = layer_name_fn(item.padstack.drill.start_layer)
    el = layer_name_fn(item.padstack.drill.end_layer)
    span = [sl, el] if (sl and el) else []
    if not span and via_type == "through" and len(default_span) == 2:
        span = list(default_span)
    if len(span) == 2 and copper_order:
        rank = {name: idx for idx, name in enumerate(copper_order)}
        if span[0] in rank and span[1] in rank and rank[span[0]] > rank[span[1]]:
            span = [span[1], span[0]]
    return {
        "kind": "via",
        "id": uid,
        "net": net,
        "pos": [px, py],
        "diameter": dia,
        "drill": drill,
        "layer_span": span,
        "via_type": via_type,
        "locked": locked,
    }


class LiveBoard:
    def __init__(self, kicad):
        self.kicad = kicad
        self.board = kicad.get_board()
        self._footprints = None
        self._last_created_items = []
        self._last_created_complete = True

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
            if _type_name(item) == "FootprintInstance":
                # KiCad 11 can vary protobuf field order between reads of the same board.
                footprint = board_types_pb2.FootprintInstance()
                if item.Unpack(footprint):
                    body = footprint.SerializeToString(deterministic=True)
            elif _type_name(item) == "Zone":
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

    def plan(self, changes):
        """Turn session_copper.changes() into what to do on this board:
        (items to create, items to remove, notes). Nothing is changed yet.

        A track or via the session removed is looked up among the board's own by net, layer,
        place and width (a via by net, place, and diameter and drill when the session gives
        them), within the DSN's rounding (_tol). The router planned its new copper with those
        items gone, so if one cannot be found, or several different ones match, ValueError is
        raised and nothing is changed: nothing is ever deleted that the router did not name,
        and nothing is added beside copper it meant to remove.

        The same holds for copper the router added that cannot be made here (a net or layer
        the board does not have, a via whose size the session does not give): ValueError is
        raised and nothing is changed, because the rest would be a part of a route shown as
        the whole. Items the session itself could not read (changes["skipped"]) stay notes."""
        from kipy.board_types import Track, Via
        from kipy.geometry import Vector2
        notes = list(changes.get("skipped", []))
        layers = self.layers_by_name()
        folded = {name.casefold(): layer for name, layer in layers.items()}
        nets = {n.name: n for n in self.board.get_nets()}

        def layer_of(name):
            return layers.get(name, folded.get(name.casefold()))

        create = []
        missing = []
        for item in changes["add"]:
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
        if changes["remove"]:
            tracks = [t for t in self.board.get_tracks() if type(t).__name__ == "Track"]
            vias = list(self.board.get_vias())
            taken = set()
            problems = []
            for item in changes["remove"]:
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
                    taken.add(found[0].id.value)
                    remove.append(found[0])
            if problems:
                raise ValueError("the router removed copper that is not on the board as it was exported: "
                                 + "; ".join(problems))
        return create, remove, notes

    def apply(self, create, remove, message):
        """Remove and create the items as one commit: one step in the editor's undo history.
        If anything fails the commit is dropped and the board is as it was; the error is
        raised. Captures the actual KiCad item IDs returned by create_items.
        Returns (created, removed)."""
        self._last_created_items = []
        self._last_created_complete = True
        if not create and not remove:
            return 0, 0
        commit = self.board.begin_commit()
        created_raw = None
        try:
            if remove:
                self.board.remove_items(remove)
            if create:
                created_raw = self.board.create_items(create)
                # Some hosts return no list. If KiCad supplies a count, check it before the commit.
                if created_raw is not None and len(created_raw) != len(create):
                    raise RuntimeError("Partial write. KiCad returned %d of %d items." %
                                       (len(created_raw), len(create)))
            self.board.push_commit(commit, message)
        except Exception as e:
            try:
                self.board.drop_commit(commit)
            except Exception as drop:
                e.rollback_error = drop  # the first error is the one raised; the caller warns
            raise
        self._capture_created_items(create, created_raw)
        return len(create), len(remove)

    def _copper_layer_order(self):
        """Return enabled copper layer canonical names in stack order."""
        from kipy.util import board_layer
        cu = [l for l in self.board.get_enabled_layers() if board_layer.is_copper_layer(l)]
        return tuple(n for n in (_canonical_layer_name(l, self.board) for l in cu) if n)

    def _capture_created_items(self, planned_create, created_raw):
        """Store normalized records for every item that KiCad created in apply()."""
        if not planned_create:
            self._last_created_items = []
            self._last_created_complete = True
            return
        cu_order = self._copper_layer_order()
        default_span = (cu_order[0], cu_order[-1]) if cu_order else ()
        layer_fn = lambda l: _canonical_layer_name(l, self.board)
        if not created_raw:
            # KiCad did not return created items. Keep geometry with empty IDs so reload marks them uncertain.
            records = []
            for item in planned_create:
                rec = _copper_record_from_item(item, layer_name_fn=layer_fn, default_span=default_span,
                                               copper_order=cu_order)
                if rec is not None:
                    rec["id"] = ""
                    records.append(rec)
            self._last_created_items = records
            self._last_created_complete = False
            return
        records = []
        complete = (len(created_raw) == len(planned_create))
        for item in created_raw:
            rec = _copper_record_from_item(item, layer_name_fn=layer_fn, default_span=default_span,
                                           copper_order=cu_order)
            if rec is None:
                complete = False
                continue
            if not rec["id"]:
                complete = False
            records.append(rec)
        self._last_created_items = records
        self._last_created_complete = complete

    def last_created_records(self):
        """Return the items created by the last apply() call with their KiCad UUIDs."""
        return {
            "items": copy.deepcopy(self._last_created_items),
            "ids_complete": bool(self._last_created_complete),
            "id_source": "kicad_ipc_create_items",
        }

    def edge_cut_ids(self):
        """Return sorted unique UUIDs of graphic shapes on Edge.Cuts."""
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2
        from kipy.proto.common.types import KiCadObjectType
        command = editor_commands_pb2.GetItems()
        command.types.append(KiCadObjectType.KOT_PCB_SHAPE)
        ids = []
        for item in self._raw(command, editor_commands_pb2.GetItemsResponse):
            if _type_name(item) != "BoardGraphicShape":
                continue
            shape = board_types_pb2.BoardGraphicShape()
            item.Unpack(shape)
            if shape.layer == board_types_pb2.BL_Edge_Cuts and shape.id.value:
                ids.append(str(shape.id.value))
        return sorted(set(ids))

    def board_identity(self):
        """Return persisted non-copper identity anchors for this open board.

        KiCad 10.0.9 does not persist a board-level UUID in .kicad_pcb files.
        This method uses persisted footprint, pad, and Edge.Cuts UUIDs instead.
        """
        fps = self.footprints()
        fp_ids = [f["id"] for f in fps if f.get("id")]
        pad_ids = [p["id"] for f in fps for p in f.get("pads", ()) if p.get("id")]
        edge_ids = self.edge_cut_ids()
        digest, payload = _board_anchor_digest(fp_ids, pad_ids, edge_ids)
        board_path = self.path()
        board_name = os.path.basename(board_path) if board_path else str(getattr(self.board, "name", "") or "")
        anchor_count = len(payload["footprints"]) + len(payload["pads"]) + len(payload["edge_cuts"])
        return {
            "scheme": "kicad_anchor_uuids_v1",
            "board_name": board_name,
            "footprint_count": len(payload["footprints"]),
            "pad_count": len(payload["pads"]),
            "edge_cut_count": len(payload["edge_cuts"]),
            "anchor_count": anchor_count,
            "anchor_digest": digest,
            "native_board_uuid_stable": False,
            "stable": anchor_count > 0,
        }

    def copper_records(self):
        """Read current tracks and vias with their KiCad UUIDs, geometry, layer span, and lock state."""
        cu_order = self._copper_layer_order()
        default_span = (cu_order[0], cu_order[-1]) if cu_order else ()
        layer_fn = lambda l: _canonical_layer_name(l, self.board)
        out = []
        for t in self.board.get_tracks():
            rec = _copper_record_from_item(t, layer_name_fn=layer_fn, default_span=default_span,
                                           copper_order=cu_order)
            if rec is not None:
                out.append(rec)
        for v in self.board.get_vias():
            rec = _copper_record_from_item(v, layer_name_fn=layer_fn, default_span=default_span,
                                           copper_order=cu_order)
            if rec is not None:
                out.append(rec)
        return out

    def provenance_snapshot(self):
        """Read a read-only provenance snapshot (board identity and copper records) from KiCad."""
        return {
            "board_identity": self.board_identity(),
            "copper_items": self.copper_records(),
            "source": "kicad_ipc_live",
        }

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
        from kipy.proto.common.commands import editor_commands_pb2
        from kipy.proto.common.types import KIID
        self.board.clear_selection()
        command = editor_commands_pb2.AddToSelection()
        command.items.append(KIID(value=pad))
        self._raw(command, editor_commands_pb2.SelectionResponse)
        return True

    def selected_graphics(self):
        """Return selected board graphic shapes (lines, arcs, polygons) in KiCad mm (Y-down)."""
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2
        from kipy.util import board_layer
        out = []
        for item in self._raw(editor_commands_pb2.GetSelection(), editor_commands_pb2.SelectionResponse):
            if _type_name(item) != "BoardGraphicShape":
                continue
            bgs = board_types_pb2.BoardGraphicShape()
            item.Unpack(bgs)
            layer_id = bgs.layer
            layer_name = self.board.get_layer_name(layer_id)
            is_copper = bool(board_layer.is_copper_layer(layer_id))
            gs = bgs.shape
            geom = gs.WhichOneof("geometry")
            rec = {"id": bgs.id.value, "layer": layer_name, "is_copper": is_copper}
            if geom == "segment":
                rec.update(
                    kind="line",
                    start_mm=[gs.segment.start.x_nm / 1e6, gs.segment.start.y_nm / 1e6],
                    end_mm=[gs.segment.end.x_nm / 1e6, gs.segment.end.y_nm / 1e6],
                )
            elif geom == "arc":
                rec.update(
                    kind="arc",
                    start_mm=[gs.arc.start.x_nm / 1e6, gs.arc.start.y_nm / 1e6],
                    mid_mm=[gs.arc.mid.x_nm / 1e6, gs.arc.mid.y_nm / 1e6],
                    end_mm=[gs.arc.end.x_nm / 1e6, gs.arc.end.y_nm / 1e6],
                )
            elif geom == "polygon" and gs.polygon.polygons:
                outline = gs.polygon.polygons[0].outline
                pts = []
                for node in outline.nodes:
                    if node.HasField("point"):
                        pts.append([node.point.x_nm / 1e6, node.point.y_nm / 1e6])
                    elif node.HasField("arc"):
                        pts.append([node.arc.start.x_nm / 1e6, node.arc.start.y_nm / 1e6])
                        pts.append([node.arc.mid.x_nm / 1e6, node.arc.mid.y_nm / 1e6])
                        pts.append([node.arc.end.x_nm / 1e6, node.arc.end.y_nm / 1e6])
                rec.update(kind="poly", points_mm=pts, closed=bool(outline.closed))
            else:
                rec.update(kind=geom or "other", points_mm=[])
            out.append(rec)
        return out
