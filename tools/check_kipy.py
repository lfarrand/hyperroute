# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the IPC plugin calls in an explicit Python environment. Never connect to KiCad."""
import argparse
from contextlib import redirect_stdout
from dataclasses import dataclass
import importlib
from importlib import metadata
import inspect
import json
import os
from pathlib import Path
import re
import subprocess
import sys


SETTINGS = ("routing-settings",)
GUIDE = ("route-guided-net",)
SELECTION = ("route-selected-nets", "reroute-selected-parts") + GUIDE + SETTINGS
ROUTE = ("route-unrouted",) + SELECTION
COPILOT = ("open-copilot",)
EXPORT = ROUTE + ("explain-unrouted",)
ALL = EXPORT + COPILOT
BOARD = "kipy.board"
TYPES = "kipy.board_types"
GEOMETRY = "kipy.geometry"
MESSAGES = "kipy.proto.board.board_types_pb2"
COMMANDS = "kipy.proto.common.commands.editor_commands_pb2"
COMMON = "kipy.proto.common.types"


@dataclass(frozen=True)
class Requirement:
    actions: tuple
    module: str
    member: str
    kind: str
    args: int = 0
    keywords: tuple = ()
    optional: bool = False
    value: int = 0


def requirements():
    """Calls use the number of positional arguments at the call site, excluding self."""
    yield Requirement(ALL, "kipy", "KiCad", "call", keywords=("timeout_ms",))
    yield Requirement(ALL, "kipy", "KiCad.get_board", "method")
    yield Requirement(("explain-unrouted",), "kipy", "KiCad.run_action", "method", 1)
    yield Requirement(EXPORT, "kipy", "KiCad.get_kicad_binary_path", "method", 1)
    yield Requirement(ALL, "kipy.client", "KiCadClient.send", "method", 2)
    yield Requirement(ALL, "kipy.project", "Project.path", "read")
    yield Requirement(EXPORT, BOARD, "Board.save_as", "method", 1, ("overwrite", "include_project"))
    for name in ("name", "client", "document"):
        yield Requirement(ALL, BOARD, "Board." + name, "read")
    for name in ("get_project", "get_nets", "clear_selection"):
        yield Requirement(ALL, BOARD, "Board." + name, "method")
    yield Requirement(ALL, BOARD, "Board.get_netclass_for_nets", "method", 1)
    for name in ("get_enabled_layers", "get_tracks", "get_vias", "get_zones", "begin_commit"):
        yield Requirement(ROUTE, BOARD, "Board." + name, "method")
    for name in ("get_layer_name", "remove_items", "create_items", "drop_commit"):
        yield Requirement(ROUTE, BOARD, "Board." + name, "method", 1)
    yield Requirement(ROUTE, BOARD, "Board.push_commit", "method", 2)
    yield Requirement(ROUTE, BOARD, "Board.set_active_layer", "method", 1, optional=True)
    for name, count in (("zoom_to_box", 4), ("set_viewport", 1), ("pan_to", 2)):
        for module, host in ((BOARD, "Board"), ("kipy", "KiCad")):
            yield Requirement(ALL, module, host + "." + name, "method", count, optional=True)
    yield Requirement(ALL, "kipy.util.board_layer", "is_copper_layer", "call", 1)
    yield Requirement(ROUTE, "kipy.util.board_layer", "canonical_name", "call", 1)

    for name in ("Track", "Via"):
        yield Requirement(ROUTE, TYPES, name, "call")
    yield Requirement(ROUTE, TYPES, "Zone.is_rule_area", "method")
    yield Requirement(ROUTE, GEOMETRY, "Vector2.from_xy", "call", 2)
    # Only the settings path requests native PCB output and merges the zone changes.
    yield Requirement(SETTINGS, TYPES, "Zone", "call")
    yield Requirement(SETTINGS, GEOMETRY, "PolyLine", "call")
    yield Requirement(SETTINGS, GEOMETRY, "PolyLine.append", "method", 1)
    yield Requirement(SETTINGS, GEOMETRY, "PolyLineNode.from_xy", "call", 2)
    yield Requirement(SETTINGS, GEOMETRY, "PolygonWithHoles", "call")
    for actions, module, owner, read, write in (
        (ROUTE, TYPES, "Net", "name", ""),
        (ROUTE, TYPES, "Track", "id locked", "start end layer width net"),
        (ROUTE, TYPES, "Via", "id locked type padstack", "position diameter drill_diameter net"),
        (ROUTE, TYPES, "PadStack", "copper_layers drill", ""),
        (ROUTE, TYPES, "DrillProperties", "start_layer end_layer", ""),
        (ROUTE, GEOMETRY, "Vector2", "x y", ""),
        (SETTINGS, TYPES, "Zone", "id locked connection", "outline layers net priority name min_thickness clearance"),
        (SETTINGS, TYPES, "ZoneConnectionSettings", "", "zone_connection"),
        (SETTINGS, GEOMETRY, "PolyLine", "nodes", "closed"),
        (SETTINGS, GEOMETRY, "PolyLineNode", "point", ""),
        (SETTINGS, GEOMETRY, "PolygonWithHoles", "", "outline"),
    ):
        for kind, names in (("read", read), ("write", write)):
            for name in names.split():
                yield Requirement(actions, module, owner + "." + name, kind)

    for name, number in (("FOOTPRINT", 1), ("SHAPE", 3), ("TEXT", 7), ("TEXTBOX", 8),
                         ("TRACE", 11), ("VIA", 12), ("ARC", 13), ("ZONE", 16)):
        yield Requirement(ALL, COMMON, "KiCadObjectType.KOT_PCB_" + name, "enum", value=number)
    for name, number in (("NONE", 2), ("THERMAL", 3), ("FULL", 4), ("PTH_THERMAL", 5)):
        yield Requirement(SETTINGS, TYPES, "ZoneConnectionStyle.ZCS_" + name, "enum", value=number)
    for number, name in enumerate(("THROUGH", "BLIND_BURIED", "MICRO", "BLIND", "BURIED"), 1):
        yield Requirement(ROUTE, MESSAGES, "VT_" + name, "enum", value=number)
    yield Requirement(ALL, MESSAGES, "PSS_CIRCLE", "enum", value=1)
    yield Requirement(ROUTE, MESSAGES, "BL_Edge_Cuts", "enum", value=47)

    # Protobuf constructors accept field names. Use descriptors, including nested fields,
    # instead of the opaque native signatures of generated message classes.
    for actions, module, message, fields in (
        (ALL, COMMANDS, "GetItems", "header.document types"),
        (ALL, COMMANDS, "GetItemsResponse", "items.type_url items.value"),
        # The preview can explain the selected pad even for Route unrouted.
        (ROUTE + COPILOT, COMMANDS, "GetSelection", "header.document"),
        (ALL, COMMANDS, "SelectionResponse", "items.type_url"),
        (ALL, COMMANDS, "AddToSelection", "header.document items.value"),
        (ALL, COMMON, "KIID", "value"),
        (ALL, MESSAGES, "FootprintInstance", "definition.items.type_url reference_field.text.text.text id.value"),
        (ALL, MESSAGES, "Pad", "number id.value net.name pad_stack.layers pad_stack.copper_layers.shape "
         "pad_stack.copper_layers.size.x_nm pad_stack.drill.diameter.x_nm"),
        (ROUTE, MESSAGES, "Pad", "position.x_nm position.y_nm"),
        (ALL, MESSAGES, "Zone", "filled filled_polygons"),
        (SELECTION + COPILOT, MESSAGES, "Zone", "copper_settings.net.name"),
        (ROUTE, MESSAGES, "BoardGraphicShape", "id.value layer"),
    ):
        for field in fields.split():
            yield Requirement(actions, module, message + "." + field, "field")
    for message in ("Track", "Arc", "Via"):
        yield Requirement(SELECTION + COPILOT, MESSAGES, message + ".net.name", "field")
    shape = "BoardGraphicShape.shape."
    yield Requirement(GUIDE, MESSAGES, shape + "geometry", "oneof")
    outline = "polygon.polygons.outline."
    yield Requirement(GUIDE, MESSAGES, shape + outline + "closed", "field")
    for path in ("segment.start", "segment.end", "arc.start", "arc.mid", "arc.end",
                 *(outline + "nodes." + p for p in ("point", "arc.start", "arc.mid", "arc.end"))):
        for axis in ("x_nm", "y_nm"):
            yield Requirement(GUIDE, MESSAGES, shape + path + "." + axis, "field")


