# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Private, opt-in memory for checked circuit selections (item 586).

Inputs are a local JSON export of circuit facts and the design revision it
describes. See docs/ARCHITECTURE.md for the schema and the consent boundary.
No discovery, model, route writer or network client participates in a query.
"""
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
import hashlib
from itertools import permutations, product
import json
import math
import os
from pathlib import Path
import sqlite3
from typing import NamedTuple


MAX_NODES = 128
MAX_EDGES = 160
MAX_ORDERS = 4096
MAX_BYTES = 1024 * 1024


def canonical_json(value):
    """Return the exact evidence bytes, independent of map insertion order."""
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False,
                      allow_nan=False).encode("utf-8")


def _digest(data):
    return hashlib.sha256(data).hexdigest()


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _text(value):
    _require(isinstance(value, str) and value.strip() and len(value) <= 512,
             "Expected nonempty text of at most 512 characters")
    return value


def _local(path):
    _require(str(path).strip(), "Specify a local path")
    _require(not str(path).replace("\\", "/").startswith("//"), "Network path")
    return Path(path).resolve()


def _project_id(project):
    return _digest(canonical_json(["project", os.path.normcase(str(_local(project)))]))


def _current_grant(db, project):
    row = db.execute("""SELECT generation,body FROM consent WHERE project=?
                        ORDER BY generation DESC LIMIT 1""", (project,)).fetchone()
    if row and row[1]:
        return dict(json.loads(row[1]), generation=row[0])
    return None


def _file(project, name):
    path = _local(name if Path(name).is_absolute() else project / name)
    _require(project in path.parents and path.is_file(), "Expected a file inside the project")
    return path


def _unique(pairs):
    obj = dict(pairs)
    _require(len(obj) == len(pairs), "Duplicate JSON field")
    return obj


def _number(value):
    return type(value) is int or (type(value) is float and math.isfinite(value))


def _fields(obj, fields):
    _require(isinstance(obj, dict) and obj.keys() == set(fields.split()),
             f"Expected fields {fields}")


def _table(obj):
    _require(isinstance(obj, dict), "Expected a table")
    for name in obj:
        _text(name)
    return obj


def _selection(data, refs):
    """Keep every pin on the selected nets, including the far side of the cut."""
    _fields(data, "revision_sha256 variant checks parts nets")
    parts, nets = _table(data["parts"]), _table(data["nets"])
    _require(isinstance(refs, (tuple, list)) and refs and len(set(refs)) == len(refs)
             and set(refs) <= parts.keys(), "Missing or duplicate part")
    _require(len(parts) + len(nets) <= MAX_NODES, "Node limit")
    pins = 0
    used = set()
    for ref, part in parts.items():
        _fields(part, "role value unit fitted pins")
        _text(part["role"])
        _text(part["unit"])
        _require(_number(part["value"]) and type(part["fitted"]) is bool, "Invalid value or fit")
        _require(_table(part["pins"]), "Missing pins")
        pins += len(part["pins"])
        _require(len(parts) + len(nets) + pins <= MAX_NODES, "Node limit")
        _require(2 * pins <= MAX_EDGES, "Edge limit")
        for pin in part["pins"].values():
            _fields(pin, "role polarity net")
            _text(pin["role"])
            _text(pin["polarity"])
            _require(_text(pin["net"]) in nets, "Unknown net")
            if ref in refs:
                used.add(pin["net"])

    selected = {}
    for ref, part in parts.items():
        connected = {k: p for k, p in part["pins"].items() if p["net"] in used}
        if connected:
            selected[ref] = dict(part, pins=connected, external=ref not in refs)
    for name in sorted(used):
        net = nets[name]
        has_limits = isinstance(net, dict) and "limits" in net
        _fields(net, "role polarity limits" if has_limits else "role polarity")
        _text(net["role"])
        _text(net["polarity"])
        if net.get("limits") is not None:
            limits = net["limits"]
            _fields(limits, "min max unit")
            _text(limits["unit"])
            _require(_number(limits["min"]) and _number(limits["max"])
                     and limits["min"] <= limits["max"], "Invalid supply limits")
    checks = _table(data["checks"])
    for result in checks.values():
        _text(result)
    return {"parts": selected, "nets": {n: nets[n] for n in sorted(used)},
            "variant": _text(data["variant"]), "checks": checks}


def _capture(project, source, revision, refs):
    source = _file(project, source)
    revision = _file(project, revision)
    with source.open("rb") as stream:
        raw = stream.read(MAX_BYTES + 1)
    _require(len(raw) <= MAX_BYTES, "Circuit facts exceed size limit")
    data = json.loads(raw.decode("utf-8"), object_pairs_hook=_unique)
    graph = _selection(data, refs)
    sha = hashlib.sha256()
    with revision.open("rb") as stream:
        for chunk in iter(lambda: stream.read(65536), b""):
            sha.update(chunk)
    _require(data["revision_sha256"] == sha.hexdigest(), "Stale revision digest")
    return {"project": str(project), "source": source.relative_to(project).as_posix(),
            "revision": revision.relative_to(project).as_posix(), "refs": sorted(refs),
            "source_sha256": _digest(raw), "revision_sha256": sha.hexdigest(), "graph": graph}


def _unmet(graph):
    issues = []
    if not graph["checks"]:
        issues.append("No check results")
    for name, result in sorted(graph["checks"].items()):
        if result != "pass":
            issues.append(f"Check {name} is {result}")
    if not any(net.get("limits") for net in graph["nets"].values()):
        issues.append("No supply limits")
    for name, net in sorted(graph["nets"].items()):
        if net["role"] in ("supply", "reference") and not net.get("limits"):
            issues.append(f"Missing limits on {name}")
    return issues


class _Canonical(NamedTuple):
    shape: bytes
    objects: dict
    ambiguous: bool


def _canonical(graph):
    """Number nets on first use. Only indistinguishable part labels need permutations.

    Minimize the structural encoding first, then the electrical facts. Count
    equal minima so that a symmetric channel cannot get a name-based winner.
    Pin numbers are physical identities within a part.
    """
    parts, nets = graph["parts"], graph["nets"]
    groups = defaultdict(list)
    for ref, part in sorted(parts.items()):
        labels = tuple((key, pin["role"], pin["polarity"])
                       for key, pin in sorted(part["pins"].items()))
        groups[part["external"], part["role"], labels].append(ref)
    choices = [groups[key] for key in sorted(groups)]
    orders = math.prod(math.factorial(len(group)) for group in choices)
    _require(orders <= MAX_ORDERS, "Ambiguous selection exceeds permutation limit")
    best = None
    for order in product(*(permutations(group) for group in choices)):
        refs = [ref for group in order for ref in group]
        numbers = {}
        shape = []
        values = []
        for ref in refs:
            part = parts[ref]
            pins = []
            for key, pin in sorted(part["pins"].items()):
                index = numbers.setdefault(pin["net"], len(numbers))
                pins.append((key, pin["role"], pin["polarity"], index))
            shape.append((part["external"], part["role"], pins))
            values.append((part["value"], part["unit"], part["fitted"]))
        ports = [(nets[n]["role"], nets[n]["polarity"]) for n in numbers]
        limits = [nets[n].get("limits") for n in numbers]
        key = canonical_json([shape, ports]), canonical_json([values, limits])
        if best is None or key < best:
            best = key
            objects = {"parts": refs, "nets": list(numbers)}
            ambiguous = False
        elif key == best:
            ambiguous = True
    return _Canonical(best[0], objects, ambiguous)


def _differences(source, current, mapping):
    """Compare the actual objects, with names a designer can locate in each project."""
    differences = []

    def compare(left, right, fields, **objects):
        for field in fields:
            if canonical_json(left.get(field)) != canonical_json(right.get(field)):
                differences.append(dict(field=field, source=left.get(field),
                                        current=right.get(field), **objects))

    compare(source, current, ("variant", "checks"))
    for kind, fields in (("parts", ("value", "unit", "fitted")), ("nets", ("limits",))):
        for old, new in mapping[kind].items():
            compare(source[kind][old], current[kind][new], fields,
                    kind=kind, source_object=old, current_object=new)
    return differences


def _permissions(names):
    _require(isinstance(names, (list, tuple, set, frozenset)), "Expected a list of collections")
    return frozenset(_text(name) for name in names)


class CircuitMemory:
    """Each caller supplies its own grants. No grant survives a restart."""

    def __init__(self, library, project, *, allow_read=(), allow_write=(), exclude_projects=()):
        self.project = _local(project)
        self.library = _local(library)
        self.excluded = {_local(p) for p in exclude_projects}
        self.read = _permissions(allow_read)
        self.write = _permissions(allow_write)
        _require(self.project.is_dir() and self.project != self.library
                 and self.project not in self.library.parents, "Library must be outside the project")
        self.path = self.library / "circuit-memory.sqlite3"

    def _open(self, *, readonly=False):
        _require(_local(self.path) == self.path, "Unexpected library link")
        if readonly:
            return sqlite3.connect(self.path.as_uri() + "?mode=ro", uri=True)
        self.library.mkdir(mode=0o700, parents=True, exist_ok=True)
        db = sqlite3.connect(self.path)
        db.execute("""CREATE TABLE IF NOT EXISTS examples (
            collection TEXT, id TEXT, state TEXT, signature TEXT, body BLOB,
            PRIMARY KEY (collection, id))""")
        db.execute("""CREATE INDEX IF NOT EXISTS lookup ON examples(collection, signature)
                      WHERE state='approved'""")
        return db

    def _contribute(self, collection):
        if collection not in self.write or self.project in self.excluded:
            raise PermissionError("No contribution consent")

    def preview(self, collection, source, revision, refs, *, correction, reason, evidence,
                decision="approved", supersedes=None):
        """Show the complete record before save. A rejected record has no lookup key."""
        self._contribute(collection)
        _require(decision in ("approved", "rejected"), "Unknown decision")
        capture = _capture(self.project, source, revision, refs)
        shape, _, ambiguous = _canonical(capture["graph"])
        if decision == "approved":
            _require(not ambiguous, "Ambiguous selection")
            issues = _unmet(capture["graph"])
            _require(not issues, ", ".join(issues))
        else:
            _require(supersedes is None, "A rejection cannot supersede an approval")
        record = dict(capture, collection=collection, decision=decision,
                      correction=_text(correction), reason=_text(reason), evidence=_text(evidence),
                      signature=_digest(shape) if decision == "approved" else None)
        return dict(record, id=_digest(canonical_json(record)), supersedes=supersedes)

    def save(self, preview):
        """Recheck the preview and replace a prior example in one transaction."""
        fields = ("collection", "source", "revision", "refs", "correction", "reason",
                  "evidence", "decision", "supersedes")
        current = self.preview(**{k: preview[k] for k in fields})
        _require(canonical_json(current) == canonical_json(preview), "Stale or changed preview")
        old = current.pop("supersedes")
        key = current.pop("id")
        collection = current["collection"]
        with closing(self._open()) as db, db:
            if old is not None:
                changed = db.execute("""UPDATE examples SET state='superseded', signature=NULL
                    WHERE collection=? AND id=? AND state='approved'""", (collection, old))
                _require(changed.rowcount == 1, "No active example to supersede")
            db.execute("INSERT INTO examples VALUES (?, ?, ?, ?, ?)",
                       (collection, key, current["decision"], current["signature"], canonical_json(current)))
        return key

    def revoke(self, collection, key):
        self._contribute(collection)
        with closing(self._open()) as db, db:
            db.execute("""UPDATE examples SET state='revoked', signature=NULL
                          WHERE collection=? AND id=?""", (collection, key))

    def delete(self, collection, key):
        self._contribute(collection)
        with closing(self._open()) as db, db:
            db.execute("DELETE FROM examples WHERE collection=? AND id=?", (collection, key))

    def _verify(self, row, target, current):
        collection, key, body = row
        match = {"collection": collection, "id": key, "score": 0, "objects": {},
                 "differences": [], "unmet": []}
        try:
            _require(isinstance(body, bytes) and _digest(body) == key, "Stale evidence")
            record = json.loads(body)
            _require(record["collection"] == collection and record["decision"] == "approved",
                     "Stale evidence")
            project = _local(record["project"])
            if project in self.excluded:
                return None
            fresh = _capture(project, record["source"], record["revision"], record["refs"])
            _require(fresh["source_sha256"] == record["source_sha256"], "Stale source digest")
            _require(all(record[k] == value for k, value in fresh.items()), "Stale evidence")
            shape, objects, ambiguous = _canonical(fresh["graph"])
            _require(not ambiguous and shape == target.shape, "Structural mismatch")
        except (ValueError, OSError) as exc:
            match["unmet"].append(str(exc) if isinstance(exc, ValueError) else "Source unavailable")
            return match
        match["source"] = record
        mapping = {kind: dict(zip(names, target.objects[kind])) for kind, names in objects.items()}
        mapping["pins"] = [{"source": [ref, pin], "current": [mapping["parts"][ref], pin]}
                           for ref in objects["parts"] for pin in sorted(fresh["graph"]["parts"][ref]["pins"])]
        match["objects"] = mapping
        match["differences"] = _differences(fresh["graph"], current, mapping)
        match["score"] = 50 if match["differences"] else 100
        return match

    def _permitted_rows(self, rows, for_use):
        """Keep the standalone inspector inside the managed library's consent boundary."""
        ledger = self.library / "circuit-eval.sqlite3"
        if not ledger.exists():
            return rows  # Standalone item 586 review library.
        _require(_local(ledger) == ledger, "Unexpected ledger link")
        destination = _project_id(self.project)
        allowed = []
        with closing(sqlite3.connect(ledger.as_uri() + "?mode=ro", uri=True)) as db:
            db.execute("BEGIN")
            if not db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='consent'").fetchone():
                return []
            if for_use and (_current_grant(db, destination) or {}).get("use") is not True:
                return []
            banned = {r[0] for r in db.execute("SELECT key FROM revoked")}
            for row in rows:
                collection, key, body = row
                if key in banned or not isinstance(body, bytes) or _digest(body) != key:
                    continue
                owner = _project_id(json.loads(body)["project"])
                grant = _current_grant(db, owner)
                if (grant and grant["capture"] is True and grant["retrieval"] is True
                        and (not for_use or grant["use"] is True) and key in grant["facts"]
                        and collection in grant["collections"]
                        and (owner == destination or destination in grant["recipients"])):
                    allowed.append(row)
        return allowed

    def query(self, source, revision, refs, *, workers=1, for_use=False):
        """Return evidence for one explicit selection, never an electrical approval."""
        _require(type(workers) is int and 1 <= workers <= 16, "Expected 1 to 16 workers")
        report = {"status": "unknown", "candidates": [], "unmet": []}
        if not self.read or self.project in self.excluded or not self.path.exists():
            report["unmet"].append("No permitted match")
            return report
        try:
            current = _capture(self.project, source, revision, refs)
            target = _canonical(current["graph"])
        except (ValueError, OSError) as exc:
            report["unmet"].append(str(exc) if isinstance(exc, ValueError) else "Selection unavailable")
            return report
        report["current"] = current
        report["unmet"].extend(_unmet(current["graph"]))
        if target.ambiguous:
            report["unmet"].append("Ambiguous selection")
        with closing(self._open(readonly=True)) as db:
            rows = [row for name in sorted(self.read) for row in db.execute(
                """SELECT collection, id, body FROM examples
                   WHERE collection=? AND state='approved' AND signature=? ORDER BY id""",
                (name, _digest(target.shape)))]
        rows = self._permitted_rows(rows, for_use)
        with ThreadPoolExecutor(max_workers=workers) as pool:
            matches = pool.map(lambda row: self._verify(row, target, current["graph"]), rows)
            candidates = sorted(filter(None, matches), key=lambda m: (-m["score"], m["id"]))
        if rows != self._permitted_rows(rows, for_use):
            report["unmet"].append("Changed consent")
            return report
        report["candidates"] = candidates
        for match in candidates:
            report["unmet"].extend(match["unmet"])
        if not candidates:
            report["unmet"].append("No permitted structural match")
        elif len(candidates) > 1 and candidates[0]["score"] == candidates[1]["score"]:
            report["unmet"].append("Ambiguous examples")
        elif candidates[0]["score"] == 50:
            report["unmet"].append("Electrical differences")
        elif not report["unmet"]:
            report["status"] = "match"
        return report
