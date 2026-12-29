# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Synthetic offline examples for item 624. Use --benchmark only on the exclusive PC."""
from contextlib import closing
from copy import deepcopy
import json
from pathlib import Path
import socket
import statistics
import subprocess
import time
import sys
import tempfile
import unittest
from unittest import mock

from test_circuit_memory import cm, divider, write_project
import ai_hybrid_retrieval as hr


QUERY = ("facts.json", "design.sch", ["R99", "R10"])
QUESTION = "protect adc input"
CHECKS = dict.fromkeys(("DRC", "SPICE", "SI", "thermal", "EMC"), "pass")


def circuit(top=20000, *, renamed=False):
    names = ("R99", "R10", "IC3", "bias", "input", "return") if renamed else (
        "R1", "R2", "U1", "VREF", "OUT", "GND")
    data = divider(*names)
    data["parts"][names[0]]["value"] = top
    data["checks"] = CHECKS.copy()
    return data


class Library:
    def __init__(self, root):
        self.library = root / "private"
        self.a, self.b = root / "source", root / "target"
        self.original, self.target = circuit(), circuit(renamed=True)
        write_project(self.a, self.original)
        write_project(self.b, self.target)
        self.writer = hr.HybridRetrieval(self.library, self.a, allow_write=["lab", "private"],
                                         allow_read=["lab", "private"])
        self.reader = self.restart()

    def restart(self, **kwargs):
        return hr.HybridRetrieval(self.library, self.b, allow_read=["lab"], **kwargs)

    def save(self, name, facts=None, *, correction=QUESTION, reason="divider",
             evidence="maximum input", collection="lab", decision="approved", supersedes=None,
             enrol=True, family="alpha", **kwargs):
        file = name + ".json"
        data = dict(facts or self.original, revision_sha256=self.original["revision_sha256"])
        (self.a / file).write_bytes(cm.canonical_json(data))
        record = self.writer.preview(collection, file, "design.sch", ["R1", "R2"],
                                     correction=correction, reason=reason, evidence=evidence,
                                     decision=decision, supersedes=supersedes)
        key = self.writer.save(record)
        if enrol:
            self.writer.index(collection, key, family=family, project_id="divider", **kwargs)
        return key

    def query(self, reader=None, text=QUESTION, **kwargs):
        (self.b / QUERY[0]).write_bytes(cm.canonical_json(self.target))
        return (reader or self.reader).search(*QUERY, text=text, **kwargs)


class RetrievalTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.lib = Library(Path(folder.name))

    def test_golden_offline_restart_and_replay(self):
        lib = self.lib
        with mock.patch.object(socket, "socket", side_effect=AssertionError), \
                mock.patch.object(socket, "getaddrinfo", side_effect=AssertionError):
            self.assertEqual(lib.query()["status"], "unknown")
            key = lib.save("fix", kind="verified_fix")
            report = lib.query()
            self.assertEqual(report["status"], "match")
            match, = report["candidates"]
            self.assertEqual(match["id"], key)
            self.assertEqual(match["objects"]["parts"]["R1"], "R99")
            self.assertEqual(match["objects"]["nets"]["VREF"], "bias")
            self.assertEqual(match["source"]["graph"]["checks"], CHECKS)
            self.assertEqual(match["source"]["revision_sha256"], lib.original["revision_sha256"])
            self.assertEqual(match["source"]["source_sha256"], cm._digest((lib.a / "fix.json").read_bytes()))
            self.assertEqual([match[k] for k in ("graph", "shared_nets", "vector", "text", "hybrid")],
                             [1000, 3, 1000, 600, 928])
            self.assertTrue(lib.restart().replay(report, *QUERY, text=QUESTION))
            match["vector"] -= 1
            self.assertFalse(lib.reader.replay(report, *QUERY, text=QUESTION))

    def test_permission_and_freshness_before_scoring(self):
        lib = self.lib
        pending = lib.save("pending", enrol=False)
        self.assertFalse(lib.query()["candidates"])
        rejected = lib.save("rejected", decision="rejected", enrol=False)
        with self.assertRaises(ValueError):
            lib.writer.index("lab", rejected, family="X", project_id="X")
        no_read = hr.HybridRetrieval(lib.library, lib.a, allow_write=["lab"])
        with self.assertRaises(PermissionError):
            no_read.index("lab", pending, family="X", project_id="X")
        with self.assertRaises(PermissionError):
            lib.reader.index("lab", pending, family="X", project_id="X")
        lib.save("private", collection="private")
        lib.save("family", family="  BeTa ")
        old = lib.save("old")
        new = lib.save("new", supersedes=old)
        lib.writer.revoke("lab", new)
        lib.writer.delete("lab", lib.save("deleted"))
        lib.save("stale")
        (lib.a / "stale.json").write_bytes(b"{}")
        lib.save("lost")
        (lib.a / "lost.json").unlink()
        with mock.patch.object(hr, "_scores", side_effect=AssertionError):
            self.assertEqual(lib.query(sealed_family="beta")["status"], "no_match")
            self.assertFalse(lib.query(lib.restart(exclude_projects=[lib.a]))["candidates"])
            self.assertFalse(lib.query(hr.HybridRetrieval(lib.library, lib.b))["candidates"])
            (lib.a / "design.sch").write_bytes(b"new revision")
            self.assertFalse(lib.query()["candidates"])
        with closing(lib.writer._open(readonly=True)) as db:
            self.assertFalse(db.execute("SELECT id FROM retrieval WHERE id IN (?,?)", (old, new)).fetchall())

    def test_same_revision_is_sealed_even_with_another_family_label(self):
        lib = self.lib
        lib.save("cloned")
        (lib.b / "design.sch").write_bytes((lib.a / "design.sch").read_bytes())
        lib.target["revision_sha256"] = lib.original["revision_sha256"]
        self.assertFalse(lib.query(sealed_family="not-alpha")["candidates"])

    def test_new_approval_and_revoke_between_queries_and_during_ranking(self):
        lib = self.lib
        first = lib.save("first")
        report = lib.query()
        lib.writer.revoke("lab", first)
        self.assertFalse(lib.reader.replay(report, *QUERY, text=QUESTION))
        self.assertEqual(lib.query(lib.restart())["status"], "no_match")
        second = lib.save("second")
        self.assertEqual(lib.query()["candidates"][0]["id"], second)
        fuse = hr._fuse

        def revoke(rows):
            fuse(rows)
            lib.writer.revoke("lab", second)

        with mock.patch.object(hr, "_fuse", side_effect=revoke):
            self.assertEqual(lib.query(), {"status": "unknown", "candidates": []})

    def test_exact_differences_and_ambiguous_or_unrelated_selection(self):
        lib = self.lib
        lib.save("reference")
        lib.target["nets"]["bias"]["limits"]["max"] = 12
        report = lib.query()
        self.assertEqual(report["status"], "unknown")
        match, = report["candidates"]
        self.assertFalse(match["verified"])
        self.assertEqual(match["differences"][0]["field"], "limits")
        lib.target["parts"]["R10"] = deepcopy(lib.target["parts"]["R99"])
        for method in hr.METHODS:
            self.assertEqual(lib.query(method=method)["status"], "unknown")
        lib.target["parts"]["R10"]["role"] = "fuse"
        for method in hr.METHODS:
            self.assertEqual(lib.query(method=method)["status"], "no_match")
        lib.target["checks"]["DRC"] = "fail"
        self.assertEqual(lib.query()["status"], "unknown")

    def test_cosine_and_absolute_floor_even_with_one_example(self):
        self.assertEqual(hr._cosine([1, 0], [1, 1]), 707)
        self.assertEqual(hr._cosine([1], [-1]), 0)
        self.assertEqual(hr._cosine([0], [0]), 0)
        lib = self.lib
        lib.save("old")
        lib.target["variant"] = "development"
        for part in lib.target["parts"].values():
            part["value"] += 1
        lib.target["nets"]["bias"]["limits"]["max"] = 9
        self.assertEqual(lib.query(text="unrelated")["status"], "no_match")

    def test_ties_are_portable_and_ambiguous_even_at_k_one(self):
        sets = []
        for order in ("abcdefg", "gfedcba"):
            with tempfile.TemporaryDirectory() as folder:
                lib = Library(Path(folder))
                for name in order:
                    lib.save(name)
                self.assertEqual(lib.query(k=1)["status"], "unknown")
                ids = [m["source_id"] for m in lib.query()["candidates"]]
                self.assertEqual(ids, sorted(ids))
                self.assertEqual(len(ids), 5)
                sets.append(ids)
        self.assertEqual(*sets)

    def test_pages_and_review_decisions_are_bound_to_source_bytes(self):
        lib = self.lib
        page = lib.a / "sheet.txt"
        page.write_text("title\fmaximum input\n", encoding="utf-8")
        for kind in ("application_note", "datasheet"):
            lib.save(kind, kind=kind, document=page.name, page=2)
        with self.assertRaisesRegex(ValueError, "quotation"):
            lib.save("wrong", kind="datasheet", document=page.name, page=1)
        revision = {"board": lib.original["revision_sha256"]}
        anchor = {"kind": "component", "ref": "R1"}
        review = dict(revision=revision, revision_changed=False,
                      history=dict(revision=revision, notes=[dict(anchor=anchor, note="limit",
                                                                  disposition="approved")]),
                      results=[dict(target=anchor, state="current", orphaned=False, stale=False)])
        file = lib.a / "board.review.json"
        file.write_bytes(cm.canonical_json(dict(review_anchors=review)))
        lib.save("review", kind="review", document=file.name, page=1)
        report = lib.query()
        citations = {m["metadata"]["kind"]: m["metadata"]["attachment"] for m in report["candidates"]}
        self.assertEqual(citations["review"]["quotation"], "limit")
        self.assertEqual(citations["application_note"]["page"], 2)
        self.assertEqual(citations["datasheet"]["sha256"], cm._digest(page.read_bytes()))
        review["results"][0]["stale"] = True
        file.write_bytes(cm.canonical_json(dict(review_anchors=review)))
        with self.assertRaisesRegex(ValueError, "stale"):
            lib.save("bad", kind="review", document=file.name, page=1)
        page.write_text("different title\fmaximum input\n", encoding="utf-8")
        self.assertEqual(lib.query()["status"], "no_match")

    def test_review_must_identify_a_selected_object(self):
        graph = self.lib.original
        self.assertTrue(hr._selected(dict(kind="pad", ref="R1", pad="2"), graph))
        self.assertFalse(hr._selected(dict(kind="pad", ref="R1", pad="99"), graph))
        self.assertTrue(hr._selected(dict(kind="net", net="OUT"), graph))
        self.assertFalse(hr._selected(dict(kind="component", ref="C99"), graph))

    def test_shared_capture_and_late_document_change(self):
        lib = self.lib
        page = lib.a / "sheet.txt"
        page.write_text("maximum input", encoding="utf-8")
        lib.save("same", kind="datasheet", document=page.name, page=1)
        lib.save("same", correction="different")
        self.assertEqual(lib.query()["scored"], 2)
        fuse = hr._fuse

        def change(rows):
            fuse(rows)
            page.write_text("changed\nmaximum input", encoding="utf-8")

        with mock.patch.object(hr, "_fuse", side_effect=change):
            self.assertFalse(lib.query()["candidates"])

    def test_corrupt_or_changed_evidence_is_not_returned(self):
        lib = self.lib
        key = lib.save("example")
        with closing(lib.writer._open()) as db, db:
            db.execute("UPDATE retrieval SET metadata=?", (b'{"project_id":"changed"}',))
        self.assertFalse(lib.query()["candidates"])
        with closing(lib.writer._open()) as db, db:
            db.execute("UPDATE retrieval SET metadata=?", (b"not json",))
        self.assertFalse(lib.query()["candidates"])
        lib.writer.delete("lab", key)
        lib.save("other")
        with mock.patch.object(hr.HybridRetrieval, "_verify", return_value=None):
            self.assertFalse(lib.query()["candidates"])

    def test_verified_at_five_across_renamed_dividers(self):
        lib = self.lib
        # Graph alone cannot distinguish resistor values. Vector alone cannot
        # distinguish different sense pins. Text favours the wrong circuit.
        valid = []
        for i in range(8):
            facts = circuit(20000 + i)
            valid.append(lib.save(f"valid{i}", facts, correction="protect input"))
            for j in range(6):
                facts = circuit(20000 + i)
                pins = facts["parts"]["U1"]["pins"]
                pins[str(10 + j)] = pins.pop("6")
                lib.save(f"other-pin{i}-{j}", facts, reason=QUESTION, evidence=QUESTION)

        def compare(reader):
            counts = dict.fromkeys(hr.METHODS, 0)
            for i in range(8):
                lib.target["parts"]["R99"]["value"] = 20000 + i
                for method in hr.METHODS:
                    report = lib.query(reader, method=method)
                    hits = [m["id"] for m in report["candidates"] if m["verified"]]
                    if hits:
                        self.assertEqual(hits, [valid[i]])
                    counts[method] += len(hits)
            return counts

        counts = compare(lib.reader)
        self.assertGreater(counts["hybrid"], max(counts[m] for m in hr.METHODS[:3]), counts)
        self.assertEqual(counts["hybrid"], 8, counts)
        self.assertEqual(compare(lib.restart()), counts)
        lib.writer.revoke("lab", valid[0])
        after = compare(lib.restart())
        self.assertEqual(after["hybrid"], 7)
        self.assertGreater(after["hybrid"], max(after[m] for m in hr.METHODS[:3]))
        self.assertEqual(counts, dict(graph=5, text=0, vector=5, hybrid=8))
        self.assertEqual(after, dict(graph=5, text=0, vector=4, hybrid=7))

    def test_benchmark_percentile(self):
        result = summarize([(n, "digest") for n in range(20, 0, -1)])
        self.assertEqual(result["p95_ns"], 19)
        self.assertEqual(result["median_ns"], 10.5)
        self.assertEqual(result["spread"], 19 / 10.5)


