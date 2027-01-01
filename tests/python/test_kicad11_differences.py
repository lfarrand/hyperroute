# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 311. Check the saved matrix offline and probe a separate KiCad 11 CLI if present."""
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "kicad_plugin/hyperroute_ipc"))
import hr_kicad
import kicad_noswig
import kicad_roundtrip as rt

RECORD = ROOT / "bench/sweeps/2026-12-21_item136-kicad11-matrix"
FIXTURE = ROOT / "tests/fixtures/kicad11-identities.kicad_pcb"
NIL = "00000000-0000-0000-0000-000000000000"
RP = "rp2350_fpga_eensy_prePlane"


def uid(number):
    return f"00000000-0000-4000-8000-{number:012}"


def clearance_board():
    # One more pair than the 499 clearance slots. Each track also violates
    # hole clearance to the same plated slot (75 um copper, 175 um hole gap).
    tracks = "\n".join(
        f'(segment (start {x} 4.7) (end {x} 5.7) (width 0.25) (layer "F.Cu") '
        f'(net 1) (uuid "{uid(x + 100)}"))' for x in range(10, 510))
    return f"""(kicad_pcb (version 20241229) (generator "qa")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net 0 "") (net 1 "A") (net 2 "B")
      (gr_rect (start 0 0) (end 520 10) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))
      (footprint "P" (layer "F.Cu") (at 260 4)
        (pad "1" thru_hole oval (at 0 0) (size 510 1) (drill oval 509.8 0.8)
          (layers "*.Cu" "*.Mask") (net 2 "B") (uuid "{uid(10)}")))
      {tracks})"""


class SavedMatrix(unittest.TestCase):
    def test_deltas_preserve_multiplicity(self):
        rows = json.loads((RECORD / "results.json").read_bytes())["boards"]
        diff = json.loads((RECORD / "identity-diff.json").read_bytes())
        self.assertEqual(len(rows), 29)
        self.assertEqual(set(diff), {"interf_u", "orangecrab_ext_pll", RP, "sonde_u",
                                     "splitflap_driver", "ulx3s", "watchy"})
        mismatches = {}
        for row in rows:
            name = row["name"]
            drc, harness = row["input_drc"], row["harness"]
            if row["windows_10"]["identity_sha256"] != drc["wsl_10"]["identity_sha256"]:
                mismatches[name] = (row["windows_10"]["errors"], drc["wsl_10"]["errors"])
            self.assertEqual(row["ipc"]["headless_selection"], "GetSelection and ClearSelection refused")
            self.assertTrue(row["ipc"]["edit_and_restore"])
            for phase, before, after, counts in (
                ("input", drc["wsl_10"], drc["rc"], drc["removed_added"]),
                ("post_ses", harness["result10"], harness["result11"], harness["cross_version_removed_added"]),
            ):
                with self.subTest(board=name, phase=phase):
                    delta = diff.get(name, {}).get(phase, {})
                    old, new = (delta.get(key, []) for key in ("removed", "added"))
                    self.assertEqual([len(old), len(new)], counts)
                    self.assertEqual(before["errors"] - len(old), after["errors"] - len(new))
                    self.assertEqual(before["identity_sha256"] == after["identity_sha256"], not delta)
                    self.assertFalse(set(old) & set(new))
                    for signature in old + new:
                        kind, *ids = signature.split("|")
                        items = [{"uuid": i} for i in reversed(ids)]
                        self.assertEqual(rt.violation_signature({"type": kind, "items": items}), signature)
        self.assertEqual(mismatches, {RP: (1053, 1012)})

    def test_cause_by_board(self):
        diff = json.loads((RECORD / "identity-diff.json").read_bytes())
        # The edge substitutions below cancel one for one. The other changes
        # persist after import only on the two boards with mask differences.
        residual = {
            "orangecrab_ext_pll": ({"clearance": 114, "shorting_items": 1}, {"clearance": 72}),
            RP: ({"clearance": 203, "hole_clearance": 20}, {"clearance": 203}),
            "ulx3s": ({"solder_mask_bridge": 5}, {"solder_mask_bridge": 5}),
            "watchy": ({"solder_mask_bridge": 26}, {"solder_mask_bridge": 29}),
        }
        for name, phases in diff.items():
            for phase, delta in phases.items():
                with self.subTest(board=name, phase=phase):
                    old, new = delta["removed"], delta["added"]
                    if name == "orangecrab_ext_pll":
                        # Only this comparison strips the spurious rule area, never the gate.
                        old = [s.replace("|" + NIL, "") for s in old]
                        self.assertEqual(sum((Counter(old) & Counter(new)).values()), 551)
                        a, b = Counter(old), Counter(new)
                        old, new = (a - b).elements(), (b - a).elements()
                    if name not in ("orangecrab_ext_pll", "watchy"):
                        a, b = ([s for s in side if s.startswith("copper_edge_clearance|")] for side in (old, new))
                        self.assertEqual((len(a), len(b)), (1, 1))
                        self.assertEqual(len(set(a[0].split("|")[1:]) & set(b[0].split("|")[1:])), 1)
                        old, new = ([s for s in side if not s.startswith("copper_edge_clearance|")]
                                    for side in (old, new))
                    counts = tuple(Counter(s.split("|")[0] for s in side) for side in (old, new))
                    expected = ({}, {}) if name == RP and phase == "post_ses" else residual.get(name, ({}, {}))
                    self.assertEqual(counts, expected)

    def test_fixture_geometry(self):
        board = kicad_noswig.parse_board(FIXTURE.read_text())
        self.assertEqual(board["zones"][0]["node"].find("uuid").atom(1), NIL)
        self.assertEqual([t["width_nm"] for t in board["tracks"]], [100000, 250000, 250000])
        self.assertEqual(len(board["vias"]), 2)
        self.assertEqual(len(board["pads"]), 2)
        board = kicad_noswig.parse_board(clearance_board())
        self.assertEqual(len(board["pads"]), 1)
        self.assertEqual(len({t["start_nm"] for t in board["tracks"]}), 500)
        self.assertEqual({t["net"] for t in board["tracks"]}, {"A"})


