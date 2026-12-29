# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Local example certificates and consent in the item 588 ledger (item 625)."""
from collections import Counter
from contextlib import closing, contextmanager
import hashlib
import json
import math
import os
from pathlib import Path
import sqlite3
import tempfile

import circuit_memory as cm
import local_circuit_llm as llm
from circuit_memory import _current_grant as current, _project_id as project_id, _require, canonical_json

PURPOSES = ("capture", "retrieval", "evaluation", "training", "use", "synthetic_derivation")
SOLVERS = ("spice", "si", "thermal", "emc", "fdtd")


def digest(value):
    return cm._digest(canonical_json(value))


def read_facts(memory, ids, *, required=False, enrolling=False):
    """Restrict the library to named, approved and still verifiable rows."""
    examples = {}
    if not ids or not memory.path.exists():
        return examples
    with closing(memory._open(readonly=True)) as db:
        for key in sorted(ids):
            row = db.execute("SELECT collection,id,body FROM examples WHERE id=? AND state='approved'",
                             (key,)).fetchone()
            if not row or not isinstance(row[2], bytes) or hashlib.sha256(row[2]).hexdigest() != key:
                continue
            if row[0] not in memory.read or memory.project in memory.excluded:
                if required:
                    raise PermissionError("Missing library permission")
                continue
            record = json.loads(row[2])
            if enrolling and (cm._local(record["project"]) != memory.project or row[0] not in memory.write):
                raise PermissionError("Cannot grant another project's fact")
            if cm._local(record["project"]) in memory.excluded:
                if required:
                    raise PermissionError("Restricted example")
                continue
            graph = record["graph"]
            match = memory._verify(row, cm._canonical(graph), graph)
            if not match or match["unmet"] or cm._unmet(graph):
                continue
            checked = llm._example(match, llm._divider(graph))
            if checked:
                examples[key] = (record, checked["check"])
    return examples


def family_id(family):
    return digest(["family", cm._text(family).strip().casefold()])


def schema(db):
    db.execute("""CREATE TABLE IF NOT EXISTS consent (
        project TEXT, generation INTEGER, body BLOB, PRIMARY KEY(project,generation))""")
    db.execute("""CREATE TABLE IF NOT EXISTS run_consent (
        version INTEGER, project TEXT, generation INTEGER, PRIMARY KEY(version,project))""")
    db.execute("""CREATE TABLE IF NOT EXISTS certificates (
        id TEXT PRIMARY KEY, project TEXT, generation INTEGER, body BLOB)""")


def permits(grant, *purposes):
    return grant and all(grant[p] is True for p in purposes)


def _change(db, project, body):
    # A new grant never brings back an old certificate or an old adapter.
    db.execute("""INSERT INTO consent SELECT ?,coalesce(max(generation),0)+1,?
                  FROM consent WHERE project=?""", (project, body, project))
    db.execute("""UPDATE runs SET state='revoked', delta=NULL WHERE delta IS NOT NULL AND version IN
                  (SELECT version FROM run_consent WHERE project=?)""", (project,))


def _file_hash(file):
    with file.open("rb") as stream:
        sha = hashlib.sha256()
        for block in iter(lambda: stream.read(65536), b""):
            sha.update(block)
        return sha.hexdigest()


def _inputs(project, source, proposal):
    before, after = (cm._file(project, name) for name in (source, proposal))
    _require(before.suffix == after.suffix == ".kicad_pcb", "Expected board copies")
    files = {"before": before, "after": after}
    for ext in (".kicad_pro", ".kicad_dru"):
        rule = before.with_suffix(ext)
        candidate = after.with_suffix(ext)
        if rule.exists():
            files[ext] = cm._file(project, rule)
        if candidate.exists():
            _require(ext in files and _file_hash(cm._file(project, candidate)) == _file_hash(files[ext]),
                     "Different project rules")
    _require(".kicad_pro" in files, "Missing project rules")
    return files


def snapshot(project, source, proposal):
    """Review these input hashes before authorising a specific change."""
    return {k: _file_hash(p) for k, p in _inputs(cm._local(project), source, proposal).items()}


def fault_id(category, finding):
    """Identify a KiCad finding by kind, severity, objects and positions in mm."""
    items = finding["items"]
    _require(isinstance(items, list) and items, "Missing DRC location")
    positions = []
    for item in items:
        x, y = item["pos"]["x"], item["pos"]["y"]
        _require(all(type(v) in (float, int) and math.isfinite(v) for v in (x, y)), "Invalid location")
        positions.append((cm._text(item["uuid"]), x, y))
    return digest([category, cm._text(finding["type"]), cm._text(finding["severity"]),
                   finding.get("excluded", False), sorted(positions)])