CHECKS = tuple(requirements())


def check(module, req):
    owner, _, name = req.member.rpartition(".")
    if req.kind in ("field", "oneof"):
        message, *path = owner.split(".")
        desc = getattr(module, message).DESCRIPTOR
        for part in path:
            desc = desc.fields_by_name[part].message_type
        members = desc.oneofs_by_name if req.kind == "oneof" else desc.fields_by_name
        return "match" if name in members else "missing"
    host = getattr(module, owner) if owner else module
    if req.kind == "enum":
        return "match" if getattr(host, name) == req.value else "wrong_value"
    member = inspect.getattr_static(host, name, None)
    if member is None:
        return "absent_optional" if req.optional else "missing"
    if req.kind in ("read", "write"):
        if isinstance(member, (classmethod, staticmethod)) or callable(member):
            return "member_kind_mismatch"
        if isinstance(member, property):
            if member.fget is None:
                return "missing"
            if req.kind == "write" and member.fset is None:
                return "read_only"
        elif inspect.getattr_static(type(member), "__get__", None) is not None:
            if req.kind == "write" and inspect.getattr_static(type(member), "__set__", None) is None:
                return "read_only"
        return "match"
    # Inspect the underlying function without invoking a descriptor or the method.
    receiver = isinstance(member, classmethod)
    if isinstance(member, (classmethod, staticmethod)):
        member = member.__func__
    elif req.kind == "method":
        receiver = inspect.isfunction(member) or inspect.ismethoddescriptor(member)
    if not callable(member):
        return "not_callable"
    try:
        signature = inspect.signature(member)
    except (TypeError, ValueError):
        return "unknown_signature"
    try:
        signature.bind(*([None] * (req.args + int(receiver))), **dict.fromkeys(req.keywords))
    except TypeError:
        return "incompatible_signature"
    params = list(signature.parameters.values())
    # A bare *args absorbs the receiver too. It gives no evidence of the argument list.
    if receiver and params and params[0].kind in (inspect.Parameter.POSITIONAL_ONLY,
                                                 inspect.Parameter.POSITIONAL_OR_KEYWORD):
        params = params[1:]
    if params and all(p.kind in (p.VAR_POSITIONAL, p.VAR_KEYWORD) for p in params):
        return "unknown_signature"
    return "match"


