# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 626. Certificates and grants in this suite are synthetic."""
import contextlib
import copy
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import ai_route_trace as at


def fixture(board=b"dsn", pitch=100):
    grid = dict(pitch_um=pitch, nx=512, ny=512, layers=2, nets=3)
    action = dict(net=0, seeded=False, ripup_capped=False)
    wave = dict(wave=1, wide_index=1, actions=[action, dict(action, net=1)])
    plan = {"pass": 1, "partial": False, "pressure": 0, "via_cost": 20, "corridor_factor": 4,
            "order": [1, 0], "waves": [wave]}
    tail = dict(plan, waves=[dict(wave, wide_index=0, actions=[dict(action, ripup_capped=True)])],
                order=[0], **{"pass": 2})
    search = dict(net=0, window=[2, 3, 4, 5], corridor=True, expansions=3, found=False)
    detail = dict(wave=1, wide_index=1, fingerprint="42", via_cost=20, searches=[search], **{"pass": 1})
    trace = dict(schema="kr.route-trace.v1", board_sha256=at.digest(board), session_sha256=at.digest(b"ses"),
                 options_sha256="a" * 64, fingerprint="42", grid=grid, max_expansions=300,
                 pass_budget=10, passes=[plan, tail], detail=detail)
    phase = dict(phase="negotiate 1", wave_columns=at.COUNTS, waves=[[[0, 2, 7, 0, 0], [1, 0, 0, 0, 0]]])
    retry = dict(phase, phase="negotiate 2", waves=[[[0, 1, 6, 1, 4]]],
                 net_columns="net order x0 y0 x1 y1 expansions solo_expansions complete".split(),
                 nets=[[0, 0, 0.1, 2, 4, 9.5, 6, 4, 0]])
    report = dict(grid_um=pitch, grid_nx=512, grid_ny=512, expansions=17, connections=4, connections_routed=3,
                  copper_audit=dict(track_mm=7.4, vias=1), verifier_violations=[], stopped_early=False,
                  phases=[phase, retry], route_trace=trace)
    conflicts = dict(schema="kr.conflicts.v1", board_sha256=trace["board_sha256"],
                     rules_sha256=at.digest(("a" * 64 + ":42").encode()), last_pass=2, truncated=False,
                     passes=[{"pass": 1, "status": "complete",
                              "cells": [[1, 2, 6, 0, "via", 2], [1, 2, 6, 1, "track", 1]]},
                             {"pass": 2, "status": "complete", "cells": []}])
    return dict(board=board, session=b"ses", report=report, conflicts=conflicts)


def certify(folder, project="c" * 64, family="a" * 64):
    inputs = {k: at.digest((folder / name).read_bytes()) for k, name in at.FILES.items()}
    scope = dict(project_sha256=project, family_sha256=family, revoked=False)
    return dict(schema="kr.route-ledger.v1", grants=[dict(scope, capture=True, training=True)],
                certificates=[dict(scope, inputs=inputs, verified=True, connectivity=True,
                                   drc_after_refill=True, kicad="10.0.9")])


def save(folder, data, *scope):
    folder.mkdir(exist_ok=True)
    for key, value in data.items():
        (folder / at.FILES[key]).write_bytes(value if isinstance(value, bytes) else at.encode(value))
    return certify(folder, *scope)


def files(folder):
    return {p.name: p.read_bytes() for p in folder.iterdir()}


