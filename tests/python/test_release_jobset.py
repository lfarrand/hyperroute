#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 605. Use the same synthetic project in the offline and live suites."""
import contextlib
import copy
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import release_jobset as runner

EXAMPLE = ROOT / "tests/fixtures/release_jobset"
REAL_COMMAND = runner.command


def snapshot(folder):
    return {p.name: p.read_bytes() for p in folder.iterdir()}


class Recipient(unittest.TestCase):
    def test_only_the_pinned_recipient_files_enter_the_archive(self):
        job = b'{"schema_version":1,"outputs":[]}'
        bom = b"reference,mpn\nR1,\n"
        proof = dict(schema_version=1, policy_sha256="1" * 64, input_sha256="2" * 64,
                     job_sha256=runner.digest(job), files={"bom.csv": runner.digest(bom)},
                     zero_leakage_verified=True)
        raw = runner.encode(proof)
        files = {runner.MANIFEST: raw, "bom.csv": bom}
        trusted = runner.digest(raw)
        payload = runner.recipient_archive(files, job, trusted)
        self.assertEqual(payload, runner.recipient_archive(files, job, trusted))
        with zipfile.ZipFile(io.BytesIO(payload)) as z:
            self.assertEqual({name: z.read(name) for name in z.namelist()}, files)
        for changed in ({}, {**files, "bom.csv": bytearray(bom)}, {runner.MANIFEST: raw},
                        {**files, "bom.csv": bom + b"secret"}, {**files, "private.txt": b"memo"},
                        {**files, runner.MANIFEST: raw + b" "}):
            with self.assertRaises(ValueError):
                runner.recipient_archive(changed, job, trusted)
        with self.assertRaises(ValueError):
            runner.recipient_archive(files, job + b" ", trusted)
        for change in (dict(zero_leakage_verified=False), dict(input_sha256=""), dict(files={}),
                       dict(schema_version=True)):
            bad = runner.encode({**proof, **change})
            with self.assertRaises(ValueError):
                runner.recipient_archive({**files, runner.MANIFEST: bad}, job, runner.digest(bad))


