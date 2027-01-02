#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline unit tests for tools/ai_layout_bench.py (Plan item 184, no KiCad required)."""
import ast
import io
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import ai_layout_bench as alb  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402


SYNTH_START_PCB = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "VIN")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
  (footprint "R_0603" (layer "F.Cu") (at 10 10)
    (property "Reference" "R1")
    (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net "VIN"))
    (pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net "GND"))
  )
  (footprint "R_0603" (layer "F.Cu") (at 20 10)
    (property "Reference" "R2")
    (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net "VIN"))
    (pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net "GND"))
  )
)
"""

SYNTH_PLACED_PCB = """(kicad_pcb (version 20260206) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "VIN")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
  (footprint "R_0603" (layer "F.Cu") (at 10 10)
    (property "Reference" "R1")
    (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net "VIN"))
    (pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net "GND"))
  )
  (footprint "R_0603" (layer "F.Cu") (at 20 10)
    (property "Reference" "R2")
    (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net "VIN"))
    (pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net "GND"))
  )
  (segment (start 9 10) (end 19 10) (width 0.25) (layer "F.Cu") (net "VIN") (uuid "00000000-0000-4000-8000-000000000001"))
  (via (at 11 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND") (uuid "00000000-0000-4000-8000-000000000002"))
  (zone (net "GND") (layer "B.Cu")
    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
  )
)
"""

SYNTH_PRO = json.dumps({
    "board": {
        "design_settings": {
            "rules": {
                "min_clearance": 0.2,
                "min_track_width": 0.15,
                "min_via_diameter": 0.6,
                "min_via_annular_width": 0.15,
            }
        }
    },
    "net_settings": {
        "classes": [{
            "name": "Default",
            "clearance": 0.2,
            "track_width": 0.2,
            "via_diameter": 0.6,
            "via_drill": 0.3,
        }]
    },
})

SYNTH_SCH = "(kicad_sch (version 20260206) (generator \"eeschema\"))\n"

ROUTER_STUB = """#!/usr/bin/env python3
import json
import os
import sys

args = sys.argv[1:]
if "--pcb-in" in args:
    pcb_in = args[args.index("--pcb-in") + 1]
    pcb_out = args[args.index("--pcb-out") + 1]
    report = args[args.index("--report") + 1]
    with open(pcb_in, encoding="utf-8") as f:
        text = f.read()
    routed_add = (
        '  (segment (start 9 10) (end 19 10) (width 0.25) (layer "F.Cu") (net "VIN") '
        '(uuid "11111111-1111-4111-8111-000000000001"))\\n'
        '  (segment (start 11 10) (end 21 10) (width 0.25) (layer "B.Cu") (net "GND") '
        '(uuid "11111111-1111-4111-8111-000000000002"))\\n'
        '  (via (at 11 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND") '
        '(uuid "11111111-1111-4111-8111-000000000003"))\\n'
        '  (via (at 21 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND") '
        '(uuid "11111111-1111-4111-8111-000000000004"))\\n'
    )
    idx = text.rfind(")")
    out_text = text[:idx] + routed_add + text[idx:]
    with open(pcb_out, "w", encoding="utf-8", newline="\\n") as f:
        f.write(out_text)
    with open(report, "w", encoding="utf-8") as f:
        json.dump({
            "schema_version": 1,
            "verdict": "converged",
            "expansion_budget": 100000,
            "rounds": [{"round": 1, "connections": 2, "connections_routed": 2, "expansions": 420}],
        }, f)
    sys.exit(0)

if "--input" in args:
    ses_out = args[args.index("--output") + 1]
    report = args[args.index("--report") + 1]
    ses_text = \"\"\"(session "board.ses"
  (base_design "board.dsn")
  (placement
    (resolution um 10)
  )
  (routes
    (resolution um 10)
    (library_out
      (padstack "Via[0-1]_600:300_um"
        (shape (circle F.Cu 6000))
        (shape (circle B.Cu 6000))
        (attach off)
      )
    )
    (network_out
      (net VIN
        (wire (path F.Cu 2500 90000 -100000 190000 -100000))
      )
      (net GND
        (via "Via[0-1]_600:300_um" 110000 -100000)
        (wire (path B.Cu 2500 110000 -100000 210000 -100000))
      )
    )
  )
)
\"\"\"
    with open(ses_out, "w", encoding="utf-8", newline="\\n") as f:
        f.write(ses_text)
    with open(report, "w", encoding="utf-8") as f:
        json.dump({
            "connections": 2,
            "connections_routed": 2,
            "expansion_budget": 50000,
            "work": {"expansions": 310},
        }, f)
    sys.exit(0)

sys.stderr.write("unexpected router args\\n")
sys.exit(64)
"""

KICAD_CLI_STUB = """#!/usr/bin/env python3
import json
import os
import sys

args = sys.argv[1:]
if args == ["--version"]:
    print("10.0.9")
    sys.exit(0)

if args[:2] == ["pcb", "drc"]:
    out_path = args[args.index("--output") + 1]
    board_path = args[-1]
    severity_all = "--severity-all" in args
    schematic_parity = "--schematic-parity" in args
    refill = "--refill-zones" in args
    save_board = "--save-board" in args

    with open(board_path, encoding="utf-8") as f:
        text = f.read()

    if refill and save_board and "(zone " in text and "(filled_polygon" not in text:
        text = text.replace(
            '(polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))',
            '(polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29))) '
            '(filled_polygon (layer "B.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))',
        )
        with open(board_path, "w", encoding="utf-8", newline="\\n") as f:
            f.write(text)

    violations = [
        {
            "type": "courtyard_overlap",
            "severity": "error",
            "description": "Pre-existing baseline finding",
            "items": [{"uuid": "base-u1", "description": "R1"}],
        }
    ]
    if severity_all:
        violations.extend([
            {
                "type": "lib_footprint_mismatch",
                "severity": "warning",
                "description": "Library link unavailable",
                "items": [{"uuid": "warn-u1", "description": "R1"}],
            },
            {
                "type": "silk_over_copper",
                "severity": "warning",
                "description": "Silkscreen near pad",
                "items": [{"uuid": "warn-u2", "description": "R2"}],
            },
        ])
    payload = {
        "violations": violations,
        "unconnected_items": [],
        "schematic_parity": [],
    }
    if schematic_parity:
        sch = os.path.splitext(board_path)[0] + ".kicad_sch"
        if not os.path.isfile(sch):
            sys.stderr.write("missing companion schematic\\n")
            sys.exit(2)
        payload["schematic_parity"] = []
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(payload, f)
    sys.exit(0)

sys.stderr.write("unsupported kicad-cli args\\n")
sys.exit(2)
"""

REFEREE_STUB = """#!/usr/bin/env python3
import json
import os
import sys