def benchmark_query(reader, clock=time.perf_counter_ns):
    start = clock()
    report = reader.search(*QUERY, text=QUESTION)
    elapsed = clock() - start
    if (report["status"] != "match" or report["scored"] != 1000
            or report["candidates"][0]["source"]["source"] != "example0.json"):
        raise AssertionError("Unexpected benchmark evidence")
    return elapsed, cm._digest(cm.canonical_json(report))


def summarize(samples):
    values = sorted(ns for ns, _ in samples)
    median = statistics.median(values)
    return dict(n=len(values), min_ns=values[0], median_ns=median, max_ns=values[-1],
                spread=(values[-1] - values[0]) / median,
                p95_ns=values[(95 * len(values) - 1) // 100], samples_ns=[x[0] for x in samples])


def benchmark(timed):
    """Cold means the first search in a fresh interpreter. Leave OS file caches intact."""
    with tempfile.TemporaryDirectory() as folder:
        lib = Library(Path(folder))
        for i in range(1000):
            lib.save(f"example{i}", circuit(20000 + i))
        command = [sys.executable, str(Path(__file__).resolve()), "--first-query", folder]
        if not timed:
            _, digest = benchmark_query(lib.reader, clock=lambda: 0)
            if json.loads(subprocess.check_output(command + ["--untimed"]))[1] != digest:
                raise AssertionError("Evidence changed after restart")
            print("Verified 1,000 examples and the same top five after restart.")
            return
        _, digest = benchmark_query(lib.reader)  # Discard warm-up.
        cold = [json.loads(subprocess.check_output(command)) for _ in range(20)]
        warm = [benchmark_query(lib.reader) for _ in range(100)]
        if any(result != digest for _, result in cold + warm):
            raise AssertionError("Evidence changed")
        report = dict(python=sys.version, examples=1000, evidence_sha256=digest,
                      cold=summarize(cold), warm=summarize(warm))
        report["warm_under_10_ms"] = report["warm"]["p95_ns"] < 10_000_000
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    if sys.argv[1:] in (["--benchmark"], ["--check-fixture"]):
        benchmark(sys.argv[1] == "--benchmark")
    elif sys.argv[1:2] == ["--first-query"]:
        root = Path(sys.argv[2])
        reader = hr.HybridRetrieval(root / "private", root / "target", allow_read=["lab"])
        clock = (lambda: 0) if "--untimed" in sys.argv else time.perf_counter_ns
        print(json.dumps(benchmark_query(reader, clock)))
    else:
        unittest.main()