class Project(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.project = shutil.copytree(EXAMPLE, self.root / "design")
        self.file = self.project / "kr_jobset.json"
        self.spec = json.loads(self.file.read_bytes())
        self.output = self.root / "output"
        self.folder = self.output / "R-1"
        self.manifest = self.folder / runner.MANIFEST
        self.zip = self.folder / "release.zip"

    def job(self, name):
        return next(j for j in self.spec["jobs"] if j["id"] == name)

    def save(self):
        self.file.write_bytes(runner.encode(self.spec))

    def pin(self, name, data):
        (self.project / name).write_bytes(data)
        self.spec["inputs"][name] = runner.digest(data)
        self.save()

    def run_jobs(self, **kwargs):
        return runner.release(self.file, self.output, **kwargs)

    def verify(self, **kwargs):
        return self.run_jobs(verify_only=True, **kwargs)

    def unpublished(self):
        self.assertFalse(self.folder.exists())
        if self.output.exists():
            self.assertEqual(list(self.output.iterdir()), [])


class Schema(Project):
    def test_strict_json(self):
        for data in (b'{"schema_version":1,"schema_ver\\u0073ion":1}', b'{"x":NaN}', b'{"x":Infinity}',
                     b'{}{}', b'{"x":1,}', b'\xff'):
            with self.subTest(data=data), self.assertRaises(ValueError):
                runner.decode(data)

    def test_reject_unsafe_targets(self):
        for bad in ("", "a/", "/etc", "../p", "a//b", "a/../b", "c:/t", "a\\b", "NUL", "com1.csv", "x."):
            self.job("drc")["output"] = bad
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, "drc"):
                runner.plan(self.spec, False)

    def test_order_is_independent_of_input_order(self):
        jobs = runner.plan(self.spec, False)
        self.spec["jobs"].reverse()
        self.assertEqual(runner.plan(self.spec, False), jobs)
        self.assertEqual(jobs[-1]["kind"], "archive_zip")
        self.assertLess(jobs.index(self.job("verify")), jobs.index(self.job("cert")))

    def test_faults_name_the_job_before_starting_tools(self):
        original = self.spec
        for key, changes, error in [
            ("resources", dict(needs=["audit"]), "cycle.*audit"),
            ("cert", dict(needs=["gerber"]), "cert.*drill"),
            ("drc", dict(needs=["gone"]), "drc.*gone"),
            ("drill", dict(output="GERBER/holes"), "drill.*duplicate"),
            ("drc", dict(output="erc"), "drc.*duplicate"),
            ("audit", dict(output="SHA256SUMS"), "audit.*duplicate"),
            ("bom-base", dict(needs=[]), "bom-base.*audit"),
            ("cpl-base", dict(variant="unknown"), "cpl-base.*variant"),
            ("erc", dict(shell="true"), "erc.*expected"),
            ("drc", dict(id="erc"), "erc.*duplicate"),
            ("archive_zip", dict(output="test.tar"), "archive_zip.*ZIP"),
            ("cert", dict(kind="typo"), "cert.*unknown"),
        ]:
            self.spec = copy.deepcopy(original)
            self.job(key).update(changes)
            self.save()
            with self.subTest(key=key, changes=changes), mock.patch.object(runner, "command") as run:
                with self.assertRaisesRegex(ValueError, error):
                    self.run_jobs()
                run.assert_not_called()
                self.unpublished()

    def test_skipped_and_missing_jobs(self):
        for key in ("drc", "erc", "resources", "audit", "cpl-Lite", "verify", "cert", "step", "archive_zip"):
            spec = copy.deepcopy(self.spec)
            spec["jobs"].remove(self.job(key))
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, self.job(key)["kind"]):
                runner.plan(spec, False)
        self.job("archive_zip")["needs"].remove("step")
        with self.assertRaisesRegex(ValueError, "archive_zip.*step"):
            runner.plan(self.spec, False)

    def test_required_resources(self):
        self.spec["profile"]["resources"] = ["model.step"]
        self.save()
        with self.assertRaisesRegex(ValueError, "resources.*model.step"):
            self.run_jobs()
        self.pin("model.step", b"model")
        (self.project / "model.step").unlink()
        with self.assertRaisesRegex(ValueError, "resources.*missing"):
            self.run_jobs()
        project = b'{"schematic":{"page_layout_descr_file":"page.kicad_wks"}}'
        with self.assertRaisesRegex(ValueError, "unpinned template"):
            runner.check_resources({"a.kicad_pro": project})
        runner.check_resources({"a.kicad_pro": project, "page.kicad_wks": b"(kicad_wks)"})
        for name, design in [("a.kicad_sch", b'(kicad_sch (sheet (property "Sheetfile" "b.kicad_sch")))'),
                             ("a.kicad_pcb", b'(kicad_pcb (footprint "X" (model "b.step")))')]:
            with self.assertRaisesRegex(ValueError, "unpinned"):
                runner.check_resources({name: design})
        self.unpublished()

    def test_partial_exports_are_not_success(self):
        for kind, files in [
                ("step", {"board.step": b"ISO-10303-21;"}),
                ("ipc2581", {"board.xml": b"<other/>"}),
                ("odbpp", {"matrix/matrix": b""}),
                ("gerber", {"job.gbrjob": b'{"FilesAttributes":[{"Path":"lost.gbr"}]}'}),
                ("drill", {"board.drl": b"M48"})]:
            with self.subTest(kind=kind), self.assertRaisesRegex(ValueError, "incomplete"):
                runner.check_export(kind, files)

    def test_stale_rule_or_waiver(self):
        rules = "test.kicad_dru"
        (self.project / rules).write_bytes(b"(version 1)")
        with self.assertRaisesRegex(ValueError, "unpinned"):
            self.run_jobs()
        self.pin(rules, b"(version 1)")
        self.spec["profile"]["active_waivers"] = ["approval.json"]
        self.pin("approval.json", b'{"id":"local-1"}')
        for name in (rules, "approval.json", "test.kicad_pcb", "test.kicad_sch"):
            path = self.project / name
            raw = path.read_bytes()
            path.write_bytes(raw + b" ")
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "stale input " + name):
                self.run_jobs()
            path.write_bytes(raw)
        self.unpublished()


