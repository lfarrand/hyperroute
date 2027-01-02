#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for the external Kelvin comparison adapter (Plan item 495)."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import benchmark_graph  # noqa: E402
import kelvin_adapter as ka  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import other_routers as orr  # noqa: E402

SAMPLE_BOARD = """(kicad_pcb
  (version 20260206)
  (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (setup
    (pad_to_mask_clearance 0.05)
    (solder_mask_min_width 0.1)
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "core") (thickness 1.53) (epsilon_r 4.5))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG_A")
  (net_class "Default" "Default class"
    (clearance 0.2)
    (trace_width 0.25)
    (add_net "GND")
    (add_net "SIG_A")
  )
  (footprint "R_0603" (layer "F.Cu") (uuid "11111111-1111-1111-1111-111111111111") (at 10 10)
    (property "Reference" "R1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "GND"))
    (pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "SIG_A"))
  )
  (zone (net 0) (net_name "") (layer "F.Cu") (uuid "22222222-2222-2222-2222-222222222222")
    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
    (polygon (pts (xy 20 20) (xy 25 20) (xy 25 25) (xy 20 25)))
  )
  (zone (net 0) (net_name "") (layer "F.Cu") (name "kr_tmp_keepout:33333333-3333-3333-3333-333333333333") (uuid "33333333-3333-3333-3333-333333333333")
    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
    (polygon (pts (xy 30 30) (xy 31 30) (xy 31 31) (xy 30 31)))
  )
)
"""

SAMPLE_ROUTED = SAMPLE_BOARD.rstrip()[:-1] + """  (segment (start 11 10) (end 15 10) (width 0.25) (layer "F.Cu") (net 2) (uuid "aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa"))
)
"""

SAMPLE_PRO = json.dumps({
    "board": {
        "design_settings": {
            "rules": {
                "min_clearance": 0.2,
                "min_track_width": 0.25,
                "min_via_diameter": 0.6,
                "min_via_annular_width": 0.15,
                "min_through_hole_diameter": 0.3,
                "min_hole_clearance": 0.25,
                "min_copper_edge_clearance": 0.3,
            }
        }
    },
    "net_settings": {
        "classes": [
            {"name": "Default", "clearance": 0.2, "track_width": 0.25, "via_diameter": 0.6, "via_drill": 0.3}
        ]
    },
}, indent=2)

SAMPLE_DRU = '(version 1)\n(rule "edge" (constraint edge_clearance (min 0.3mm)))\n'


def _write_sample_board(folder, name="demo", with_pro=True, with_dru=True, board_text=SAMPLE_BOARD):
    os.makedirs(folder, exist_ok=True)
    pcb = os.path.join(folder, f"{name}.kicad_pcb")
    with open(pcb, "w", encoding="utf-8", newline="\n") as f:
        f.write(board_text)
    if with_pro:
        with open(os.path.join(folder, f"{name}.kicad_pro"), "w", encoding="utf-8", newline="\n") as f:
            f.write(SAMPLE_PRO)
    if with_dru:
        with open(os.path.join(folder, f"{name}.kicad_dru"), "w", encoding="utf-8", newline="\n") as f:
            f.write(SAMPLE_DRU)
    return pcb


def _make_fake_kelvin_dir(root):
    kdir = os.path.join(root, "kelvin")
    rel = os.path.join(kdir, "target", "release")
    os.makedirs(rel, exist_ok=True)
    exe = ".exe" if os.name == "nt" else ""
    bpath = os.path.join(rel, "kelvin" + exe)
    with open(bpath, "wb") as f:
        f.write(b"fake-kelvin-binary")
    return kdir, bpath


class FakeGit:
    """Offline git and cargo stub for Kelvin manifest registration tests."""

    def __init__(self, tags=(), describe="v0.2.6-3-g991bad4", fail_build=False):
        self.tags = list(tags)
        self.describe = describe
        self.fail_build = fail_build
        self.calls = []

    def __call__(self, cmd, cwd=None):
        self.calls.append((list(cmd), cwd))
        if cmd[:2] == ["git", "ls-remote"]:
            return "".join(f"deadbeef\trefs/tags/{t}\n" for t in self.tags)
        if cmd[:2] == ["git", "clone"]:
            os.makedirs(os.path.join(cmd[-1], ".git"), exist_ok=True)
            return ""
        if "rev-parse" in cmd:
            return "991bad4\n"
        if "describe" in cmd:
            return self.describe + "\n"
        if cmd[0] == "cargo":
            if self.fail_build:
                raise RuntimeError("cargo build failed")
            rel = os.path.join(cwd, "target", "release")
            os.makedirs(rel, exist_ok=True)
            exe = ".exe" if os.name == "nt" else ""
            with open(os.path.join(rel, "kelvin" + exe), "wb") as f:
                f.write(b"fake-kelvin-bin")
            return ""
        return ""


class KelvinManifestTests(unittest.TestCase):
    def test_kelvin_registered_in_other_routers_and_graph(self):
        self.assertIn("kelvin", orr.ROUTERS)
        spec = orr.ROUTERS["kelvin"]
        self.assertEqual(spec["repo"], "https://github.com/hridaya423/kelvin.git")
        self.assertEqual(spec["licence"], "GPL-3.0-or-later")
        self.assertEqual(spec["build"], ["cargo", "build", "--release", "-p", "kelvin-cli", "--bin", "kelvin"])
        self.assertEqual(kr.router_kind(spec["template"]), "template-pcb")
        self.assertEqual(list(benchmark_graph.NAMES), ["hyperroute", *orr.ROUTERS])
        self.assertEqual(benchmark_graph.NAMES["kelvin"], "Kelvin")

    def test_update_one_and_build_failure(self):
        with tempfile.TemporaryDirectory(prefix="kelvin dir ") as d:
            git = FakeGit(tags=["v0.2.5", "v0.2.6"])
            entry = orr.update_one("kelvin", orr.ROUTERS["kelvin"], d, runner=git)
            self.assertEqual(entry["label"], "kelvin")
            self.assertEqual(entry["source"], "https://github.com/hridaya423/kelvin")
            self.assertEqual(entry["commit"], "991bad4")
            self.assertEqual(entry["binary_sha256"], hashlib.sha256(b"fake-kelvin-bin").hexdigest())
            argv = kr.split_command(entry["template"])
            self.assertIn("run-kelvin", argv)
            self.assertEqual(argv[argv.index("--kelvin-dir") + 1], os.path.join(d, "kelvin"))

            _, manifest_fail = orr.update(d, only={"kelvin"}, runner=FakeGit(fail_build=True))
            self.assertIn("kelvin", manifest_fail["failed"])
            self.assertEqual(manifest_fail["outcomes"]["kelvin"]["outcome"], orr.OUTCOME_BUILD_FAILURE)


