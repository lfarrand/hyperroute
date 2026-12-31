# SPDX-License-Identifier: AGPL-3.0-or-later
"""Item 261. Offline record checks and an optional KiCad replay (see the sweep README)."""
from collections import Counter
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
CORPUS = ROOT / "bench/corpus/krt"
RECORD = ROOT / "bench/sweeps/2026-12-30_item261-m4pro-realboard-diff-swaps/results.json"
# Pad and net order throughout is A+, A-, B+, B-.
CASES = {
    "glasgow_revC": ("J5", "35 33 27 29", "/IO_Banks/Z2_P /IO_Banks/Z2_N /IO_Banks/Z3_P /IO_Banks/Z3_N"),
    "ulx3s": ("U1", "Y7 Y8 Y14 Y15", "/serdes/SRXP01 /serdes/SRXN01 /serdes/SRXP10 /serdes/SRXN10"),
    "haasoscope_pro_max_test": ("U3", "R23 P23 R18 R19",
                                "/fpga_adc/lvds_rx1_2_P /fpga_adc/lvds_rx1_2_N "
                                "/fpga_adc/lvds_rx1_3_P /fpga_adc/lvds_rx1_3_N"),
    "crossed": ("J1", "1 2 3 4", "B_P B_N A_P A_N"),
    "aligned": ("J1", "1 2 3 4", "A_P A_N B_P B_N"),
}
DUPLICATES = {"glasgow_revC": "REF**", "ulx3s": "EMARD"}
PERMUTATIONS = {"exchange": (2, 3, 0, 1), "reverse": (1, 0, 2, 3), "split": (2, 1, 0, 3)}


def digest(data):
    return sha256(data).hexdigest()


