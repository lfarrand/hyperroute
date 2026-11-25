"""Exercise the step 18 policy decision with the determinism producer's report format."""
from contextlib import redirect_stdout
import copy
import hashlib
import io
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import check_reserve as score
from ci_regression import FULL_BASELINES as LIVE_FULL_BASELINES


class ReserveGate(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        capture = self.root / "capture"
        capture.mkdir()
        ses = capture / "video.ses"
        ses.write_bytes(b"(session video)")
        dsn = capture / "video.dsn"
        dsn.write_bytes(b"(pcb video)")
        executable = "1" * 64
        (self.root / "router-sha256.txt").write_text(executable)
        counters = dict(expansions=27, searches=4, connections_routed=3)
        self.board = dict(router=dict(counters, workers=2, stopped_early=False), score=dict(routed=3),
                          class_width_issues=[], off_board=dict(router_agrees=True), timed_out=False, router_exit=2)
        summary = dict(counters, sha256=score.digest(ses))
        runs = {label: dict(summary, workers=count, stopped_early=False, router_exit=2)
                for label, count in (("scored", 8), ("1t", 1), ("8t-a", 8), ("8t-b", 8))}
        row = dict(summary, board="video", ok=True, original_workers=2, max_scratch_mb=8192,
                   supplementary_score=dict(routed=3), supplementary_new_violations=[], project_args=[],
                   dsn_sha256=score.digest(dsn), runs=runs)
        self.data = dict(rows=[row], failures=[], executable_sha256=executable, router_head=score.TRIAL)

    def failures(self, data, targets=True):
        return score.determinism_failures(data, {"video": self.board}, self.root, targets=targets)

    def test_preserves_capped_original_and_requires_actual_eight_workers(self):
        self.assertEqual([], self.failures(self.data))
        for key, value in (("workers", 2), ("expansions", 28), ("searches", 3),
                           ("connections_routed", 4), ("sha256", "3" * 64),
                           ("stopped_early", True), ("router_exit", None)):
            with self.subTest(key=key):
                changed = copy.deepcopy(self.data)
                changed["rows"][0]["runs"]["8t-b"][key] = value
                self.assertTrue(self.failures(changed))
        changed = copy.deepcopy(self.data)
        changed["rows"][0]["supplementary_score"]["routed"] = 2
        self.assertTrue(self.failures(changed))

    def test_determinism_summary_must_pass_and_match_scored_session_and_work(self):
        for targets in (True, False):
            changed = copy.deepcopy(self.data)
            changed["failures"].append("SES differs")
            self.assertIn("SES differs", self.failures(changed, targets))
            for key, value in (("ok", False), ("sha256", "f" * 64), ("expansions", 26)):
                changed = copy.deepcopy(self.data)
                changed["rows"][0][key] = value
                self.assertTrue(self.failures(changed, targets))
        for key, value in (("dsn_sha256", "f" * 64), ("original_workers", 1), ("project_args", ["--different"])):
            changed = copy.deepcopy(self.data)
            changed["rows"][0][key] = value
            with self.assertRaises(ValueError):
                self.failures(changed)
        with self.assertRaises(ValueError):
            self.failures(dict(self.data, rows=self.data["rows"] * 2))

    def test_rules_and_non_target_session_drift(self):
        changed = copy.deepcopy(self.board)
        changed["router"]["connections_routed"] -= 1
        changed["class_width_issues"] = ["width"]
        changed["off_board"]["router_agrees"] = False
        self.assertEqual(len(score.qualification_failures("StickHub", self.board, changed, False)), 4)
        self.assertEqual(score.qualification_failures("video", self.board, self.board, False), [])
        self.assertTrue(score.complete_run(self.board))
        for row in (dict(self.board, timed_out=True), dict(self.board, router_exit=None),
                    dict(self.board, router=dict(self.board["router"], stopped_early=True))):
            self.assertFalse(score.complete_run(row))

    def test_strict_cli_writes_failure_result_before_returning_nonzero(self):
        args = ["control", "reserve", "explained"]
        rejected = dict(passed=False, blocking_failures=["video: SES differs"])
        with patch.object(score, "evaluate", return_value=rejected):
            for suffix, code in (([], 0), (["--require-pass"], 1)):
                stream = io.StringIO()
                with redirect_stdout(stream):
                    self.assertEqual(score.main(args + suffix), code)
                self.assertEqual(json.loads(stream.getvalue()), rejected)
        with patch.object(score, "evaluate", side_effect=FileNotFoundError("target receipt")):
            stream = io.StringIO()
            with redirect_stdout(stream):
                self.assertEqual(score.main(args), 1)
            self.assertFalse(json.loads(stream.getvalue())["passed"])

    def test_filed_primary_and_supplement_archives_reproduce_exact_strict_rejection(self):
        primary_meta = json.loads((score.HERE / "step18-primary.json").read_text(encoding="utf-8"))
        supp_meta = json.loads((score.HERE / "step18-supplement.json").read_text(encoding="utf-8"))
        expected_result_path = score.HERE / supp_meta["result_file"]["path"]
        expected_bytes = expected_result_path.read_text(encoding="utf-8").encode("utf-8")
        self.assertEqual(len(expected_bytes), supp_meta["result_file"]["size_in_bytes"])
        self.assertEqual(hashlib.sha256(expected_bytes).hexdigest(), supp_meta["result_file"]["sha256"])

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            arms = root / "arms"
            for entry in primary_meta["artifacts"]:
                archive = score.HERE / "step18-primary" / (entry["name"] + ".zip")
                self.assertEqual(archive.stat().st_size, entry["size_in_bytes"])
                self.assertEqual("sha256:" + score.digest(archive), entry["digest"])
                arm_name = entry["name"].removeprefix("step18-")
                with zipfile.ZipFile(archive) as zf:
                    zf.extractall(arms / arm_name)

            supp_root = root / "supp"
            for entry in supp_meta["artifacts"]:
                rel = entry["archived_path"]
                if rel is None:
                    continue
                archive = score.HERE / rel
                self.assertEqual(archive.stat().st_size, entry["size_in_bytes"])
                self.assertEqual("sha256:" + score.digest(archive), entry["digest"])
                with zipfile.ZipFile(archive) as zf:
                    zf.extractall(supp_root / entry["name"])

            for arm in ("control", "reserve"):
                folder = arms / arm
                rec_dir = supp_root / f"recovered-{arm}"
                old = {r["board"]: r for r in json.loads((folder / "rules.json").read_text(encoding="utf-8"))}
                rec = {r["board"]: r for r in json.loads((rec_dir / "recovered-rules.json").read_text(encoding="utf-8"))}
                self.assertEqual(old.keys(), rec.keys())
                for name, row in rec.items():
                    ref = old[name]
                    for key in ("score", "new_violations", "class_width_issues", "off_board", "router_exit"):
                        self.assertEqual(row[key], ref[key])
                    for key in (*score.WORK_FIELDS, "connections", "unrouted_details"):
                        self.assertEqual(row["router"][key], ref["router"][key])
                shutil.copytree(rec_dir / "gate-rules", folder / "gate-rules")

            reserve = arms / "reserve"
            exe_sha = supp_meta["executable"]["binary_sha256"]
            (reserve / "router-sha256.txt").write_text(exe_sha + "\n", encoding="utf-8")
            baseline = {r["board"]: r for r in json.loads((reserve / "bench.json").read_text(encoding="utf-8"))}
            rows = []
            for name in ("kit-dev-coldfire-xilinx_5213", "video"):
                raw = supp_root / f"target-{name}"
                block = json.loads((raw / "target.json").read_text(encoding="utf-8"))
                self.assertEqual(block["executable_sha256"], exe_sha)
                self.assertEqual(block["router_head"], score.TRIAL)
                self.assertEqual(block["failures"], [])
                for ext in (".dsn", ".ses"):
                    self.assertEqual(
                        score.digest(raw / "capture" / (name + ext)),
                        score.digest(reserve / "capture" / (name + ext)),
                    )
                for ext in (".kicad_pro", ".kicad_dru"):
                    sidecar = raw / "capture" / (name + ext)
                    if sidecar.is_file():
                        shutil.copy2(sidecar, reserve / "capture" / sidecar.name)
                fresh, = json.loads((raw / "scored.json").read_text(encoding="utf-8"))
                orig = baseline[name]
                for key in ("score", "new_violations", "class_width_issues", "off_board", "router_exit"):
                    self.assertEqual(fresh[key], orig[key])
                for key in (*score.WORK_FIELDS, "connections", "unrouted_details"):
                    self.assertEqual(fresh["router"][key], orig["router"][key])
                row = dict(block["row"], original_workers=orig["router"]["workers"])
                rows.append(row)
            (reserve / "determinism-targets.json").write_text(
                json.dumps(dict(rows=rows, failures=[], executable_sha256=exe_sha, router_head=score.TRIAL), indent=2)
                + "\n",
                encoding="utf-8",
            )

            coldfire = "kit-dev-coldfire-xilinx_5213"
            live_floor = dict(LIVE_FULL_BASELINES[coldfire], routed=527, kicad=518)
            stream = io.StringIO()
            with patch.dict(LIVE_FULL_BASELINES, {coldfire: live_floor}), redirect_stdout(stream):
                code = score.main([str(arms / "control"), str(reserve), str(arms / "reserve-explained"), "--require-pass"])
            self.assertEqual(code, 1)
            replayed_bytes = stream.getvalue().encode("utf-8")
            self.assertEqual(replayed_bytes, expected_bytes)
            parsed = json.loads(replayed_bytes.decode("utf-8"))
            self.assertFalse(parsed["passed"])
            self.assertEqual(parsed["determinism"]["failures"], [])
            self.assertEqual(parsed["target_determinism"]["failures"], [])
            self.assertEqual(parsed["blocking_failures"], supp_meta["classification"]["policy_blocking_failures"])


if __name__ == "__main__":
    unittest.main()
