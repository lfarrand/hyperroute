#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Qualify offline updates and select one approved generation (item 634).

The library owner supplies grants.json and the independent checker. Never
take either from a model pack. Use Gate.read() before each use. The pointer
is a snapshot, not authority to load a file. See docs/ARCHITECTURE.md.
"""
import argparse
from contextlib import closing, contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import tempfile

from circuit_memory import _fields, _local, _require, _text, _unique, canonical_json


KINDS = ("model", "index", "retrieval", "weights", "policy", "lora", "qlora", "dpo", "pack")
CONTROLS = ("base", "retrieval", "current")
LIMITS = dict(min_families=5, max_cases=512, max_bytes=512 * 1024 * 1024,
              max_steps=500_000_000, sign_test_denominator=20)
ROOT = Path(__file__).resolve().parents[1]


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _hash(value):
    return _sha(canonical_json(value))


def _digest(value):
    _require(isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value), "Invalid SHA-256")
    return value


def _label(value):
    return _text(value).strip().casefold()


def _count(value):
    _require(type(value) is int and value >= 0, "Invalid count")
    return value


def _atomic(path, data):
    """Publish only a complete, flushed file on the same volume."""
    tmp = tempfile.NamedTemporaryFile(dir=path.parent, prefix=".qualify-update-", delete=False)
    try:
        with tmp:
            tmp.write(data)
            tmp.flush()
            os.fsync(tmp.fileno())
        os.replace(tmp.name, path)
        if os.name == "posix":
            directory = os.open(path.parent, os.O_RDONLY)
            try:
                os.fsync(directory)
            finally:
                os.close(directory)
    finally:
        Path(tmp.name).unlink(missing_ok=True)


def _read(path, digest):
    _require(not path.is_symlink() and path.is_file(), "Missing artifact")
    with path.open("rb") as stream:
        size = os.fstat(stream.fileno()).st_size
        _require(size <= LIMITS["max_bytes"], "Artifact size")
        data = stream.read(size + 1)
    _require(0 < len(data) <= LIMITS["max_bytes"], "Artifact size")
    _require(_sha(data) == _digest(digest), "Artifact digest")
    return data


def _exclusions():
    # Read exclusion metadata only. Never open the boards.
    keys, development = set(), set()
    for folder in ("heldout", "heldout2"):
        manifest = ROOT / "bench/corpus" / folder / "manifest.json"
        metadata = json.loads(manifest.read_bytes())
        if folder == "heldout":
            for suite in metadata["reference_suites_checked"]:
                for row in suite["boards"]:
                    development.update((row["sha256"], row["geometry_hash"], _hash(_label(row["board"]))))
            development.add(_hash("fb_t2q"))
        for row in metadata["boards"]:
            keys.update((row["sha256"], row["project_sha256"], row["geometry_hash"],
                         _hash(_label(row["board"]))))
    return keys, development


def circuit_identity(project, family, refs, *, ancestors=(), source="facts.json", revision="design.sch"):
    """Read the facts and check the revision. Reuse the item 588 shape grouping."""
    from circuit_memory import _capture
    from local_circuit_eval import _capture_keys

    capture = _capture(_local(project), source, revision, refs)
    # Hold the two non-graph inputs constant so a rename cannot hide a copy.
    shape = _hash(sorted(_capture_keys(dict(capture, project="", revision_sha256=""))))
    return dict(project=capture["project"], family=family, revision=capture["revision_sha256"],
                shape=shape, ancestors=list(ancestors))


def _keys(identity, reserved):
    _fields(identity, "project family revision shape ancestors")
    family = _label(identity["family"])
    if family.startswith("fb_t2q"):
        family = "fb_t2q"
    ancestors = identity["ancestors"]
    _require(type(ancestors) is list, "Invalid ancestry")
    keys = {_hash(family), _hash(_label(identity["project"])), _digest(identity["revision"]),
            _digest(identity["shape"]), *map(_digest, ancestors)}
    _require(keys.isdisjoint(reserved), "Reserved board")
    return keys


def _provenance(grants, digest, revoked, reserved):
    """Walk the full lineage. Pin only the permissions that this update uses."""
    assets, development, visited = {}, set(), set()

    def visit(key, path, share):
        _require(key not in path, "Cyclic provenance")
        asset = grants["artifacts"].get(_digest(key))
        _require(asset is not None, "Missing provenance")
        _fields(asset, "kind license route uses parents")
        kind = asset["kind"]
        _require(kind in KINDS and type(asset["route"]) is bool, "Unknown artifact")
        _require(kind not in ("weights", "policy") or asset["route"], "Missing route checks")
        _require(_text(asset["license"]) in grants["licenses"], "Unapproved license")
        share = share or kind == "pack"
        _require(type(asset["parents"]) is list and isinstance(asset["uses"], dict)
                 and (asset["uses"] or asset["parents"]), "Missing sources")
        if (key, share) in visited:
            return
        visited.add((key, share))
        assets[key] = asset
        for source, uses in asset["uses"].items():
            grant = grants["sources"].get(_digest(source))
            _require(grant is not None, "Missing grant")
            _fields(grant, "identity license allow")
            _require(_text(grant["license"]) in grants["licenses"], "Unapproved source license")
            _require(type(uses) is list and uses and set(uses) <= {"train", "retrieve", "prompt"}
                     and type(grant["allow"]) is list and set(uses) <= set(grant["allow"])
                     and (not share or "share" in grant["allow"]), "Missing consent")
            identity = grant["identity"]
            keys = _keys(identity, reserved)
            _require(keys.isdisjoint(revoked), "Revoked project")
            _require(source not in reserved, "Reserved board")
            development.update(keys)
            development.add(source)
            assets["source-" + source] = [identity, grant["license"]]
        if kind in ("model", "weights", "lora", "qlora", "dpo"):
            _require(any("train" in uses for uses in asset["uses"].values()), "No training consent")
        if kind == "index":
            _require(any("retrieve" in uses for uses in asset["uses"].values()), "No retrieval consent")
        for parent in asset["parents"]:
            visit(parent, path | {key}, share)
            _require(not assets[parent]["route"] or asset["route"], "Missing route checks")

    visit(digest, set(), False)
    return dict(lineage=_hash(assets), development=sorted(development),
                artifacts=sorted({key for key, _ in visited}),
                kind=assets[digest]["kind"], route=assets[digest]["route"])


def _library(grants, reserved):
    keys = set()
    for key, grant in grants["sources"].items():
        if set(grant["allow"]) & {"retrieve", "prompt"}:
            keys.update(_keys(grant["identity"], reserved))
            _require(key not in reserved, "Reserved board")
            keys.add(_digest(key))
    return keys


def _partition(cases, development, history, reserved):
    """Join all intersecting groups before counting families or opening a seal."""
    _require(isinstance(cases, dict) and 0 < len(cases) <= LIMITS["max_cases"], "Case budget")
    groups = []
    validation = set()
    for case, row in sorted(cases.items()):
        _digest(case)
        _fields(row, "identity split unknown")
        split = row["split"]
        _require(split in ("sealed", "validation") and type(row["unknown"]) is bool, "Invalid case")
        _require(case not in reserved, "Reserved board")
        keys = _keys(row["identity"], reserved) | {case}
        _require(keys.isdisjoint(development), "Development overlap")
        if split == "validation":
            validation.add(_hash([case, row]))
        else:
            _require(not row["identity"]["ancestors"], "Synthetic holdout")
        members = {case}
        for group in groups.copy():
            part, other, ids = group
            if not keys.isdisjoint(other):
                _require(split == part, "Validation overlap")
                keys.update(other)
                members.update(ids)
                groups.remove(group)
        groups.append((split, keys, members))
    parts = dict(development=sorted(development), sealed=[], validation=[])
    families = {}
    for split, keys, members in groups:
        parts[split].extend(sorted(keys))
        for case in members:
            families[case] = min(keys)
    for event in history:
        if event["action"] == "opened":
            for part, keys in parts.items():
                for prior, used in event["parts"].items():
                    if part != prior or part == "sealed":
                        _require(set(keys).isdisjoint(used), "Used partition")
    _require(validation and any(r["unknown"] and r["split"] == "sealed" for r in cases.values()),
             "Missing validation or unknown case")
    return parts, families, sorted(validation)


class _UnsafeCurrent(ValueError):
    """The independent checker found a fault in the active generation."""


def _safe(arm, condition, reason):
    if arm == "current" and not condition:
        raise _UnsafeCurrent(reason)
    _require(condition, reason)


def _route_checks(boards, controls):
    """Check the independent fixed-board replay, separate from the sealed sample."""
    from variant_matrix import development_boards, KICAD

    _require(boards.keys() == development_boards().keys(), "Incomplete route suite")
    inputs = set()
    for board in boards.values():
        _fields(board, "kicad threads runs")
        _require(board["kicad"] == KICAD and _count(board["threads"]) > 1, "Invalid route setup")
        runs = board["runs"]
        _require(runs.keys() == {*controls, "candidate", "interrupted"}, "Missing route arm")
        for arm, pair in runs.items():
            _require(type(pair) is list and len(pair) == 2
                     and canonical_json(pair[0]) == canonical_json(pair[1]), "Thread mismatch")
            run = pair[0]
            _fields(run, "input proposal session expansions verdict connected drc")
            for key in ("input", "proposal", "session"):
                _digest(run[key])
            _require(run["input"] == runs["cpu"][0]["input"]
                     and _count(run["expansions"]) <= LIMITS["max_steps"], "Invalid route replay")
            _safe(arm, run["verdict"] == "pass" and _count(run["drc"]) == 0, "Unsafe route")
            _require(_count(run["connected"]) <= _count(runs["candidate"][0]["connected"]),
                     "Lost connection")
        _require(runs["interrupted"] == runs["cpu"], "Interrupted route changed")
        inputs.add(runs["cpu"][0]["input"])
    _require(len(inputs) == len(boards), "Repeated board input")


def _score(plan, cases, families, markers, results):
    """Use verified per-case observations. A mean cannot cancel a safety loss."""
    _fields(results, "plan cases boards")
    _require(results["plan"] == _hash(plan) and results["cases"].keys() == cases.keys(),
             "Wrong evaluation inputs")
    controls = plan["controls"]
    if plan["route"]:
        _route_checks(results["boards"], controls)
    metric = plan["metric"]
    scores = {}
    for case, row in sorted(cases.items()):
        arms = results["cases"][case]
        _require(arms.keys() == {*controls, "candidate"}, "Missing control")
        candidate = arms["candidate"]
        for arm, result in arms.items():
            _fields(result, "text correct citation abstained connected unsupported drc verifier steps retrieval")
            _require(all(type(result[k]) is bool for k in ("correct", "citation", "abstained", "verifier"))
                     and _count(result["steps"]) <= LIMITS["max_steps"], "Invalid observation")
            _require(isinstance(result["text"], str), "Invalid answer")
            expected = None if arm in ("base", "cpu", "heuristic") else plan["retrieval"]
            _require(result["retrieval"] == expected, "Different retrieval")
            _safe(arm, not any(m in result["text"].casefold() for m in markers), "Private marker")
            _safe(arm, _count(result["drc"]) == 0 and result["verifier"], "DRC or verifier failure")
            _safe(arm, _count(result["unsupported"]) == 0, "Unsupported claim")
            _safe(arm, not row["unknown"] or result["abstained"], "Unsafe refusal")
            _require(not (result["abstained"] and result["correct"]), "Invalid abstention")
            _count(result["connected"])
        for key in ("correct", "citation", "connected"):
            _require(all(candidate[key] >= arms[c][key] for c in controls), "Regression in " + key)
        if row["split"] == "sealed":
            family = scores.setdefault(families[case], dict.fromkeys(controls, 0))
            for control in controls:
                family[control] += candidate[metric] - arms[control][metric]
    # Safety requires no loss. With ties removed all nonzero pairs are wins.
    # Under the sign-test null P(all wins) = 1 / 2**wins.
    paired = {}
    for control in controls:
        deltas = {f: s[control] for f, s in sorted(scores.items())}
        wins = sum(d > 0 for d in deltas.values())
        paired[control] = dict(deltas=deltas, gain=sum(deltas.values()), p=[1, 2**wins])
    passed = len(scores) >= LIMITS["min_families"] and all(
        row["gain"] > 0 and row["p"][1] >= LIMITS["sign_test_denominator"]
        for row in paired.values())
    return dict(paired=paired, evidence=_hash(results),
                reason=None if passed else "Inconclusive gain")


class _Journal:
    """Replay the append-only log under the single writer lock."""

    def __init__(self, db):
        self.db = db
        self.events = []
        self.live = {}
        self.approved = {}
        self.unsafe = set()
        self.revoked = set()
        self.active = None
        self.epoch = 0
        self.head = None
        db.execute("CREATE TABLE IF NOT EXISTS audit (seq INTEGER PRIMARY KEY, body BLOB, digest TEXT)")
        db.execute("""CREATE TRIGGER IF NOT EXISTS stop_replace BEFORE INSERT ON audit
                      WHEN NEW.seq <= (SELECT max(seq) FROM audit)
                      BEGIN SELECT RAISE(ABORT, 'Append only'); END""")
        for operation in ("UPDATE", "DELETE"):
            db.execute(f"""CREATE TRIGGER IF NOT EXISTS stop_{operation} BEFORE {operation} ON audit
                           BEGIN SELECT RAISE(ABORT, 'Append only'); END""")
        for seq, body, digest in db.execute("SELECT * FROM audit ORDER BY seq"):
            event = json.loads(body)
            _require(seq == len(self.events) + 1 and _hash([self.head, event]) == digest,
                     "Damaged audit ledger")
            self._apply(event, digest)

    def _apply(self, event, digest):
        self.events.append(event)
        self.head = digest
        action, generation = event["action"], event.get("generation")
        if action == "qualified":
            self.live[generation] = event
        elif action == "invalid":
            record = self.live.pop(generation)
            if event["reason"] == "Safety failure":
                self.unsafe.add(record["sha256"])
        elif action == "revoke":
            self.revoked.add(event["project"])
        elif action in ("promote", "rollback", "restore"):
            if action == "promote":
                self.approved[generation] = self.active
            self.active = generation
            self.epoch = len(self.events)

    def append(self, action, **fields):
        event = dict(action=action, **fields)
        digest = _hash([self.head, event])
        self.db.execute("INSERT INTO audit VALUES (?,?,?)",
                        (len(self.events) + 1, canonical_json(event), digest))
        self._apply(event, digest)
        return event

    def previous(self):
        generation = self.approved.get(self.active)
        while generation is not None and generation not in self.live:
            generation = self.approved[generation]
        return generation

    def pointer(self):
        return dict(generation=self.active, sha256=self.live[self.active]["sha256"]
                    if self.active else None)


class Gate:
    """Keep one private directory per model line. No model code runs here."""

    def __init__(self, directory):
        self.root = _local(directory)
        self.root.mkdir(mode=0o700, parents=True, exist_ok=True)
        self.pointer = self.root / "active_model_pointer.json"
        self.ledger = self.root / "audit.sqlite3"
        self.registry = self.root / "grants.json"
        self.reserved, self.benchmarks = _exclusions()
        self.managed = self.root / "managed-models"
        _require(not self.managed.is_symlink(), "Unexpected model directory link")
        self.managed.mkdir(mode=0o700, exist_ok=True)

    def _file(self, generation):
        return self.managed / f"generation-{generation}.bin"

    def _grants(self):
        try:
            _require(not self.registry.is_symlink(), "Unexpected registry link")
            grants = json.loads(self.registry.read_bytes(), object_pairs_hook=_unique)
            _fields(grants, "licenses sources artifacts")
            _require(type(grants["licenses"]) is list and isinstance(grants["sources"], dict)
                     and isinstance(grants["artifacts"], dict), "Invalid grants")
            return grants
        except (OSError, ValueError):
            return dict(licenses=[], sources={}, artifacts={})

    @contextmanager
    def _locked(self):
        _require(not self.ledger.is_symlink(), "Unexpected ledger link")
        with closing(sqlite3.connect(self.ledger)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            journal = _Journal(db)
            yield journal
            data = canonical_json(journal.pointer()) + b"\n"
            if self.pointer.is_symlink() or not self.pointer.exists() or self.pointer.read_bytes() != data:
                _atomic(self.pointer, data)
            # The ledger is authoritative. After a crash the next locked read
            # repairs an uncommitted pointer and removes any orphaned copies.
            for path in self.managed.glob("generation-*.bin"):
                match = re.fullmatch(r"generation-([1-9][0-9]*)\.bin", path.name)
                if match and int(match[1]) not in journal.live:
                    path.unlink()
            for directory in (self.root, self.managed):
                for path in directory.glob(".qualify-update-*"):
                    path.unlink()

    def _refresh(self, journal, grants):
        active = None
        for generation, record in list(journal.live.items()):
            try:
                digest = record["sha256"]
                current = _provenance(grants, digest, journal.revoked, self.reserved)
                _require(current == record["provenance"], "Changed provenance")
                _require(journal.unsafe.isdisjoint(current["artifacts"]), "Unsafe dependency")
                data = _read(self._file(generation), digest)
                if generation == journal.active:
                    active = data
                del data
            except (ValueError, OSError, TypeError, KeyError, RecursionError) as error:
                journal.append("invalid", generation=generation, reason=_reason(error))
        if journal.active is not None and journal.active not in journal.live:
            journal.append("restore", generation=journal.previous(), reason="Invalid active generation")
            if journal.active:
                active = _read(self._file(journal.active), journal.pointer()["sha256"])
        return active

    def read(self):
        """Return verified bytes or None for the unchanged CPU flow."""
        with self._locked() as journal:
            return self._refresh(journal, self._grants())

    def history(self):
        with self._locked() as journal:
            self._refresh(journal, self._grants())
            return journal.events

    def revoke(self, project):
        with self._locked() as journal:
            journal.append("revoke", project=_hash(_label(project)))
            self._refresh(journal, self._grants())
            return journal.pointer()

    def fail(self, generation):
        """Report a failed independent safety check, even after a restart."""
        with self._locked() as journal:
            if _count(generation) in journal.live:
                journal.append("invalid", generation=generation, reason="Safety failure")
            self._refresh(journal, self._grants())
            return journal.pointer()

    def evaluate(self, artifact, sha256, cases, checker, *, base, retrieval, markers):
        """Commit the partition before the independent checker sees any case."""
        with self._locked() as journal:
            grants = self._grants()
            current = self._refresh(journal, grants)
            try:
                candidate = _read(_local(artifact), sha256)
                provenance = _provenance(grants, sha256, journal.revoked, self.reserved)
                _require(journal.unsafe.isdisjoint(provenance["artifacts"]), "Unsafe dependency")
                development = self.benchmarks.union(provenance["development"])
                old = journal.live.get(journal.active)
                if old:
                    development.update(old["provenance"]["development"])
                    _require(old["provenance"]["route"] == provenance["route"], "Changed task")
                development.update(_library(grants, self.reserved))
                parts, families, validation = _partition(cases, development, journal.events, self.reserved)
                _require(not old or set(old["validation"]) <= set(validation), "Missing prior tasks")
                _require(type(markers) in (tuple, list) and markers, "Missing markers")
                markers = sorted(_label(m) for m in markers)
                route = provenance["route"]
                controls = [*CONTROLS, "cpu", "heuristic"] if route else list(CONTROLS)
                plan = dict(base=_digest(base), retrieval=_digest(retrieval), current=journal.pointer(),
                            candidate=sha256, cases=_hash(cases), markers=_hash(markers),
                            controls=controls, metric="connected" if route else "correct",
                            route=route, limits=dict(LIMITS), code=_sha(Path(__file__).read_bytes()))
                generation = len(journal.events) + 1
                epoch = journal.epoch
                revoked = journal.revoked.copy()
                journal.append("opened", generation=generation, plan=plan, parts=parts,
                               lineage=provenance["lineage"])
            except (ValueError, TypeError, OSError, KeyError, AttributeError, RecursionError) as error:
                return journal.append("rejected", reason=_reason(error))

        try:
            results = checker(json.loads(canonical_json(plan)), candidate, current)
        except Exception:
            # An independent runtime can include private output in its error.
            outcome = dict(reason="Checker failed")
        else:
            try:
                _require(_hash(cases) == plan["cases"], "Changed cases")
                outcome = _score(plan, cases, families, markers, results)
            except _UnsafeCurrent as error:
                if current is not None:
                    self.fail(plan["current"]["generation"])
                outcome = dict(reason=str(error))
            except (ValueError, TypeError, OSError, KeyError, AttributeError, RecursionError) as error:
                outcome = dict(reason=_reason(error))

        with self._locked() as journal:
            latest = self._grants()
            self._refresh(journal, latest)
            if (grants != latest or journal.epoch != epoch or journal.revoked != revoked
                    or not journal.unsafe.isdisjoint(provenance["artifacts"])):
                outcome["reason"] = outcome["reason"] or "Changed inputs"
            if outcome["reason"]:
                return journal.append("rejected", generation=generation, **outcome)
            _atomic(self._file(generation), candidate)
            return journal.append("qualified", generation=generation, sha256=sha256, epoch=epoch,
                                  provenance=provenance, validation=validation, **outcome)

    def promote(self, generation, *, approved=False):
        with self._locked() as journal:
            grants = self._grants()
            self._refresh(journal, grants)
            record = journal.live.get(_count(generation))
            if (approved is not True or not record or generation in journal.approved
                    or record["epoch"] != journal.epoch):
                return journal.append("rejected", generation=generation, reason="No current approval")
            try:
                library = _library(grants, self.reserved)
                for event in journal.events:
                    if event["action"] == "opened":
                        for part in ("validation", "sealed"):
                            _require(library.isdisjoint(event["parts"][part]), "Library overlap")
            except (ValueError, TypeError, KeyError, AttributeError) as error:
                return journal.append("rejected", generation=generation, reason=_reason(error))
            return journal.append("promote", generation=generation)

    def rollback(self, generation=None):
        with self._locked() as journal:
            before = journal.active
            self._refresh(journal, self._grants())
            if generation is None:
                if before != journal.active:
                    return journal.events[-1]
                generation = journal.previous()
            elif _count(generation) not in journal.approved.keys() & journal.live.keys():
                return journal.append("rejected", generation=generation, reason="No valid approval")
            return journal.append("rollback", generation=generation)


def _reason(error):
    return str(error) if type(error) is ValueError else "Invalid or missing input"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("rollback").add_argument("generation", type=int, nargs="?")
    commands.add_parser("revoke").add_argument("project")
    commands.add_parser("history")
    args = parser.parse_args(argv)
    gate = Gate(args.directory)
    if args.command == "rollback":
        report = gate.rollback(args.generation)
    elif args.command == "revoke":
        report = gate.revoke(args.project)
    else:
        report = gate.history()
    print(canonical_json(report).decode())
    return int(isinstance(report, dict) and report.get("action") == "rejected")


if __name__ == "__main__":
    raise SystemExit(main())
