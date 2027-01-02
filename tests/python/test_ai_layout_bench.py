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
            "items": [{"uuid": "base-u1", "description": "R1", "pos": {"x": 1.0, "y": 1.0}}],
        }
    ]
    if severity_all:
        violations.extend([
            {
                "type": "lib_footprint_mismatch",
                "severity": "warning",
                "description": "Library link unavailable",
                "items": [{"uuid": "warn-u1", "description": "R1", "pos": {"x": 2.0, "y": 1.0}}],
            },
            {
                "type": "silk_over_copper",
                "severity": "warning",
                "description": "Silkscreen near pad",
                "items": [{"uuid": "warn-u2", "description": "R2", "pos": {"x": 3.0, "y": 1.0}}],
            },
        ])
    payload = {
        "kicad_version": "10.0.9",
        "coordinate_units": "mm",
        "included_severities": ["error", "warning", "exclusion"] if severity_all else ["error", "warning"],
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


if __name__ == "__main__":
    unittest.main()