class RouteTrace(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.run_dir = self.root / "run"

    def extract(self, data):
        return at.extract(self.run_dir, save(self.run_dir, data))

    def test_scope_and_resolution(self):
        meta, tables = self.extract(fixture())
        self.assertEqual(tables["placement"], [dict(board_sha256=meta["board_sha256"])])
        self.assertEqual([r["key"] for r in tables["features"]], [r["key"] for r in tables["labels"]])
        first, zero, retry = (r["labels"] for r in tables["labels"])
        self.assertEqual(first["observed_edges"], [0])
        self.assertEqual(tables["graph"][0]["edges"][0], dict(cell=[1, 2, 6], net=0, via=True, competitors=2))
        self.assertEqual(first["searches"], [dict(window=[2, 3, 4, 5], corridor=True, expansions=3, status="failed")])
        self.assertEqual(first["work"]["expansions"], 7)
        self.assertIsNone(first["net_window"])
        self.assertEqual(zero["searches"], [])
        self.assertEqual(zero["work"]["expansions"], 0)
        self.assertEqual(retry["status"], "failed")
        self.assertEqual(retry["conflict_count"], 0)
        self.assertIsNone(retry["searches"])
        self.assertEqual(retry["search_status"], "omitted")
        self.assertEqual(zero["search_status"], "recorded")
        self.assertEqual(retry["net_window"], [0.1, 2, 4, 9.5])
        self.assertEqual(retry["work"]["solo_expansions"], 4)
        features = [r["features"] for r in tables["features"]]
        self.assertTrue(features[-1]["ripup_capped"])
        self.assertEqual(features[0]["order"], 1)
        self.assertEqual(features[0]["corridor_via_cost"], 5)
        self.assertEqual(tables["runs"][0]["labels"], dict(open_connections=1, connections_routed=3, waves=2, expansions=17,
                         wirelength_mm=7.4, vias=1, verifier_pass=True, drc_after_refill=True, truncated=False))

    def test_masks_and_future_changes(self):
        data = fixture()
        _, before = self.extract(data)
        data["report"]["connections_routed"] = 4
        data["report"]["phases"][1]["nets"][0][-1] = 1
        data["report"]["route_trace"]["detail"]["searches"][0]["found"] = True
        data["conflicts"]["passes"][1]["status"] = "missing_data"
        _, after = self.extract(data)
        self.assertEqual(before["features"], after["features"])
        self.assertEqual(before["placement"], after["placement"])
        self.assertNotEqual(before["labels"], after["labels"])
        self.assertIsNone(after["labels"][-1]["labels"]["conflict_count"])
        data["report"]["route_trace"]["passes"][1]["pressure"] = 5
        data["report"]["phases"][0]["waves"][0][1][0] = -1
        data["conflicts"]["passes"][0]["status"] = "truncated"
        data["conflicts"]["truncated"] = True
        _, cut = self.extract(data)
        self.assertEqual(before["features"][:2], cut["features"][:2])
        self.assertIsNone(cut["labels"][0]["labels"]["conflict_count"])
        self.assertEqual(cut["labels"][0]["labels"]["observed_edges"], [0])
        self.assertEqual(cut["labels"][1]["labels"]["status"], "untried")
        self.assertIsNone(cut["labels"][1]["labels"]["work"])
        self.assertEqual(cut["labels"][1]["labels"]["search_status"], "untried")
        self.assertIsNone(cut["labels"][1]["labels"]["searches"])

    def test_graph_hash_and_grid(self):
        data = fixture()
        meta, tables = self.extract(data)
        data["report"]["phases"].reverse()
        data["report"]["route_trace"]["passes"].reverse()
        data["conflicts"]["passes"][0]["cells"].reverse()
        data["conflicts"]["passes"].reverse()
        self.assertEqual(self.extract(data), (meta, tables))
        other, _ = self.extract(fixture(pitch=200))
        self.assertNotEqual(meta["graph_sha256"], other["graph_sha256"])
        data["report"]["grid_um"] = 200
        with self.assertRaisesRegex(ValueError, "grid"):
            self.extract(data)

    def test_replay_limits(self):
        data = fixture()
        meta, _ = self.extract(data)
        record = data["conflicts"]
        record["last_pass"] = 4097
        record["truncated"] = True
        record["passes"] = [{"pass": n, "status": "complete", "cells": []} for n in range(1, 4097)]
        cells = [[0, n % 256, n // 256, 0, "track", 1] for n in range(65536)]
        record["passes"][-1].update(status="truncated", cells=cells)
        frames, edges = at.graph(record, meta)
        self.assertEqual(len(frames), 4097)
        self.assertEqual(len(edges[4096, 0]), 65536)
        self.assertTrue(frames[4094]["complete"])
        self.assertFalse(frames[4095]["complete"])
        self.assertFalse(frames[4096]["complete"])
        cells.append([1, 0, 0, 0, "via", 1])
        with self.assertRaisesRegex(ValueError, "cell limit"):
            at.graph(record, meta)
        record["passes"].append({"pass": 4097})
        with self.assertRaisesRegex(ValueError, "pass limits"):
            at.graph(record, meta)

    def test_reject_ambiguous_joins_and_leaks(self):
        for change in (
            lambda t: t.update(fingerprint="2"),
            lambda t: t["grid"].update(expansions=1),
            lambda t: t["passes"][0].update(net_complete=True),
            lambda t: t["passes"][0]["waves"][0]["actions"][0].update(labels={}),
            lambda t: t["passes"][0]["waves"][0].update(wide_index=2),
            lambda t: t["passes"][0]["order"].append(1),
            lambda t: t["passes"][0]["waves"][0]["actions"].reverse(),
            lambda t: t["passes"][0].update(pressure=True),
            lambda t: t["detail"].update(fingerprint="2"),
            lambda t: t["detail"].update(wave=2),
            lambda t: t["detail"]["searches"][0].update(net=2),
            lambda t: t["detail"]["searches"][0].update(expansions=8),
            lambda t: t["detail"]["searches"][0].update(window=[0, 0, 512, 512]),
        ):
            data = fixture()
            change(data["report"]["route_trace"])
            with self.assertRaises(ValueError):
                self.extract(data)
        for change in (lambda d: d.update(session=b"other"), lambda d: d.update(board=b"other"),
                       lambda d: d["report"].update(stopped_early=True),
                       lambda d: d["report"].update(verifier_violations=[{}]),
                       lambda d: d["report"]["phases"].append(d["report"]["phases"][0]),
                       lambda d: d["conflicts"].update(last_pass=3),
                       lambda d: d["conflicts"]["passes"][0]["cells"][0].__setitem__(0, 2)):
            data = fixture()
            change(data)
            with self.assertRaises(ValueError):
                self.extract(data)
        with self.assertRaises(ValueError):
            at.read(b'{"x":1,"x":2}')

    def test_permissions_and_checks_are_bound_to_all_files(self):
        ledger = save(self.run_dir, fixture())
        for name, key, value in (("grants", "training", False), ("grants", "capture", False),
                                 ("grants", "revoked", True), ("grants", "family_sha256", "f" * 64),
                                 ("certificates", "revoked", True), ("certificates", "verified", 1),
                                 ("certificates", "drc_after_refill", False), ("certificates", "connectivity", False),
                                 ("certificates", "kicad", "unknown")):
            changed = copy.deepcopy(ledger)
            changed[name][0][key] = value
            with self.assertRaises(ValueError):
                at.extract(self.run_dir, changed)
        for name in ("grants", "certificates"):
            for rows in ([], ledger[name] * 2):
                with self.assertRaises(ValueError):
                    at.extract(self.run_dir, dict(ledger, **{name: rows}))
        for name in at.FILES.values():
            path = self.run_dir / name
            saved = path.read_bytes()
            path.write_bytes(saved + b" ")
            with self.assertRaisesRegex(ValueError, "certificate"):
                at.extract(self.run_dir, ledger)
            path.write_bytes(saved)

    def test_split_files_and_cli(self):
        ledger = dict(schema="kr.route-ledger.v1", grants=[], certificates=[])
        folders = []
        for i, family in enumerate((0, 0, 1, 2)):
            folder = self.root / str(i)
            record = save(folder, fixture(str(i).encode()), f"{i:064x}", f"{family:064x}")
            folders.append(folder)
            for key in ("grants", "certificates"):
                ledger[key].extend(record[key])
        path = self.root / "ledger.json"
        path.write_bytes(at.encode(ledger))
        out = self.root / "out"
        args = [*map(str, folders), "--output", str(out), "--ledger", str(path)]
        at.main(args)
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            at.main(args)
        second = self.root / "second"
        subprocess.run([sys.executable, str(ROOT / "tools/ai_route_trace.py"), *reversed(folders),
                        "--ledger", path, "--output", second], check=True)
        self.assertEqual(files(out), files(second))
        manifest = json.loads((out / "manifest.json").read_bytes())
        self.assertCountEqual([r["split"] for r in manifest["runs"]], ["test", "test", "validation", "train"])
        for name, tab in manifest["tables"].items():
            contents = (out / (name + ".jsonl")).read_bytes()
            self.assertEqual(tab["sha256"], at.digest(contents))
            self.assertEqual(tab["rows"], len(contents.splitlines()))
        with self.assertRaisesRegex(ValueError, "Duplicate run"):
            at.export(folders * 2, ledger, out)
        cert = save(folders[-1], fixture(b"0", 200), f"{3:064x}", f"{2:064x}")
        ledger["certificates"][-1] = cert["certificates"][0]
        with self.assertRaisesRegex(ValueError, "two families"):
            at.export(folders, ledger, out)

    @unittest.skipUnless(os.environ.get("KR_ROUTER"), "CTest supplies the router.")
    def test_live_parity(self):
        folder = self.run_dir
        folder.mkdir()
        board = folder / "board.dsn"
        board.write_bytes((ROOT / "tests/fixtures/bypass/alternate.dsn").read_bytes())
        args = [os.environ["KR_ROUTER"], "--input", board, "--output", folder / "board.ses",
                "--report", folder / "report.json"]
        subprocess.run(args, capture_output=True, check=True)
        original = (folder / "board.ses").read_bytes()
        plain = at.read((folder / "report.json").read_bytes())
        self.assertNotIn("route_trace", plain)
        reference = None
        for threads in ("1", "4", "8"):
            subprocess.run([*args, "--profile-nets", "--conflict-replay", folder / "conflicts.json",
                            "--threads", threads, "--record-wave", folder / "wave.hrwave"],
                           capture_output=True, check=True)
            out = self.root / threads
            at.export([folder], certify(folder), out)
            self.assertEqual(original, (folder / "board.ses").read_bytes())
            self.assertEqual(at.read((out / "runs.jsonl").read_bytes())["labels"]["expansions"], plain["expansions"])
            if reference is None:
                reference = files(out)
            self.assertEqual(reference, files(out))
        subprocess.run([*args, "--profile-nets", "--conflict-replay", folder / "conflicts.json",
                        "--no-wide-batch"], capture_output=True, check=True)
        _, tables = at.extract(folder, certify(folder))
        self.assertTrue(all(row["labels"]["searches"] is None for row in tables["labels"]))


if __name__ == "__main__":
    unittest.main()
