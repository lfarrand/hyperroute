# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""bench/corpus/krt: the boards copied from KiCad Routing Tools stay as they were copied.

They are other people's files under other licences, so each one's origin, licence and sha256 is
written down (PROVENANCE.json, and the table of the folder's README). These cases fail when a
board is changed, added or removed without that record, when the corpus manifest no longer says
what tools/corpus.py reads from the folder, or when git would rewrite the files' line ends.
"""
import hashlib
import io
import json
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import corpus  # noqa: E402

FOLDER = os.path.join(ROOT, "bench", "corpus", "krt")
BOARD_FILES = (".kicad_pcb", ".kicad_pro", ".kicad_dru")


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def provenance():
    with io.open(os.path.join(FOLDER, "PROVENANCE.json"), encoding="utf-8") as f:
        return json.load(f)


def board_files(folder):
    """The KiCad files of a corpus folder, sorted: boards, projects and custom rules."""
    return sorted(n for n in os.listdir(folder) if n.endswith(BOARD_FILES))


def problems(folder, record):
    """What is wrong between a folder's KiCad files and a provenance record: a list of lines."""
    out = []
    listed = [e.get("file", "") for e in record.get("files", [])]
    for name in sorted({n for n in listed if listed.count(n) > 1}):
        out.append(f"{name}: listed twice")
    on_disk = board_files(folder)
    for name in on_disk:
        if name not in listed:
            out.append(f"{name}: in the folder, not in PROVENANCE.json")
    for e in record.get("files", []):
        name = e.get("file", "")
        if name not in on_disk:
            out.append(f"{name}: in PROVENANCE.json, not in the folder")
            continue
        if sha256(os.path.join(folder, name)) != e.get("sha256"):
            out.append(f"{name}: its sha256 is not the one recorded")
        for key in ("kind", "origin", "licence", "basis"):
            if not str(e.get(key, "")).strip():
                out.append(f"{name}: no {key}")
    for e in record.get("left_out", []):
        if not str(e.get("file", "")).strip() or not str(e.get("why", "")).strip():
            out.append("a left_out entry without a file or a reason")
    return out


class Provenance(unittest.TestCase):
    def test_every_file_is_recorded_as_copied(self):
        self.assertEqual(problems(FOLDER, provenance()), [])

    def test_where_it_was_copied_from(self):
        src = provenance()["from"]
        self.assertRegex(src["commit"], r"^[0-9a-f]{40}$")
        self.assertIn("KiCadRoutingTools", src["repository"])
        with io.open(os.path.join(FOLDER, "LICENSE.KiCadRoutingTools"), encoding="utf-8") as f:
            self.assertIn("MIT License", f.read())

    def test_the_readme_has_a_row_for_every_board_and_no_other(self):
        with io.open(os.path.join(FOLDER, "README.md"), encoding="utf-8") as f:
            text = f.read()
        rows = re.findall(r"^\| `([^`]+)` \|", text, flags=re.M)
        boards = [n[:-len(".kicad_pcb")] for n in board_files(FOLDER) if n.endswith(".kicad_pcb")]
        self.assertEqual(sorted(rows), boards)
        self.assertIn(f"{len(boards)} boards copied", text)

    def test_the_readme_gives_each_boards_layers_as_the_manifest_does(self):
        with io.open(os.path.join(FOLDER, "README.md"), encoding="utf-8") as f:
            rows = dict(re.findall(r"^\| `([^`]+)` \| (\d+) \|", f.read(), flags=re.M))
        self.assertEqual(rows, {b["board"]: str(b["layers"]) for b in corpus.load(FOLDER)["boards"]})

    def test_boards_with_no_licence_stated_say_so(self):
        # Five were first held back for want of a licence and copied on Lee's instruction
        # (2026-11-23). Their record must go on saying that none is stated, and why they are here.
        none_stated = sorted(e["file"] for e in provenance()["files"]
                             if e["licence"] in ("none stated upstream", "unknown") and e["file"].endswith(".kicad_pcb"))
        self.assertEqual(none_stated, ["fb_t2q_fresh.kicad_pcb", "fb_t2q_human.kicad_pcb", "fb_t2q_pairs.kicad_pcb",
                                       "fb_t2q_pairs2.kicad_pcb", "rp2350_fpga_eensy_prePlane.kicad_pcb"])
        for e in provenance()["files"]:
            if e["licence"] in ("none stated upstream", "unknown"):
                self.assertIn("Lee's instruction", e["basis"], e["file"])
                self.assertIn("NO ", e["basis"], e["file"])
        with io.open(os.path.join(FOLDER, "README.md"), encoding="utf-8") as f:
            text = " ".join(f.read().split())
        self.assertIn("five have no licence stated at all", text)
        self.assertFalse(any("HELD" in e["why"] for e in provenance()["left_out"]))


class Manifest(unittest.TestCase):
    def test_the_manifest_lists_exactly_the_boards(self):
        self.assertEqual([b["file"] for b in corpus.load(FOLDER)["boards"]], corpus.find_boards(FOLDER))

    def test_the_manifest_is_what_the_tool_reads_today(self):
        stored = corpus.load(FOLDER)
        fresh = corpus.build(FOLDER, synthetic=stored["synthetic"], source=stored["source"],
                             keep_pours=[b["board"] for b in stored["boards"] if b["keep_pours"]])
        self.assertEqual(fresh, stored)

    def test_it_is_a_corpus_of_real_boards_with_no_two_of_a_name(self):
        stored = corpus.load(FOLDER)
        self.assertFalse(stored["synthetic"])
        names = [b["board"] for b in stored["boards"]]
        self.assertEqual(len(names), len(set(names)))
        self.assertIn("61565f3", stored["source"])


class StoredByteForByte(unittest.TestCase):
    def test_git_does_not_rewrite_the_folders_line_ends(self):
        with io.open(os.path.join(ROOT, ".gitattributes"), encoding="utf-8") as f:
            lines = [l.split() for l in f.read().splitlines() if l.strip() and not l.startswith("#")]
        self.assertIn(["bench/corpus/**", "-text"], lines)
        # Order matters in .gitattributes: a later line wins.
        self.assertGreater(lines.index(["bench/corpus/**", "-text"]), lines.index(["*", "text=auto", "eol=lf"]))


class FirstLook(unittest.TestCase):
    """The totals quoted from the first look are those of its stored results (review of #83: the
    pages said 11 boards complete of 16 where results.json had 10)."""

    SWEEP = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_krt-boards-first-look")

    def totals(self):
        with io.open(os.path.join(self.SWEEP, "results.json"), encoding="utf-8") as f:
            rows = json.load(f)
        return (sum(r["routed"] for r in rows), sum(r["connections"] for r in rows),
                sum(1 for r in rows if r["routed"] == r["connections"]), len(rows))

    def text(self, *parts):
        with io.open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
            return " ".join(f.read().split())

    def test_the_results_are_of_the_boards_in_the_folder(self):
        with io.open(os.path.join(self.SWEEP, "results.json"), encoding="utf-8") as f:
            self.assertEqual([r["board"] for r in json.load(f)], [b["board"] for b in corpus.load(FOLDER)["boards"]])

    def test_every_page_quotes_the_stored_totals(self):
        routed, total, complete, boards = self.totals()
        self.assertEqual((routed, total, complete, boards), (2572, 4688, 10, 21))
        sweep = self.text("bench", "sweeps", "2026-11-23_krt-boards-first-look", "README.md")
        self.assertIn(f"**{routed}/{total}**", sweep)
        self.assertIn(f"**{complete} of {boards} are complete**", sweep)
        self.assertIn(f"{routed} of {total} connections, {complete} boards complete", self.text("bench", "corpus", "krt", "README.md"))
        self.assertIn(f"{routed} of {total} connections, {complete} boards complete", self.text("docs", "BENCHMARKS.md"))
        self.assertIn(f"{routed} of {total} connections and {complete} of {boards} boards complete", self.text("STATUS.md"))


class Problems(unittest.TestCase):
    """The checker itself, on folders made here."""

    def setUp(self):
        import tempfile
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name
        for name, data in (("a.kicad_pcb", b"(kicad_pcb)\n"), ("a.kicad_pro", b"{}\n"), ("notes.txt", b"x")):
            with open(os.path.join(self.d, name), "wb") as f:
                f.write(data)

    def entry(self, name, **over):
        e = {"file": name, "sha256": sha256(os.path.join(self.d, name)), "kind": "k", "origin": "o",
             "licence": "l", "basis": "b"}
        e.update(over)
        return e

    def test_a_complete_record_has_no_problems_and_other_files_are_ignored(self):
        self.assertEqual(board_files(self.d), ["a.kicad_pcb", "a.kicad_pro"])
        self.assertEqual(problems(self.d, {"files": [self.entry("a.kicad_pcb"), self.entry("a.kicad_pro")],
                                           "left_out": [{"file": "b", "why": "w"}]}), [])

    def test_a_file_missing_from_the_record(self):
        self.assertEqual(problems(self.d, {"files": [self.entry("a.kicad_pcb")]}),
                         ["a.kicad_pro: in the folder, not in PROVENANCE.json"])

    def test_a_record_of_a_file_that_is_gone(self):
        rec = {"files": [self.entry("a.kicad_pcb"), self.entry("a.kicad_pro"),
                         {"file": "gone.kicad_pcb", "sha256": "0", "kind": "k", "origin": "o", "licence": "l", "basis": "b"}]}
        self.assertEqual(problems(self.d, rec), ["gone.kicad_pcb: in PROVENANCE.json, not in the folder"])

    def test_a_changed_file_and_an_empty_field(self):
        rec = {"files": [self.entry("a.kicad_pcb", sha256="0" * 64), self.entry("a.kicad_pro", licence=" ")]}
        self.assertEqual(problems(self.d, rec), ["a.kicad_pcb: its sha256 is not the one recorded", "a.kicad_pro: no licence"])

    def test_a_file_listed_twice_and_a_left_out_entry_without_a_reason(self):
        rec = {"files": [self.entry("a.kicad_pcb"), self.entry("a.kicad_pcb"), self.entry("a.kicad_pro")],
               "left_out": [{"file": "b", "why": ""}, {"file": "", "why": "w"}]}
        self.assertEqual(problems(self.d, rec), ["a.kicad_pcb: listed twice", "a left_out entry without a file or a reason",
                                                 "a left_out entry without a file or a reason"])

    def test_an_empty_record(self):
        self.assertEqual(problems(self.d, {}), ["a.kicad_pcb: in the folder, not in PROVENANCE.json",
                                                "a.kicad_pro: in the folder, not in PROVENANCE.json"])


if __name__ == "__main__":
    unittest.main()