class Offline(Project):
    def setUp(self):
        super().setUp()
        # Exercise the normal runner with only the two installed programs replaced.
        keep = runner.GATES | runner.ASSEMBLY | {"archive_zip"}
        jobs = [j for j in self.spec["jobs"] if j["kind"] in keep]
        self.spec["jobs"] = jobs
        jobs[-1]["needs"] = [j["id"] for j in jobs[:-1]]
        self.spec["profile"]["required_jobs"] = ["bom", "cpl", "drawings"]
        self.save()
        self.audit = dict(input_board_sha256=self.spec["inputs"]["test.kicad_pcb"],
                          report_meta=dict(fab_profile=self.spec["profile"]["name"]),
                          verdict=dict(exit_code=0, verdict="complete-clean", checks_not_run=[]))
        self.failure = None
        patch = mock.patch.object(runner, "command", side_effect=self.tool)
        self.command = patch.start()
        self.addCleanup(patch.stop)

    def tool(self, cwd, program, *args):
        if program == sys.executable:
            return REAL_COMMAND(cwd, program, *args)
        if args == ("version",):
            return b"10.0.9\n"
        if args == ("--version",):
            return b"hyperroute fixture\n"
        if args[0] == "--pcb-in":
            args[-1].write_bytes(runner.encode(self.audit))
        else:
            kind = args[1]
            self.assertIn("--exit-code-violations", args)
            report = dict(source=args[-1], kicad_version="10.0.9", included_severities=["error"])
            violations = ["failed"] if kind == self.failure else []
            if kind == "erc":
                report["sheets"] = [{"violations": violations}]
            else:
                report.update(violations=violations, unconnected_items=[], schematic_parity=[])
            args[-2].write_bytes(runner.encode(report))
        return b""

    def external(self, code):
        archive = self.job("archive_zip")
        self.spec["jobs"].append(dict(kind="external", id="final", needs=archive["needs"],
                                      output="final", argv=[sys.executable, "-c", code]))
        archive["needs"] = ["final"]
        self.save()

    def test_job_gates_and_atomic_failure(self):
        for self.failure in ("erc", "drc"):
            with self.assertRaisesRegex(ValueError, self.failure):
                self.run_jobs()
            self.unpublished()
        self.failure = None
        for change in (dict(exit_code=2), dict(verdict="incomplete"), dict(checks_not_run=["custom_rules"])):
            previous = self.audit["verdict"].copy()
            self.audit["verdict"].update(change)
            with self.assertRaisesRegex(ValueError, "audit"):
                self.run_jobs()
            self.unpublished()
            self.audit["verdict"] = previous
        self.audit["input_board_sha256"] = "0" * 64
        with self.assertRaisesRegex(ValueError, "stale board audit"):
            self.run_jobs()
        self.unpublished()

    def test_external_command_requires_opt_in_and_is_never_run_by_verifier(self):
        marker = self.root / "marker"
        self.external(f"from pathlib import Path; Path({str(marker)!r}).touch(); print('checked')")
        with self.assertRaisesRegex(ValueError, "final.*--allow-external-job"):
            self.run_jobs()
        self.command.assert_not_called()
        self.assertFalse(marker.exists())
        self.unpublished()
        self.run_jobs(allow_external=True)
        self.assertTrue(marker.exists())
        self.assertIs(json.loads(self.manifest.read_bytes())["non_hermetic"], True)
        marker.unlink()
        self.command.reset_mock()
        self.verify()
        self.command.assert_not_called()
        self.assertFalse(marker.exists())

    def test_final_job_or_zip_failure_leaves_nothing(self):
        self.external("raise SystemExit(3)")
        with self.assertRaisesRegex(ValueError, "final.*failed"):
            self.run_jobs(allow_external=True)
        self.unpublished()
        self.job("final")["argv"][-1] = "print('ok')"
        self.save()
        with mock.patch.object(runner, "archive", side_effect=OSError("disk full")):
            with self.assertRaisesRegex(ValueError, "archive_zip.*disk full"):
                self.run_jobs(allow_external=True)
        self.unpublished()

    def test_inputs_change_during_last_job(self):
        path = self.project / "test.kicad_pcb"
        self.external(f"from pathlib import Path; Path({str(path)!r}).write_bytes(b'changed')")
        with self.assertRaisesRegex(ValueError, "archive_zip.*stale input"):
            self.run_jobs(allow_external=True)
        self.unpublished()

    def test_repeat_and_detect_conflicts(self):
        with mock.patch("socket.socket", side_effect=AssertionError("network")):
            sha = self.run_jobs()
            self.assertEqual(self.verify(trusted=sha), sha)
            with self.assertRaisesRegex(ValueError, "approval"):
                self.verify(trusted="0" * 64)
            previous = snapshot(self.folder)
            self.assertEqual(self.run_jobs(), sha)
            self.audit["extra"] = "changed"
            with self.assertRaisesRegex(ValueError, "conflicting contents"):
                self.run_jobs()
            self.pin("test.kicad_dru", b"(version 1)")
            for check in (self.verify, self.run_jobs):
                with self.assertRaisesRegex(ValueError, "obsolete"):
                    check()
            self.assertEqual(previous, snapshot(self.folder))

    def test_file_inventory_and_manifest_tampering(self):
        self.run_jobs()
        extra = self.folder / "old.gbr"
        extra.touch()
        for operation in (self.verify, self.run_jobs):
            with self.assertRaisesRegex(ValueError, "untracked.*old.gbr"):
                operation()
        extra.unlink()
        for path in self.folder.iterdir():
            raw = path.read_bytes()
            path.unlink()
            with self.assertRaisesRegex(ValueError, "missing"):
                self.verify()
            path.write_bytes(raw + b" ")
            with self.assertRaisesRegex(ValueError, "changed"):
                self.verify()
            path.write_bytes(raw)
        record = json.loads(self.manifest.read_bytes())
        record["jobs"][0]["status"] = "skipped"
        self.manifest.write_bytes(runner.encode(record))
        with self.assertRaisesRegex(ValueError, "failed job"):
            self.verify()

    def test_missing_changed_or_extra_member_with_updated_outer_digest(self):
        self.run_jobs()
        with zipfile.ZipFile(self.zip) as z:
            original = {name: z.read(name) for name in z.namelist()}
        name = "bom-base/bom.csv"
        for fault in ("missing", "changed", "extra"):
            entries = original.copy()
            if fault == "missing":
                del entries[name]
            elif fault == "changed":
                entries[name] += b"R2"
            else:
                entries["extra.txt"] = b"obsolete"
            blob = runner.archive(entries)
            self.zip.write_bytes(blob)
            (self.folder / runner.SUMS).write_text(
                f"{runner.digest(self.manifest.read_bytes())}  {runner.MANIFEST}\n"
                f"{runner.digest(blob)}  release.zip\n", encoding="ascii")
            with self.subTest(fault=fault), self.assertRaises((ValueError, KeyError)):
                self.verify()

    def test_verifier_rejects_rehashed_failure_or_different_assembly(self):
        self.run_jobs()
        jobs = runner.plan(self.spec, False)
        record = json.loads(self.manifest.read_bytes())
        with zipfile.ZipFile(self.zip) as z:
            original = {job["id"]: {path.removeprefix(job["output"] + "/"): z.read(path)
                                    for path in row["files"]}
                        for job, row in zip(jobs, record["jobs"])}
        for key, error in (("drc", "DRC failed"), ("bom-Lite", "assembly mismatch")):
            outputs = copy.deepcopy(original)
            if key == "drc":
                report = json.loads(outputs[key]["drc.json"])
                report["unconnected_items"] = ["R1"]
                outputs[key]["drc.json"] = runner.encode(report)
            else:
                outputs[key] = outputs["bom-base"]
            for name, data in runner.bundle(self.spec, jobs, outputs, record["tools"]).items():
                (self.folder / name).write_bytes(data)
            with self.assertRaisesRegex(ValueError, error):
                self.verify()

    def test_cli(self):
        args = [str(self.file), "--output", str(self.output)]
        with contextlib.redirect_stdout(io.StringIO()) as stdout:
            self.assertEqual(runner.main(["--run-jobset", *args]), 0)
            self.assertEqual(runner.main(["--verify-jobset", *args]), 0)
        self.assertEqual(stdout.getvalue().splitlines(), [self.verify()] * 2)
        self.zip.unlink()
        with contextlib.redirect_stderr(io.StringIO()) as stderr:
            self.assertEqual(runner.main(["--verify-jobset", *args]), 1)
        self.assertIn("release.zip", stderr.getvalue())