def _drc(data):
    _require(data["kicad_version"] == "10.0.9" and data["coordinate_units"] == "mm",
             "Incorrect KiCad version or units")
    rows = {}
    for category in ("violations", "unconnected_items"):
        findings = data[category]
        _require(type(findings) is list and len(findings) < 1000, "Incomplete DRC")
        rows[category] = sorted(fault_id(category, item) for item in findings)
    return rows


def _run(*args):
    from kicad_roundtrip import run_hidden
    result = run_hidden(list(map(str, args)), capture_output=True, timeout=180, check=True)
    return result.stdout


def _stage(folder, files, side, inputs, kicad):
    folder.mkdir()
    board = folder / "board.kicad_pcb"
    for key in (side, ".kicad_pro", ".kicad_dru"):
        if key in files:
            dest = board if key == side else board.with_suffix(key)
            dest.write_bytes(files[key].read_bytes())
            _require(_file_hash(dest) == inputs[key], "Stale scratch input")
    os.utime(board, (0, 0))
    reports = []
    for name, flags in (("fill", ["--refill-zones", "--save-board"]), ("reload", [])):
        output = folder / (name + ".json")
        _run(kicad, "pcb", "drc", "--format", "json", "--units", "mm", "--severity-all",
             "--all-track-errors", "--output", output, *flags, board)
        _require(board.stat().st_mtime_ns and board.stat().st_size, "KiCad did not save the board")
        reports.append(_drc(json.loads(output.read_bytes(), object_pairs_hook=cm._unique)))
    _require(reports[0] == reports[1], "Unstable DRC after reload")
    for ext in (".kicad_pro", ".kicad_dru"):
        if ext in inputs:
            _require(_file_hash(board.with_suffix(ext)) == inputs[ext], "Stale scratch rules")
    return board, dict(reports[1], board_sha256=_file_hash(board))


def _measurement(row, board_hash):
    _require(row["board_sha256"] == board_hash and row["converged"] is True, "Unknown solver result")
    for field in ("evidence_id", "version", "units", "scope"):
        cm._text(row[field])
    value, low, high, error = (row[k] for k in ("value", "minimum", "maximum", "error"))
    _require(all(type(v) in (float, int) and math.isfinite(v) for v in (value, low, high, error))
             and low <= high and error >= 0, "Invalid solver bounds")
    if value - error >= low and value + error <= high:
        return True
    _require(value + error < low or value - error > high, "Unresolved solver limit")
    return False


def _compare(reports, native, target):
    """Only complete, reproducible failures can support a negative example."""
    before, after = reports["before"], reports["after"]
    failures = []
    _require(type(native["preserved"]) is bool and type(native["locks_and_setup"]) is bool,
             "Incomplete input check")
    if not native["preserved"] or not native["locks_and_setup"]:
        failures.append("input or lock changed")
    for side in reports:
        for field in ("violations", "opens"):
            n = native[side][field]
            _require(type(n) is int and n >= 0, "Incomplete CPU check")
    if native["after"]["violations"]:
        failures.append("CPU violation")
    if native["after"]["opens"] or after["unconnected_items"]:
        failures.append("open connection")
    if Counter(after["violations"]) - Counter(before["violations"]):
        failures.append("new DRC violation")
    faults = {side: set(r["violations"] + r["unconnected_items"]) for side, r in reports.items()}
    for solver in before["solvers"]:
        first, second = (report["solvers"][solver] for report in (before, after))
        _require(all(first[k] == second[k] for k in ("version", "units", "scope", "minimum", "maximum")),
                 "Changed solver or limits")
        for side, report in reports.items():
            if not _measurement(report["solvers"][solver], report["board_sha256"]):
                faults[side].add(solver)
                if side == "after":
                    failures.append(solver + " outside limits")
    _require(target in faults["before"], "Target absent from input")
    if target in faults["after"]:
        failures.append("target remains")
    return failures


