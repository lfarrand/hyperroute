# SPDX-License-Identifier: AGPL-3.0-or-later
"""Validate the native inputs used for DRC independently of routing results."""
import argparse
from decimal import Decimal
import hashlib
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(Path.cwd() / "tools"))
import kicad_roundtrip as rt
from native_contacts import sha


class EvidenceMismatch(ValueError):
    def __init__(self, path, reason):
        self.filename = str(path)
        super().__init__(f"{path}: {reason}")


def digest(value):
    text = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def nodes(items, kind):
    return [x for x in items if isinstance(x, list) and x[:1] == [kind]]


def board_identity(path):
    root, = rt.sexpr_parse(path.read_text(encoding="utf-8"))
    if root[0] != "kicad_pcb":
        raise EvidenceMismatch(path, f"expected a KiCad board")
    pads = {}
    for footprint in nodes(root, "footprint"):
        for pad in nodes(footprint, "pad"):
            floor = nodes(pad, "clearance")
            if not floor or Decimal(floor[0][1]) <= 0:
                continue
            uuid = nodes(pad, "uuid")[0][1]
            if uuid in pads:
                raise EvidenceMismatch(path, f"repeated positive pad UUID {uuid}")
            pads[uuid] = dict(floor_nm=int(Decimal(floor[0][1]) * 1000000),
                              definition=digest([nodes(footprint, "at"), nodes(footprint, "layer"), pad]))
    # Strip creates temporary keepouts with fresh UUIDs. Keep every layer, point and rule.
    # The current exporter also copies the generated UUID into the zone name.
    for zone in nodes(root, "zone"):
        names, uuids = nodes(zone, "name"), nodes(zone, "uuid")
        if not nodes(zone, "keepout") or len(names) != 1 or len(uuids) != 1:
            continue
        name = names[0][1]
        if name == rt.TMP_KEEPOUT or name == rt.TMP_KEEPOUT + ":" + uuids[0][1]:
            names[0][1] = rt.TMP_KEEPOUT
            zone.remove(uuids[0])
    return dict(physical_pads=pads, stripped_structure=digest(sorted(digest(node) for node in root[1:])))


def rule_inputs(board, expected):
    found = {}
    for extension in (".kicad_pro", ".kicad_dru"):
        path = board.with_suffix(extension)
        actual = sha(path) if path.exists() else None
        if actual != expected[extension]:
            raise EvidenceMismatch(path, f"project/rule SHA-256 expected {expected[extension]}, found {actual}")
        found[extension] = actual
    return found


def report_identity(report):
    doc = json.loads(report.read_text(encoding="utf-8"))
    del doc["date"]
    # KiCad truncates the ulx3s airwire list at 499. Equivalent nearest-pad ties
    # select different endpoints on Linux and Windows. The full raw report is
    # authenticated by the producer receipt or original GitHub archive; the
    # cross-platform control covers the violations, DRC settings and airwire count.
    doc["unconnected_items"] = len(doc["unconnected_items"])
    for field in ("violations", "schematic_parity"):
        doc[field] = sorted(digest(dict(v, items=sorted(v["items"], key=digest))) for v in doc[field])
    doc["included_severities"] = sorted(doc["included_severities"])
    doc["ignored_checks"] = sorted(map(digest, doc["ignored_checks"]))
    return digest(doc)


def check_pads(path, actual, expected):
    for uuid in sorted(set(actual) | set(expected)):
        if actual.get(uuid) != expected.get(uuid):
            raise EvidenceMismatch(path, f"physical pad {uuid}, expected {expected.get(uuid)}, found {actual.get(uuid)}")


def validate_inputs(name, stripped, report, routed, saved=None, *, graphic_export=False):
    pin = json.loads((HERE / "native-input-controls.json").read_text(encoding="utf-8"))[name]
    source = Path("bench/corpus/krt") / (name + ".kicad_pcb")
    actual_source = sha(source)
    if actual_source != pin["source_sha256"]:
        raise EvidenceMismatch(source, f"corpus hash differs from native control")
    rules = {"corpus": rule_inputs(source, pin["project_rules"])}
    result = dict(source_sha256=actual_source, stripped_board_sha256=sha(stripped),
                  stripped_report_sha256=sha(report), project_rules=rules)
    for path in [stripped, *routed]:
        rules[str(path.name)] = rule_inputs(path, pin["project_rules"])
        identity = board_identity(path)
        check_pads(path, identity["physical_pads"], pin["physical_pads"])
        if path == stripped:
            key = "graphic_stripped_structure" if graphic_export else "stripped_structure"
            if identity["stripped_structure"] != pin[key]:
                raise EvidenceMismatch(path, f"stripped board differs from the trusted native reconstruction")
            result.update(identity)
    result["stripped_report_profile"] = report_identity(report)
    if result["stripped_report_profile"] != pin["stripped_report_profile"]:
        raise EvidenceMismatch(report, f"native violation witnesses or report settings differ from the Windows control")
    if saved is not None and result != saved:
        different = sorted(k for k in result.keys() | saved.keys() if result.get(k) != saved.get(k))
        raise EvidenceMismatch(stripped, f"producer input receipt mismatch in {different}")
    return result


def capture(windows):
    boards = json.loads((HERE / "inventory.json").read_text(encoding="utf-8"))["boards"]
    result = {}
    for entry in boards:
        name = entry["board"]
        if name not in ("esp_prog", "ulx3s"):
            continue
        source = Path("bench/corpus/krt") / (name + ".kicad_pcb")
        stripped = windows / source.name
        report = windows / (name + ".unrouted.drc.json")
        expected_rules = {ext: entry["project_files"].get(name + ext) for ext in (".kicad_pro", ".kicad_dru")}
        if sha(source) != entry["input_sha256"]:
            raise EvidenceMismatch(source, f"wrong control source")
        identity = board_identity(stripped)
        with TemporaryDirectory() as td:
            rebuilt, _ = rt.prepare(str(source), td)
            if board_identity(Path(rebuilt)) != identity:
                raise EvidenceMismatch(stripped, f"fresh reconstruction differs")
        expected_pads = {p["uuid"]: p["floor_nm"] for p in entry["positive_pads"]}
        if {k: p["floor_nm"] for k, p in identity["physical_pads"].items()} != expected_pads:
            raise EvidenceMismatch(stripped, f"overrides differ from baseline inventory")
        rule_inputs(stripped, expected_rules)
        result[name] = dict(**identity, source_sha256=sha(source), project_rules=rule_inputs(source, expected_rules),
                            windows_stripped_sha256=sha(stripped), windows_report_sha256=sha(report),
                            stripped_report_profile=report_identity(report))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("windows_boards", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(capture(args.windows_boards), indent=2) + "\n", encoding="utf-8")
