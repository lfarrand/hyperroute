# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from report_residency import report
from residency import sha


class ReportResidencyTest(unittest.TestCase):
    def test_reopens_all_rows_and_rejects_changed_study(self):
        here = Path(__file__).resolve().parent
        with TemporaryDirectory() as temp:
            study = Path(temp)
            with ZipFile(here / "studypc-residency.zip") as archive:
                archive.extractall(study)
            metadata = study / "pins.json"
            settings_path = study / "runs/settings.json"
            pins = json.loads(metadata.read_bytes())
            settings = json.loads(settings_path.read_bytes())
            # Use fixture pins for local files omitted from the measurement archive.
            for pin in pins:
                name = pin["Path"].split("\\")[-1]
                local = study / name
                if name.endswith(".dll"):
                    continue
                if not local.exists():
                    local.write_bytes(name.encode())
                pin["Hash"] = sha(local)
                if name in settings["binaries"]:
                    settings["binaries"][name] = sha(local)
            metadata.write_text(json.dumps(pins))
            settings_path.write_text(json.dumps(settings))
            installed = study / "install-pins.json"
            report(study, installed, study)
            self.assertEqual((study / "studypc-residency.md").read_text(),
                             (here / "studypc-residency.md").read_text())
            (study / "residency.exe").write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "artifact pin differs"):
                report(study, installed, study)