def candidate_cli():
    override = os.environ.get("KICAD11_CLI")
    paths = [shutil.which(name) for name in ("kicad-cli-11", "kicad-cli-nightly", "kicad-cli")]
    if os.name == "nt":
        root = Path(os.environ["ProgramFiles"]) / "KiCad"
        paths.extend(root.glob("*/bin/kicad-cli.exe"))
    elif sys.platform == "darwin":
        paths.extend(Path("/Applications").glob("KiCad*/KiCad*.app/Contents/MacOS/kicad-cli"))
    versions = []
    candidates = [override] if override else dict.fromkeys(Path(p) for p in paths if p)
    for path in candidates:
        version = rt.run_hidden([str(path), "version"], capture_output=True, text=True,
                                check=True, timeout=30).stdout.strip()
        if re.match(r"^(10\.99|11\.\d+)\b", version):
            return str(path)
        versions.append(version)
    reason = "KiCad 10.99 or 11 required, found " + (", ".join(versions) or "no kicad-cli")
    if override:
        raise AssertionError(reason)
    raise unittest.SkipTest(reason)


class LiveCandidate(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cli = candidate_cli()

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.board = Path(directory.name) / "probe.kicad_pcb"

    def drc(self, text, *flags):
        self.board.write_text(text)
        report = self.board.with_suffix(".json")
        report.unlink(missing_ok=True)
        cmd = [self.cli, "pcb", "drc", "--format", "json", "--severity-error", *flags,
               "-o", str(report), str(self.board)]
        rt.run_hidden(cmd, check=True, timeout=60)
        return Counter(rt.uuid_violation_signature(v) for v in json.loads(report.read_bytes())["violations"])

    def test_identities(self):
        text = FIXTURE.read_text()
        expected = Counter([f"clearance|{uid(10)}|{uid(11)}", f"track_width|{uid(13)}",
                            f"copper_edge_clearance|{uid(4)}|{uid(13)}",
                            f"solder_mask_bridge|{uid(12)}|{uid(14)}",
                            f"solder_mask_bridge|{uid(21)}|{uid(22)}"])
        self.assertEqual(self.drc(text), expected)
        self.assertEqual(self.drc(text.replace("0.960000", "0.959")), expected)
        del expected[f"solder_mask_bridge|{uid(21)}|{uid(22)}"]
        self.assertEqual(self.drc(text.replace("0.960000", "0.961")), expected)
        expected[f"copper_edge_clearance|{uid(2)}|{uid(13)}"] = 1
        self.assertEqual(self.drc(text.replace("0.960000", "0.961"), "--all-track-errors"), expected)

    def test_clearance_limit(self):
        text = clearance_board()
        for flags, holes in [((), 0), (("--all-track-errors",), 199)]:
            signatures = self.drc(text, *flags)
            counts = Counter(s.split("|")[0] for s in signatures.elements())
            self.assertEqual(counts, Counter(clearance=499, hole_clearance=holes))

    def test_headless_editor_commands(self):
        try:
            from kipy.errors import ApiError, ConnectionError
            from kipy.kicad import KiCad
            from kipy.proto.common import ApiStatusCode
        except ModuleNotFoundError as e:
            if e.name != "kipy":
                raise
            self.skipTest("The IPC probe requires kicad-python")
        shutil.copyfile(FIXTURE, self.board)
        socket = self.board.with_suffix(".sock")
        cmd = [self.cli, "api-server", "--socket", str(socket), str(self.board)]
        with rt.popen_hidden(cmd) as server:
            try:
                client = KiCad(socket_path=f"ipc://{socket}", kicad_token="")
                deadline = time.monotonic() + 30
                while True:
                    try:
                        live = hr_kicad.LiveBoard(client)
                        break
                    except (ConnectionError, ApiError):
                        if server.poll() is not None or time.monotonic() >= deadline:
                            raise
                        time.sleep(0.1)
                tracks = live.board.get_tracks()
                self.assertEqual(len(tracks), 3)
                self.assertEqual(live.apply([], tracks[:1], "Remove one track"), (0, 1))
                for name, call in [("GetSelection", live.selection),
                                   ("ClearSelection", live.board.clear_selection),
                                   ("RunAction", lambda: client.run_action("common.Interactive.undo"))]:
                    with self.subTest(command=name):
                        with self.assertRaises(ApiError) as error:
                            call()
                        self.assertEqual(error.exception.code, ApiStatusCode.AS_UNIMPLEMENTED)
                        self.assertIn(name + " is not available in headless mode", error.exception.raw_message)
                self.assertEqual(len(live.board.get_tracks()), 2)
            finally:
                server.terminate()


if __name__ == "__main__":
    unittest.main(verbosity=2)