class Live(Project):
    def setUp(self):
        super().setUp()
        router = os.environ.get("KR_ROUTER")
        if not router or not Path(router).is_file() or not shutil.which("kicad-cli"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER and install KiCad 10.0.9")
            self.skipTest("Set KR_ROUTER and install KiCad 10.0.9")
        self.router = Path(router).resolve()

    def test_two_complete_releases(self):
        original = snapshot(self.project)
        first = self.run_jobs(router=self.router)
        other = self.root / "second"
        self.assertEqual(runner.release(self.file, other, router=self.router), first)
        self.assertEqual(snapshot(self.folder), snapshot(other / "R-1"))
        self.assertEqual(snapshot(self.project), original)
        with mock.patch.object(runner, "command", side_effect=AssertionError("tool ran")):
            self.assertEqual(self.verify(), first)
        with zipfile.ZipFile(self.zip) as z:
            self.assertEqual(z.namelist(), sorted(z.namelist()))
            self.assertEqual(z.read(runner.MANIFEST), self.manifest.read_bytes())
            for entry in z.infolist():
                self.assertEqual(entry.date_time, (1980, 1, 1, 0, 0, 0))
                self.assertNotIn(b"\r", z.read(entry))
                self.assertNotIn(str(self.root).encode(), z.read(entry))
            for kind in ("bom", "cpl"):
                self.assertIn(b"R1", z.read(f"{kind}-base/{kind}.csv"))
                self.assertNotIn(b"R1", z.read(f"{kind}-Lite/{kind}.csv"))
            self.assertIn(b'populate="false"', z.read("ipc2581-Lite/board.xml"))
            self.assertIn(b".no_pop", z.read("odbpp-Lite/steps/pcb/layers/comp_+_top/components"))
            self.assertIn(b"ISO-10303-21", z.read("step/board.step"))
            self.assertFalse(json.loads(z.read(runner.MANIFEST))["non_hermetic"])

        # A rule revision can leave every coordinate unchanged. Old plots still need a new release.
        before = snapshot(self.folder)
        self.pin("test.kicad_dru", b"(version 1)\n")
        for operation in (self.verify, self.run_jobs):
            with self.assertRaisesRegex(ValueError, "obsolete release"):
                operation()
        self.assertEqual(snapshot(self.folder), before)

    def test_real_drc_error_stops_before_exports(self):
        self.job("audit")["needs"].append("drc")
        name = "test.kicad_pcb"
        self.pin(name, (self.project / name).read_bytes().replace(b"(at 15 15)", b"(at 10 15)"))
        with mock.patch.object(runner, "export", side_effect=AssertionError("export after DRC failure")):
            with self.assertRaisesRegex(ValueError, "drc.*failed"):
                self.run_jobs(router=self.router)
        self.unpublished()

    def test_stale_plot_and_bad_oracle(self):
        original_export = runner.export

        def moved(*args):
            original_export(*args)
            if args[2] == "gerber":
                plot = args[3] / "test-F_Cu.gbr"
                plot.write_bytes(plot.read_bytes().replace(b"X15000000", b"X16000000"))

        with mock.patch.object(runner, "export", side_effect=moved):
            with self.assertRaisesRegex(ValueError, "verify.*stale"):
                self.run_jobs(router=self.router)
        self.unpublished()
        self.pin("test.pins", b"pin 1 12000000 -15000000 R1 1 NC\n")
        with self.assertRaisesRegex(ValueError, "cert.*failed"):
            self.run_jobs(router=self.router)
        self.unpublished()


if __name__ == "__main__":
    unittest.main()
