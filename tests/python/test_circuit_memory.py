# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 586. All projects and library files live in a private test directory."""
from copy import deepcopy
from contextlib import closing
import hashlib
import json
from pathlib import Path
import socket
import sqlite3
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import circuit_memory as cm


def divider(top, bottom, adc, high, tap, low):
    def pin(net, role="terminal", polarity="passive"):
        return {"role": role, "net": net, "polarity": polarity}

    def resistor(a, b, value):
        return {"role": "resistor", "value": value, "unit": "ohm", "fitted": True,
                "pins": {"1": pin(a), "2": pin(b)}}

    return {
        "parts": {
            top: resistor(high, tap, 20000),
            bottom: resistor(tap, low, 10000),
            adc: {"role": "adc", "value": 12, "unit": "bit", "fitted": True,
                  "pins": {"6": pin(tap, "sense", "+"), "7": pin("clock", "clock", "+")}},
        },
        "nets": {
            high: {"role": "reference", "polarity": "+", "limits": {"min": 4.9, "max": 5.1, "unit": "V"}},
            low: {"role": "return", "polarity": "-"},
            tap: {"role": "output", "polarity": "+"},
            "clock": {"role": "clock", "polarity": "+"},
        },
        "variant": "production", "checks": {"adc input range": "pass"},
    }


def write_project(folder, facts):
    folder.mkdir()
    revision = (folder.name + " design").encode()
    (folder / "design.sch").write_bytes(revision)
    facts["revision_sha256"] = hashlib.sha256(revision).hexdigest()
    (folder / "facts.json").write_bytes(cm.canonical_json(facts))
    (folder / "default.route.json").write_bytes(b"report")
    (folder / "default.ses").write_bytes(b"session")


def snapshot(*folders):
    return {p: (p.stat().st_mtime_ns, p.read_bytes()) for root in folders for p in root.rglob("*")
            if p.is_file()}


class CircuitMemoryTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.library = root / "private"
        self.a, self.b = root / "A", root / "B"
        self.source = divider("R1", "R2", "U1", "VREF", "OUT", "GND")
        self.target = divider("R99", "R10", "IC3", "bias", "input", "return")
        write_project(self.a, self.source)
        write_project(self.b, self.target)
        self.writer = cm.CircuitMemory(self.library, self.a, allow_write=["lab", "other"])
        self.reader = self.restart()

    def restart(self, **options):
        return cm.CircuitMemory(self.library, self.b, allow_read=["lab"], **options)

    def preview(self, writer=None, collection="lab", source="facts.json", **changes):
        fields = dict(correction="Use 20 kΩ above the tap", reason="Keep the ADC below 1.8 V",
                      evidence="5.1 V × 10/30 = 1.7 V")
        fields.update(changes)
        return (writer or self.writer).preview(collection, source, "design.sch",
                                               ["R1", "R2"], **fields)

    def query(self, reader=None, workers=1, refs=("R10", "R99")):
        return (reader or self.reader).query("facts.json", "design.sch", refs, workers=workers)

    def change(self, facts):
        (self.b / "facts.json").write_bytes(cm.canonical_json(facts))
        result = self.query()
        self.assertEqual(result["status"], "unknown")
        return result

    def test_preview_restart_and_renamed_divider(self):
        before = snapshot(self.a, self.b)
        preview = self.preview()
        self.assertFalse(self.library.exists())
        self.assertEqual(self.query()["candidates"], [])
        self.assertEqual(preview["graph"]["parts"]["U1"]["pins"].keys(), {"6"})
        self.assertNotIn("clock", preview["graph"]["nets"])
        self.assertEqual(preview["source_sha256"], hashlib.sha256((self.a / "facts.json").read_bytes()).hexdigest())
        self.assertEqual(preview["revision_sha256"], self.source["revision_sha256"])
        key = self.writer.save(preview)
        result = self.query(self.restart())
        self.assertEqual(result["status"], "match")
        match, = result["candidates"]
        self.assertEqual(match["id"], key)
        self.assertEqual(match["source"]["evidence"], preview["evidence"])
        self.assertEqual(match["objects"]["parts"], {"R1": "R99", "R2": "R10", "U1": "IC3"})
        self.assertEqual(match["objects"]["nets"], {"VREF": "bias", "OUT": "input", "GND": "return"})
        self.assertIn({"source": ["U1", "6"], "current": ["IC3", "6"]}, match["objects"]["pins"])
        self.assertEqual(match["differences"], [])
        self.assertEqual(cm.canonical_json(result), cm.canonical_json(self.query()))
        self.assertEqual(snapshot(self.a, self.b), before)

    def test_reversal_missing_pin_polarity_pin_role_and_external_connection(self):
        self.writer.save(self.preview())
        for change in ("reverse", "omit", "polarity", "role", "boundary", "short"):
            with self.subTest(change=change):
                facts = deepcopy(self.target)
                pins = facts["parts"]["R99"]["pins"]
                if change == "reverse":
                    pins["1"], pins["2"] = pins["2"], pins["1"]
                elif change == "omit":
                    del pins["1"]
                elif change == "polarity":
                    facts["nets"]["bias"]["polarity"] = "-"
                elif change == "role":
                    pins["2"]["role"] = "wiper"
                elif change == "boundary":
                    facts["parts"]["IC3"]["pins"]["6"]["net"] = "bias"
                else:
                    pins["1"]["net"] = "input"
                self.assertEqual(self.change(facts)["candidates"], [])

    def test_electrical_differences_have_both_values(self):
        self.writer.save(self.preview())
        for field, value in (("value", 22000), ("unit", "kΩ"), ("fitted", False),
                             ("variant", "prototype"), ("checks", {"adc input range": "fail"}),
                             ("limits", {"min": 3.2, "max": 3.4, "unit": "V"})):
            with self.subTest(field=field):
                facts = deepcopy(self.target)
                obj = facts if field in facts else facts["parts"]["R99"]
                if field == "limits":
                    obj = facts["nets"]["bias"]
                old, obj[field] = obj[field], value
                match, = self.change(facts)["candidates"]
                diff, = match["differences"]
                self.assertEqual(diff["field"], field)
                self.assertEqual((diff["source"], diff["current"]), (old, value))
                if field == "limits":
                    self.assertEqual((diff["source_object"], diff["current_object"]), ("VREF", "bias"))
                elif field in ("value", "unit", "fitted"):
                    self.assertEqual((diff["source_object"], diff["current_object"]), ("R1", "R99"))
                self.assertEqual(match["score"], 50)

    def test_missing_limits_and_missing_checks(self):
        self.writer.save(self.preview())
        del self.target["nets"]["bias"]["limits"]
        self.target["checks"] = {}
        issues = self.change(self.target)["unmet"]
        self.assertIn("Missing limits on bias", issues)
        self.assertIn("No check results", issues)
        self.target["nets"]["bias"] = None
        self.assertIn("Expected fields role polarity", self.change(self.target)["unmet"])

    def test_acceptance_cannot_replace_checks_or_publish_rejections(self):
        self.source["checks"]["adc input range"] = "fail"
        (self.a / "facts.json").write_bytes(cm.canonical_json(self.source))
        with self.assertRaisesRegex(ValueError, "fail"):
            self.preview()
        rejected = self.preview(decision="rejected")
        self.assertIsNone(rejected["signature"])
        self.writer.save(rejected)
        self.assertEqual(self.query(self.restart())["candidates"], [])
        with self.assertRaisesRegex(ValueError, "rejection"):
            self.preview(decision="rejected", supersedes="prior")

    def test_empty_denied_and_excluded(self):
        denied = cm.CircuitMemory(self.library, self.a)
        with self.assertRaises(PermissionError):
            self.preview(denied)
        with self.assertRaises(ValueError):
            cm.CircuitMemory(self.library, self.a, allow_read="lab")
        self.writer.save(self.preview(collection="other", reason="private"))
        self.assertEqual(self.query()["candidates"], [])
        key = self.writer.save(self.preview())
        for reader in (denied, self.writer, self.restart(exclude_projects=[self.a]),
                       self.restart(exclude_projects=[self.b])):
            result = self.query(reader)
            self.assertEqual(result["candidates"], [])
            self.assertNotIn(key.encode(), cm.canonical_json(result))
        with self.assertRaises(PermissionError):
            self.reader.delete("lab", key)
        self.assertNotIn(b'"private"', cm.canonical_json(self.query()))

    def test_atomic_correction_revocation_and_deletion(self):
        old = self.writer.save(self.preview())
        new = self.writer.save(self.preview(supersedes=old, correction="Use precision resistors"))
        for reader in (self.reader, self.restart()):
            result = self.query(reader)
            self.assertEqual([m["id"] for m in result["candidates"]], [new])
            self.assertNotIn(old.encode(), cm.canonical_json(result))
        with self.assertRaisesRegex(ValueError, "active"):
            self.writer.save(self.preview(supersedes=old, correction="Too late"))
        with self.assertRaises(sqlite3.IntegrityError):
            self.writer.save(self.preview(supersedes=new, correction="Use precision resistors"))
        self.assertEqual(self.query()["status"], "match")
        self.writer.revoke("lab", new)
        self.assertEqual(self.query(self.restart())["candidates"], [])
        third = self.writer.save(self.preview(reason="third"))
        self.writer.delete("lab", third)
        self.assertEqual(self.query()["candidates"], [])
        self.assertEqual(self.query(self.restart())["candidates"], [])
        with closing(sqlite3.connect(self.writer.path)) as db:
            self.assertFalse(db.execute("SELECT 1 FROM examples WHERE id=?", (third,)).fetchall())

    def test_damaged_evidence_and_wrong_index_cannot_authorize_a_match(self):
        key = self.writer.save(self.preview())
        with closing(sqlite3.connect(self.writer.path)) as db, db:
            db.execute("UPDATE examples SET body=? WHERE id=?", (b"damaged", key))
        self.assertIn("Stale evidence", self.query()["unmet"])
        self.writer.delete("lab", key)
        preview = self.preview()
        self.writer.save(preview)
        self.target["parts"]["R99"]["pins"]["1"]["role"] = "other"
        graph = cm._selection(self.target, ["R99", "R10"])
        signature = hashlib.sha256(cm._canonical(graph).shape).hexdigest()
        with closing(sqlite3.connect(self.writer.path)) as db, db:
            db.execute("UPDATE examples SET signature=?", (signature,))
        self.assertIn("Structural mismatch", self.change(self.target)["unmet"])

    def test_stale_preview_source_and_revision(self):
        preview = self.preview()
        self.writer.save(preview)
        source = self.a / "facts.json"
        original = source.read_bytes()
        source.write_bytes(original + b"\n")
        with self.assertRaisesRegex(ValueError, "Stale"):
            self.writer.save(preview)
        self.assertIn("Stale source digest", self.query(self.restart())["unmet"])
        source.write_bytes(original)
        (self.a / "design.sch").write_bytes(b"revision two")
        self.assertIn("Stale revision digest", self.query()["unmet"])
        source.unlink()
        self.assertIn("Expected a file inside the project", self.query()["unmet"])

    def test_duplicate_channels_and_oversized_permutation_class(self):
        self.writer.save(self.preview())
        twin = divider("R3", "R4", "U2", "bias2", "tap2", "ret2")
        self.target["parts"].update(twin["parts"])
        self.target["nets"].update(twin["nets"])
        path = self.b / "facts.json"
        path.write_bytes(cm.canonical_json(self.target))
        result = self.query(refs=["R3", "R4", "R10", "R99"])
        self.assertEqual(result["status"], "unknown")
        self.assertIn("Ambiguous selection", result["unmet"])
        for i in range(8):
            self.target["parts"][f"R{i}"] = self.target["parts"]["R99"]
        path.write_bytes(cm.canonical_json(self.target))
        result = self.query(refs=[f"R{i}" for i in range(8)])
        self.assertIn("permutation limit", result["unmet"][0])

    def test_size_node_edge_and_path_limits(self):
        self.writer.save(self.preview())
        with self.assertRaisesRegex(ValueError, "outside"):
            cm.CircuitMemory(self.a / "private", self.a)
        with self.assertRaisesRegex(ValueError, "Network"):
            cm.CircuitMemory("//host/share", self.a)
        with self.assertRaisesRegex(ValueError, "inside"):
            self.writer.preview("lab", "../B/facts.json", "design.sch", ["R1"],
                                correction="x", reason="y", evidence="z")
        for count, issue in ((cm.MAX_NODES, "Node limit"), (cm.MAX_EDGES // 2 + 1, "Edge limit")):
            pin = self.target["parts"]["R99"]["pins"]["1"]
            self.target["parts"]["R99"]["pins"] = {str(i): pin for i in range(count)}
            self.assertIn(issue, self.change(self.target)["unmet"])
        path = self.b / "facts.json"
        path.write_bytes(b" " * (cm.MAX_BYTES + 1))
        self.assertIn("Circuit facts exceed size limit", self.query()["unmet"])
        path.write_bytes(b'{"a":1,"a":2}')
        self.assertIn("Duplicate JSON field", self.query()["unmet"])

    @mock.patch.object(socket, "socket", side_effect=AssertionError("Unexpected socket"))
    @mock.patch.object(socket, "create_connection", side_effect=AssertionError("Unexpected connection"))
    @mock.patch.object(socket, "getaddrinfo", side_effect=AssertionError("Unexpected DNS lookup"))
    def test_offline_file_order_workers_and_ambiguous_examples(self, *network):
        for n in (1, 2, 3):
            source = deepcopy(self.source)
            source["parts"]["R1"]["value"] *= n
            (self.a / f"facts{n}.json").write_bytes(cm.canonical_json(source))
        before = snapshot(self.a, self.b)
        expected = None
        expected_tie = None
        for i, order in enumerate(((1, 2, 3), (3, 2, 1), (2, 3, 1))):
            folder = self.library / str(i)
            writer = cm.CircuitMemory(folder, self.a, allow_write=["lab"])
            for n in order:
                writer.save(self.preview(writer, source=f"facts{n}.json", correction=f"Correction {n}"))
            reader = cm.CircuitMemory(folder, self.b, allow_read=["lab"])
            result = self.query(reader, workers=i + 1)
            self.assertEqual(result["status"], "match")
            self.assertEqual([m["score"] for m in result["candidates"]], [100, 50, 50])
            output = cm.canonical_json(result)
            if expected is None:
                expected = output
            self.assertEqual(output, expected)
            writer.save(self.preview(writer, correction="Conflicting advice"))
            report = self.query(reader, workers=i + 1)
            self.assertEqual(report["status"], "unknown")
            self.assertIn("Ambiguous examples", report["unmet"])
            keys = [(-m["score"], m["id"]) for m in report["candidates"]]
            self.assertEqual(len(keys), 4)
            self.assertEqual(keys, sorted(keys))
            output = cm.canonical_json(report)
            if expected_tie is None:
                expected_tie = output
            self.assertEqual(output, expected_tie)
        for guard in network:
            guard.assert_not_called()
        self.assertEqual(before, snapshot(self.a, self.b))


if __name__ == "__main__":
    unittest.main()
