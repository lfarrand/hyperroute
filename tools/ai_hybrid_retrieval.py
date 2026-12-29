# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline evidence retrieval for CircuitMemory (item 624). See docs/ARCHITECTURE.md."""
from collections import Counter
from contextlib import closing
import hashlib
import json
import math
from pathlib import Path
import re
import sqlite3

import circuit_memory as cm
import datasheet_claim_check as sheets


METHODS = ("graph", "text", "vector", "hybrid")
KINDS = ("subcircuit", "verified_fix", "review", "datasheet", "application_note")
INVALID = (ValueError, KeyError, TypeError, IndexError, OSError, RecursionError,
           sheets.layout_template.TemplateError)


def _hash(value):
    return cm._digest(cm.canonical_json(value))


def _words(text):
    return frozenset(re.findall("[a-z0-9]+", text.lower(), re.ASCII))


def _features(graph):
    """Count typed net neighbourhoods. Local names select edges but are never labels."""
    edges = {net: [] for net in graph["nets"]}
    facts = [("variant", graph["variant"])]
    for part in graph["parts"].values():
        facts.append(("part", part["role"], part["value"], part["unit"], part["fitted"]))
        for number, pin in part["pins"].items():
            edges[pin["net"]].append((part["external"], part["role"], number,
                                      pin["role"], pin["polarity"]))
    neighbourhoods = Counter()
    for name, net in graph["nets"].items():
        neighbourhoods[net["role"], net["polarity"], tuple(sorted(edges[name]))] += 1
        if net.get("limits"):
            facts.append(("range", net["role"], net["limits"]))

    # A fixed signed projection of electrical facts. Each fact contributes one
    # sign to each of 64 coordinates. Integer addition is independent of order.
    vector = [0] * 64
    for fact in facts:
        digest = hashlib.sha256(cm.canonical_json(fact)).digest()
        for i in range(64):
            vector[i] += 1 if digest[i // 8] & (1 << (i % 8)) else -1
    return neighbourhoods, vector


def _cosine(a, b):
    """Floor positive cosine to thousandths without rounding a square root."""
    dot = sum(x * y for x, y in zip(a, b))
    if dot <= 0:
        return 0
    norm = sum(x * x for x in a) * sum(y * y for y in b)
    return math.isqrt((1000 * dot) ** 2 // norm)


def _scores(query, candidate, exact):
    nets, vector, words = query
    other, embedding, tokens = candidate
    shared = sum((nets & other).values())
    total = sum(nets.values()) + sum(other.values())
    return dict(graph=1000 if exact else 1000 * shared // total,
                text=1000 * len(words & tokens) // max(1, len(words | tokens)),
                vector=_cosine(vector, embedding), shared_nets=shared)


def _fuse(rows):
    """Equal channel scores share a rank. Stable source IDs break final ties only."""
    for channel in METHODS[:3]:
        previous = None
        for i, row in enumerate(sorted(rows, key=lambda r: -r[channel]), 1):
            if previous != row[channel]:
                previous, rank = row[channel], i
            row["ranks"][channel] = rank
    for row in rows:
        # Absolute scores set the floor independently of the number of examples.
        row["similarity"] = (5 * row["graph"] + 3 * row["vector"] + 2 * row["text"]) // 10
        votes = sum(1000 // r for r in row["ranks"].values())
        row["hybrid"] = (9 * row["similarity"] + votes // 3) // 10


def _selected(anchor, graph):
    if anchor["kind"] == "net":
        return anchor["net"] in graph["nets"]
    if anchor["kind"] not in ("component", "pad") or anchor["ref"] not in graph["parts"]:
        return False
    return anchor["kind"] == "component" or anchor["pad"] in graph["parts"][anchor["ref"]]["pins"]


def _attachment(project, record, kind, document, page):
    """Pin the entire document and the exact cited page or current review note."""
    if kind in ("subcircuit", "verified_fix"):
        cm._require(document is None and page is None, "Unexpected document")
        return None
    cm._text(document)
    cm._require(type(page) is int and page > 0, "Expected a page or note number")
    digest, pages = sheets._document(project, document)
    cm._require(digest, "Missing local document")
    anchor = None
    if kind == "review":
        review = json.loads("\f".join(pages), object_pairs_hook=cm._unique)["review_anchors"]
        note = review["history"]["notes"][page - 1]
        result = review["results"][page - 1]
        anchor = note["anchor"]
        cm._require(review["revision"]["board"] == record["revision_sha256"]
                    and review["history"]["revision"] == review["revision"]
                    and review["revision_changed"] is False and result["state"] == "current"
                    and result["stale"] is False and result["orphaned"] is False
                    and result["target"] == anchor and _selected(anchor, record["graph"])
                    and note["disposition"] == "approved", "Unapproved or stale review")
        quotation = cm._text(note["note"])
    else:
        cm._require(page <= len(pages) and record["evidence"] in pages[page - 1].splitlines(),
                    "Missing quotation on cited page")
        quotation = record["evidence"]
    return dict(document=document, sha256=digest, page=page, quotation=quotation, anchor=anchor)


def _check_attachment(project, record, meta):
    cited = meta["attachment"]
    if cited:
        fresh = _attachment(project, record, meta["kind"], cited["document"], cited["page"])
        cm._require(fresh == cited, "Changed document")


def _approved(body, key, collection):
    cm._require(cm._digest(body) == key, "Changed example")
    record = json.loads(body, object_pairs_hook=cm._unique)
    cm._require(record["collection"] == collection and record["decision"] == "approved",
                "Unapproved example")
    return record


def _fresh(project, record, cache):
    # Share file reads for selections of the same revision within this scan only.
    key = project, record["source"], record["revision"], tuple(record["refs"])
    if key not in cache:
        capture = cm._capture(*key)
        canonical = cm._canonical(capture["graph"])
        cm._require(not canonical.ambiguous and not cm._unmet(capture["graph"]), "Unchecked facts")
        cache[key] = capture, canonical
    capture, canonical = cache[key]
    cm._require(all(record[k] == v for k, v in capture.items())
                and record["signature"] == cm._digest(canonical.shape), "Stale source")
    return canonical


class HybridRetrieval(cm.CircuitMemory):
    """An approval needs explicit enrolment for retrieval. No model or background index."""

    def index(self, collection, key, *, family, project_id, kind="subcircuit",
              document=None, page=None):
        """Bind an existing approval to stable, caller-supplied project and family IDs."""
        self._contribute(collection)
        if collection not in self.read:
            raise PermissionError("No read consent")
        cm._require(kind in KINDS, "Unknown evidence kind")
        family = cm._text(family).strip().casefold()
        project_id = cm._text(project_id).strip()
        with closing(self._open()) as db, db:
            db.execute("BEGIN IMMEDIATE")
            row = db.execute("""SELECT body FROM examples WHERE collection=? AND id=?
                                AND state='approved'""", (collection, key)).fetchone()
            cm._require(row, "No active approval")
            record = _approved(row[0], key, collection)
            _fresh(self.project, record, {})
            attachment = _attachment(self.project, record, kind, document, page)
            metadata = dict(family=family, project_id=project_id, kind=kind, attachment=attachment)
            # The item 586 key contains an absolute project path. Omit it from tie breaks.
            source_id = _hash([dict(record, project=project_id), metadata])
            db.execute("""CREATE TABLE IF NOT EXISTS retrieval (
                collection TEXT, id TEXT, source_id TEXT UNIQUE, metadata BLOB,
                PRIMARY KEY (collection, id))""")
            for event in ("DELETE", "UPDATE"):
                db.execute(f"""CREATE TRIGGER IF NOT EXISTS forget_on_{event}
                    AFTER {event} ON examples BEGIN
                    DELETE FROM retrieval WHERE collection=OLD.collection AND id=OLD.id;
                    END""")
            db.execute("INSERT INTO retrieval VALUES (?,?,?,?)",
                       (collection, key, source_id, cm.canonical_json(metadata)))
        return source_id

    def _scan(self, db, current, target, query, sealed):
        rows, captures, features = [], {}, {}
        for collection in sorted(self.read):
            for key, body, source_id, metadata in db.execute("""
                    SELECT e.id,e.body,r.source_id,r.metadata FROM examples e
                    JOIN retrieval r ON r.collection=e.collection AND r.id=e.id
                    WHERE e.collection=? AND e.state='approved'""", (collection,)):
                try:
                    meta = json.loads(metadata, object_pairs_hook=cm._unique)
                    if sealed and meta["family"] == sealed:
                        continue
                    record = _approved(body, key, collection)
                    project = cm._local(record["project"])
                    if project in self.excluded or (sealed and (
                            project == self.project or record["revision_sha256"] == current["revision_sha256"])):
                        continue
                    if _hash([dict(record, project=meta["project_id"]), meta]) != source_id:
                        continue
                    canonical = _fresh(project, record, captures)
                    attachment = meta["attachment"]
                    _check_attachment(project, record, meta)
                    text = [record[k] for k in ("correction", "reason", "evidence")]
                    if attachment:
                        text.append(attachment["quotation"])
                    identity = record["source_sha256"], tuple(record["refs"])
                    if identity not in features:
                        features[identity] = _features(record["graph"])
                    candidate = (*features[identity], _words(" ".join(text)))
                    scores = _scores(query, candidate, canonical.shape == target.shape)
                    rows.append(dict(scores, ranks={}, source_id=source_id, metadata=meta,
                                     row=(collection, key, body)))
                except INVALID:
                    continue
        return rows

    def search(self, source, revision, refs, *, text, method="hybrid", k=5, sealed_family=None):
        """Return cited evidence only. Even a verified match cannot authorize an edit."""
        cm._require(method in METHODS and type(k) is int and 1 <= k <= 100, "Invalid search")
        sealed = cm._text(sealed_family).strip().casefold() if sealed_family is not None else None
        words = _words(cm._text(text))
        unknown = dict(status="unknown", candidates=[])
        if not self.read or self.project in self.excluded or not self.path.is_file():
            return unknown
        grants = self.read, frozenset(self.excluded)
        try:
            current = cm._capture(self.project, source, revision, refs)
            target = cm._canonical(current["graph"])
            if target.ambiguous or cm._unmet(current["graph"]):
                return unknown
            query = (*_features(current["graph"]), words)
            with closing(self._open(readonly=True)) as db:
                version = db.execute("PRAGMA data_version").fetchone()
                rows = self._scan(db, current, target, query, sealed)
                _fuse(rows)
                rows.sort(key=lambda r: (-r[method], r["source_id"]))
                matches = []
                for row in rows[:k]:
                    if row["graph"] != 1000 or row["similarity"] < 650:
                        continue
                    match = self._verify(row.pop("row"), target, current["graph"])
                    if not match or match["unmet"]:
                        return unknown
                    record = match["source"]
                    _check_attachment(Path(record["project"]), record, row["metadata"])
                    match.update(row, verified=not match["differences"],
                                 graph_match="Exact part roles, pins, net roles, polarity and connections")
                    matches.append(match)
                if (grants != (self.read, self.excluded)
                        or current != cm._capture(self.project, source, revision, refs)
                        or version != db.execute("PRAGMA data_version").fetchone()):
                    return unknown
        except INVALID + (sqlite3.Error,):
            return unknown
        if not matches:
            return dict(status="no_match", candidates=[])
        tied = len(rows) > 1 and rows[0][method] == rows[1][method]
        status = "match" if matches[0]["verified"] and not tied else "unknown"
        return dict(status=status, candidates=matches, current=current, scored=len(rows))

    def replay(self, report, *args, **kwargs):
        """Recompute the entire ranking and evidence on the CPU before display."""
        return cm.canonical_json(report) == cm.canonical_json(self.search(*args, **kwargs))