def control(crossed):
    """Two 0.8 mm pitch pad pairs, isolated by a keepout on both layers."""
    text = """(kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 30 16) (stroke (width 0.1) (type default)) (layer "Edge.Cuts"))
 (zone (net "") (layers "F.Cu" "B.Cu") (keepout (tracks not_allowed) (vias not_allowed))
   (polygon (pts (xy 0 7.9) (xy 30 7.9) (xy 30 8.1) (xy 0 8.1))))
"""
    for ref, x in (("U1", 3), ("J1", 27)):
        text += f' (footprint "Test:Pair" (layer "F.Cu") (at {x} 0) (uuid "00000000-0000-4000-8000-{x:012d}")\n'
        text += f'  (property "Reference" "{ref}" (at 0 2) (layer "F.SilkS") hide)\n'
        for i, y in enumerate((4, 4.8, 11.2, 12)):
            lane = "BA" if crossed and ref == "J1" else "AB"
            net = lane[i // 2] + "_" + "PN"[i % 2]
            text += (f'  (pad "{i+1}" smd rect (at 0 {y}) (size 0.7 0.4) '
                     f'(layers "F.Cu") (net "{net}"))\n')
        text += ' )\n'
    return (text + ')\n').encode()


def source(name):
    if name in ("aligned", "crossed"):
        return control(name == "crossed")
    return (CORPUS / (name + ".kicad_pcb")).read_bytes()


def selector_input(name):
    raw = source(name)
    if name not in DUPLICATES:
        return raw
    text = raw.decode()
    key = '(property "Reference" "' + DUPLICATES[name] + '"'
    for i in range(text.count(key)):
        text = text.replace(key, f'(property "Reference" "T261_{i}"', 1)
    return re.sub(r'\(layer "([FB])\.CrtYd"\)', r'(layer "\1.Fab")', text).encode()


def run(*args, code=0):
    proc = subprocess.run(args, capture_output=True, text=True)
    if proc.returncode != code:
        raise RuntimeError((args, proc.returncode, proc.stderr))
    return proc


def pcb(stem):
    path = Path(stem + ".kicad_pcb")
    if Path("board.kicad_pro").exists() and stem != "board":
        path.with_suffix(".kicad_pro").write_bytes(Path("board.kicad_pro").read_bytes())
    return path


def inspect_board(path, ref, pads, expected):
    import pcbnew
    board = pcbnew.LoadBoard(str(path.resolve()))
    by_pad = {(f.GetReference(), p.GetNumber()): p.GetNetname()
              for f in board.GetFootprints() for p in f.Pads()}
    assert [by_pad[ref, p] for p in pads] == expected
    counts = Counter(p.GetNetname() for f in board.GetFootprints() for p in f.Pads())
    assert all(counts[net] == 2 for net in expected)
    assert board.BuildConnectivity()
    return board.GetConnectivity().GetUnconnectedCount(False)


def drc(path, baseline=None):
    report = path.with_suffix(".drc.json")
    run("kicad-cli", "pcb", "drc", "--format", "json", "--severity-all", "--refill-zones",
        "-o", report, path)
    violations = json.loads(report.read_text())["violations"]
    signatures = Counter((v["severity"], v["type"], tuple(sorted(
        i.get("uuid") or i["description"] for i in v.get("items", [])))) for v in violations)
    if baseline is None:
        return signatures
    added = signatures - baseline
    assert not added, added
    return {"violations": len(violations), "new": sum(added.values())}


def round_trip(start, selected, record, prefix):
    change = json.loads(record.read_text())
    applied, restored = pcb(prefix + "-applied"), pcb(prefix + "-restored")
    for action, src, dst in (("apply", start, applied), ("revert", applied, restored)):
        report = run("hyperroute", "--input", src, f"--{action}-swap-record", record, "--output", dst)
        assert json.loads(report.stdout)["matches_expected_sha256"]
    assert selected.read_bytes() == applied.read_bytes()
    assert start.read_bytes() == restored.read_bytes()
    forward, inverse = change["forward"], change["inverse"]
    assert forward["final_assignments"] == change["final_assignments"]
    assert inverse["final_assignments"] == [
        dict(row, old_net=row["new_net"], new_net=row["old_net"]) for row in change["final_assignments"]]
    assert change["board_sha256_before"] == digest(start.read_bytes())
    assert change["board_sha256_after"] == digest(selected.read_bytes())
    return restored


def write_json(name, **fields):
    path = Path(name + ".json")
    path.write_text(json.dumps(dict(schema_version=1, **fields)) + "\n")
    return path


def replay(name):
    """Run from an empty temporary directory. Every board has its own matching project."""
    import pcbnew
    ref, pad_text, net_text = CASES[name]
    pads, nets = pad_text.split(), net_text.split()
    project = CORPUS / (name + ".kicad_pro")
    if project.is_file():
        Path("board.kicad_pro").write_bytes(project.read_bytes())
    raw, trial = pcb("board"), pcb("trial")
    raw.write_bytes(source(name))
    trial.write_bytes(selector_input(name))
    baseline = drc(raw)
    initial = inspect_board(raw, ref, pads, nets)
    result = dict(ref=ref, pads=pads, nets=nets, input_sha256=digest(raw.read_bytes()),
                  selector_sha256=digest(trial.read_bytes()), violations=sum(baseline.values()),
                  errors=sum(n for (severity, _, _), n in baseline.items() if severity == "error"),
                  unconnected=initial)
    group = dict(name="lanes", type="pairs", ref=ref, pairs=[
        dict(name=letter, p=pads[i], n=pads[i+1]) for letter, i in (("A", 0), ("B", 2))])
    locked = write_json("locked", groups=[group])
    allowed = write_json("allowed", groups=[dict(group, allow_polarity_reversal=True)])
    files = {key: write_json(key, moves=[{"from": ref + ":" + pads[i], "to": ref + ":" + pads[j]}
                                         for i, j in enumerate(order) if i != j])
             for key, order in PERMUTATIONS.items()}
    select = ["--swap-pairs", "lanes", "--swap-contract"]
    result["refusals"] = {}
    for key in ("split", "reverse", "split_allowed"):
        contract = allowed if key == "split_allowed" else locked
        reject = pcb(key + "-refused")
        proc = run("hyperroute", "--input", raw, *select, contract, "--swap-permutation",
                   files["split" if key == "split_allowed" else key],
                   "--swap-change-record", key + "-refused.json", "--output", reject, code=2)
        report = json.loads(proc.stdout)
        assert not reject.exists() and report["accepted"] is False
        assert report["forward"] is report["inverse"] is None and not report["final_assignments"]
        result["refusals"][key] = report["refusals"][0]["code"]
    if name in DUPLICATES:
        refused = run("hyperroute", "--input", raw, *select, locked, "--output", pcb("blocked"),
                      "--swap-change-record", "blocked.json", code=1)
        assert not pcb("blocked").exists() and not Path("blocked.json").exists()
        result["raw_selector"] = refused.stderr.splitlines()[0]
    else:
        result["raw_selector"] = "accepted"

    def route(key, path, expected):
        copper = pcb(key + "-copper")
        skew = [int(x) for x in run("route261", path, copper, *nets).stdout.split()]
        assert len(skew) == 2 and min(skew) >= -1
        count = inspect_board(copper, ref, pads, expected)
        assert count == initial - 4 + 2 * skew.count(-1)
        return dict(opens=2 * skew.count(-1), total_abs_skew_nm=sum(x for x in skew if x >= 0),
                    pair_skew_nm=[None if x < 0 else x for x in skew], unconnected=count,
                    drc=drc(copper, baseline))

    result["original"] = route("original", raw, nets)
    for key, contract in (("exchange", locked), ("reverse", allowed)):
        args = [] if key == "exchange" else ["--swap-permutation", files[key]]
        expected = [nets[i] for i in PERMUTATIONS[key]]
        reports = []
        for i in range(2):
            prefix = key + str(i)
            record, selected = Path(prefix + ".json"), pcb(prefix)
            proc = run("hyperroute", "--input", trial, *select, contract, *args,
                       "--swap-change-record", record, "--output", selected)
            report = json.loads(proc.stdout)
            reports.append(digest(proc.stdout.encode()))
            assert report["change_record"] == json.loads(record.read_text())
            assert report["change_record"]["accepted"] is True
            chosen = expected if report["selected"] == "proposed" else nets
            assert inspect_board(selected, ref, pads, chosen) == initial
            trial_back = round_trip(trial, selected, record, prefix)
        assert reports[0] == reports[1]
        # Exercise the nonempty ECO even when the selector kept the original.
        change, swapped = Path(key + "-eco.json"), pcb(key + "-eco")
        run("hyperroute", "--input", raw, "--swap-contract", contract, "--swap-permutation", files[key],
            "--swap-change-record", change, "--output", swapped)
        restored = round_trip(raw, swapped, change, key)
        assert inspect_board(swapped, ref, pads, expected) == initial
        assert inspect_board(restored, ref, pads, nets) == initial
        proposal = route(key, swapped, expected)
        for field, data in (("original", result["original"]), ("proposed", proposal)):
            assert report[field] == {k: data[k] for k in ("opens", "total_abs_skew_nm")}
        result[key] = dict(proposed=proposal, selected=report["selected"], report_sha256=reports,
                           selector_restored_sha256=digest(trial_back.read_bytes()),
                           selector_moves=len(report["change_record"]["final_assignments"]),
                           applied_nets=expected, applied_sha256=digest(swapped.read_bytes()),
                           restored_sha256=digest(restored.read_bytes()), restored_drc=drc(restored, baseline))
    session = []
    for i, path in enumerate((raw, restored)):
        if i:
            Path("default.ses").rename("first.ses")
        assert pcbnew.ExportSpecctraDSN(pcbnew.LoadBoard(str(path.resolve())), "board.dsn")
        run("hyperroute", "--input", "board.dsn", "--output", "default.ses", "--report", "default.json",
            code=0 if name == "aligned" else 2)
        session.append(digest(Path("default.ses").read_bytes()))
    assert session[0] == session[1]
    result["session_sha256"] = session
    return result


# DRC entries, errors, whole-board opens, then skew per pair for each assignment.
# None denotes an open pair. A routed pair with equal lengths would have skew 0.
EXPECTED = {
    "glasgow_revC": (283, 74, 811, [None, 107320], [None, 48100], [None, 107320]),
    "ulx3s": (647, 283, 827, [997349, 687781], [759747, 332841], [283789, 687781]),
    "haasoscope_pro_max_test": (12, 0, 548, [None, None], [None, None], [None, None]),
    "crossed": (2, 0, 4, [None, None], [328098, 124451], [None, None]),
    "aligned": (2, 0, 4, [124451, 328098], [None, None], [1983052, 328098]),
}


def unique_fields(items):
    if len(dict(items)) != len(items):
        raise ValueError("duplicate JSON field")
    return dict(items)


class Item261Record(unittest.TestCase):
    def setUp(self):
        self.record = json.loads(RECORD.read_text(encoding="utf-8"), object_pairs_hook=unique_fields)

    def test_run(self):
        meta = self.record.copy()
        self.assertEqual(set(meta.pop("cases")), set(CASES))
        self.assertRegex(meta.pop("compiler"), r"^Apple clang version [0-9.]+ \(clang-[0-9.]+\)$")
        self.assertEqual(meta, dict(schema=1, base="2829a362f608ff4308aba81e9cd347aa33ee9af8",
                                    kicad=".".join(map(str, (10, 0, 9))), processor="Apple M4 Pro",
                                    machine_state="in use", build="Release", group="lanes",
                                    strategy="Joint", max_expansions=250000, max_repair_attempts=4,
                                    max_lead_follow_retries=4))
        # JSON true and 1.0 compare equal to 1 in Python.
        def check_types(value):
            if isinstance(value, dict):
                for child in value.values():
                    check_types(child)
            elif isinstance(value, list):
                for child in value:
                    check_types(child)
            else:
                self.assertIn(type(value), (str, int, type(None)))
        check_types(self.record)

    def repeated(self, hashes):
        self.assertIsInstance(hashes, list)
        self.assertEqual(len(hashes), 2)
        self.assertRegex(hashes[0], r"^[0-9a-f]{64}\Z")
        self.assertEqual(hashes[0], hashes[1])

    def check_case(self, name, row):
        ref, pads, net_text = CASES[name]
        nets = net_text.split()
        violations, errors, initial, first, swap, reverse = EXPECTED[name]
        drc_result = dict(violations=violations, new=0)

        def check_score(score, skew):
            opens = 2 * skew.count(None)
            total = sum(v for v in skew if v is not None)
            self.assertEqual(score, dict(opens=opens, total_abs_skew_nm=total, pair_skew_nm=skew,
                                         unconnected=initial - 4 + opens, drc=drc_result))
            return opens, total

        start = digest(source(name))
        trial = digest(selector_input(name))
        data = row.copy()
        self.repeated(data.pop("session_sha256"))
        original = check_score(data.pop("original"), first)
        for key, skew in (("exchange", swap), ("reverse", reverse)):
            action = data.pop(key).copy()
            proposal = check_score(action.pop("proposed"), skew)
            self.repeated(action.pop("report_sha256"))
            applied = action.pop("applied_sha256")
            self.assertRegex(applied, r"^[0-9a-f]{64}\Z")
            self.assertNotEqual(applied, start)
            if name in ("crossed", "aligned") and key == "exchange":
                self.assertEqual(applied, digest(control(name == "aligned")))
            order = PERMUTATIONS[key]
            moves = sum(i != j for i, j in enumerate(order))
            self.assertEqual(action, dict(selected="proposed" if proposal < original else "original",
                                          selector_moves=moves if proposal < original else 0,
                                          selector_restored_sha256=trial, applied_nets=[nets[i] for i in order],
                                          restored_sha256=start, restored_drc=drc_result))
        status = "error: The pair swap failed the input integrity check." if name in DUPLICATES else "accepted"
        self.assertEqual(data, dict(ref=ref, pads=pads.split(), nets=nets, input_sha256=start,
                                    selector_sha256=trial, raw_selector=status, violations=violations,
                                    errors=errors, unconnected=initial,
                                    refusals=dict(split="swap.pair_split", split_allowed="swap.pair_split",
                                                  reverse="swap.polarity_reversed")))

    def test_assignments(self):
        for name, row in self.record["cases"].items():
            with self.subTest(name=name):
                self.check_case(name, row)

    def test_replay(self):
        if os.environ.get("KR_ITEM261_LIVE") != "1":
            self.skipTest("Set KR_ITEM261_LIVE=1 for live KiCad and router verification")
        import pcbnew
        self.assertTrue(__debug__, "Replay requires Python assertions enabled")
        self.assertEqual(run("kicad-cli", "version").stdout.strip(), self.record["kicad"])
        self.assertEqual(pcbnew.GetBuildVersion(), self.record["kicad"])
        for name in CASES:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                previous = Path.cwd()
                try:
                    os.chdir(directory)
                    self.assertEqual(replay(name), self.record["cases"][name])
                finally:
                    os.chdir(previous)


if __name__ == "__main__":
    unittest.main()
