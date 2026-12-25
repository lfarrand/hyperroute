#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Verify the first-run tutorial and its three example projects (Plan item 287).

Offline checks (run everywhere in CTest with KR_ROUTER, no KiCad required):
- Parse `docs/TUTORIAL.md` for the three example project rows (directory, project files,
  connection counts, expected open connections, expected `.ses` SHA-256) and the quoted
  `--explain-unrouted` output for the array escape board.
- Confirm every listed project file exists and passes `hyperroute --preflight`.
- Route all three example `.dsn` files with `KR_ROUTER` and their project rules, verifying
  exit codes, connection counts, open counts, exact `.ses` SHA-256 hashes, cross-thread
  determinism (`--threads 1` == `--threads 2`), selective net/region commands, visual diff
  generation, and verbatim `--explain-unrouted` output against `docs/TUTORIAL.md`.

Live KiCad 10 checks (mandatory when KR_REQUIRE_LIVE=1; run whenever `kicad-cli` is available):
- Import each routed `.ses` into a temporary copy of its `.kicad_pcb` and run `kicad-cli pcb drc`,
  verifying zero new DRC violations and KiCad unconnected counts matching the tutorial text.
- Run `tools/kicad_roundtrip.py run` end-to-end on all three `.kicad_pcb` files, verifying zero
  new DRC violations and expected open connection counts.