def inspect_package():
    try:
        version = metadata.version("kicad-python")
    except metadata.PackageNotFoundError:
        version = None
    modules = {}
    for name in sorted({req.module for req in CHECKS}):
        try:
            modules[name] = importlib.import_module(name)
        except ModuleNotFoundError as exc:
            if not exc.name or not (name == exc.name or name.startswith(exc.name + ".")):
                raise
            modules[name] = None
    results = []
    for req in CHECKS:
        module = modules[req.module]
        try:
            results.append("missing_module" if module is None else check(module, req))
        except (AttributeError, KeyError):
            results.append("missing")
    return version, results


def report(python):
    # Never forward the child's output, exception text, environment or file names.
    result = {"live_editor": "not_checked", "kicad-python": None, "actions": {}}
    env = {key: os.environ[key] for key in ("SYSTEMROOT", "WINDIR") if key in os.environ}
    try:
        # Keep the interpreter's own site policy. CI uses the user site, KiCad uses a venv.
        child = subprocess.run(
            [os.path.abspath(python), "-E", "-B", str(Path(__file__).resolve()), "--worker"],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            env=env, cwd=Path(__file__).resolve().parent, timeout=30,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
    except OSError:
        return dict(result, error="interpreter_unavailable")
    except subprocess.TimeoutExpired:
        return dict(result, error="timeout")
    if child.returncode:
        return dict(result, error="inspection_failed")
    try:
        version, results = json.loads(child.stdout)
    except (TypeError, ValueError):
        return dict(result, error="invalid_response")
    allowed = ("match", "absent_optional", "missing", "missing_module", "unknown_signature",
               "incompatible_signature", "wrong_value", "read_only", "not_callable", "member_kind_mismatch")
    if not isinstance(results, list) or len(results) != len(CHECKS) or any(s not in allowed for s in results):
        return dict(result, error="invalid_response")
    if isinstance(version, str) and re.fullmatch(r"[0-9]+(?:\.[0-9]+){1,3}(?:(?:a|b|rc|\.post|\.dev)[0-9]+)?", version):
        result["kicad-python"] = version
    for action in ALL:
        issues = []
        for req, status in zip(CHECKS, results):
            if action in req.actions and status not in ("match", "absent_optional"):
                member = req.module if status == "missing_module" else req.module + "." + req.member
                issue = {"member": member, "reason": status}
                if issue not in issues:
                    issues.append(issue)
        result["actions"][action] = issues
    if result["kicad-python"] is None:
        result["error"] = "version_unavailable"
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--python", required=True, help="Path to the Python interpreter for the IPC plugin")
    args = parser.parse_args(argv)
    result = report(args.python)
    print(json.dumps(result, indent=2))
    if "error" in result:
        return 2
    return int(any(result["actions"].values()))


if __name__ == "__main__":
    if sys.argv[1:] == ["--worker"]:
        with redirect_stdout(sys.stderr):
            data = inspect_package()
        print(json.dumps(data))
    else:
        sys.exit(main())