class KelvinAdapterCoreTests(unittest.TestCase):
    def _ok_net_probe(self):
        return (True, "/usr/bin/unshare", None)

    def _ok_ver_probe(self, binary_path, _kdir):
        return {
            "cli_version": "kelvin 0.2.6",
            "commit": "991bad4e5a533e573892e37e0ef6301d74c9e2c0",
            "describe": "v0.2.6-3-g991bad4",
            "binary_sha256": kr.file_sha256(binary_path),
        }

    def test_clean_output_preserves_source_rules_and_blocks_network(self):
        with tempfile.TemporaryDirectory() as d:
            src_dir = os.path.join(d, "src")
            pcb = _write_sample_board(src_dir, "clean")
            kdir, bpath = _make_fake_kelvin_dir(d)
            out_pcb = os.path.join(d, "out", "clean.routed.kicad_pcb")
            prov_path = os.path.join(d, "out", "clean.route.json")
            seen = {}

            def fake_runner(cmd, timeout, env=None, cwd=None):
                seen["cmd"] = list(cmd)
                seen["timeout"] = timeout
                seen["env"] = dict(env or {})
                seen["cwd"] = cwd
                # Must run inside unshare -rn on a private copy, NEVER the source path!
                self.assertEqual(cmd[:3], ["/usr/bin/unshare", "-rn", "--"])
                self.assertEqual(cmd[3], bpath)
                in_arg = cmd[6]
                out_arg = cmd[cmd.index("-o") + 1]
                self.assertNotEqual(os.path.realpath(in_arg), os.path.realpath(pcb))
                # Benign numeric formatting difference (0.200 vs 0.2), temporary graphic keepout
                # re-serialization, and added track are accepted while real keepouts remain enforced.
                routed_text = (
                    SAMPLE_ROUTED
                    .replace("(clearance 0.2)", "(clearance 0.200)")
                    .replace("(xy 31 31)", "(xy 31.0004 31)")
                )
                with open(out_arg, "w", encoding="utf-8", newline="\n") as f:
                    f.write(routed_text)
                report = json.dumps({"routed": 2, "of": 2, "open_count": 0, "vias": 0, "length_mm": 4.0, "written": [out_arg]})
                return 0, report + "\n", ""

            with mock.patch.dict(os.environ, {"HTTP_PROXY": "http://127.0.0.1:9999"}):
                rc = ka.run_kelvin(
                    kdir, pcb, out_pcb,
                    time_limit=60, provenance_path=prov_path, source_board=pcb,
                    stage_runner=fake_runner, network_probe=self._ok_net_probe,
                    version_probe=self._ok_ver_probe,
                )

            self.assertEqual(rc, 0)
            self.assertTrue(os.path.isfile(out_pcb))
            self.assertEqual(seen["env"]["KELVIN_OFFLINE"], "1")
            self.assertNotIn("HTTP_PROXY", seen["env"])
            self.assertTrue(seen["env"]["HOME"].startswith(seen["cwd"]))
            self.assertIn("--max-seconds", seen["cmd"])
            self.assertEqual(seen["cmd"][seen["cmd"].index("--max-seconds") + 1], "60")

            with open(prov_path, encoding="utf-8") as f:
                prov = json.load(f)
            self.assertEqual(prov["status"], ka.STATUS_COMPLETE)
            self.assertEqual(prov["outcome"], ka.OUTCOME_OK)
            self.assertTrue(prov["source_unchanged"])
            self.assertTrue(prov["rules_preserved"])
            self.assertEqual(prov["rule_diffs"], [])
            self.assertEqual(prov["kelvin_version"], "kelvin 0.2.6")
            self.assertEqual(prov["kelvin_commit"], "991bad4e5a533e573892e37e0ef6301d74c9e2c0")
            self.assertEqual(prov["network_isolation"]["method"], "unshare -rn")
            self.assertEqual(prov["binary_path"], "<kelvin>/target/release/kelvin")
            self.assertEqual(prov["stages"][0]["command"][:4], ["unshare", "-rn", "--", prov["binary_path"]])
            self.assertIn("{outdir}/clean.kicad_pcb", prov["inputs"])
            self.assertTrue(prov["network_isolation"]["blocked"])
            self.assertEqual(prov["kelvin_report"]["routed"], 2)
            self.assertGreaterEqual(len(prov["inputs"]), 3)
            self.assertIsNotNone(prov["output_sha256"])
            self.assertIsNotNone(prov["copper_sha256"])

    def test_changed_rule_rejected_for_every_rule_surface(self):
        mutations = [
            ("setup_mask", SAMPLE_ROUTED.replace("(pad_to_mask_clearance 0.05)", "(pad_to_mask_clearance 0.01)")),
            ("stackup_thick", SAMPLE_ROUTED.replace("(thickness 1.53)", "(thickness 0.80)")),
            ("board_thickness", SAMPLE_ROUTED.replace("(general (thickness 1.6))", "(general (thickness 1.0))")),
            ("layers", SAMPLE_ROUTED.replace('(2 "B.Cu" signal)', '(2 "B.Cu" power)')),
            ("net_class_clearance", SAMPLE_ROUTED.replace("(clearance 0.2)", "(clearance 0.1)")),
            ("net_removed", SAMPLE_ROUTED.replace('  (net 2 "SIG_A")\n', "")),
            ("keepout_relaxed", SAMPLE_ROUTED.replace("(tracks not_allowed)", "(tracks allowed)")),
            ("pad_net_reassigned", SAMPLE_ROUTED.replace(
                '(pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "SIG_A"))',
                '(pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "GND"))',
            )),
            ("invalid_sexpr", "not a kicad board"),
            ("second_board", SAMPLE_ROUTED + "(kicad_pcb)"),
            ("move_keepout", SAMPLE_ROUTED.replace("(xy 20 20)", "(xy 20.0001 20)")),
            ("rename_keepout", SAMPLE_ROUTED.replace("(zone ", '(zone (name "protected") ', 1)),
            ("add_net", SAMPLE_ROUTED.replace("(net 0", '(net 3 "added") (net 0', 1)),
            ("pad_rule", SAMPLE_ROUTED.replace("(size 0.8", "(clearance 0.01) (size 0.8", 1)),
            ("footprint_rule", SAMPLE_ROUTED.replace("(property ", "(clearance 0.01) (property ", 1)),
            ("new_setup", SAMPLE_ROUTED.replace("(setup", "(setup (via_min_size 0.02)")),
            ("stackup_material", SAMPLE_ROUTED.replace("(epsilon_r", '(material "changed") (epsilon_r')),
        ]
        for label, bad_text in mutations:
            with self.subTest(mutation=label), tempfile.TemporaryDirectory() as d:
                pcb = _write_sample_board(os.path.join(d, "src"), "rule_case")
                kdir, _ = _make_fake_kelvin_dir(d)
                out_pcb = os.path.join(d, "out", "rule_case.routed.kicad_pcb")
                prov_path = os.path.join(d, "out", "rule_case.route.json")

                def fake_runner(cmd, timeout, env=None, cwd=None, text=bad_text):
                    out_arg = cmd[cmd.index("-o") + 1]
                    with open(out_arg, "w", encoding="utf-8", newline="\n") as f:
                        f.write(text)
                    return 0, '{"routed": 2, "of": 2}\n', ""

                rc = ka.run_kelvin(
                    kdir, pcb, out_pcb,
                    time_limit=30, provenance_path=prov_path,
                    stage_runner=fake_runner, network_probe=self._ok_net_probe,
                    version_probe=self._ok_ver_probe,
                )
                self.assertNotEqual(rc, 0)
                self.assertFalse(os.path.exists(out_pcb))
                with open(prov_path, encoding="utf-8") as f:
                    prov = json.load(f)
                self.assertEqual(prov["status"], ka.STATUS_FAILED)
                self.assertEqual(prov["outcome"], ka.OUTCOME_RULE_CHANGED)
                self.assertFalse(prov["rules_preserved"])
                self.assertTrue(prov["rule_diffs"])
                status, reason = ka.classify_kelvin_row({"provenance": prov})
                self.assertEqual(status, ka.STATUS_FAILED)
                self.assertIn("altered design rules", reason)

    def test_changed_companion_pro_or_dru_rejected(self):
        for target in ("work_input_pcb", "work_input_pro", "output_dir_pro", "output_dir_dru"):
            with self.subTest(target=target), tempfile.TemporaryDirectory() as d:
                pcb = _write_sample_board(os.path.join(d, "src"), "comp")
                kdir, _ = _make_fake_kelvin_dir(d)
                out_pcb = os.path.join(d, "out", "comp.routed.kicad_pcb")
                prov_path = os.path.join(d, "out", "comp.route.json")

                def fake_runner(cmd, timeout, env=None, cwd=None, mode=target):
                    in_arg = cmd[6]
                    out_arg = cmd[cmd.index("-o") + 1]
                    with open(out_arg, "w", encoding="utf-8", newline="\n") as f:
                        f.write(SAMPLE_ROUTED)
                    if mode == "work_input_pcb":
                        Path(in_arg).write_text(SAMPLE_BOARD.replace("0.05", "0.01"), encoding="utf-8")
                    elif mode == "work_input_pro":
                        with open(os.path.splitext(in_arg)[0] + ".kicad_pro", "w", encoding="utf-8") as f:
                            f.write('{"board":{"design_settings":{"rules":{"min_clearance":0.05}}}}')
                    elif mode == "output_dir_pro":
                        with open(os.path.splitext(out_arg)[0] + ".kicad_pro", "w", encoding="utf-8") as f:
                            f.write('{"board":{"design_settings":{"rules":{"min_clearance":0.05}}}}')
                    else:
                        with open(os.path.splitext(out_arg)[0] + ".kicad_dru", "w", encoding="utf-8") as f:
                            f.write('(version 1)\n(rule "weak" (constraint clearance (min 0.05mm)))\n')
                    return 0, '{"routed": 2, "of": 2}\n', ""

                rc = ka.run_kelvin(
                    kdir, pcb, out_pcb,
                    time_limit=30, provenance_path=prov_path,
                    stage_runner=fake_runner, network_probe=self._ok_net_probe,
                    version_probe=self._ok_ver_probe,
                )
                self.assertNotEqual(rc, 0)
                self.assertFalse(os.path.exists(out_pcb))
                with open(prov_path, encoding="utf-8") as f:
                    prov = json.load(f)
                self.assertEqual(prov["outcome"], ka.OUTCOME_RULE_CHANGED)
                self.assertFalse(prov["rules_preserved"])

    def test_source_mutation_or_sidecar_rejected(self):
        for mode in ("mutate_pcb", "delete_dru", "sidecar_backup"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as d:
                src_dir = os.path.join(d, "src")
                pcb = _write_sample_board(src_dir, "immut")
                kdir, _ = _make_fake_kelvin_dir(d)
                out_pcb = os.path.join(d, "out", "immut.routed.kicad_pcb")
                prov_path = os.path.join(d, "out", "immut.route.json")

                def fake_runner(cmd, timeout, env=None, cwd=None, m=mode):
                    out_arg = cmd[cmd.index("-o") + 1]
                    with open(out_arg, "w", encoding="utf-8") as f:
                        f.write(SAMPLE_ROUTED)
                    if m == "mutate_pcb":
                        with open(pcb, "a", encoding="utf-8") as f:
                            f.write("\n; mutated\n")
                    elif m == "delete_dru":
                        os.remove(os.path.splitext(pcb)[0] + ".kicad_dru")
                    else:
                        os.makedirs(os.path.join(src_dir, "immut-backups"), exist_ok=True)
                    return 0, '{"routed": 2, "of": 2}\n', ""

                rc = ka.run_kelvin(
                    kdir, pcb, out_pcb,
                    time_limit=30, provenance_path=prov_path,
                    stage_runner=fake_runner, network_probe=self._ok_net_probe,
                    version_probe=self._ok_ver_probe,
                )
                self.assertEqual(rc, 1)
                self.assertFalse(os.path.exists(out_pcb))
                with open(prov_path, encoding="utf-8") as f:
                    prov = json.load(f)
                self.assertEqual(prov["status"], ka.STATUS_FAILED)
                self.assertEqual(prov["outcome"], ka.OUTCOME_SOURCE_MUTATED)
                self.assertFalse(prov["source_unchanged"])
                self.assertEqual(ka.classify_kelvin_row({"provenance": prov})[0], ka.STATUS_FAILED)

    def test_input_aliases_and_mismatched_stripped_rules(self):
        with tempfile.TemporaryDirectory() as d:
            src = _write_sample_board(os.path.join(d, "src"))
            pcb = _write_sample_board(os.path.join(d, "copy"), with_dru=False)
            kdir, _ = _make_fake_kelvin_dir(d)
            out = os.path.join(d, "out.kicad_pcb")
            report = os.path.join(d, "result.json")
            alias = os.path.join(d, "alias")
            os.link(pcb, alias)
            original = ka.snapshot_source_files(src, pcb)
            for dest, prov in ((alias, report), (src, report), (out, out), (out, Path(src).with_suffix(".kicad_pro"))):
                with self.subTest(dest=dest, prov=prov), self.assertRaisesRegex(ValueError, "output path"):
                    ka.run_kelvin(kdir, pcb, dest, source_board=src, provenance_path=prov)
            with self.assertRaisesRegex(ValueError, "output path"):
                ka.main(["evaluate", "--json", src, src])
            with self.assertRaisesRegex(ValueError, "adapter sets"):
                ka.run_kelvin(kdir, pcb, out, extra_args=["-o", src])
            rc = ka.run_kelvin(kdir, pcb, out, source_board=src, provenance_path=report,
                               network_probe=self._ok_net_probe, version_probe=self._ok_ver_probe)
            self.assertEqual(rc, 1)
            self.assertIn("different project rules", json.loads(Path(report).read_bytes())["error"])
            self.assertEqual(ka.verify_source_unchanged(original), [])

    def test_real_keepout_with_reserved_prefix_and_invalid_project(self):
        with tempfile.TemporaryDirectory() as d:
            for name in ("kr_tmp_keepout", "kr_tmp_keepout:other"):
                text = SAMPLE_BOARD.replace("(zone ", f'(zone (name "{name}") ', 1)
                pcb = _write_sample_board(d, board_text=text)
                self.assertEqual(len(ka.extract_board_rules(pcb)["keepouts"]), 1)
            for invalid in ("[]", "{"):
                Path(pcb).with_suffix(".kicad_pro").write_text(invalid, encoding="utf-8")
                with self.assertRaises(ValueError):
                    ka.extract_board_rules(pcb)

    def test_version_probe_requires_isolation_and_reports_errors(self):
        with tempfile.TemporaryDirectory() as d:
            kdir, binary = _make_fake_kelvin_dir(d)
            Path(kdir, ".git").mkdir()
            pcb = _write_sample_board(os.path.join(d, "src"))
            report = os.path.join(d, "results.json")
            out = os.path.join(d, "output.kicad_pcb")

            def version(cmd, timeout, env, cwd):
                self.assertEqual(cmd, ["/usr/bin/unshare", "-rn", "--", binary, "--version"])
                self.assertEqual(cwd, env["HOME"])
                return 0, "kelvin 0.2.6", ""

            success = mock.Mock(returncode=0, stdout="abc", stderr="")
            failure = mock.Mock(returncode=1, stdout="", stderr="git error")
            with mock.patch.object(kr, "run_hidden", side_effect=[success, success, failure]):
                info = ka.probe_kelvin_version(binary, kdir, unshare_bin="/usr/bin/unshare",
                                               env={"HOME": d}, stage_runner=version)
                self.assertEqual((info["commit"], info["describe"]), ("abc", "abc"))
                for runner, reason in ((version, "git error"), (lambda *a, **kw: (1, "", "no version"), "no version")):
                    rc = ka.run_kelvin(kdir, pcb, out, provenance_path=report,
                                       network_probe=self._ok_net_probe, stage_runner=runner)
                    self.assertEqual(rc, 127)
                    data = json.loads(Path(report).read_bytes())
                    self.assertEqual(data["status"], "unavailable")
                    self.assertIn(reason, data["refusal_reason"])
                    self.assertFalse(os.path.exists(out))

    def test_missing_board_missing_binary_and_network_unavailable(self):
        with tempfile.TemporaryDirectory() as d:
            kdir, _ = _make_fake_kelvin_dir(d)
            out_pcb = os.path.join(d, "out.kicad_pcb")

            # 1) Missing board -> unavailable.
            prov_missing = os.path.join(d, "missing.route.json")
            rc = ka.run_kelvin(kdir, os.path.join(d, "nope.kicad_pcb"), out_pcb, provenance_path=prov_missing)
            self.assertEqual(rc, 2)
            with open(prov_missing, encoding="utf-8") as f:
                p = json.load(f)
            self.assertEqual(p["status"], ka.STATUS_UNAVAILABLE)
            self.assertIn("missing board", p["refusal_reason"])
            self.assertEqual(ka.classify_kelvin_row({"provenance": p})[0], ka.STATUS_UNAVAILABLE)

            # 1b) Missing source_board -> unavailable.
            pcb = _write_sample_board(os.path.join(d, "src"), "ok")
            prov_src = os.path.join(d, "missing_src.route.json")
            rc_src = ka.run_kelvin(
                kdir, pcb, out_pcb, source_board=os.path.join(d, "gone.kicad_pcb"), provenance_path=prov_src,
            )
            self.assertEqual(rc_src, 2)

            # 2) Missing kelvin binary -> unavailable (build_failure).
            prov_bin = os.path.join(d, "nobin.route.json")
            rc_bin = ka.run_kelvin(os.path.join(d, "unbuilt"), pcb, out_pcb, provenance_path=prov_bin)
            self.assertEqual(rc_bin, 127)
            with open(prov_bin, encoding="utf-8") as f:
                pb = json.load(f)
            self.assertEqual(pb["status"], ka.STATUS_UNAVAILABLE)
            self.assertEqual(pb["outcome"], ka.OUTCOME_BUILD_FAILURE)
            self.assertEqual(ka.classify_kelvin_row({"provenance": pb})[0], ka.STATUS_UNAVAILABLE)

            # 3) Network blocking unavailable -> unavailable, refuses execution!
            prov_net = os.path.join(d, "nonet.route.json")
            called = []
            rc_net = ka.run_kelvin(
                kdir, pcb, out_pcb, provenance_path=prov_net,
                network_probe=lambda: (False, None, "unshare -rn unavailable"),
                stage_runner=lambda *a, **kw: called.append(a) or (0, "", ""),
            )
            self.assertEqual(rc_net, 126)
            self.assertEqual(called, [])
            with open(prov_net, encoding="utf-8") as f:
                pn = json.load(f)
            self.assertEqual(pn["status"], ka.STATUS_UNAVAILABLE)
            self.assertEqual(pn["outcome"], ka.OUTCOME_NETWORK_BLOCK_UNAVAILABLE)
            self.assertFalse(pn["network_isolation"]["blocked"])
            self.assertEqual(ka.classify_kelvin_row({"provenance": pn})[0], ka.STATUS_UNAVAILABLE)

            # Invalid input board -> failed at rules_before.
            bad_pcb = _write_sample_board(os.path.join(d, "bad_src"), "bad", board_text="not-sexpr")
            prov_bad = os.path.join(d, "bad.route.json")
            rc_bad = ka.run_kelvin(
                kdir, bad_pcb, out_pcb, provenance_path=prov_bad,
                extra_args=("--retry",), network_probe=self._ok_net_probe,
                version_probe=self._ok_ver_probe,
            )
            self.assertEqual(rc_bad, 1)
            with open(prov_bad, encoding="utf-8") as f:
                self.assertEqual(json.load(f)["failed_stage"], "rules_before")
            # 4) Binary OSError on exec -> unavailable.
            prov_os = os.path.join(d, "oserr.route.json")

            def raise_os(cmd, timeout, env=None, cwd=None):
                raise OSError("Exec format error")

            rc_os = ka.run_kelvin(
                kdir, pcb, out_pcb, provenance_path=prov_os,
                extra_args=("--retry",),
                stage_runner=raise_os, network_probe=self._ok_net_probe,
                version_probe=self._ok_ver_probe,
            )
            self.assertEqual(rc_os, 127)
            with open(prov_os, encoding="utf-8") as f:
                self.assertEqual(json.load(f)["status"], ka.STATUS_UNAVAILABLE)

    def test_partial_timeout_crash_and_no_output_outcomes(self):
        with tempfile.TemporaryDirectory() as d:
            pcb = _write_sample_board(os.path.join(d, "src"), "cases")
            kdir, _ = _make_fake_kelvin_dir(d)

            # 1) Partial route (exit 2 with time_limit and usable output) -> exit 2, status partial.
            out_part = os.path.join(d, "partial.kicad_pcb")
            prov_part = os.path.join(d, "partial.route.json")

            def fake_partial(cmd, timeout, env=None, cwd=None):
                out_arg = cmd[cmd.index("-o") + 1]
                with open(out_arg, "w", encoding="utf-8", newline="\n") as f:
                    f.write(SAMPLE_ROUTED)
                return 2, '{"routed": 1, "of": 2, "open_count": 1, "stopped": "time_limit", "skipped": [], "warnings": []}\n', ""

            rc = ka.run_kelvin(
                kdir, pcb, out_part, time_limit=10, provenance_path=prov_part,
                stage_runner=fake_partial, network_probe=self._ok_net_probe,
                version_probe=self._ok_ver_probe,
            )
            self.assertEqual(rc, 2)
            self.assertTrue(os.path.isfile(out_part))
            with open(prov_part, encoding="utf-8") as f:
                pp = json.load(f)
            self.assertEqual(pp["status"], ka.STATUS_PARTIAL)
            self.assertEqual(pp["outcome"], ka.OUTCOME_TIME_LIMIT)
            self.assertTrue(pp["timed_out"])

            # 2) Hard timeout without output -> failed (124).
            out_to = os.path.join(d, "to.kicad_pcb")
            prov_to = os.path.join(d, "to.route.json")
            rc_to = ka.run_kelvin(
                kdir, pcb, out_to, time_limit=10, provenance_path=prov_to,
                stage_runner=lambda cmd, timeout, env=None, cwd=None: (None, "", ""),
                network_probe=self._ok_net_probe, version_probe=self._ok_ver_probe,
            )
            self.assertEqual(rc_to, 124)
            self.assertFalse(os.path.exists(out_to))
            with open(prov_to, encoding="utf-8") as f:
                self.assertEqual(json.load(f)["status"], ka.STATUS_FAILED)

            # 3) Crash / refusal (exit 1, e.g. HV prompt or gate held) -> failed, never promotes output.
            out_cr = os.path.join(d, "cr.kicad_pcb")
            prov_cr = os.path.join(d, "cr.route.json")
            rc_cr = ka.run_kelvin(
                kdir, pcb, out_cr, time_limit=10, provenance_path=prov_cr,
                stage_runner=lambda cmd, timeout, env=None, cwd=None: (1, "", "high voltage net requires --confirm-hv"),
                network_probe=self._ok_net_probe, version_probe=self._ok_ver_probe,
            )
            self.assertEqual(rc_cr, 1)
            self.assertFalse(os.path.exists(out_cr))
            with open(prov_cr, encoding="utf-8") as f:
                pc = json.load(f)
            self.assertEqual(pc["status"], ka.STATUS_FAILED)
            self.assertEqual(pc["outcome"], ka.OUTCOME_CRASH)
            self.assertIn("high voltage", pc["refusal_reason"])

            # 4) Signal kill (-11) -> 139.
            rc_sig = ka.run_kelvin(
                kdir, pcb, out_cr, time_limit=10, provenance_path=prov_cr,
                stage_runner=lambda cmd, timeout, env=None, cwd=None: (-11, "", ""),
                network_probe=self._ok_net_probe, version_probe=self._ok_ver_probe,
            )
            self.assertEqual(rc_sig, 139)

            # 5) Exit 0 without writing output -> failed (no_output).
            rc_no = ka.run_kelvin(
                kdir, pcb, out_cr, time_limit=10, provenance_path=prov_cr,
                stage_runner=lambda cmd, timeout, env=None, cwd=None: (0, "", ""),
                network_probe=self._ok_net_probe, version_probe=self._ok_ver_probe,
            )
            self.assertEqual(rc_no, 1)
            with open(prov_cr, encoding="utf-8") as f:
                self.assertEqual(json.load(f)["outcome"], ka.OUTCOME_NO_OUTPUT)


class ClassificationEvaluationAndSuiteTests(unittest.TestCase):
    def test_classify_kelvin_row_all_cases(self):
        def phys_drc(violations=(), unconnected=(), *, truncated=False):
            raw = {
                "kicad_version": "10.0.9",
                "coordinate_units": "mm",
                "included_severities": ["error", "warning"],
                "violations": list(violations),
                "unconnected_items": list(unconnected),
            }
            if truncated:
                raw["unconnected_truncated"] = True
            return {
                "kicad_version": "10.0.9",
                "violation_types": {},
                "unconnected_truncated": truncated,
                "physical_report": raw,
            }

        def make_viol(kind, idx=0, severity="error"):
            return {
                "type": kind,
                "severity": severity,
                "description": f"{kind} {idx}",
                "items": [{"description": f"Track [SIG] on F.Cu", "uuid": f"u-{idx}",
                           "pos": {"x": float(idx), "y": 1.0}}],
            }

        # Clean complete output.
        clean_row = {
            "board": "b_clean",
            "kicad_version": "10.0.9",
            "router_exit": 0,
            "timed_out": False,
            "score": {"connections": 10, "routed": 10, "unconnected": 0, "off_board": 0},
            "new_violations": [],
            "drc": phys_drc(),
            "unrouted_baseline": phys_drc(),
            "provenance": {"status": "complete", "outcome": "ok", "source_unchanged": True, "rules_preserved": True,
                           "network_isolation": {"blocked": True}},
        }
        self.assertEqual(ka.classify_kelvin_row(clean_row), (ka.STATUS_COMPLETE, None))
        self.assertEqual(ka.classify_kelvin_row(clean_row, require_physical=True), (ka.STATUS_COMPLETE, None))

        # Incomplete route (open pad groups > 0) -> partial, NEVER complete.
        partial_row = dict(clean_row, board="b_partial",
                           score={"connections": 10, "routed": 7, "unconnected": 3, "off_board": 0})
        st, reason = ka.classify_kelvin_row(partial_row)
        self.assertEqual(st, ka.STATUS_PARTIAL)
        self.assertIn("3 open pad groups", reason)

        # All connections routed BUT new KiCad DRC violation -> failed, NEVER complete.
        drc_bad = dict(clean_row, board="b_drc",
                       drc=phys_drc(violations=[make_viol("clearance", 1)]),
                       new_violations=["clearance|a|b"])
        st_drc, reason_drc = ka.classify_kelvin_row(drc_bad)
        self.assertEqual(st_drc, ka.STATUS_FAILED)
        self.assertIn("1 new KiCad DRC", reason_drc)

        # Truncated DRC violation cap (499 clearance, 199 other) -> failed, NEVER complete.
        trunc_clr = dict(clean_row, board="b_trunc_clr",
                         drc=phys_drc(violations=[make_viol("clearance", i) for i in range(kr.drc_limit("clearance"))]))
        self.assertEqual(ka.classify_kelvin_row(trunc_clr)[0], ka.STATUS_FAILED)
        trunc_tw = dict(clean_row, board="b_trunc_tw",
                        drc=phys_drc(violations=[make_viol("track_width", i) for i in range(kr.DRC_TYPE_CAP)]))
        self.assertEqual(ka.classify_kelvin_row(trunc_tw)[0], ka.STATUS_FAILED)

        # Truncated unconnected_items on input or output -> failed under the one shared completeness rule.
        trunc_open_in = dict(clean_row, board="b_large_in",
                             unrouted_baseline=phys_drc(truncated=True))
        self.assertEqual(ka.classify_kelvin_row(trunc_open_in)[0], ka.STATUS_FAILED)
        trunc_open_out = dict(clean_row, board="b_large_out",
                              drc=phys_drc(truncated=True))
        self.assertEqual(ka.classify_kelvin_row(trunc_open_out)[0], ka.STATUS_FAILED)
        # 498 opens (one below the 499 limit) is complete; 499 opens fails.
        open_item = {"type": "unconnected_items", "severity": "error", "description": "open",
                     "items": [{"description": "Pad 1 [A]", "pos": {"x": 1.0, "y": 1.0}}]}
        below_open = dict(clean_row, board="b_498", unrouted_baseline=phys_drc(unconnected=[open_item] * 498))
        self.assertEqual(ka.classify_kelvin_row(below_open), (ka.STATUS_COMPLETE, None))
        at_open = dict(clean_row, board="b_499", unrouted_baseline=phys_drc(unconnected=[open_item] * 499))
        self.assertEqual(ka.classify_kelvin_row(at_open)[0], ka.STATUS_FAILED)

        # Exit 2 with 0 open pad groups -> partial, NEVER complete.
        exit2 = dict(clean_row, router_exit=2)
        self.assertEqual(ka.classify_kelvin_row(exit2)[0], ka.STATUS_PARTIAL)

        for change in ({"provenance": {}}, {"router_exit": 1}, {"router_exit": None},
                       {"score": None}, {"score": kr.score(1, -1)}, {"kicad_version": "10.0.8"},
                       {"score": kr.score(10, 2), "drc": phys_drc(violations=[make_viol("clearance", 9)]),
                        "new_violations": ["clearance"]}):
            with self.subTest(change=change):
                self.assertEqual(ka.classify_kelvin_row(dict(clean_row, **change))[0], "failed")
        for change in ({"status": "failed"}, {"exit_code": 1}, {"outcome": "crash"}, {"outcome": "no_output"},
                       {"network_isolation": {"blocked": False}}, {"failed_stage": "route"}):
            row = dict(clean_row, provenance=dict(clean_row["provenance"], **change))
            self.assertEqual(ka.classify_kelvin_row(row)[0], "failed")
            summary = ka.summarize_suite([dict(row, status="complete")])
            self.assertEqual((summary["complete"], summary["scored"]), (0, 0))
        for change in ({"status": "partial"}, {"outcome": "partial"}, {"exit_code": 2}):
            row = dict(clean_row, provenance=dict(clean_row["provenance"], **change))
            self.assertEqual(ka.classify_kelvin_row(row)[0], "partial")

        # Summary keeps complete, partial, failed, unavailable strictly separate.
        unavail_row = {
            "board": "b_missing",
            "status": ka.STATUS_UNAVAILABLE,
            "refusal_reason": "missing board",
            "provenance": {"status": "unavailable", "outcome": "unavailable"},
        }
        rows = [
            dict(clean_row, status=ka.STATUS_COMPLETE),
            dict(partial_row, status=ka.STATUS_PARTIAL, refusal_reason="3 open pad groups remaining"),
            dict(drc_bad, status=ka.STATUS_FAILED, refusal_reason="1 new KiCad DRC violations"),
            unavail_row,
        ]
        summary = ka.summarize_suite(rows)
        self.assertEqual(summary["total_boards"], 4)
        self.assertEqual(summary["complete"], 1)
        self.assertEqual(summary["partial"], 1)
        self.assertEqual(summary["failed"], 1)
        self.assertEqual(summary["unavailable"], 1)
        self.assertEqual(summary["scored"], 3)
        self.assertEqual(summary["routed_connections"], 27)
        self.assertEqual(summary["total_connections"], 30)
        self.assertEqual(summary["open_pad_groups"], 3)
        self.assertEqual(summary["new_drc_violations"], 1)
        self.assertEqual(sorted(summary["refusals"]), ["b_drc", "b_missing", "b_partial"])

    def test_evaluate_board_missing_clean_incomplete_and_source_mutated(self):
        with tempfile.TemporaryDirectory() as d:
            # Missing board -> unavailable without invoking kr.run.
            row_miss = ka.evaluate_board(os.path.join(d, "missing.kicad_pcb"), os.path.join(d, "out"))
            self.assertEqual(row_miss["status"], ka.STATUS_UNAVAILABLE)
            self.assertIn("missing board", row_miss["refusal_reason"])

            pcb = _write_sample_board(os.path.join(d, "src"), "eval_ok")
            kdir, _ = _make_fake_kelvin_dir(d)

            failed = ka.evaluate_board(pcb, os.path.join(d, "error"), kelvin_dir=kdir,
                                       run_fn=mock.Mock(side_effect=SystemExit("kicad-cli drc failed")))
            self.assertEqual(failed["status"], "failed")
            self.assertEqual(failed["refusal_reason"], "kicad-cli drc failed")

            # Clean evaluated board.
            def fake_kr_clean(board_path, outdir, template, router_args, **kwargs):
                self.assertIn("run-kelvin", template)
                clean_phys = {
                    "kicad_version": "10.0.9",
                    "coordinate_units": "mm",
                    "included_severities": ["error", "warning"],
                    "violations": [],
                    "unconnected_items": [],
                }
                return {
                    "board": "eval_ok",
                    "router_exit": 0,
                    "timed_out": False,
                    "route_seconds": 1.25,
                    "score": {"connections": 5, "routed": 5, "unconnected": 0, "off_board": 0},
                    "new_violations": [],
                    "drc": {"violation_types": {}, "unconnected_truncated": False, "kicad_version": "10.0.9",
                            "physical_report": clean_phys},
                    "unrouted_baseline": {"violation_types": {}, "unconnected_truncated": False,
                                          "physical_report": clean_phys},
                    "provenance": {"status": "complete", "outcome": "ok", "source_unchanged": True, "rules_preserved": True,
                                   "network_isolation": {"blocked": True}},
                }

            row_ok = ka.evaluate_board(pcb, os.path.join(d, "out_ok"), kelvin_dir=kdir, run_fn=fake_kr_clean)
            self.assertEqual(row_ok["status"], ka.STATUS_COMPLETE)
            self.assertTrue(row_ok["clean"])
            self.assertEqual(row_ok["open_pad_groups"], 0)
            self.assertEqual(row_ok["new_violation_count"], 0)

            # Outer source mutation guard catches mutation during evaluation!
            def fake_kr_mutates(board_path, outdir, template, router_args, **kwargs):
                with open(board_path, "a", encoding="utf-8") as f:
                    f.write("\n; mutated externally\n")
                return fake_kr_clean(board_path, outdir, template, router_args, **kwargs)

            row_mut = ka.evaluate_board(pcb, os.path.join(d, "out_mut"), kelvin_dir=kdir, run_fn=fake_kr_mutates)
            self.assertEqual(row_mut["status"], ka.STATUS_FAILED)
            self.assertFalse(row_mut["clean"])
            self.assertIn("source mutated", row_mut["refusal_reason"])

    def test_kicad_roundtrip_propagates_kelvin_refusal_outcomes(self):
        with tempfile.TemporaryDirectory() as d:
            board = _write_sample_board(os.path.join(d, "src"), "tiny")
            stripped = os.path.join(d, "tiny.stripped.kicad_pcb")
            dsn = os.path.join(d, "tiny.dsn")
            with open(stripped, "w", encoding="utf-8") as f:
                f.write(SAMPLE_BOARD)
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb tiny)")

            for outcome, reason in (
                ("rule_changed", "altered design rules: board setup rules changed"),
                ("source_mutated", "source mutated during kelvin run"),
                ("network_block_unavailable", "unshare -rn unavailable"),
            ):
                with self.subTest(outcome=outcome):
                    outdir = os.path.join(d, outcome)
                    os.makedirs(outdir, exist_ok=True)
                    report_path = os.path.join(outdir, "tiny.route.json")

                    def fake_run_tree(cmd, timeout):
                        self.assertEqual(cmd[cmd.index("--source-board") + 1], board)
                        with open(report_path, "w", encoding="utf-8") as f:
                            json.dump({
                                "backend": "cpu",
                                "outcome": outcome,
                                "refusal_reason": reason,
                                "failed_stage": "rule_guard",
                                "stages": [],
                            }, f)
                        return 1, "", ""

                    with mock.patch.object(kr, "prepare", return_value=(stripped, dsn)), \
                         mock.patch.object(kr, "project_rules", return_value=[]), \
                         mock.patch.object(kr, "drc", return_value={"violations": 0, "signatures": []}), \
                         mock.patch.object(kr, "run_tree", side_effect=fake_run_tree):
                        row = kr.run(board, outdir, "python other_routers.py run-kelvin --provenance {report} {pcb} {pcb_out}", [])
                    self.assertEqual(row["error"], reason)
                    self.assertEqual(row["status"], "unavailable" if outcome == "network_block_unavailable" else "failed")
                    self.assertEqual(row["provenance"]["outcome"], outcome)

    def test_roundtrip_requires_verified_output_and_uses_kicad_for_status(self):
        with tempfile.TemporaryDirectory() as d:
            board = _write_sample_board(os.path.join(d, "src"), "tiny")
            stripped = _write_sample_board(d, "tiny")
            template = "python other_routers.py run-kelvin --provenance {report} {pcb} {pcb_out}"
            drc = {
                "kicad_version": "10.0.9",
                "signatures": [],
                "violation_types": {},
                "physical_report": {
                    "kicad_version": "10.0.9",
                    "coordinate_units": "mm",
                    "included_severities": ["error", "warning"],
                    "violations": [],
                    "unconnected_items": [],
                },
            }

            def route(cmd, timeout):
                Path(d, "tiny.routed.kicad_pcb").write_text(SAMPLE_ROUTED, encoding="utf-8")
                if verified:
                    Path(d, "tiny.route.json").write_text(json.dumps({
                        "backend": "cpu", "status": "complete", "outcome": "ok", "stages": [],
                        "source_unchanged": True, "rules_preserved": True,
                        "network_isolation": {"blocked": True},
                    }), encoding="utf-8")
                return 0, "", ""

            with mock.patch.object(kr, "prepare", return_value=(stripped, os.path.join(d, "tiny.dsn"))), \
                 mock.patch.object(kr, "run_tree", side_effect=route), \
                 mock.patch.object(kr, "drc", return_value=drc), \
                 mock.patch.object(kr, "finish_routed_board") as finish, \
                 mock.patch.object(kr, "scored", return_value=(kr.score(2, 1), {})), \
                 mock.patch.object(kr, "per_net_results", return_value=None), \
                 mock.patch.object(kr, "copper_stats", return_value={}), \
                 mock.patch.object(kr, "class_width_issues", return_value=[]), \
                 mock.patch.object(kr, "original_routing", return_value={}):
                verified = False
                rejected = kr.run(board, d, template, [])
                self.assertEqual(rejected["status"], "failed")
                self.assertNotIn("score", rejected)
                finish.assert_not_called()
                verified = True
                partial = kr.run(board, d, template, [])
                finish.assert_called_once()
                self.assertEqual(partial["status"], "partial")
                self.assertEqual(partial["open_pad_groups"], 1)
                self.assertFalse(partial["clean"])

    def test_graph_does_not_count_a_partial_exit_as_clean(self):
        row = dict(board="x", route_seconds=1, score=kr.score(1, 0), new_violations=[],
                   copper={"tracks": 1, "vias": 0})
        for status in ("partial", "complete"):
            stats = benchmark_graph.summarize(
                ["x"], [dict(row, label="hyperroute"), dict(row, label="kelvin", status=status)])
            self.assertEqual(stats["kelvin"].clean, int(status == "complete"))

    def test_missing_demos_are_explicit_refusals(self):
        with tempfile.TemporaryDirectory() as d, mock.patch("bench.demo_boards", return_value=[]):
            report = os.path.join(d, "res.json")
            self.assertEqual(ka.main(["evaluate", "--demos", "--out", d, "--json", report]), 0)
            data = json.loads(Path(report).read_bytes())
            self.assertEqual(data["summary"]["unavailable"], 8)
            self.assertEqual(set(data["summary"]["refusals"]), set(benchmark_graph.suites()["demos"]))

    def test_sweep_provenance_and_scores(self):
        path = Path(ROOT, "bench/sweeps/2026-12-27_item495-kelvin/results.json")
        record = json.loads(path.read_bytes())
        self.assertEqual(record["kicad_version"], "10.0.9")
        self.assertRegex(record["kelvin_commit"], r"^[a-f0-9]{40}$")
        self.assertRegex(record["kelvin_binary_sha256"], r"^[a-f0-9]{64}$")
        self.assertEqual(ka.summarize_suite(record["rows"]), record["summary"])
        for suite, names in benchmark_graph.suites().items():
            rows = [r for r in record["rows"] if r["suite"] == suite]
            self.assertCountEqual([r["board"] for r in rows], names)
            self.assertEqual(ka.summarize_suite(rows), record["by_suite"][suite])
            for row in rows:
                with self.subTest(board=row["board"]):
                    prov = row["provenance"]
                    for key in ("kelvin_commit", "kelvin_version", "kelvin_describe"):
                        self.assertEqual(prov[key], record[key])
                    self.assertEqual(prov["binary_sha256"], record["kelvin_binary_sha256"])
                    self.assertEqual(row["kicad_version"], record["kicad_version"])
                    self.assertTrue(prov["source_unchanged"])
                    self.assertTrue(prov["network_isolation"]["blocked"])
                    self.assertEqual(prov["network_isolation"]["method"], "unshare -rn")
                    self.assertEqual(prov["binary_path"], "<kelvin>/target/release/kelvin")
                    self.assertEqual(prov["stages"][0]["command"][:4], ["unshare", "-rn", "--", prov["binary_path"]])
                    self.assertEqual(prov["options"]["max_seconds"], 120)
                    self.assertEqual(prov["stages"][0]["command"][-3:], ["--json", "--max-seconds", "120"])
                    stripped = f"<out>/{suite}/{row['board']}.kicad_pcb"
                    self.assertRegex(prov["inputs"][stripped], r"^[a-f0-9]{64}$")
                    for key, digest in row["inputs"].items():
                        if not key.endswith(".dsn"):
                            self.assertEqual(prov["inputs"][key], digest)
                    self.assertEqual(ka.classify_kelvin_row(row)[0], row["status"])
                    self.assertEqual(row["clean"], row["status"] == "complete")
                    if row["status"] != "complete":
                        self.assertTrue(row["refusal_reason"])
                    if row["score"] is not None:
                        self.assertTrue(prov["rules_preserved"])
                        self.assertEqual(row["open_pad_groups"], row["score"]["unconnected"])
                        self.assertEqual(row["new_violation_count"], len(row["new_violations"]))
                    else:
                        self.assertEqual(row["status"], "failed")

    def test_cli_dispatch_and_probe_helpers(self):
        with mock.patch.object(orr, "run_kelvin", return_value=0) as m_rk:
            rc = orr.main([
                "run-kelvin", "--kelvin-dir", "/tmp/k", "--time-limit", "120",
                "--provenance", "/tmp/p.json",
                "--extra-arg=--retry", "a.kicad_pcb", "b.kicad_pcb",
            ])
            self.assertEqual(rc, 0)
            m_rk.assert_called_once_with(
                "/tmp/k", "a.kicad_pcb", "b.kicad_pcb",
                time_limit=120.0, provenance_path="/tmp/p.json",
                source_board=None, kelvin_bin=None,
                extra_args=["--retry"],
            )

        with mock.patch.object(ka, "run_kelvin", return_value=0) as m_ka:
            rc2 = ka.main(["run", "--kelvin-dir", "/tmp/k", "a.kicad_pcb", "b.kicad_pcb"])
            self.assertEqual(rc2, 0)
            m_ka.assert_called_once()

        # Probe helpers on POSIX vs Windows / missing unshare.
        with mock.patch.object(os, "name", "nt"):
            ok_w, _, err_w = ka.probe_network_isolation()
            self.assertFalse(ok_w)
            self.assertIn("Windows", err_w)

        with mock.patch.object(os, "name", "posix"), mock.patch.object(ka.shutil, "which", return_value=None):
            ok, bin_path, err = ka.probe_network_isolation()
            self.assertFalse(ok)
            self.assertIsNone(bin_path)
            self.assertIn("unshare", err)

        with mock.patch.object(os, "name", "posix"), \
             mock.patch.object(ka.shutil, "which", return_value="/usr/bin/unshare"):
            ok, bin_path, err = ka.probe_network_isolation(runner=lambda cmd, t: (0, "", ""))
            self.assertTrue(ok)
            self.assertEqual(bin_path, "/usr/bin/unshare")
            self.assertIsNone(err)

            ok2, _, err2 = ka.probe_network_isolation(runner=lambda cmd, t: (1, "", "Operation not permitted"))
            self.assertFalse(ok2)
            self.assertIn("Operation not permitted", err2)

            def raise_probe(cmd, t):
                raise OSError("denied")

            ok3, _, err3 = ka.probe_network_isolation(runner=raise_probe)
            self.assertFalse(ok3)
            self.assertIn("denied", err3)

        with tempfile.TemporaryDirectory() as d:
            kdir, bpath = _make_fake_kelvin_dir(d)
            vinfo = ka.probe_kelvin_version(
                bpath, kdir, unshare_bin="/usr/bin/unshare",
                env={"HOME": d}, stage_runner=lambda cmd, t, **kw: (0, "kelvin 0.2.6\n", ""),
            )
            self.assertEqual(vinfo["cli_version"], "kelvin 0.2.6")
            self.assertIsNotNone(vinfo["binary_sha256"])

            # evaluate CLI subcommand writes valid JSON summary.
            pcb = _write_sample_board(os.path.join(d, "src"), "cli_eval")
            out_json = os.path.join(d, "res.json")
            fake_row = {
                "board": "cli_eval",
                "router_exit": 0,
                "kicad_version": "10.0.9",
                "provenance": {"status": "complete", "outcome": "ok", "source_unchanged": True,
                               "rules_preserved": True, "network_isolation": {"blocked": True}},
                "label": "kelvin",
                "status": ka.STATUS_COMPLETE,
                "clean": True,
                "open_pad_groups": 0,
                "new_violation_count": 0,
                "route_seconds": 0.5,
                "score": {"connections": 2, "routed": 2, "unconnected": 0, "off_board": 0},
                "new_violations": [],
            }
            with mock.patch.object(ka, "evaluate_board", return_value=fake_row):
                rc_ev = ka.main(["evaluate", "--out", os.path.join(d, "ev"), "--json", out_json, pcb])
            self.assertEqual(rc_ev, 0)
            with open(out_json, encoding="utf-8") as f:
                data = json.load(f)
            self.assertEqual(data["summary"]["complete"], 1)
            self.assertEqual(data["by_suite"]["custom"]["complete"], 1)


if __name__ == "__main__":
    unittest.main()