"""
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

TUTORIAL = ROOT / "docs" / "TUTORIAL.md"
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def _find_router():
    env = os.environ.get("KR_ROUTER")
    if env and os.path.isfile(env):
        return env
    for rel in (
        "build/hyperroute",
        "build/hyperroute.exe",
        "build/Release/hyperroute.exe",
    ):
        cand = ROOT / rel
        if cand.is_file():
            return str(cand)
    return None


def _find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (
        r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe",
        r"C:\Program Files\KiCad\bin\kicad-cli.exe",
    ):
        if os.path.isfile(cand):
            return cand
    return None


def _have_pcbnew():
    try:
        import pcbnew  # noqa: F401
        return True
    except Exception:  # noqa: BLE001
        return False


def parse_tutorial_table(text):
    """Return list of dicts parsed from the example summary table in `docs/TUTORIAL.md`."""
    rows = []
    lines = text.splitlines()
    start = None
    for idx, line in enumerate(lines):
        if line.strip().startswith("| Example |"):
            start = idx
            break
    if start is None:
        raise ValueError("missing '| Example |' summary table in docs/TUTORIAL.md")
    for line in lines[start + 2:]:
        s = line.strip()
        if not s.startswith("|"):
            break
        cells = [c.strip() for c in s.strip("|").split("|")]
        if len(cells) != 6:
            raise ValueError(f"expected 6 columns in tutorial table row: {line!r}")
        name = cells[0]
        rel_dir = cells[1].strip("`")
        files = [f.strip().strip("`") for f in cells[2].split(",") if f.strip()]
        connections = int(cells[3].strip("`"))
        opens = int(cells[4].strip("`"))
        sha256 = cells[5].strip("`").lower()
        if not re.fullmatch(r"[0-9a-f]{64}", sha256):
            raise ValueError(f"invalid SHA-256 in tutorial table for {name!r}: {sha256!r}")
        rows.append({
            "name": name,
            "dir": rel_dir,
            "files": files,
            "connections": connections,
            "opens": opens,
            "sha256": sha256,
        })
    return rows


def parse_explain_block(text):
    """Extract the fenced `text` code block under `### Read the open connection cause`."""
    m = re.search(
        r"^###\s+Read the open connection cause\s*$.*?^```text\s*\n(.*?)^```\s*$",
        text,
        re.M | re.S,
    )
    if not m:
        raise ValueError("missing fenced ```text block under '### Read the open connection cause'")
    return m.group(1).strip()


def extract_explain_lines(stderr_text):
    """Keep the deterministic unrouted-net and --explain-unrouted lines from router stderr."""
    kept = []
    capture = False
    for line in stderr_text.splitlines():
        if line.startswith("unrouted nets:"):
            capture = True
        if capture:
            kept.append(line)
    return "\n".join(kept).strip()


def sha256_file(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def run_router(router, args, cwd=None):
    return kr.run_hidden(
        [router] + list(args),
        cwd=str(cwd) if cwd else None,
        capture_output=True,
        text=True,
        timeout=120,
    )


class TutorialParsers(unittest.TestCase):
    SAMPLE = (
        "## The three example projects\n\n"
        "| Example | Directory | Project files | Connections | Expected open connections | Expected `.ses` SHA-256 |\n"
        "| --- | --- | --- | --- | --- | --- |\n"
        "| A | `examples/tutorial/a` | `a.kicad_pcb`, `a.kicad_pro`, `a.dsn` | `4` | `0` | `" + "0" * 64 + "` |\n"
        "\n### Read the open connection cause\n\n"
        "```text\nunrouted nets: B2\nB2 U1-B2 at (1, 2) mm: static\n```\n"
    )

    def test_parse_table_and_explain_block(self):
        rows = parse_tutorial_table(self.SAMPLE)
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["dir"], "examples/tutorial/a")
        self.assertEqual(rows[0]["files"], ["a.kicad_pcb", "a.kicad_pro", "a.dsn"])
        self.assertEqual(rows[0]["connections"], 4)
        self.assertEqual(rows[0]["opens"], 0)
        self.assertEqual(rows[0]["sha256"], "0" * 64)
        self.assertEqual(
            parse_explain_block(self.SAMPLE),
            "unrouted nets: B2\nB2 U1-B2 at (1, 2) mm: static",
        )

    def test_rejects_bad_hash_or_missing_sections(self):
        with self.assertRaises(ValueError):
            parse_tutorial_table("no table here")
        with self.assertRaises(ValueError):
            parse_tutorial_table(self.SAMPLE.replace("0" * 64, "not-a-hash"))
        with self.assertRaises(ValueError):
            parse_explain_block("no heading here")


class TutorialDocumentAndFiles(unittest.TestCase):
    def setUp(self):
        self.assertTrue(TUTORIAL.is_file(), f"missing {TUTORIAL}")
        self.text = TUTORIAL.read_text(encoding="utf-8")
        self.rows = parse_tutorial_table(self.text)

    def test_three_examples_and_files_exist(self):
        self.assertEqual(len(self.rows), 3)
        self.assertEqual([r["opens"] for r in self.rows], [0, 0, 1])
        for row in self.rows:
            folder = ROOT / row["dir"]
            self.assertTrue(folder.is_dir(), f"missing directory {row['dir']}")
            for fname in row["files"]:
                self.assertTrue((folder / fname).is_file(), f"missing file {row['dir']}/{fname}")

    def test_required_workflow_steps_present(self):
        lower = self.text.lower()
        for phrase in (
            "open the board",
            "check the rules",
            "--preflight",
            "--only-nets",
            "--reroute-box",
            "see the difference",
            "run drc",
            "kicad 10.0.9",
            "undo",
            "--explain-unrouted",
        ):
            self.assertIn(phrase, lower, f"docs/TUTORIAL.md is missing required step/reference {phrase!r}")


class TutorialRouting(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.router = _find_router()
        cls.text = TUTORIAL.read_text(encoding="utf-8")
        cls.rows = parse_tutorial_table(cls.text)
        cls.explain_expected = parse_explain_block(cls.text)

    def _require_router(self):
        if self.router is None:
            if REQUIRE_LIVE:
                self.fail("KR_ROUTER is required when KR_REQUIRE_LIVE=1")
            self.skipTest("hyperroute binary not found (set KR_ROUTER)")
        return self.router

    def _board_files(self, row):
        folder = ROOT / row["dir"]
        pcb = next(folder / f for f in row["files"] if f.endswith(".kicad_pcb"))
        dsn = next(folder / f for f in row["files"] if f.endswith(".dsn"))
        return pcb, dsn

    def test_preflight_passes_on_all_three_examples(self):
        router = self._require_router()
        for row in self.rows:
            pcb, _ = self._board_files(row)
            with self.subTest(example=row["name"]):
                done = run_router(router, ["--preflight", "--input", str(pcb)])
                self.assertEqual(done.returncode, 0, f"preflight failed for {pcb}: {done.stdout}\n{done.stderr}")
                data = json.loads(done.stdout)
                self.assertEqual(data.get("faults", []), [], f"preflight faults for {pcb}: {data}")

    def test_route_hashes_opens_and_explain_match_tutorial(self):
        router = self._require_router()
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            for row in self.rows:
                pcb, dsn = self._board_files(row)
                stem = pcb.stem
                ses = tmp_path / f"{stem}.ses"
                rep = tmp_path / f"{stem}.route.json"
                rule_args = kr.project_rules(str(pcb))
                cmd = ["--input", str(dsn), "--output", str(ses), "--report", str(rep)] + rule_args
                if row["opens"] > 0:
                    cmd.append("--explain-unrouted")
                with self.subTest(example=row["name"]):
                    done = run_router(router, cmd)
                    expected_rc = 0 if row["opens"] == 0 else 2
                    self.assertEqual(
                        done.returncode,
                        expected_rc,
                        f"{stem} exited {done.returncode} (expected {expected_rc}):\n{done.stdout}\n{done.stderr}",
                    )
                    self.assertTrue(ses.is_file(), f"missing session {ses}")
                    report = json.loads(rep.read_text(encoding="utf-8"))
                    self.assertEqual(report["connections"], row["connections"])
                    opens = report["connections"] - report["connections_routed"]
                    self.assertEqual(opens, row["opens"])
                    got_hash = sha256_file(ses)
                    self.assertEqual(
                        got_hash,
                        row["sha256"],
                        f"{stem}.ses SHA-256 mismatch: got {got_hash}, tutorial has {row['sha256']}",
                    )
                    if row["opens"] > 0:
                        got_explain = extract_explain_lines(done.stderr)
                        self.assertEqual(
                            got_explain,
                            self.explain_expected,
                            f"--explain-unrouted mismatch:\n--- got ---\n{got_explain}\n--- tutorial ---\n{self.explain_expected}",
                        )
                        details = report.get("unrouted_details", [])
                        self.assertTrue(details, "expected unrouted_details in report JSON")
                        self.assertEqual(details[0]["net"], "B2")
                        self.assertIn("explain", details[0])

    def test_determinism_across_thread_counts(self):
        router = self._require_router()
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            for row in self.rows:
                pcb, dsn = self._board_files(row)
                stem = pcb.stem
                rule_args = kr.project_rules(str(pcb))
                for threads in (1, 2):
                    out_dir = tmp_path / f"t{threads}"
                    out_dir.mkdir(exist_ok=True)
                    ses = out_dir / f"{stem}.ses"
                    with self.subTest(example=row["name"], threads=threads):
                        done = run_router(
                            router,
                            ["--input", str(dsn), "--output", str(ses), "--threads", str(threads)] + rule_args,
                        )
                        expected_rc = 0 if row["opens"] == 0 else 2
                        self.assertEqual(done.returncode, expected_rc, done.stderr)
                        self.assertEqual(sha256_file(ses), row["sha256"])

    def test_selective_net_region_and_visual_diff(self):
        router = self._require_router()
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            # Example 1: select one net (--only-nets LED_DRV), then full route + offline visual diff.
            pcb1, dsn1 = self._board_files(self.rows[0])
            ses_one = tmp_path / "simple_board_led_drv.ses"
            rep_one = tmp_path / "simple_board_led_drv.json"
            done = run_router(
                router,
                ["--input", str(dsn1), "--output", str(ses_one), "--report", str(rep_one), "--only-nets", "LED_DRV"]
                + kr.project_rules(str(pcb1)),
            )
            self.assertEqual(done.returncode, 0, done.stderr)
            r1 = json.loads(rep_one.read_text(encoding="utf-8"))
            self.assertEqual(r1["nets_to_route"], 1)
            self.assertEqual(r1["nets_complete"], 1)
            self.assertEqual(r1["nets_not_selected"], 3)

            ses_full1 = tmp_path / "simple_board.ses"
            done = run_router(
                router,
                ["--input", str(dsn1), "--output", str(ses_full1)] + kr.project_rules(str(pcb1)),
            )
            self.assertEqual(done.returncode, 0, done.stderr)
            routed_pcb1 = tmp_path / "simple_board.routed.kicad_pcb"
            ns.import_ses(str(pcb1), str(ses_full1), str(routed_pcb1), same_file_fn=kr.same_file, copy_rules_fn=kr.copy_project_rules)
            diff_html = tmp_path / "review.html"
            vis = kr.run_hidden(
                [
                    sys.executable,
                    str(TOOLS / "visual_report.py"),
                    "--pcb",
                    str(routed_pcb1),
                    "--before",
                    str(pcb1),
                    "--out",
                    str(diff_html),
                ],
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(vis.returncode, 0, vis.stderr)
            self.assertTrue(diff_html.is_file() and diff_html.stat().st_size > 1000)

            # Example 2: select one net (CLK) and re-route one region (--reroute-box on D0).
            pcb2, dsn2 = self._board_files(self.rows[1])
            rules2 = kr.project_rules(str(pcb2))
            ses_clk = tmp_path / "bus_clk.ses"
            rep_clk = tmp_path / "bus_clk.json"
            done = run_router(
                router,
                ["--input", str(dsn2), "--output", str(ses_clk), "--report", str(rep_clk), "--only-nets", "CLK"] + rules2,
            )
            self.assertEqual(done.returncode, 0, done.stderr)
            r_clk = json.loads(rep_clk.read_text(encoding="utf-8"))
            self.assertEqual(r_clk["nets_to_route"], 1)
            self.assertEqual(r_clk["nets_complete"], 1)

            ses_full2 = tmp_path / "two_layer_bus.ses"
            done = run_router(router, ["--input", str(dsn2), "--output", str(ses_full2)] + rules2)
            self.assertEqual(done.returncode, 0, done.stderr)
            routed_pcb2 = tmp_path / "two_layer_bus.routed.kicad_pcb"
            ns.import_ses(str(pcb2), str(ses_full2), str(routed_pcb2), same_file_fn=kr.same_file, copy_rules_fn=kr.copy_project_rules)
            inc_dsn = tmp_path / "two_layer_bus_inc.dsn"
            inc_dsn.write_text(
                ns.export_dsn_text(
                    routed_pcb2.read_text(encoding="utf-8"),
                    "two_layer_bus_inc.dsn",
                    board_path=str(routed_pcb2),
                    keep_tracks=True,
                    hole_clearance_um=250.0,
                ),
                encoding="utf-8",
                newline="\n",
            )
            # Note: DSN Y is negated relative to KiCad Y (KiCad Y in [104, 128] mm -> DSN Y in [-128000, -104000] um).
            ses_box = tmp_path / "bus_box.ses"
            rep_box = tmp_path / "bus_box.json"
            done = run_router(
                router,
                [
                    "--input",
                    str(inc_dsn),
                    "--output",
                    str(ses_box),
                    "--report",
                    str(rep_box),
                    "--reroute-box",
                    "D0@115000,-128000,137000,-104000",
                ]
                + rules2,
            )
            self.assertEqual(done.returncode, 0, f"reroute-box failed:\n{done.stdout}\n{done.stderr}")
            r_box = json.loads(rep_box.read_text(encoding="utf-8"))
            self.assertEqual(r_box["connections_routed"], r_box["connections"])

    def test_live_kicad_drc_all_three_examples(self):
        router = self._require_router()
        kicad_cli = _find_kicad_cli()
        if kicad_cli is None:
            if REQUIRE_LIVE:
                self.fail("kicad-cli is required when KR_REQUIRE_LIVE=1")
            self.skipTest("kicad-cli not installed")
        use_swig = _have_pcbnew()
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            for row in self.rows:
                pcb, dsn = self._board_files(row)
                stem = pcb.stem
                rules = kr.project_rules(str(pcb))
                with self.subTest(example=row["name"]):
                    # 1. Route the shipped tutorial DSN, import into a copy of the board, check KiCad DRC.
                    ses = tmp_path / f"{stem}.ses"
                    done = run_router(router, ["--input", str(dsn), "--output", str(ses)] + rules)
                    expected_rc = 0 if row["opens"] == 0 else 2
                    self.assertEqual(done.returncode, expected_rc, done.stderr)
                    self.assertEqual(sha256_file(ses), row["sha256"])

                    work_dir = tmp_path / f"import_{stem}"
                    work_dir.mkdir(exist_ok=True)
                    base_copy = work_dir / pcb.name
                    shutil.copy2(pcb, base_copy)
                    kr.copy_project_rules(str(pcb), str(base_copy))
                    before_drc = kr.drc(str(base_copy), str(work_dir / f"{stem}.before.drc.json"))

                    routed_copy = work_dir / f"{stem}.routed.kicad_pcb"
                    kr.import_ses(str(base_copy), str(ses), str(routed_copy), reader=None if use_swig else "noswig")
                    after_drc = kr.drc(str(routed_copy), str(work_dir / f"{stem}.after.drc.json"))

                    new_viols = kr.new_violations(after_drc, before_drc)
                    self.assertEqual(new_viols, [], f"{stem}: new KiCad DRC violations after importing tutorial .ses: {new_viols}")
                    self.assertEqual(
                        after_drc["unconnected"],
                        row["opens"],
                        f"{stem}: KiCad unconnected count {after_drc['unconnected']} != tutorial {row['opens']}",
                    )

                    # 2. End-to-end kicad_roundtrip.run on the .kicad_pcb project.
                    rt_dir = tmp_path / f"roundtrip_{stem}"
                    summary = kr.run(str(pcb), str(rt_dir), router, ["--explain-unrouted"] if row["opens"] > 0 else [], reader=None if use_swig else "noswig")
                    self.assertEqual(
                        summary["new_violations"],
                        [],
                        f"{stem}: new KiCad DRC violations in kicad_roundtrip.run: {summary['new_violations']}",
                    )
                    self.assertEqual(
                        summary["score"]["unconnected"],
                        row["opens"],
                        f"{stem}: roundtrip unconnected {summary['score']['unconnected']} != {row['opens']}",
                    )


if __name__ == "__main__":
    unittest.main()
