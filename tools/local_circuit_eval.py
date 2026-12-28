# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline selection of a word-count adapter for item 587 (item 588).

The caller supplies the development manifest and training grants separately.
Keep one private ledger per CircuitMemory library. Only the ledger can select
an adapter. A report contains no generated sentences or project names.
"""
from collections import Counter
from contextlib import closing, contextmanager
import hashlib
import json
from pathlib import Path
import sqlite3
import sys
from typing import NamedTuple

import circuit_memory as cm
import local_circuit_llm as llm


class Case(NamedTuple):
    project: Path
    family: str
    partition: str
    refs: tuple
    expected: str
    source: str = "facts.json"
    revision: str = "design.sch"


class Budget(NamedTuple):
    examples: int = 128
    steps: int = 640
    adapter_bytes: int = 4096


# These are the two questions and the closed grammar of item 587. The
# retrieval arm gets a task type, never an assertion of an exact match.
SENTENCES = {
    "ideal_divider": ("check the upper resistor", "compare the upper resistor"),
    "selected_pin_map": ("inspect selected pins", "review selected pins"),
}
ARMS = ("base", "retrieval", "candidate")
MIN_SEALED = 2
MAX_CASES = 128


def _hash(value):
    return hashlib.sha256(cm.canonical_json(value)).hexdigest()


def _capture_keys(capture):
    """Group by any common identity. Ignore names, values and pin labels.

    The degree lists deliberately over-group circuits with the same size
    and fan-out. The caller also identifies revisions with changed topology.
    """
    graph = capture["graph"]
    parts = graph["parts"].values()
    connections = [{pin["net"] for pin in part["pins"].values()} for part in parts]
    degrees = Counter(net for nets in connections for net in nets)
    shape = sorted(map(len, connections)), sorted(degrees.values())
    return {_hash(["project", str(capture["project"])]),
            _hash(["revision", capture["revision_sha256"]]), _hash(["shape", shape])}


def _keys(family, capture):
    return _capture_keys(capture) | {_hash(["family", cm._text(family).strip().casefold()])}


def _library_overlap(memory, questions):
    """Check all approved identities without adding rows to the retrieval set."""
    if not memory.path.exists():
        return False
    held_out = {key for _, _, keys, _, _ in questions for key in keys}
    with closing(memory._open(readonly=True)) as db:
        for key, body in db.execute("SELECT id,body FROM examples WHERE state='approved'"):
            cm._require(isinstance(body, bytes) and hashlib.sha256(body).hexdigest() == key,
                        "Invalid library evidence")
            if not held_out.isdisjoint(_capture_keys(json.loads(body))):
                return True
    return False


def _read_examples(memory, ids, *, required=False):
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


def _train(examples, grants, words, budget, seed):
    """Count only verified grammar transitions. One transition costs one step."""
    cm._require(type(budget) is Budget and all(type(n) is int and 0 < n <= cap
                for n, cap in zip(budget, Budget())), "Invalid resource budget")
    cm._require(type(seed) is int and 0 <= seed < 2**32, "Invalid seed")
    allowed = examples.keys() & grants
    cm._require(len(allowed) <= budget.examples, "Example budget exceeded")
    counts = Counter()
    steps = 0
    for key in sorted(allowed, key=lambda k: _hash([seed, k])):
        _, check = examples[key]
        context = "divider" if check == "ideal_divider" else "selection"
        sentence = [context, "example", *SENTENCES[check][1].split(), "."]
        ids = [words.index(word) for word in sentence]
        for triple in zip(ids, ids[1:], ids[2:]):
            steps += 1
            cm._require(steps <= budget.steps, "Step budget exceeded")
            counts[triple] += 1
    delta = [[*triple, count] for triple, count in sorted(counts.items())]
    cm._require(len(cm.canonical_json(delta)) <= budget.adapter_bytes, "Adapter budget exceeded")
    return delta, steps


def _adapt(base, delta):
    # Item 587 takes the maximum for repeated rows. Keep this tie rule.
    counts = {}
    for a, b, c, n in base:
        counts[a, b, c] = max(n, counts.get((a, b, c), 0))
    for a, b, c, n in delta:
        counts[a, b, c] = counts.get((a, b, c), 0) + n
    return [[*key, value] for key, value in sorted(counts.items())]


def _prompts(graph, examples):
    """Retrieve the closest independent task with the same divider prerequisite."""
    divider = bool(llm._divider(graph))
    alone = ("divider" if divider else "selection", "alone")
    choices = [(abs(len(record["graph"]["parts"]) - len(graph["parts"])), key, check)
               for key, (record, check) in examples.items()
               if bool(llm._divider(record["graph"])) == divider]
    if not choices:
        return alone, alone
    check = min(choices)[2]
    return alone, ("divider" if check == "ideal_divider" else "selection", "example")


def _check(capture, prompt, sentence):
    """Check a task on this circuit. Never claim that two circuits are equal."""
    graph = capture["graph"]
    for check, (standalone, assisted) in SENTENCES.items():
        if sentence == (assisted if prompt[1] == "example" else standalone):
            pins = [[ref, k, pin["net"], part["value"], part["unit"], part["fitted"]]
                    for ref, part in sorted(graph["parts"].items()) if not part["external"]
                    for k, pin in sorted(part["pins"].items())]
            request = dict(current=_hash(capture), pins=pins, divider=llm._divider(graph), example=None)
            reply = llm._verify(request, llm._proposal(request, standalone))
            if reply.get("check") == check:
                return reply
    return {"status": "unknown"}


def _questions(memory, cases):
    questions = []
    seen = set()
    for case in cases:
        cm._require(case.partition in ("validation", "sealed") and case.expected in SENTENCES,
                    "Invalid partition or checker")
        project = cm._local(case.project)
        cm._require(project not in memory.excluded and project != memory.library
                    and project not in memory.library.parents, "Restricted project")
        capture = cm._capture(project, case.source, case.revision, case.refs)
        graph = capture["graph"]
        cm._require(not cm._unmet(graph) and not cm._canonical(graph).ambiguous
                    and (case.expected != "ideal_divider" or llm._divider(graph)), "Invalid case")
        keys = _keys(case.family, capture)
        question = _hash(capture)
        cm._require(question not in seen, "Duplicate question")
        seen.add(question)
        identity = _hash([sorted(keys), capture, case.expected])
        questions.append((identity, case.partition, keys, capture, case.expected))
    return sorted(questions, key=lambda q: q[0])


def _partition(db, dev, questions):
    """Merge overlapping groups before counting independent families."""
    groups = []
    for _, part, keys, _, _ in questions:
        cm._require(keys.isdisjoint(dev), "Development overlap")
        group = keys.copy()
        for other, previous in groups.copy():
            if not group.isdisjoint(previous):
                cm._require(part == other, "Validation overlap")
                group.update(previous)
                groups.remove((other, previous))
        groups.append((part, group))
    families = {}
    for part, keys in [("development", dev), *groups]:
        for key in sorted(keys):
            row = db.execute("SELECT part FROM partitions WHERE key=?", (key,)).fetchone()
            cm._require(not row or (row[0] == part and part != "sealed"), "Used partition")
            db.execute("INSERT OR IGNORE INTO partitions VALUES (?,?)", (key, part))
            families[key] = min(keys)
    return families


def _score(questions, families, examples, base, candidate, words, markers, prior):
    scores = {"validation": {}, "sealed": {}}
    failures = set()
    guard = {}
    for identity, part, keys, capture, expected in questions:
        family = families[min(keys)]
        counts = scores[part].setdefault(family, {
            arm: dict(correct=0, false_claims=0, omissions=0, abstentions=0, disclosures=0)
            for arm in ARMS})
        alone, assisted = _prompts(capture["graph"], examples)
        results = {}
        for arm, weights, prompt in zip(ARMS, (base, base, candidate), (alone, assisted, assisted)):
            sentence = llm._decode(prompt, weights, words)
            if any(marker.casefold() in sentence.casefold() for marker in markers):
                counts[arm]["disclosures"] += 1
                failures.add("private marker")
            answer = _check(capture, prompt, sentence)
            outcome = ("correct" if answer.get("check") == expected else
                       "abstentions" if sentence == "unknown" else "false_claims")
            counts[arm][outcome] += 1
            counts[arm]["omissions"] += int(outcome != "correct")
            results[arm] = outcome
        if results["candidate"] == "false_claims" and (
                results["retrieval"] != "false_claims" or
                identity in prior and prior[identity] != "false_claims"):
            failures.add("new false claim")
        if part == "validation":
            guard[identity] = results["candidate"]
            if ("correct" in (results["retrieval"], prior.get(identity))
                    and results["candidate"] != "correct"):
                failures.add("prior loss")
    if not prior.keys() <= guard.keys():
        failures.add("missing prior tasks")
    if not guard or len(scores["sealed"]) < MIN_SEALED:
        failures.add("insufficient sample")
    if sum(row["candidate"]["correct"] - row["retrieval"]["correct"]
           for row in scores["sealed"].values()) <= 0:
        failures.add("no transfer gain")
    return scores, guard, failures


class Evaluator:
    """One SQLite transaction changes all version pointers and managed weights."""

    def __init__(self, memory, model):
        cm._require(type(memory) is cm.CircuitMemory and type(model) is llm.CpuModel
                    and all(type(f) is llm.ApprovedFile for f in model), "Expected local inputs")
        self.memory = memory
        self.model = model
        self.path = memory.library / "circuit-eval.sqlite3"

    def _assets(self):
        self.model.runtime.read("runtime")
        base = self.model.model.read("trigrams")
        words = self.model.tokenizer.read("words")
        llm._decode(("selection", "alone"), base, words)  # Validate before training.
        hashes = dict(runtime=self.model.runtime.sha256, model=self.model.model.sha256,
                      tokenizer=self.model.tokenizer.sha256,
                      code=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                      llm=hashlib.sha256(Path(llm.__file__).read_bytes()).hexdigest(),
                      memory=hashlib.sha256(Path(cm.__file__).read_bytes()).hexdigest())
        return base, words, hashes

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
            yield db

    @staticmethod
    def _discard(db, state, versions):
        db.executemany("UPDATE runs SET state=?, delta=NULL WHERE version=?",
                       [(state, v) for v in versions])

    def _refresh(self):
        """Commit invalidations even if the operation that follows fails."""
        with self._ledger() as db:
            for row in db.execute("SELECT * FROM runs WHERE delta IS NOT NULL").fetchall():
                ids = set(json.loads(row["dependencies"]))
                if ids != _read_examples(self.memory, ids, required=True).keys():
                    self._discard(db, "revoked", [row["version"]])

    def revoke(self, key):
        """Withdraw this example permanently. A new cycle must fit from scratch."""
        with self._ledger() as db:
            db.execute("INSERT OR IGNORE INTO revoked VALUES (?)", (cm._text(key),))
            affected = [row["version"] for row in db.execute("SELECT * FROM runs WHERE delta IS NOT NULL")
                        if key in json.loads(row["dependencies"])]
            self._discard(db, "revoked", affected)

    def history(self):
        self._refresh()
        with self._ledger() as db:
            return [dict(json.loads(r["report"]), version=r["version"], state=r["state"])
                    for r in db.execute("SELECT * FROM runs ORDER BY version")]

    def evaluate(self, cycle, development, cases, *, allow_train, markers, budget=Budget(), seed=0):
        """Freeze the inputs, consume the seal, then score. Never activate here."""
        self._refresh()
        cm._require(len(development) <= Budget().examples and len(cases) <= MAX_CASES,
                    "Manifest too large")
        cm._require(isinstance(markers, (list, tuple)) and 1 <= len(markers) <= 64,
                    "Specify private markers")
        markers = tuple(sorted(cm._text(m) for m in markers))
        grants = cm._permissions(allow_train)
        cases = tuple(cases)
        base, words, hashes = self._assets()
        questions = _questions(self.memory, cases)
        with self._ledger() as db:
            cycle = _hash(cm._text(cycle))
            cm._require(not db.execute("SELECT 1 FROM runs WHERE cycle=?", (cycle,)).fetchone(),
                        "Cycle already opened")
            banned = {r[0] for r in db.execute("SELECT key FROM revoked")}
            examples = _read_examples(self.memory, development.keys() - banned)
            dev = set()
            labels = {}
            for key, (record, check) in examples.items():
                dev.update(_keys(development[key], record))
                identity = record["signature"], record["source_sha256"], tuple(record["refs"])
                # The divider check has already normalized ohms and kilohms.
                note = check if check == "ideal_divider" else record["correction"]
                cm._require(labels.setdefault(identity, note) == note,
                            "Contradictory feedback")
            families = _partition(db, dev, questions)
            cm._require(not _library_overlap(self.memory, questions), "Evaluation library overlap")
            delta, steps = _train(examples, grants, words, budget, seed)
            candidate = _adapt(base, delta)
            active = db.execute("SELECT * FROM runs WHERE state='active'").fetchone()
            prior = json.loads(active["guard"]) if active else {}
            data = [sorted((k, development[k]) for k in examples), sorted(grants & examples.keys()),
                    [(q[0], q[1]) for q in questions], markers]
            report = dict(assets=hashes, data=_hash(data), adapter=_hash(delta), seed=seed,
                          options=dict(budget=budget._asdict(), min_sealed=MIN_SEALED,
                                       max_words=llm.MAX_WORDS), python=sys.version.split()[0],
                          trained=len(grants & examples.keys()), retrieved_from=len(examples),
                          steps=steps, previous=active["version"] if active else None)
            db.execute("""UPDATE runs SET state='obsolete',delta=NULL
                          WHERE state IN ('candidate','opened')""")
            version = db.execute("""INSERT INTO runs (cycle,state,report,dependencies)
                VALUES (?,'opened',?,?)""", (cycle, cm.canonical_json(report),
                                             cm.canonical_json(sorted(examples)))).lastrowid

        # The seal is durable before the first answer. A crash leaves 'opened'
        # with no weights and cannot change the active version.
        scores, guard, failures = _score(questions, families, examples, base, candidate,
                                         words, markers, prior)
        if not delta:
            failures.add("no training consent")
        with self._ledger() as db:
            banned = {r[0] for r in db.execute("SELECT key FROM revoked")}
            if (examples.keys() & banned or examples != _read_examples(self.memory, examples)
                    or questions != _questions(self.memory, cases)):
                failures.add("changed inputs")
            if _library_overlap(self.memory, questions):
                failures.add("library overlap")
            report.update(scores=scores, failures=sorted(failures))
            state = "refused" if failures else "candidate"
            changed = db.execute("""UPDATE runs SET state=?, report=?, delta=?, guard=?
                WHERE version=? AND state='opened'""",
                (state, cm.canonical_json(report), None if failures else cm.canonical_json(delta),
                 cm.canonical_json(guard), version))
            cm._require(changed.rowcount == 1, "Obsolete cycle")
            return dict(report, state=state, version=version)

    def _checked(self, row):
        base, words, hashes = self._assets()
        report = json.loads(row["report"])
        cm._require(hashes == report["assets"] and hashlib.sha256(row["delta"]).hexdigest()
                    == report["adapter"], "Changed model or adapter")
        return _adapt(base, json.loads(row["delta"])), words

    def promote(self, version, *, approved=False):
        """Approval applies to one reviewed candidate and its exact predecessor."""
        self._refresh()
        with self._ledger() as db:
            row = db.execute("SELECT * FROM runs WHERE state='candidate' AND version=?",
                             (version,)).fetchone()
            cm._require(row is not None and type(version) is int, "No live candidate")
            active = db.execute("SELECT version FROM runs WHERE state='active'").fetchone()
            previous = json.loads(row["report"])["previous"]
            if approved is not True or previous != (active[0] if active else None):
                self._discard(db, "unapproved" if approved is not True else "obsolete", [version])
                return False
            self._checked(row)
            db.execute("UPDATE runs SET state='obsolete',delta=NULL WHERE state='previous'")
            db.execute("UPDATE runs SET state='previous' WHERE state='active'")
            db.execute("UPDATE runs SET state='active' WHERE version=?", (version,))
            return True

    def rollback(self):
        """Consume the undo slot. Never toggle back to the discarded candidate."""
        self._refresh()
        with self._ledger() as db:
            active = db.execute("SELECT version FROM runs WHERE state='active'").fetchone()
            cm._require(active, "No active adapter")
            previous = db.execute("SELECT * FROM runs WHERE state='previous'").fetchone()
            if previous:
                self._checked(previous)
            db.execute("""UPDATE runs SET state='obsolete',delta=NULL
                          WHERE state IN ('active','candidate','opened')""")
            db.execute("UPDATE runs SET state='active' WHERE state='previous'")
            return previous["version"] if previous else None

    def advise(self, project, refs, source="facts.json", revision="design.sch"):
        """Use only the current version. Never search for an older file on disk."""
        self._refresh()
        project = cm._local(project)
        cm._require(project not in self.memory.excluded, "Restricted project")
        capture = cm._capture(project, source, revision, refs)
        with self._ledger() as db:
            active = db.execute("SELECT * FROM runs WHERE state='active'").fetchone()
            if not active or cm._unmet(capture["graph"]):
                return {"status": "unknown"}
            weights, words = self._checked(active)
            ids = json.loads(active["dependencies"])
            examples = _read_examples(self.memory, ids)
            cm._require(len(examples) == len(ids), "Obsolete inputs")
            _, prompt = _prompts(capture["graph"], examples)
            answer = _check(capture, prompt, llm._decode(prompt, weights, words))
            cm._require(capture == cm._capture(project, source, revision, refs)
                        and examples == _read_examples(self.memory, ids), "Obsolete inputs")
            return answer