class Ledger:
    """Use a private local library. Only the project owner can change its grants."""

    def __init__(self, memory):
        self.memory = memory
        self.path = memory.library / "circuit-eval.sqlite3"

    @contextmanager
    def _ledger(self):
        cm._require(cm._local(self.path) == self.path, "Unexpected ledger link")
        self.memory.library.mkdir(mode=0o700, parents=True, exist_ok=True)
        with closing(sqlite3.connect(self.path)) as db, db:
            db.row_factory = sqlite3.Row
            db.execute("PRAGMA secure_delete=ON")
            db.execute("BEGIN IMMEDIATE")
            db.execute("CREATE TABLE IF NOT EXISTS partitions (key TEXT PRIMARY KEY, part TEXT)")
            db.execute("CREATE TABLE IF NOT EXISTS revoked (key TEXT PRIMARY KEY)")
            db.execute("""CREATE TABLE IF NOT EXISTS runs (
                version INTEGER PRIMARY KEY, cycle TEXT UNIQUE, state TEXT, report BLOB,
                dependencies BLOB, delta BLOB, guard BLOB)""")
            schema(db)
            yield db

    @staticmethod
    def _discard(db, state, versions):
        db.executemany("UPDATE runs SET state=?, delta=NULL WHERE version=?",
                       [(state, v) for v in versions])

    def grant(self, family, rights, *, capture=False, retrieval=False, evaluation=False,
              training=False, use=False, synthetic_derivation=False, share_with=(), facts=()):
        """Replace consent for this project and family. Name each approved item 587 fact."""
        project = self.memory.project
        if project in self.memory.excluded or not self.memory.write:
            raise PermissionError("No project contribution consent")
        flags = dict(zip(PURPOSES, (capture, retrieval, evaluation, training, use, synthetic_derivation)))
        _require(all(type(v) is bool for v in flags.values()), "Expected explicit booleans")
        _require(isinstance(share_with, (tuple, list, set)), "Expected recipient projects")
        facts = cm._permissions(facts)
        if facts:
            _require(capture and facts == read_facts(self.memory, facts, enrolling=True).keys(),
                     "Unverified circuit fact")
        body = canonical_json(dict(flags, family=family_id(family), rights=digest(cm._text(rights)),
                                   recipients=sorted({project_id(p) for p in share_with}),
                                   collections=sorted(self.memory.write), facts=sorted(facts)))
        key = project_id(project)
        with self._ledger() as db:
            previous = current(db, key)
            if previous:
                previous.pop("generation")
            if canonical_json(previous) != body:
                _change(db, key, body)

    def revoke(self, key):
        """Withdraw a fact or board certificate. Refuse all of its descendants."""
        with self._ledger() as db:
            db.execute("INSERT OR IGNORE INTO revoked VALUES (?)", (cm._text(key),))
            affected = [row["version"] for row in db.execute("SELECT * FROM runs WHERE delta IS NOT NULL")
                        if key in json.loads(row["dependencies"])]
            self._discard(db, "revoked", affected)

    def revoke_project(self):
        if not self.memory.write:
            raise PermissionError("No project contribution consent")
        with self._ledger() as db:
            _change(db, project_id(self.memory.project), None)

    def audit(self):
        with self._ledger() as db:
            return [dict(generation=n, grant=json.loads(body) if body else None)
                    for n, body in db.execute("SELECT generation,body FROM consent WHERE project=? "
                                              "ORDER BY generation", (project_id(self.memory.project),))]

    def certify(self, family, *, decision, revision, change, source, proposal, reviewed, target,
                preference, review_id, applicability, checker, kicad, solvers=None,
                approve_negative=False, parents=()):
        """Check one reviewed edit. Return the reason and the id of any retained example."""
        project = self.memory.project
        key = project_id(project)
        with self._ledger() as db:
            grant = current(db, key)
            if (not self.memory.write or project in self.memory.excluded or not permits(grant, "capture")
                    or grant["family"] != family_id(family) or not self.memory.write.intersection(grant["collections"])):
                raise PermissionError("No capture consent")
            parents = sorted(cm._permissions(parents))
            if parents:
                self._parents(db, parents, project, grant)
        _require(preference in ("accepted", "rejected") and type(approve_negative) is bool,
                 "Invalid review decision")
        solvers = {} if solvers is None else solvers
        _require(set(applicability) == set(SOLVERS) and all(type(v) is bool for v in applicability.values())
                 and set(solvers) == {s for s in SOLVERS if applicability[s]}, "Unknown solver coverage")
        files = _inputs(project, source, proposal)
        inputs = {k: _file_hash(p) for k, p in files.items()}
        _require(inputs == reviewed and inputs["before"] != inputs["after"], "Stale or unchanged edit")
        checker, kicad = cm._local(checker), cm._local(kicad)
        versions = dict(cpu=_file_hash(checker), kicad=_file_hash(kicad), ledger=_file_hash(Path(__file__)))
        record = dict(project=key, family=grant["family"], generation=grant["generation"],
                      rights=grant["rights"], decision=cm._text(decision), revision=cm._text(revision),
                      change=cm._text(change), review_id=cm._text(review_id), preference=preference,
                      inputs=inputs, versions=versions, target=cm._text(target), parents=parents,
                      applicability=dict(applicability), approve_negative=approve_negative,
                      source=files["before"].relative_to(project).as_posix(),
                      proposal=files["after"].relative_to(project).as_posix())
        reports, boards = {}, {}
        with tempfile.TemporaryDirectory(prefix="kr-cert-") as tmp:
            for side in ("before", "after"):
                board, report = _stage(Path(tmp) / side, files, side, inputs, kicad)
                boards[side] = board
                report["solvers"] = {s: solvers[s](board) for s in sorted(solvers)}
                reports[side] = report
            for side, board in boards.items():
                _require(_file_hash(board) == reports[side]["board_sha256"], "Changed scratch board")
                for ext in (".kicad_pro", ".kicad_dru"):
                    rule = board.with_suffix(ext)
                    _require((_file_hash(rule) if rule.exists() else None) == inputs.get(ext), "Stale scratch rules")
            native = json.loads(_run(checker, boards["before"], boards["after"]), object_pairs_hook=cm._unique)
            _require(versions["cpu"] == _file_hash(checker) and versions["kicad"] == _file_hash(kicad),
                     "Checker changed")
        failures = _compare(reports, native, target)
        if preference == "rejected" and not failures:
            return dict(id=None, reasons=["preference only"])
        if failures and (preference != "rejected" or not approve_negative):
            return dict(id=None, reasons=failures)
        reasons = failures or ["verified change"]
        record.update(reports=reports, native=native, reasons=reasons,
                      label="negative" if failures else "positive")
        body = canonical_json(record)
        example = cm._digest(body)
        with self._ledger() as db:
            _require(current(db, key) == grant, "Changed consent")
            _require(snapshot(project, source, proposal) == inputs, "Stale revision or rules")
            if parents:
                self._parents(db, parents, project, grant)
            _require(not db.execute("SELECT 1 FROM revoked WHERE key=?", (example,)).fetchone(),
                     "Revoked certificate")
            db.execute("INSERT OR IGNORE INTO certificates VALUES (?,?,?,?)",
                       (example, key, grant["generation"], body))
        return dict(id=example, reasons=reasons)

    def _parents(self, db, parents, project, grant):
        if not permits(grant, "synthetic_derivation"):
            raise PermissionError("No derivation consent")
        live = self._live(db, project, grant)
        _require(all(p in live and live[p]["label"] == "positive" for p in parents), "Invalid parent")

    @staticmethod
    def _live(db, project, grant):
        banned = {row[0] for row in db.execute("SELECT key FROM revoked")}
        live = {}
        version = _file_hash(Path(__file__))
        for key, body in db.execute("""SELECT id,body FROM certificates WHERE project=? AND generation=?
                                       ORDER BY rowid""", (project_id(project), grant["generation"])):
            if key in banned or not isinstance(body, bytes) or cm._digest(body) != key:
                continue
            record = json.loads(body)
            if (record["project"] != project_id(project) or record["generation"] != grant["generation"]
                    or record["family"] != grant["family"] or record["rights"] != grant["rights"]
                    or record["versions"]["ledger"] != version
                    or not all(p in live for p in record["parents"])):
                continue
            try:
                inputs = snapshot(project, record["source"], record["proposal"])
            except (OSError, ValueError):
                continue  # A removed source or a different rule file invalidates this row.
            if record["inputs"] == inputs:
                live[key] = record
        return live

    def export(self, family, purpose, *, recipient=None):
        """Return canonical manifest bytes and their SHA-256. Never copy to a shared location."""
        _require(purpose in PURPOSES[1:], "Invalid export purpose")
        project = self.memory.project
        destination = project if recipient is None else cm._local(recipient)
        rows = []
        with self._ledger() as db:
            grant = current(db, project_id(project))
            if (self.memory.read and project not in self.memory.excluded and destination not in self.memory.excluded
                    and permits(grant, "capture", purpose) and grant["family"] == family_id(family)
                    and self.memory.read.intersection(grant["collections"])
                    and (destination == project or project_id(destination) in grant["recipients"])):
                for key, record in sorted(self._live(db, project, grant).items()):
                    if record["label"] == "positive" or purpose in ("evaluation", "training"):
                        rows.append(dict(id=key, example=record))
        body = canonical_json(dict(schema=1, purpose=purpose, recipient=project_id(destination), examples=rows))
        return body, cm._digest(body)