assert "--finished" in sys.argv, "referee requires --finished"
board = sys.argv[sys.argv.index("--finished") + 1]
assert os.path.isfile(board), "board must exist"
print(json.dumps({"verdict": "PASS", "checked_board": os.path.basename(board)}))
sys.exit(0)
"""

SAME_RULES_JSON_STUB = """#!/usr/bin/env python3
import json
import sys

print(json.dumps({
    "raw_violations": 3,
    "filtered_violations": 0,
    "excluded_categories": ["lib_footprint_mismatch", "silk_over_copper"],
    "unconnected": 0,
}))
sys.exit(0)
"""

SAME_RULES_TEXT_STUB = """#!/usr/bin/env python3
import sys

print("raw violations: 3\\nfiltered violations: 0\\nunconnected: 0")
sys.exit(0)
"""

SCORE_JSON_STUB = """#!/usr/bin/env python3
import json
import sys

print(json.dumps({"track_mm": 20.0, "vias": 2, "tracks": 2}))
sys.exit(0)
"""

SCORE_TEXT_STUB = """#!/usr/bin/env python3
import sys

print("total track length: 20.0 mm\\nvias: 2")
sys.exit(0)
"""


def _write_exec(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    st = os.stat(path)
    os.chmod(path, st.st_mode | stat.S_IEXEC)


def _git_init_and_commit(repo_dir):
    env = dict(
        os.environ,
        GIT_AUTHOR_NAME="Test User",
        GIT_AUTHOR_EMAIL="test@example.com",
        GIT_COMMITTER_NAME="Test User",
        GIT_COMMITTER_EMAIL="test@example.com",
    )
    for cmd in (
        ["git", "-C", repo_dir, "init"],
        ["git", "-C", repo_dir, "add", "-A"],
        ["git", "-C", repo_dir, "commit", "-m", "initial fixture"],
    ):
        proc = rt.run_hidden(cmd, env=env, capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            raise AssertionError(f"git command failed: {cmd}: {proc.stderr}")


def _build_synthetic_checkout(root, *, git_init=True, text_judges=False, omit_judge=None):
    # buck suite: unplaced start kit (with .kicad_sch) + 1 placed board (with .kicad_sch)
    _write_exec(os.path.join(root, "buck", "start", "buck.kicad_pcb"), SYNTH_START_PCB)
    _write_exec(os.path.join(root, "buck", "start", "buck.kicad_pro"), SYNTH_PRO)
    _write_exec(os.path.join(root, "buck", "start", "buck.kicad_sch"), SYNTH_SCH)
    _write_exec(os.path.join(root, "buck", "start", "design.json"), '{"name":"buck"}\n')
    if omit_judge != "referee":
        _write_exec(os.path.join(root, "buck", "start", "judge", "referee.py"), REFEREE_STUB)
    if omit_judge != "same_rules_drc":
        _write_exec(
            os.path.join(root, "buck", "start", "judge", "same_rules_drc.py"),
            SAME_RULES_TEXT_STUB if text_judges else SAME_RULES_JSON_STUB,
        )
    _write_exec(os.path.join(root, "buck", "start", "judge", "test_rules.json"), '{"min_clearance": 0.2}\n')
    _write_exec(os.path.join(root, "buck", "boards", "run_alpha", "buck.kicad_pcb"), SYNTH_PLACED_PCB)
    _write_exec(os.path.join(root, "buck", "boards", "run_alpha", "buck.kicad_pro"), SYNTH_PRO)
    _write_exec(os.path.join(root, "buck", "boards", "run_alpha", "buck.kicad_sch"), SYNTH_SCH)

    # iox32 suite: holds shared score.py (matching upstream layout)
    _write_exec(os.path.join(root, "iox32", "start", "iox32.kicad_pcb"), SYNTH_START_PCB)
    _write_exec(os.path.join(root, "iox32", "start", "iox32.kicad_pro"), SYNTH_PRO)
    _write_exec(os.path.join(root, "iox32", "start", "iox32.kicad_sch"), SYNTH_SCH)
    _write_exec(os.path.join(root, "iox32", "start", "judge", "referee.py"), REFEREE_STUB)
    _write_exec(os.path.join(root, "iox32", "start", "judge", "same_rules_drc.py"), SAME_RULES_JSON_STUB)
    if omit_judge != "score":
        _write_exec(
            os.path.join(root, "iox32", "start", "judge", "score.py"),
            SCORE_TEXT_STUB if text_judges else SCORE_JSON_STUB,
        )

    # nvme suite: no companion .kicad_sch, stem nvme_bridge
    _write_exec(os.path.join(root, "nvme", "start", "nvme_bridge.kicad_pcb"), SYNTH_START_PCB)
    _write_exec(os.path.join(root, "nvme", "start", "nvme_bridge.kicad_pro"), SYNTH_PRO)
    _write_exec(os.path.join(root, "nvme", "start", "judge", "referee.py"), REFEREE_STUB)
    _write_exec(os.path.join(root, "nvme", "start", "judge", "same_rules_drc.py"), SAME_RULES_JSON_STUB)
    _write_exec(os.path.join(root, "nvme", "boards", "run_beta", "nvme_bridge.kicad_pcb"), SYNTH_PLACED_PCB)
    _write_exec(os.path.join(root, "nvme", "boards", "run_beta", "nvme_bridge.kicad_pro"), SYNTH_PRO)

    if git_init:
        _git_init_and_commit(root)


class AiLayoutBenchTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="hr-test-ai-bench-")
        self.checkout = os.path.join(self.tmp.name, "upstream")
        self.stubs = os.path.join(self.tmp.name, "stubs")
        self.router = os.path.join(self.stubs, "fake_hyperroute.py")
        self.kicad_cli = os.path.join(self.stubs, "fake_kicad_cli.py")
        _write_exec(self.router, ROUTER_STUB)
        _write_exec(self.kicad_cli, KICAD_CLI_STUB)

    def tearDown(self):
        self.tmp.cleanup()

    def _run_cli(self, argv):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = alb.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_both_tracks_end_to_end_isolated_and_immutable(self):
        _build_synthetic_checkout(self.checkout, git_init=True)
        before_snap = alb.snapshot_tree(self.checkout)
        work_dir = os.path.join(self.tmp.name, "scratch")
        out_json = os.path.join(self.tmp.name, "results", "bench.json")

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--track", "all",
            "--router", self.router,
            "--work-dir", work_dir,
            "--out", out_json,
            "--threads", "4",
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertEqual(rc, 0, err)
        self.assertTrue(os.path.isfile(out_json))

        # Prove zero writes or modifications occurred inside --checkout.
        after_snap = alb.snapshot_tree(self.checkout)
        self.assertEqual(before_snap, after_snap)

        with open(out_json, encoding="utf-8") as f:
            data = json.load(f)

        self.assertEqual(data["schema_version"], 1)
        self.assertEqual(data["kicad_version"], "10.0.9")
        self.assertEqual(data["threads"], 4)
        self.assertTrue(data["checkout"]["is_git"])
        self.assertRegex(data["checkout"]["commit_sha"], r"^[0-9a-f]{40}$")
        self.assertFalse(data["checkout"]["dirty"])
        self.assertTrue(data["checkout"]["pinned"])
        self.assertFalse(data["checkout"]["allow_unpinned"])
        self.assertTrue(data["checkout"]["immutable_verified"])
        self.assertEqual(data["checkout"]["checkout_mutations"], [])

        # Input SHA-256 provenance map is deterministic and non-empty.
        hashes = data["checkout"]["input_sha256"]
        self.assertEqual(list(hashes.keys()), sorted(hashes.keys()))
        self.assertIn("buck/start/buck.kicad_pcb", hashes)
        self.assertIn("buck/start/buck.kicad_sch", hashes)
        self.assertIn("buck/start/design.json", hashes)
        self.assertIn("buck/start/judge/referee.py", hashes)
        self.assertIn("buck/start/judge/test_rules.json", hashes)
        self.assertIn("iox32/start/judge/score.py", hashes)

        # 3 place-route-pour runs (buck, iox32, nvme) + 2 route-only runs (buck/run_alpha, nvme/run_beta).
        self.assertEqual(data["summary"]["total_runs"], 5)
        self.assertTrue(data["summary"]["all_passed"])
        by_id = {(r["track"], r["id"]): r for r in data["runs"]}
        self.assertIn(("place-route-pour", "buck/start"), by_id)
        self.assertIn(("place-route-pour", "iox32/start"), by_id)
        self.assertIn(("place-route-pour", "nvme/start"), by_id)
        self.assertIn(("route-only", "buck/run_alpha"), by_id)
        self.assertIn(("route-only", "nvme/run_beta"), by_id)

        # Verify place-route-pour buck run details: schematic parity, raw vs filtered DRC, copper stats, hashes.
        buck_prp = by_id[("place-route-pour", "buck/start")]
        self.assertEqual(buck_prp["router"]["expansions"], 420)
        self.assertEqual(buck_prp["router"]["expansion_budget"], 100000)
        self.assertEqual(buck_prp["copper"]["vias"], 2)
        self.assertEqual(buck_prp["copper"]["track_mm"], 20.0)
        self.assertEqual(buck_prp["drc"]["new_violations_by_identity"]["count"], 0)
        self.assertEqual(buck_prp["drc"]["raw_all_severities"]["violations"], 3)
        self.assertEqual(buck_prp["drc"]["raw_all_severities"]["violation_types"], {
            "courtyard_overlap": 1,
            "lib_footprint_mismatch": 1,
            "silk_over_copper": 1,
        })
        self.assertEqual(buck_prp["judges"]["same_rules_drc"]["filtered_violations"], 0)
        self.assertEqual(buck_prp["judges"]["same_rules_drc"]["raw_violations"], 3)
        self.assertEqual(buck_prp["judges"]["same_rules_drc"]["excluded_categories"],
                         ["lib_footprint_mismatch", "silk_over_copper"])
        self.assertTrue(buck_prp["drc"]["schematic_parity"]["present"])
        self.assertTrue(buck_prp["drc"]["schematic_parity"]["ran"])
        self.assertEqual(buck_prp["drc"]["schematic_parity"]["schematic_parity_count"], 0)
        self.assertRegex(buck_prp["input_board_sha256"], r"^[0-9a-f]{64}$")
        self.assertRegex(buck_prp["output_board_sha256"], r"^[0-9a-f]{64}$")
        self.assertNotEqual(buck_prp["input_board_sha256"], buck_prp["output_board_sha256"])

        # Verify route-only nvme run details: stripped tracks/vias, no .kicad_sch so parity skipped, zones refilled.
        nvme_ro = by_id[("route-only", "nvme/run_beta")]
        self.assertEqual(nvme_ro["stripped_input_copper"]["tracks"], 1)
        self.assertEqual(nvme_ro["stripped_input_copper"]["vias"], 1)
        self.assertEqual(nvme_ro["router"]["expansions"], 310)
        self.assertEqual(nvme_ro["copper"]["vias"], 1)
        self.assertEqual(nvme_ro["copper"]["track_mm"], 20.0)
        self.assertFalse(nvme_ro["drc"]["schematic_parity"]["present"])
        self.assertFalse(nvme_ro["drc"]["schematic_parity"]["ran"])
        stages = [s["stage"] for s in nvme_ro["stage_commands"]]
        self.assertIn("route_only", stages)
        self.assertIn("refill_and_drc", stages)
        self.assertNotIn("schematic_parity_drc", stages)

        # Ensure raw temporary directory paths do not leak into serialized stage commands.
        serialized = open(out_json, encoding="utf-8").read()
        self.assertNotIn(self.tmp.name, serialized)
        self.assertIn("<work>/", serialized)
        self.assertIn("<checkout>/", serialized)

    def test_a_list_that_kicad_cut_short_gives_no_open_count(self):
        report = os.path.join(self.tmp.name, "drc.json")
        for listed, count in ((498, 498), (499, None)):
            def run_hidden(cmd, **kwargs):
                with open(report, "w", encoding="utf-8") as f:
                    json.dump({"unconnected_items": [{}] * listed}, f)
                return subprocess.CompletedProcess(cmd, 0, "", "")

            with mock.patch.object(alb.rt, "run_hidden", run_hidden):
                self.assertEqual(alb._run_drc_json(self.kicad_cli, "b.kicad_pcb", report)["unconnected"], count)

    def test_board_filter_temp_workdir_stdout_and_text_judge_parsers(self):
        _build_synthetic_checkout(self.checkout, git_init=True, text_judges=True)
        rc, out, err = self._run_cli([
            "--checkout", self.checkout,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertEqual(rc, 0, err)
        data = json.loads(out)
        self.assertEqual(data["summary"]["total_runs"], 1)
        run = data["runs"][0]
        self.assertEqual(run["id"], "buck/start")
        self.assertEqual(run["judges"]["same_rules_drc"]["filtered_violations"], 0)
        self.assertEqual(run["judges"]["same_rules_drc"]["raw_violations"], 3)
        self.assertEqual(run["judges"]["same_rules_drc"]["unconnected"], 0)
        self.assertEqual(run["judges"]["score"]["track_mm"], 20.0)
        self.assertEqual(run["judges"]["score"]["vias"], 2)

    def test_refuses_missing_checkout(self):
        rc, _, err = self._run_cli([
            "--checkout", os.path.join(self.tmp.name, "does-not-exist"),
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("does not exist", err)

    def test_refuses_missing_judge_scripts(self):
        for missing in ("referee", "same_rules_drc", "score"):
            with self.subTest(missing=missing):
                cdir = os.path.join(self.tmp.name, f"missing_{missing}")
                _build_synthetic_checkout(cdir, git_init=True, omit_judge=missing)
                rc, _, err = self._run_cli([
                    "--checkout", cdir,
                    "--track", "place-route-pour",
                    "--boards", "buck",
                    "--router", self.router,
                    "--kicad-cli", self.kicad_cli,
                ])
                self.assertNotEqual(rc, 0)
                self.assertIn(missing, err)

    def test_refuses_non_git_checkout_without_allow_unpinned_and_accepts_with_flag(self):
        _build_synthetic_checkout(self.checkout, git_init=False)
        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("not a Git repository", err)

        rc_ok, out, err_ok = self._run_cli([
            "--checkout", self.checkout,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
            "--allow-unpinned",
        ])
        self.assertEqual(rc_ok, 0, err_ok)
        data = json.loads(out)
        self.assertFalse(data["checkout"]["is_git"])
        self.assertIsNone(data["checkout"]["commit_sha"])
        self.assertFalse(data["checkout"]["pinned"])
        self.assertTrue(data["checkout"]["allow_unpinned"])

    def test_refuses_dirty_git_checkout_without_allow_unpinned_and_accepts_with_flag(self):
        _build_synthetic_checkout(self.checkout, git_init=True)
        with open(os.path.join(self.checkout, "dirty.txt"), "w", encoding="utf-8") as f:
            f.write("untracked\n")

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("dirty", err)

        rc_ok, out, err_ok = self._run_cli([
            "--checkout", self.checkout,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
            "--allow-unpinned",
        ])
        self.assertEqual(rc_ok, 0, err_ok)
        data = json.loads(out)
        self.assertTrue(data["checkout"]["is_git"])
        self.assertTrue(data["checkout"]["dirty"])
        self.assertFalse(data["checkout"]["pinned"])
        self.assertTrue(data["checkout"]["allow_unpinned"])

    def test_refuses_workdir_or_out_inside_checkout_and_bad_options(self):
        _build_synthetic_checkout(self.checkout, git_init=True)

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--work-dir", os.path.join(self.checkout, "scratch"),
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("--work-dir must be outside --checkout", err)

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--out", os.path.join(self.checkout, "result.json"),
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("--out must be outside --checkout", err)

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--threads", "0",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("--threads must be >= 1", err)

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--boards", "nonexistent_board",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("no matching boards", err)

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--boards", "buck",
            "--router", os.path.join(self.tmp.name, "missing_router"),
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("router binary not found", err)

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", os.path.join(self.tmp.name, "missing_kicad_cli"),
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("kicad-cli is not available", err)

    def test_detects_post_run_checkout_mutation(self):
        _build_synthetic_checkout(self.checkout, git_init=True)
        # Replace referee.py with one that mutates a file inside --checkout, then commit.
        mutating_ref = (
            "#!/usr/bin/env python3\n"
            "import os, sys\n"
            f"p = os.path.join({self.checkout!r}, 'leaked.tmp')\n"
            "open(p, 'w').write('mutated')\n"
            "sys.exit(0)\n"
        )
        _write_exec(os.path.join(self.checkout, "buck", "start", "judge", "referee.py"), mutating_ref)
        env = dict(
            os.environ,
            GIT_AUTHOR_NAME="Test User",
            GIT_AUTHOR_EMAIL="test@example.com",
            GIT_COMMITTER_NAME="Test User",
            GIT_COMMITTER_EMAIL="test@example.com",
        )
        rt.run_hidden(["git", "-C", self.checkout, "add", "-A"], env=env, check=True, capture_output=True)
        rt.run_hidden(["git", "-C", self.checkout, "commit", "-m", "mutating referee"],
                      env=env, check=True, capture_output=True)

        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("checkout was mutated", err)

    def test_helpers_and_failure_branches(self):
        self.assertEqual(
            alb.diff_snapshots({"a": "1", "b": "2"}, {"b": "3", "c": "4"}),
            [
                {"path": "c", "change": "added"},
                {"path": "a", "change": "deleted"},
                {"path": "b", "change": "modified"},
            ],
        )
        self.assertEqual(alb._extract_router_metrics(None)["expansions"], None)
        self.assertEqual(alb._try_parse_json("prefix log\n{\"vias\": 3}\n"), {"vias": 3})
        self.assertIsNone(alb._try_parse_json("prefix\n{broken json}\n"))
        self.assertIsNone(alb._try_parse_json("not json"))
        self.assertIsNone(alb._try_parse_json(""))
        self.assertIsNone(alb._extract_int_match("nothing here", [r"vias:\s*(\d+)"]))
        self.assertIsNone(alb._extract_float_match("nothing here", [r"length:\s*([0-9.]+)"]))
        self.assertEqual(alb._cmd_prefix("hyperroute"), ["hyperroute"])
        self.assertIsNone(alb._pick_pcb(os.path.join(self.tmp.name, "no_such_dir"), "buck"))
        alt_dir = os.path.join(self.tmp.name, "alt_board")
        _write_exec(os.path.join(alt_dir, "custom_name.kicad_pcb"), SYNTH_START_PCB)
        self.assertTrue(alb._pick_pcb(alt_dir, "buck").endswith("custom_name.kicad_pcb"))
        _write_exec(os.path.join(alt_dir, "second.kicad_pcb"), SYNTH_START_PCB)
        self.assertIsNone(alb._pick_pcb(alt_dir, "buck"))

        # Git repository with no commits yet must be refused for missing HEAD SHA.
        unborn = os.path.join(self.tmp.name, "unborn_git")
        _build_synthetic_checkout(unborn, git_init=False)
        rt.run_hidden(["git", "-C", unborn, "init"], check=True, capture_output=True)
        rc, _, err = self._run_cli([
            "--checkout", unborn,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("HEAD commit SHA", err)

        # Non-zero kicad-cli --version returns None.
        bad_ver = os.path.join(self.stubs, "bad_ver_kicad.py")
        _write_exec(bad_ver, "#!/usr/bin/env python3\nimport sys\nsys.exit(1)\n")
        self.assertIsNone(alb.detect_kicad_version(bad_ver))

        # Schematic-parity findings populate schematic_parity_types, and non-dir entries in boards/ are skipped.
        _build_synthetic_checkout(self.checkout, git_init=True)
        _write_exec(os.path.join(self.checkout, "buck", "boards", "README.txt"), "note\n")
        parity_cli = os.path.join(self.stubs, "parity_kicad.py")
        _write_exec(
            parity_cli,
            KICAD_CLI_STUB.replace(
                'payload["schematic_parity"] = []',
                'payload["schematic_parity"] = [{"type": "extra_footprint", "description": "U99"}]',
            ),
        )
        rc, out, err = self._run_cli([
            "--checkout", self.checkout,
            "--track", "route-only",
            "--boards", "buck",
            "--allow-unpinned",
            "--router", self.router,
            "--kicad-cli", parity_cli,
        ])
        self.assertEqual(rc, 0, err)
        pdata = json.loads(out)
        sp = pdata["runs"][0]["drc"]["schematic_parity"]
        self.assertEqual(sp["schematic_parity_count"], 1)
        self.assertEqual(sp["schematic_parity_types"], {"extra_footprint": 1})

        # Empty checkout without suites must fail.
        empty_dir = os.path.join(self.tmp.name, "empty_repo")
        os.makedirs(empty_dir)
        rc, _, err = self._run_cli([
            "--checkout", empty_dir,
            "--allow-unpinned",
            "--router", self.router,
            "--kicad-cli", self.kicad_cli,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("none of the expected suite folders", err)

        # Failing router (writes no output) and failing kicad-cli DRC must raise clear errors.
        noop_router = os.path.join(self.stubs, "noop_router.py")
        _write_exec(noop_router, "#!/usr/bin/env python3\nimport sys\nsys.exit(1)\n")
        for track in ("place-route-pour", "route-only"):
            rc, _, err = self._run_cli([
                "--checkout", self.checkout,
                "--track", track,
                "--boards", "buck",
                "--allow-unpinned",
                "--router", noop_router,
                "--kicad-cli", self.kicad_cli,
            ])
            self.assertNotEqual(rc, 0)
            self.assertIn("router did not write", err)

        bad_kicad = os.path.join(self.stubs, "bad_kicad_cli.py")
        _write_exec(
            bad_kicad,
            "#!/usr/bin/env python3\nimport sys\n"
            "if sys.argv[1:] == ['--version']: print('10.0.9'); sys.exit(0)\n"
            "sys.stderr.write('boom\\n'); sys.exit(5)\n",
        )
        rc, _, err = self._run_cli([
            "--checkout", self.checkout,
            "--track", "place-route-pour",
            "--boards", "buck",
            "--allow-unpinned",
            "--router", self.router,
            "--kicad-cli", bad_kicad,
        ])
        self.assertNotEqual(rc, 0)
        self.assertIn("kicad-cli pcb drc failed", err)

        # Running as a CLI script returns non-zero cleanly on missing checkout.
        proc = rt.run_hidden(
            [sys.executable, os.path.join(TOOLS, "ai_layout_bench.py"),
             "--checkout", os.path.join(self.tmp.name, "missing_cli")],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)

    def test_adapter_has_no_pcbnew_imports(self):
        adapter_path = os.path.join(TOOLS, "ai_layout_bench.py")
        with open(adapter_path, encoding="utf-8") as f:
            tree = ast.parse(f.read(), filename=adapter_path)
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                self.assertNotIn("pcbnew", [a.name.split(".")[0] for a in node.names])
            elif isinstance(node, ast.ImportFrom):
                self.assertNotEqual((node.module or "").split(".")[0], "pcbnew")


class SameRulesDrcAssessmentTests(unittest.TestCase):
    """Simulated external judge tests for Plan item 1095 (strict DRC count assessment)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="hr-test-item1095-")
        self.checkout = os.path.join(self.tmp.name, "upstream")
        self.stubs = os.path.join(self.tmp.name, "stubs")
        self.router = os.path.join(self.stubs, "fake_hyperroute.py")
        self.kicad_cli = os.path.join(self.stubs, "fake_kicad_cli.py")
        _write_exec(self.router, ROUTER_STUB)
        _write_exec(self.kicad_cli, KICAD_CLI_STUB)

    def tearDown(self):
        self.tmp.cleanup()

    def _run_cli(self, argv):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = alb.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def _make_run_record(self, *, referee_passed=True, new_drc=0, same_rules=None):
        if same_rules is None:
            same_rules = alb.assess_same_rules_drc(
                0, json.dumps({"filtered_violations": 0, "unconnected": 0})
            )
        return {
            "judges": {
                "referee": {"passed": referee_passed},
                "same_rules_drc": same_rules,
            },
            "drc": {
                "new_violations_by_identity": {"count": new_drc},
            },
        }

    def test_json_clean_and_excluded_raw_findings_pass(self):
        cases = [
            (
                "clean_minimal",
                json.dumps({"filtered_violations": 0, "unconnected": 0}),
                "",
                None,
                None,
                [],
            ),
            (
                "clean_aliases_and_detail_lists",
                json.dumps({
                    "filtered_violations": 0,
                    "violations": [],
                    "open_connections": 0,
                    "unconnected_items": [],
                }),
                "",
                None,
                None,
                [],
            ),
            (
                "violations_alias_without_filtered_key",
                json.dumps({"violations": 0, "unconnected_count": 0}),
                "",
                None,
                None,
                [],
            ),
            (
                "excluded_raw_findings_pass",
                json.dumps({
                    "raw_violations": 5,
                    "excluded_violations": 5,
                    "filtered_violations": 0,
                    "excluded_categories": ["silk_over_copper", "lib_footprint_mismatch"],
                    "unconnected": 0,
                }),
                "",
                5,
                5,
                ["lib_footprint_mismatch", "silk_over_copper"],
            ),
            (
                "prefix_log_and_non_string_excluded_list",
                "Running KiCad same_rules_drc...\n" + json.dumps({
                    "raw_violations": 2,
                    "filtered_violations": 0,
                    "excluded_categories": ["silk_over_copper", 1],
                    "unconnected": 0,
                }),
                "[INFO] zone refill complete\n",
                2,
                None,
                ["silk_over_copper", 1],
            ),
            (
                "json_on_stderr_when_stdout_empty",
                "",
                json.dumps({"raw_violations": 3, "filtered_violations": 0, "unconnected": 0}),
                3,
                None,
                [],
            ),
        ]
        for name, stdout, stderr, exp_raw, exp_excl, exp_cats in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(0, stdout, stderr)
                self.assertTrue(res["passed"], res)
                self.assertTrue(res["assessed"], res)
                self.assertEqual(res["status"], "passed")
                self.assertIsNone(res["reason"])
                self.assertEqual(res["report_format"], "json")
                self.assertEqual(res["filtered_violations"], 0)
                self.assertEqual(res["unconnected"], 0)
                self.assertEqual(res["raw_violations"], exp_raw)
                self.assertEqual(res["excluded_violations"], exp_excl)
                self.assertEqual(res["excluded_categories"], exp_cats)
                self.assertEqual(res["raw_stdout"], stdout)
                self.assertEqual(res["raw_stderr"], stderr)

    def test_text_clean_and_excluded_raw_findings_pass(self):
        cases = [
            (
                "clean_basic",
                "filtered violations: 0\nunconnected: 0\n",
                None,
                None,
                [],
            ),
            (
                "excluded_raw_findings",
                (
                    "[INFO] same_rules_drc start\n"
                    "raw violations: 4\n"
                    "excluded violations: 4\n"
                    "excluded categories: silk_over_copper, lib_footprint_mismatch\n"
                    "filtered violations: 0\n"
                    "open connections: 0\n"
                ),
                4,
                4,
                ["lib_footprint_mismatch", "silk_over_copper"],
            ),
            (
                "equals_and_underscore_syntax",
                "raw_violations=2, filtered_violations=0, unconnected_items=0",
                2,
                None,
                [],
            ),
            (
                "bare_violations_at_line_start_and_after_delimiter",
                "Summary: violations: 0; unconnected: 0\n",
                None,
                None,
                [],
            ),
            (
                "raw_zero_and_filtered_zero",
                "raw violations: 0\nexcluded categories: none\nfiltered violations: 0\nunconnected: 0\n",
                0,
                None,
                [],
            ),
        ]
        for name, stdout, exp_raw, exp_excl, exp_cats in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(0, stdout)
                self.assertTrue(res["passed"], res)
                self.assertTrue(res["assessed"], res)
                self.assertEqual(res["status"], "passed")
                self.assertIsNone(res["reason"])
                self.assertEqual(res["report_format"], "text")
                self.assertEqual(res["filtered_violations"], 0)
                self.assertEqual(res["unconnected"], 0)
                self.assertEqual(res["raw_violations"], exp_raw)
                self.assertEqual(res["excluded_violations"], exp_excl)
                self.assertEqual(res["excluded_categories"], exp_cats)
                self.assertEqual(res["raw_stdout"], stdout)

    def test_nonzero_counts_fail_even_with_exit_zero(self):
        cases = [
            ("json_one_filtered", json.dumps({"raw_violations": 3, "filtered_violations": 1, "unconnected": 0}), 1, 0, "filtered_violations=1"),
            ("json_one_open", json.dumps({"raw_violations": 0, "filtered_violations": 0, "unconnected": 1}), 0, 1, "unconnected=1"),
            ("json_both_nonzero", json.dumps({"filtered_violations": 2, "unconnected": 1}), 2, 1, "filtered_violations=2, unconnected=1"),
            ("text_one_filtered", "raw violations: 3\nfiltered violations: 1\nunconnected: 0\n", 1, 0, "filtered_violations=1"),
            ("text_one_open", "filtered violations: 0\nopen connections: 1\n", 0, 1, "unconnected=1"),
            ("text_both_nonzero", "filtered violations: 2\nunconnected: 3\n", 2, 3, "filtered_violations=2, unconnected=3"),
        ]
        for name, stdout, exp_f, exp_u, reason_frag in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(0, stdout)
                self.assertFalse(res["passed"], res)
                self.assertTrue(res["assessed"], res)
                self.assertEqual(res["status"], "failed")
                self.assertEqual(res["filtered_violations"], exp_f)
                self.assertEqual(res["unconnected"], exp_u)
                self.assertIn(reason_frag, res["reason"])
                self.assertEqual(res["raw_stdout"], stdout)

    def test_failed_process_with_zero_counts_is_rejected(self):
        cases = [
            ("json_rc1_zero_counts", 1, json.dumps({"filtered_violations": 0, "unconnected": 0}), True, "failed"),
            ("text_rc2_zero_counts", 2, "filtered violations: 0\nunconnected: 0\n", True, "failed"),
            ("bool_false_exit_code", False, json.dumps({"filtered_violations": 0, "unconnected": 0}), True, "failed"),
            ("rc1_empty_output", 1, "", False, "unassessed"),
        ]
        for name, rc, stdout, exp_assessed, exp_status in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(rc, stdout, "judge failure detail")
                self.assertFalse(res["passed"], res)
                self.assertEqual(res["assessed"], exp_assessed)
                self.assertEqual(res["status"], exp_status)
                self.assertIn("non-zero code", res["reason"])
                self.assertEqual(res["raw_stdout"], stdout)
                self.assertEqual(res["raw_stderr"], "judge failure detail")

    def test_unassessed_empty_partial_and_raw_only_reports(self):
        cases = [
            ("empty_strings", "", "", "empty"),
            ("whitespace_only", "   \n\t  ", " \n ", "empty"),
            ("json_empty_object", "{}", "", "partial"),
            ("json_partial_missing_open", json.dumps({"filtered_violations": 0}), "", "partial"),
            ("json_partial_missing_filtered", json.dumps({"unconnected": 0}), "", "partial"),
            ("json_raw_only", json.dumps({"raw_violations": 0, "unconnected": 0}), "", "raw-only"),
            ("text_partial_missing_open", "filtered violations: 0\n", "", "partial"),
            ("text_partial_missing_filtered", "unconnected: 0\n", "", "partial"),
            ("text_excluded_only_not_filtered", "excluded violations: 0\nunconnected: 0\n", "", "partial"),
            ("text_qualified_unknown_not_filtered", "baseline violations: 0\nunconnected: 0\n", "", "partial"),
            ("text_raw_only_spaces", "raw violations: 0\nunconnected: 0\n", "", "raw-only"),
            ("text_raw_only_underscores", "raw_violations=0\nunconnected=0\n", "", "raw-only"),
            ("text_raw_only_hyphens", "raw-violations: 0, unconnected: 0", "", "raw-only"),
            ("text_raw_drc_only", "raw drc violations: 0\nunconnected: 0\n", "", "raw-only"),
            ("text_unfiltered_only", "unfiltered violations: 0\nunconnected: 0\n", "", "raw-only"),
            ("text_total_only", "total violations: 0\nunconnected: 0\n", "", "raw-only"),
            ("text_raw_and_excluded_no_filtered", "raw violations: 3\nexcluded violations: 3\nunconnected: 0\n", "", "raw-only"),
        ]
        for name, stdout, stderr, reason_frag in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(0, stdout, stderr)
                self.assertFalse(res["passed"], res)
                self.assertFalse(res["assessed"], res)
                self.assertEqual(res["status"], "unassessed")
                self.assertIn(reason_frag, res["reason"])
                self.assertEqual(res["raw_stdout"], stdout)
                self.assertEqual(res["raw_stderr"], stderr)
                if "raw" in name:
                    self.assertIsNone(res["filtered_violations"])

    def test_unassessed_malformed_reports(self):
        cases = [
            ("json_truncated", '{"filtered_violations": 0, "unconnected": 0', "", "malformed JSON"),
            ("json_multiline_broken", '{\n  "filtered_violations": 0,\n  "unconnected":\n}', "", "malformed JSON"),
            ("json_broken_array", "[0, 0", "", "malformed JSON"),
            ("json_embedded_broken", "Running DRC...\n{broken json}\n", "", "malformed JSON"),
            ("json_array_not_object", "[0, 0]", "", "expected object"),
            ("json_int_not_object", "0", "", "expected object"),
            ("json_bool_not_object", "false", "", "expected object"),
            ("json_string_not_object", '"PASS"', "", "expected object"),
            ("json_null_not_object", "null", "", "expected object"),
            ("json_nan_constant", '{"filtered_violations": NaN, "unconnected": 0}', "", "malformed JSON"),
            ("json_inf_constant", '{"filtered_violations": Infinity, "unconnected": 0}', "", "malformed JSON"),
            ("json_string_count", json.dumps({"filtered_violations": "0", "unconnected": 0}), "", "malformed"),
            ("json_null_count", json.dumps({"filtered_violations": None, "unconnected": 0}), "", "malformed"),
            ("json_raw_kicad_lists", json.dumps({"violations": [], "unconnected_items": []}), "", "malformed"),
            ("json_bad_raw_count", json.dumps({"raw_violations": "three", "filtered_violations": 0, "unconnected": 0}), "", "malformed"),
            ("json_bad_excluded_count", json.dumps({"excluded_violations": "three", "filtered_violations": 0, "unconnected": 0}), "", "malformed"),
            ("stderr_broken_json", "", '{"filtered_violations": 0', "malformed JSON"),
            ("text_no_counts", "PASS: layout looks fine\n", "", "malformed report"),
            ("text_missing_value_before_newline", "filtered violations:\nunconnected: 0\n", "", "missing value"),
            ("text_alpha_value", "filtered violations: none\nunconnected: 0\n", "", "malformed"),
            ("text_trailing_alpha_token", "filtered violations: 0abc\nunconnected: 0\n", "", "malformed"),
            ("text_bad_open_token", "filtered violations: 0\nunconnected: N/A\n", "", "malformed"),
        ]
        for name, stdout, stderr, reason_frag in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(0, stdout, stderr)
                self.assertFalse(res["passed"], res)
                self.assertFalse(res["assessed"], res)
                self.assertEqual(res["status"], "unassessed")
                self.assertIn(reason_frag, res["reason"])
                self.assertEqual(res["raw_stdout"], stdout)
                self.assertEqual(res["raw_stderr"], stderr)

    def test_unassessed_conflicting_reports(self):
        cases = [
            (
                "json_filtered_vs_violations",
                json.dumps({"filtered_violations": 0, "violations": 2, "unconnected": 0}),
                "",
                "conflicting",
            ),
            (
                "json_unconnected_vs_open_connections",
                json.dumps({"filtered_violations": 0, "unconnected": 0, "open_connections": 1}),
                "",
                "conflicting",
            ),
            (
                "json_duplicate_key_different_values",
                '{"filtered_violations": 0, "filtered_violations": 2, "unconnected": 0}',
                "",
                "conflicting duplicate JSON key",
            ),
            (
                "json_duplicate_key_same_value",
                '{"filtered_violations": 0, "filtered_violations": 0, "unconnected": 0}',
                "",
                "duplicate JSON key",
            ),
            (
                "json_embedded_duplicate_key",
                'log line\n{"filtered_violations": 0, "filtered_violations": 1, "unconnected": 0}\n',
                "",
                "conflicting duplicate JSON key",
            ),
            (
                "json_two_objects_in_stdout",
                '{"filtered_violations": 0, "unconnected": 0}\n{"filtered_violations": 2, "unconnected": 0}\n',
                "",
                "conflicting JSON report",
            ),
            (
                "json_in_both_stdout_and_stderr",
                json.dumps({"filtered_violations": 0, "unconnected": 0}),
                json.dumps({"filtered_violations": 2, "unconnected": 0}),
                "conflicting JSON report",
            ),
            (
                "json_stdout_vs_text_stderr",
                json.dumps({"filtered_violations": 0, "unconnected": 0}),
                "filtered violations: 2\n",
                "conflicting filtered_violations between JSON (0) and text (2)",
            ),
            (
                "json_filtered_exceeds_raw",
                json.dumps({"raw_violations": 1, "filtered_violations": 2, "unconnected": 0}),
                "",
                "exceeds raw_violations",
            ),
            (
                "text_conflicting_filtered",
                "filtered violations: 0\nfiltered violations: 2\nunconnected: 0\n",
                "",
                "conflicting filtered_violations",
            ),
            (
                "text_conflicting_filtered_and_bare",
                "filtered violations: 0\nviolations: 1\nunconnected: 0\n",
                "",
                "conflicting filtered_violations",
            ),
            (
                "text_conflicting_open_connections",
                "filtered violations: 0\nunconnected: 0\nopen connections: 1\n",
                "",
                "conflicting unconnected",
            ),
            (
                "text_filtered_exceeds_raw",
                "raw violations: 0\nfiltered violations: 2\nunconnected: 0\n",
                "",
                "exceeds raw_violations",
            ),
        ]
        for name, stdout, stderr, reason_frag in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(0, stdout, stderr)
                self.assertFalse(res["passed"], res)
                self.assertFalse(res["assessed"], res)
                self.assertEqual(res["status"], "unassessed")
                self.assertIn(reason_frag, res["reason"])
                self.assertEqual(res["raw_stdout"], stdout)
                self.assertEqual(res["raw_stderr"], stderr)

    def test_unassessed_negative_fractional_and_boolean_counts(self):
        cases = [
            ("json_negative_filtered", json.dumps({"filtered_violations": -1, "unconnected": 0}), "negative"),
            ("json_negative_open", json.dumps({"filtered_violations": 0, "unconnected": -2}), "negative"),
            ("json_negative_raw", json.dumps({"raw_violations": -1, "filtered_violations": 0, "unconnected": 0}), "negative"),
            ("json_fractional_filtered_zero_float", json.dumps({"filtered_violations": 0.0, "unconnected": 0}), "fractional"),
            ("json_fractional_filtered_half", json.dumps({"filtered_violations": 0.5, "unconnected": 0}), "fractional"),
            ("json_fractional_open", json.dumps({"filtered_violations": 0, "unconnected": 1.5}), "fractional"),
            ("json_bool_false_filtered", json.dumps({"filtered_violations": False, "unconnected": 0}), "boolean"),
            ("json_bool_true_filtered", json.dumps({"filtered_violations": True, "unconnected": 0}), "boolean"),
            ("json_bool_false_open", json.dumps({"filtered_violations": 0, "unconnected": False}), "boolean"),
            ("json_bool_true_open", json.dumps({"filtered_violations": 0, "unconnected": True}), "boolean"),
            ("json_bool_raw", json.dumps({"raw_violations": False, "filtered_violations": 0, "unconnected": 0}), "boolean"),
            ("text_negative_filtered", "filtered violations: -1\nunconnected: 0\n", "negative"),
            ("text_negative_zero", "filtered violations: -0\nunconnected: 0\n", "negative"),
            ("text_negative_open", "filtered violations: 0\nunconnected: -1\n", "negative"),
            ("text_fractional_zero_dot_zero", "filtered violations: 0.0\nunconnected: 0\n", "fractional"),
            ("text_fractional_half", "filtered violations: 0.5\nunconnected: 0\n", "fractional"),
            ("text_fractional_scientific", "filtered violations: 0e0\nunconnected: 0\n", "fractional"),
            ("text_fractional_open", "filtered violations: 0\nunconnected: 0.5\n", "fractional"),
            ("text_bool_false", "filtered violations: false\nunconnected: false\n", "boolean"),
            ("text_bool_true", "filtered violations: True\nunconnected: 0\n", "boolean"),
        ]
        for name, stdout, reason_frag in cases:
            with self.subTest(case=name):
                res = alb.assess_same_rules_drc(0, stdout)
                self.assertFalse(res["passed"], res)
                self.assertFalse(res["assessed"], res)
                self.assertEqual(res["status"], "unassessed")
                self.assertIn(reason_frag, res["reason"])
                self.assertEqual(res["raw_stdout"], stdout)

    def test_summarize_runs_independence_and_defense_in_depth(self):
        # Empty batch never passes.
        empty_summary = alb.summarize_runs([])
        self.assertFalse(empty_summary["all_passed"])
        self.assertEqual(empty_summary["total_runs"], 0)

        # 1 passing board + 1 failed same_rules_drc board: referee & new KiCad DRC remain 2/2.
        failed_sr = alb.assess_same_rules_drc(0, json.dumps({"filtered_violations": 1, "unconnected": 0}))
        s_fail = alb.summarize_runs([self._make_run_record(), self._make_run_record(same_rules=failed_sr)])
        self.assertEqual(s_fail["total_runs"], 2)
        self.assertEqual(s_fail["referee_passed"], 2)
        self.assertEqual(s_fail["zero_new_drc"], 2)
        self.assertEqual(s_fail["same_rules_passed"], 1)
        self.assertEqual(s_fail["same_rules_failed"], 1)
        self.assertEqual(s_fail["same_rules_unassessed"], 0)
        self.assertFalse(s_fail["all_passed"])

        # 1 passing board + 1 unassessed same_rules_drc board -> all_passed is False.
        unassessed_sr = alb.assess_same_rules_drc(0, "raw violations: 0\nunconnected: 0\n")
        s_un = alb.summarize_runs([self._make_run_record(), self._make_run_record(same_rules=unassessed_sr)])
        self.assertEqual(s_un["referee_passed"], 2)
        self.assertEqual(s_un["zero_new_drc"], 2)
        self.assertEqual(s_un["same_rules_passed"], 1)
        self.assertEqual(s_un["same_rules_failed"], 0)
        self.assertEqual(s_un["same_rules_unassessed"], 1)
        self.assertFalse(s_un["all_passed"])

        # Referee failure is independent of same_rules_drc and new KiCad DRC.
        s_ref = alb.summarize_runs([self._make_run_record(referee_passed=False, new_drc=0)])
        self.assertEqual(s_ref["referee_passed"], 0)
        self.assertEqual(s_ref["same_rules_passed"], 1)
        self.assertEqual(s_ref["zero_new_drc"], 1)
        self.assertFalse(s_ref["all_passed"])

        # New KiCad DRC violation is independent of referee and same_rules_drc.
        s_drc = alb.summarize_runs([self._make_run_record(referee_passed=True, new_drc=1)])
        self.assertEqual(s_drc["referee_passed"], 1)
        self.assertEqual(s_drc["same_rules_passed"], 1)
        self.assertEqual(s_drc["zero_new_drc"], 0)
        self.assertFalse(s_drc["all_passed"])

        # Defense-in-depth: forged passed=True with boolean/nonzero counts is still rejected.
        forged = {
            "passed": True,
            "assessed": True,
            "exit_code": 0,
            "filtered_violations": False,
            "unconnected": 0,
        }
        s_forged = alb.summarize_runs([self._make_run_record(same_rules=forged)])
        self.assertEqual(s_forged["same_rules_passed"], 0)
        self.assertEqual(s_forged["same_rules_failed"], 1)
        self.assertFalse(s_forged["all_passed"])

    def test_end_to_end_simulated_judge_rejects_violations_opens_raw_only_empty_and_rc_nonzero(self):
        scenarios = [
            (
                "exit0_two_filtered_violations",
                "#!/usr/bin/env python3\nimport json, sys\n"
                "print(json.dumps({'raw_violations': 4, 'filtered_violations': 2, 'unconnected': 0}))\n"
                "sys.exit(0)\n",
                1, 1, 0, "failed",
            ),
            (
                "exit0_one_open_connection",
                "#!/usr/bin/env python3\nimport json, sys\n"
                "print(json.dumps({'raw_violations': 0, 'filtered_violations': 0, 'unconnected': 1}))\n"
                "sys.exit(0)\n",
                1, 1, 0, "failed",
            ),
            (
                "exit0_raw_only_text",
                "#!/usr/bin/env python3\nimport sys\n"
                "print('raw violations: 0\\nunconnected: 0')\n"
                "sys.exit(0)\n",
                1, 0, 1, "unassessed",
            ),
            (
                "exit0_empty_output",
                "#!/usr/bin/env python3\nimport sys\nsys.exit(0)\n",
                1, 0, 1, "unassessed",
            ),
            (
                "exit1_zero_counts",
                "#!/usr/bin/env python3\nimport json, sys\n"
                "print(json.dumps({'filtered_violations': 0, 'unconnected': 0}))\n"
                "sys.exit(1)\n",
                1, 1, 0, "failed",
            ),
        ]
        for name, bad_stub, exp_passed, exp_failed, exp_unassessed, exp_status in scenarios:
            with self.subTest(scenario=name):
                cdir = os.path.join(self.tmp.name, f"e2e_{name}")
                _build_synthetic_checkout(cdir, git_init=False)
                # Keep iox32 clean (passes), replace buck's same_rules_drc.py with the bad stub.
                _write_exec(os.path.join(cdir, "buck", "start", "judge", "same_rules_drc.py"), bad_stub)
                rc, out, err = self._run_cli([
                    "--checkout", cdir,
                    "--track", "place-route-pour",
                    "--boards", "buck,iox32",
                    "--allow-unpinned",
                    "--router", self.router,
                    "--kicad-cli", self.kicad_cli,
                ])
                self.assertEqual(rc, 0, err)
                data = json.loads(out)
                summary = data["summary"]
                self.assertEqual(summary["total_runs"], 2)
                self.assertEqual(summary["referee_passed"], 2)
                self.assertEqual(summary["zero_new_drc"], 2)
                self.assertEqual(summary["same_rules_passed"], exp_passed)
                self.assertEqual(summary["same_rules_failed"], exp_failed)
                self.assertEqual(summary["same_rules_unassessed"], exp_unassessed)
                self.assertFalse(summary["all_passed"])

                by_id = {r["id"]: r for r in data["runs"]}
                buck_sr = by_id["buck/start"]["judges"]["same_rules_drc"]
                iox_sr = by_id["iox32/start"]["judges"]["same_rules_drc"]
                self.assertFalse(buck_sr["passed"])
                self.assertEqual(buck_sr["status"], exp_status)
                self.assertIsNotNone(buck_sr["reason"])
                self.assertTrue(iox_sr["passed"])
                self.assertEqual(iox_sr["status"], "passed")
                self.assertIsNone(iox_sr["reason"])
                self.assertFalse(by_id["buck/start"]["comparison_summary"]["same_rules_passed"])
                self.assertTrue(by_id["iox32/start"]["comparison_summary"]["same_rules_passed"])


if __name__ == "__main__":
    unittest.main()
