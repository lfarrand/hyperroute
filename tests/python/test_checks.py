# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for options, finding codes, home paths, versions and release archives."""
import io
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import check_findings as cf  # noqa: E402
import check_local_paths as local  # noqa: E402
import check_options as co  # noqa: E402
import check_release_zip as cz  # noqa: E402
import check_version as cv  # noqa: E402
import clang_tidy_db as ctdb  # noqa: E402

CLI = r'''
const char* kUsage = "hyperroute " KR_VERSION R"( - test
Usage:
  hyperroute --input board.dsn --output board.ses [options]
  --grid-um N   pitch; a fine-pitch part, see docs/ARCHITECTURE.md
  --escape-planner  on; --no-escape-planner turns it off
  -v, --verbose  chatty
)";
int run(std::string a) {
    if (a == "-v" || a == "--verbose") {}
    else if (a == "--input" || a == "--output") {}
    else if (a == "--grid-um") {}
    else if (a == "--escape-planner") {} else if (a == "--no-escape-planner") {}
}
'''

README = """Intro mentioning --not-an-option in prose.

| Option | Default | Meaning |
|---|---|---|
| `--input FILE` | | in |
| `--output FILE` | | out; `--report` named in the meaning column is ignored |
| `--grid-um N` | auto | pitch |
| `--escape-planner`, `--no-escape-planner` | off | planner |
| `-v`, `--verbose` | | chatty |

| Other table | x |
|---|---|
| `--elsewhere` | not read |
"""


def run_main(mod, argv, **kw):
    buf = io.StringIO()
    with redirect_stdout(buf):
        code = mod.main(argv, **kw)
    return code, buf.getvalue()


class OptionParsing(unittest.TestCase):
    def test_parsed_options(self):
        self.assertEqual(co.parsed_options(CLI), {"-v", "--verbose", "--input", "--output", "--grid-um",
                                                  "--escape-planner", "--no-escape-planner"})

    def test_usage_text_joins_the_literals_without_the_macro(self):
        text = co.usage_text(CLI)
        self.assertTrue(text.startswith("hyperroute  - test"))
        self.assertIn("--no-escape-planner turns it off", text)

    def test_usage_options_skip_words_and_paths(self):
        self.assertEqual(co.usage_options(CLI), {"--input", "--output", "--grid-um", "--escape-planner",
                                                 "--no-escape-planner", "-v", "--verbose"})

    def test_usage_missing(self):
        self.assertIsNone(co.usage_text("int main() {}"))
        self.assertIsNone(co.usage_options("int main() {}"))

    def test_readme_reads_only_the_first_cell_of_the_option_table(self):
        self.assertEqual(co.readme_options(README), {"--input", "--output", "--grid-um", "--escape-planner",
                                                     "--no-escape-planner", "-v", "--verbose"})

    def test_readme_without_table(self):
        self.assertIsNone(co.readme_options("no table here"))

    def test_no_differences(self):
        p = co.parsed_options(CLI)
        self.assertEqual(co.differences(p, co.usage_options(CLI), co.readme_options(README)), [])

    def test_differences_both_directions(self):
        out = co.differences({"--a", "--b"}, {"--a", "--c"}, {"--b"})
        self.assertIn("--b is parsed by src/cli.cpp but missing from the usage text", out)
        self.assertIn("--c is in the usage text but src/cli.cpp doesn't parse it", out)
        self.assertIn("--a is parsed by src/cli.cpp but missing from README.md's option table", out)
        self.assertEqual(len(out), 3)

    def test_differences_missing_sources(self):
        self.assertEqual(co.differences(set(), None, None),
                         ["no kUsage text found in src/cli.cpp", "no '| Option |' table found in README.md"])

    def test_main_on_a_tree(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "src"))
            with open(os.path.join(d, "src", "cli.cpp"), "w") as f:
                f.write(CLI)
            with open(os.path.join(d, "README.md"), "w") as f:
                f.write(README)
            self.assertEqual(run_main(co, ["--root", d]), (0, "7 options, all in the usage text and README.md\n"))
            with open(os.path.join(d, "README.md"), "w") as f:
                f.write(README.replace("| `--grid-um N` | auto | pitch |\n", ""))
            code, out = run_main(co, ["--root", d])
            self.assertEqual(code, 1)
            self.assertIn("FAIL: --grid-um is parsed by src/cli.cpp but missing from README.md's option table", out)

    def test_scene_literal_limit_in_bytes(self):
        with tempfile.TemporaryDirectory() as d:
            src = Path(d) / "src"
            src.mkdir()
            (src / "cli.cpp").write_text(CLI)
            (Path(d) / "README.md").write_text(README)
            for n, expected in ((8190, 0), (8191, 1)):
                literal = 'R"SCENE(' + 'é' * n + ')SCENE"'
                (src / "live_scene.cpp").write_text(literal + literal, encoding="utf-8")
                code, output = run_main(co, ["--root", d])
                self.assertEqual(code, expected, output)

    def test_main_bad_command_line(self):
        with redirect_stdout(io.StringIO()), unittest.mock.patch("sys.stderr", io.StringIO()):
            self.assertEqual(co.main(["--nope"]), 64)

    def test_this_repository(self):
        code, out = run_main(co, [])
        self.assertEqual(code, 0, out)


class FindingCodes(unittest.TestCase):
    HEADER = "| Code | Meaning | Measurement | Correction |\n| --- | --- | --- | --- |\n"
    ROW = "| [`plane_void`](troubleshooting/zone-conflict.md) | Gap | Length | Refill |\n"
    SOURCE = """
        // const char* old_kind_name() { return "old"; }
        const char* split_kind_name(Kind k) {
            switch (k) {
                /* case Kind::Removed: return "removed"; } */
                case Kind::Void: return "plane_void";
            }
            return "plane_void";
        }
        const char* unrelated() { return "other"; }
    """

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / "src").mkdir()
        (self.root / "docs").mkdir()
        self.source = self.root / "src" / "audit.cpp"
        self.source.write_text(self.SOURCE, encoding="utf-8")
        self.guide = self.root / "docs" / "USER_GUIDE.md"
        self.guide.write_text(self.HEADER + self.ROW, encoding="utf-8")
        self.pages = self.root / "docs" / "troubleshooting"
        self.pages.mkdir()
        for page, title in cf.SYMPTOMS.items():
            (self.pages / f"{page}.md").write_text(
                f"# {title}\n\n## Evidence\n\nA.\n\n## Probable causes\n\nB.\n\n## Safe next step\n\nC.\n",
                encoding="utf-8")

    def check_tree(self, groups=None, titles=None):
        """Give each code a group, so that a test about the code table has only the errors of that table."""
        if groups is None:
            try:
                groups = [(code, "Unreliable") for code in sorted(cf.tree_codes(self.root))]
            except ValueError:
                groups = []
        (self.root / cf.GROUPS).write_text("".join(f'    {{"{code}", G::{group}, "zone-conflict"}},\n' for code, group in groups),
                                           encoding="utf-8")
        text = self.guide.read_text(encoding="utf-8").split("\n\n## Groups\n")[0] + "\n\n## Groups\n"
        for title, group in cf.GROUP_TITLES.items():
            text += f"\n### {title}\n\n| Codes of this group | Reason |\n| --- | --- |\n"
            text += "".join(f"| `{code}` | It is a test. |\n" for code, g in (titles or groups) if g == group)
        text += "".join(f"\n- [{title}](troubleshooting/{page}.md)" for page, title in cf.SYMPTOMS.items())
        self.guide.write_text(text, encoding="utf-8")
        return run_main(cf, ["--root", str(self.root)])

    def test_code_requires_a_link_to_the_same_symptom_as_the_program(self):
        for link in ("`plane_void`", "[`plane_void`](troubleshooting/other.md)",
                     "[`plane_void`](../zone-conflict.md)", "[`plane_void`](troubleshooting/no-route.md)"):
            with self.subTest(link=link):
                row = self.ROW.replace("[`plane_void`](troubleshooting/zone-conflict.md)", link)
                self.guide.write_text(self.HEADER + row, encoding="utf-8")
                code, out = self.check_tree()
                self.assertEqual(code, 1)
                self.assertIn("plane_void", out)
                self.assertIn("troubleshooting", out)

    def test_symptom_index_cannot_omit_a_page(self):
        self.assertEqual(self.check_tree()[0], 0)
        text = self.guide.read_text(encoding="utf-8")
        self.guide.write_text(text.replace("no-route.md", "zone-conflict.md"), encoding="utf-8")
        code, out = run_main(cf, ["--root", str(self.root)])
        self.assertEqual(code, 1)
        self.assertIn("no-route.md", out)

    def test_program_requires_a_page_even_when_the_guide_has_one(self):
        self.assertEqual(self.check_tree()[0], 0)
        path = self.root / cf.GROUPS
        path.write_text('{"plane_void", G::Unreliable},\n', encoding="utf-8")
        code, out = run_main(cf, ["--root", str(self.root)])
        self.assertEqual(code, 1)
        self.assertIn("plane_void", out)

    def test_all_seven_pages_are_required_and_have_advice(self):
        self.assertEqual(len(cf.SYMPTOMS), 7)
        page = self.pages / "no-route.md"
        page.unlink()
        for contents in (None, "", "# No route\n", "# No route\n\n## Evidence\n\n## Probable causes\n\nB.\n\n## Safe next step\n\nC.\n"):
            with self.subTest(contents=contents):
                if contents is not None:
                    page.write_text(contents, encoding="utf-8")
                code, out = self.check_tree()
                self.assertEqual(code, 1)
                self.assertIn("no-route.md", out)

    def test_each_code_has_one_group(self):
        good = [("plane_void", "Unreliable")]
        self.assertEqual(self.check_tree(good)[0], 0)
        for groups, titles, problem in [
            ([], [("", "")], "src/audit.cpp: plane_void has no group in src/finding_groups.cpp"),
            (good + [("stale", "CannotWork")], None, "stale is in src/finding_groups.cpp but has no source"),
            (good * 2, good, "src/finding_groups.cpp: plane_void has two groups"),
            (good, good * 2, "docs/USER_GUIDE.md: plane_void has two groups"),
            (good, [("plane_void", "CannotWork")],
             "plane_void has the group Unreliable in src/finding_groups.cpp and CannotWork in docs/USER_GUIDE.md"),
        ]:
            with self.subTest(problem=problem):
                code, out = self.check_tree(groups, titles)
                self.assertEqual(code, 1)
                self.assertIn(problem, out)

    def test_each_group_row_has_codes_and_a_reason(self):
        for row in ("| `plane_void` | |", "| plane_void | It is a test. |", "| `plane_void` `b` | It is a test. |"):
            with self.subTest(row=row), self.assertRaisesRegex(ValueError, "expected codes and one reason"):
                cf.guide_groups("### Quality or cost\n\n| Codes of this group | Reason |\n| --- | --- |\n" + row)

    def test_added_name_requires_a_row(self):
        self.assertEqual(self.check_tree()[0], 0)
        self.source.write_text(self.SOURCE.replace("switch (k) {", 'switch (k) { case Kind::New: return "new";'),
                               encoding="utf-8")
        code, out = self.check_tree()
        self.assertEqual(code, 1)
        self.assertIn("new is missing", out)

    def test_added_file_and_dotted_refusal(self):
        new = self.root / "src" / "checks" / "preflight.cpp"
        new.parent.mkdir()
        new.write_text('const char* refusal_code_name() noexcept { return "input.pad-count"; }\n'
                       'const char* refusal_code(int) { return "input.units"; }',
                       encoding="utf-8")
        code, out = self.check_tree()
        self.assertEqual(code, 1)
        self.assertIn("input.pad-count is missing", out)
        self.assertIn("input.units is missing", out)
        self.guide.write_text(
            self.HEADER + self.ROW + self.ROW.replace("plane_void", "input.pad-count")
            + self.ROW.replace("plane_void", "input.units"),
            encoding="utf-8")
        self.assertEqual(self.check_tree()[0], 0)

    def test_preflight_and_file_errors_require_separate_rows(self):
        (self.root / "src" / "preflight.cpp").write_text("""
            faults.push_back({
                "preflight.pad-count", ref, "The footprint has no pads."});
            // faults.push_back({"preflight.removed", ref, message});
        """, encoding="utf-8")
        (self.root / "src" / "cli.cpp").write_text("""
            const char* board_error = "input.read";
            const auto bytes = read_primary(path);
            board_error = "input.invalid";
            return fail(board_error, input, e.what());
        """, encoding="utf-8")
        rows = self.HEADER + self.ROW
        for name in ("preflight.pad-count", "input.read", "input.invalid"):
            code, out = self.check_tree()
            self.assertEqual(code, 1)
            self.assertIn(f"{name} is missing", out)
            rows += self.ROW.replace("plane_void", name)
            self.guide.write_text(rows, encoding="utf-8")
        code, out = self.check_tree()
        self.assertEqual(code, 0, out)

    def test_cli_failure_sites_ignore_objects_and_messages(self):
        path = self.root / "src" / "cli.cpp"
        for text, expected in [
            ('return fail("preflight.rules", "board.kicad_dru", "input.read");', {"preflight.rules"}),
            ('report_failure("input.invalid", plan, message);', {"input.invalid"}),
            ('return status.fail(report, err, "output.write", output, "Cannot write the board.");',
             {"output.write"}),
            ('const std::string code = parsed ? "operation.failed" :\n'
             '    status.revision.empty() ? "input.read" : "input.invalid";',
             {"operation.failed", "input.read", "input.invalid"}),
        ]:
            with self.subTest(source=text):
                path.write_text(text, encoding="utf-8")
                self.assertEqual(cf.source_codes(path), expected)

    def test_extra_row_and_mentions_outside_table(self):
        self.guide.write_text(self.HEADER + self.ROW.replace("plane_void", "stale") + "\n" + self.ROW,
                              encoding="utf-8")
        code, out = self.check_tree()
        self.assertEqual(code, 1)
        self.assertIn("stale is in docs/USER_GUIDE.md but has no source", out)
        self.assertIn("plane_void is missing", out)

    def test_missing_table_duplicate_and_incomplete_rows(self):
        for text, problem in [("", "missing"), (self.HEADER.splitlines()[0], "separator"),
                              (self.HEADER + self.ROW * 2, "duplicate"),
                              (self.HEADER + self.ROW.replace("Length", ""), "non-empty")]:
            with self.subTest(problem=problem):
                self.guide.write_text(text, encoding="utf-8")
                code, out = self.check_tree()
                self.assertEqual(code, 1)
                self.assertIn(problem, out)

    def test_new_code_names_the_code_and_the_file(self):
        # One new code for each way that the source can write it.
        for folder, text, new in [
            ("src", 'const char* new_code_name(New n) { return "new.name"; }', "new.name"),
            ("include", 'constexpr const char* new_code_name(New n) { return "new.header"; }', "new.header"),
            ("include", 'struct Hazard { std::string finding_code = "NewHazard"; };', "NewHazard"),
            ("include", 'inline constexpr const char* kRefCodeNew = "referee.new";', "referee.new"),
            ("src", 'out.refusal_code = "ses.new";', "ses.new"),
            ("src", 'code = inner ? narrow : "new_outer";', "new_outer"),
            ("src", 'res.findings.push_back({"vmin.new", "error", pad});', "vmin.new"),
            ("src", 'add_violation("referee.new", ref, "message");', "referee.new"),
            ("src", 'ChannelFinding f;\nf.kind = "channel_new";', "channel_new"),
            ("src", 'const char* new_audit_class_name(New n) { return "new-class"; }', "new-class"),
        ]:
            with self.subTest(source=text):
                path = self.root / folder / "fixture.hpp"
                path.parent.mkdir(exist_ok=True)
                path.write_text(text, encoding="utf-8")
                code, out = self.check_tree()
                self.assertEqual(code, 1)
                self.assertEqual(out, f"FAIL: {folder}/fixture.hpp: {new} is missing from docs/USER_GUIDE.md\n")
                path.unlink()

    def test_literal_of_a_known_family_requires_a_row(self):
        self.source.write_text(
            '#include "ses.hpp"\n'
            'const char* ses_code_name(int) { return "ses.known"; }\n'
            'void write() { emit(Level::Error, "ses.hidden"); open("board.dsn"); }',
            encoding="utf-8")
        self.guide.write_text(self.HEADER + self.ROW.replace("plane_void", "ses.known"), encoding="utf-8")
        code, out = self.check_tree()
        self.assertEqual(code, 1)
        self.assertEqual(out, "FAIL: src/audit.cpp: ses.hidden is missing from docs/USER_GUIDE.md\n")

    def test_comparisons_and_other_kinds_are_not_codes(self):
        self.source.write_text(
            self.SOURCE + 'if (issue.code == "compared") return;\n'
            'StubMeasurement m;\nm.kind = "dangling_stub";\n'
            'exit_code = failed ? 1 : 0;\n'
            'const char* fab_hole_class_name(FabHoleClass c) { return "pth"; }',
            encoding="utf-8")
        self.assertEqual(cf.source_codes(self.source), {"plane_void"})

    def test_unreadable_definitions_do_not_pass_silently(self):
        for text in ["", 'auto audit_kind_name() { return "plane_void";',
                     self.SOURCE.replace("switch (k)", "if (k) return variable; switch (k)")]:
            with self.subTest(source=text):
                self.source.write_text(text, encoding="utf-8")
                self.assertEqual(self.check_tree()[0], 1)

    def test_inline_json_rule_ids_require_rows(self):
        self.source.write_text(r'''
            o << "{\"rule_id\":\"fab-rules.max-drill-aspect\",";
            o << ", \"rule_id\" : \"fab-rules.min-inside-radius\"}";
            o << "\"rule_id\":" << json_escape(f.rule_id);
            // o << "{\"rule_id\":\"removed\"}";
            o << "{\"status\":\"partial\"}";
        ''', encoding="utf-8")
        self.assertEqual(cf.source_codes(self.source),
                         {"fab-rules.max-drill-aspect", "fab-rules.min-inside-radius"})

    def test_thermal_export_file_is_not_a_finding(self):
        self.source.write_text('f.code = "thermal.limit"; files["thermal.ecxml"] = data; '
                               'log("thermal.hidden");', encoding="utf-8")
        self.assertEqual(set(cf.tree_codes(self.root)), {"thermal.limit", "thermal.hidden"})

    def test_direct_codes(self):
        for name, text, expected in [
            ("via_spans.cpp", 'code = "bad_span"; issues.push_back({"bad_pair", msg});', {"bad_span", "bad_pair"}),
            ("placer.cpp", 'add_diag("bad_fence", part, msg);', {"bad_fence"}),
            ("audit.cpp", 'f.rule_id = "fab.min"; report.error_code = "no_data";', {"fab.min", "no_data"}),
            ("format.cpp", 's = " exit_code=" + std::to_string(x) + " out=\\"assembly.html\\"";', set()),
        ]:
            with self.subTest(name=name):
                path = self.root / "src" / name
                path.write_text(text, encoding="utf-8")
                self.assertEqual(cf.source_codes(path), expected)

    def test_this_repository(self):
        code, out = run_main(cf, [])
        self.assertEqual(code, 0, out)


class AuditCoverage(unittest.TestCase):
    """Item 142. Keep the ledger in step with the guide, report fields and test cases."""

    @classmethod
    def setUpClass(cls):
        cls.root = Path(ROOT)
        cls.ledger = (cls.root / "docs/AUDIT_COVERAGE.md").read_text(encoding="utf-8")
        evidence = cls.ledger.split("## Evidence by check\n", 1)[1]
        cls.rows = [[cell.strip() for cell in line[1:-1].split("|")]
                    for line in evidence.splitlines()
                    if line.startswith("| ") and not line.startswith("| Check and identifiers |")]

    def test_inventory(self):
        # FindingCodes.test_this_repository already compares the guide with every source file.
        expected = cf.guide_codes((self.root / cf.GUIDE).read_text(encoding="utf-8"))
        headers = self.root / "include/kr"
        for path in headers.rglob("*.hpp"):
            text = path.read_text(encoding="utf-8")
            expected.update(re.findall(r"^[\w:<>]+\s+(audit_\w+)\s*\(", text, re.M))

        for file, name in [("board_audit", "BoardAuditReport"), ("board_audit", "SiAuditReport"),
                           ("fab_profile_audit", "FabProfileAuditReport"), ("fab_profile_audit", "FabCapabilityProfile")]:
            header = (headers / (file + ".hpp")).read_text(encoding="utf-8")
            body = header.split(f"struct {name} {{", 1)[1].split("\n};", 1)[0]
            fields = set(re.findall(r"^\s*[\w:<>]+\s+(\w+)\s*(?:=[^;]*|\{[^;]*\})?;", body, re.M))
            if name == "FabCapabilityProfile":  # The other fields are limits.
                fields = {field for field in fields if field.startswith("via_protection_")}
            metadata = {"schema_version", "read_only", "audited_net_count", "audited_segment_count",
                        "audited_transition_count", "impedance_unavailable_reasons",
                        "check_impedance", "check_reference_planes", "check_return_vias",
                        "profile", "pth_holes_checked", "via_holes_checked", "npth_holes_checked"}
            expected.update("@" + field for field in fields - metadata)

        # These writers use measurement and limit names. They are not codes, so the guide does not list them.
        for file, pattern in [
            ("board_audit", r'"(\w+)"'),
            ("net_bounds", r'\bcheck\("(\w+)"'),
        ]:
            source = (self.root / "src" / (file + ".cpp")).read_text(encoding="utf-8")
            if file == "board_audit":
                source = source.split("PlacementAudit audit_placement_intent(", 1)[1].split("\n}", 1)[0]
                source = "\n".join(re.findall(r"\badd\(([^,]+),", source))
            expected.update(re.findall(pattern, source))

        listed = [key for row in self.rows for key in re.findall(r'`([^`]+)`', row[0])]
        self.assertCountEqual(listed, expected)

    def test_evidence(self):
        ranks = re.findall(r"^\| (\d+)\. ", self.ledger, re.M)
        self.assertEqual(ranks, [str(n) for n in range(1, 12)])
        for row in self.rows:
            with self.subTest(check=row[0]):
                self.assertEqual(len(row), 5)
                check, fault, clean, report, limit = row
                self.assertTrue(check and limit)
                fault_case = self.case(fault)
                clean_case = fault_case if clean == "Same" else self.case(clean)
                formats, ref = report.split(" ", 1)
                self.assertIn(formats, ("JSON/HTML", "JSON", "API"))
                case = {"Fault": fault_case, "Clean": clean_case}.get(ref)
                if case is None:
                    case = self.case(ref)
                if formats != "API":
                    for fmt in formats.split("/"):
                        # CLI cases can assert literal JSON key/value pairs on stdout.
                        pattern = r'json|"[^"]+":' if fmt == "JSON" else "html"
                        self.assertTrue(re.search(pattern, case, re.I), report)

    def case(self, ref):
        stem, title = ref.strip("`").split(":", 1)
        if stem.startswith("py/"):
            path = self.root / "tests/python" / ("test_" + stem[3:] + ".py")
            pattern = r"^    def test_(\w+)\("
        else:
            path = self.root / "tests" / ("test_" + stem + ".cpp")
            pattern = r'^TEST_CASE(?:_METHOD)?\((?:[^,"]+,\s*)?"([^"]+)"'
        parts = re.split(pattern, path.read_text(encoding="utf-8"), flags=re.M)
        matches = [body for name, body in zip(parts[1::2], parts[2::2]) if title in name]
        self.assertEqual(len(matches), 1, ref)
        return matches[0]


class VersionParsing(unittest.TestCase):
    def test_cmake_version(self):
        self.assertEqual(cv.cmake_version('project(x VERSION 1.2.3 LANGUAGES CXX)'), "1.2.3")
        self.assertEqual(cv.cmake_version('PROJECT(x\n  VERSION 0.10\n  DESCRIPTION "a (b)")'), "0.10")
        self.assertIsNone(cv.cmake_version("project(x LANGUAGES CXX)"))
        self.assertIsNone(cv.cmake_version("cmake_minimum_required(VERSION 3.20)"))

    def test_tag_problem(self):
        self.assertIsNone(cv.tag_problem("v0.2.0", "0.2.0"))
        self.assertIn("does not match", cv.tag_problem("v0.2.1", "0.2.0"))
        self.assertIn("does not match", cv.tag_problem("0.2.0", "0.2.0"))   # no "v"
        self.assertIn("does not match", cv.tag_problem("v0.2.0-rc1", "0.2.0"))
        self.assertEqual(cv.tag_problem("", "0.2.0"), "no tag given")
        self.assertEqual(cv.tag_problem(None, "0.2.0"), "no tag given")

    def test_spelled_out(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "src"))
            files = {"a.cpp": 'x = "1.2.3";', "b.cpp": 'x = "11.2.3"; y = "1.2.34";', "c.txt": "1.2.3",
                     "d.hpp.in": "#define V \"1.2.3\""}
            for name, text in files.items():
                with open(os.path.join(d, "src", name), "w") as f:
                    f.write(text)
            self.assertEqual(cv.spelled_out("1.2.3", d, dirs=("src", "missing")), ["src/a.cpp"])

    def test_a_version_of_three_parts_counts_wherever_it_is_written(self):
        # It cannot be a number, so no string and no version word is asked for: as before item 88.
        for text in ('x = "1.2.3";', "// since 1.2.3", "v1.2.3", "a\nb 1.2.3\n", "(1.2.3)"):
            self.assertTrue(cv.spells_out(text, "1.2.3"), text)
        for text in ('x = "11.2.3";', 'x = "1.2.34";', "1.2.3.4", "0.1.2.3", "1.2", ""):
            self.assertFalse(cv.spells_out(text, "1.2.3"), text)

    def test_in_string(self):
        def at(line, version="1.0"):
            start = line.index(version)
            return cv.in_string(line, start, start + len(version))
        for line in ('s = "1.0";', 's = "hyperroute 1.0 (x)";', 'os << "\\"version\\": \\"1.0\\"";',
                     "v = '1.0'", "v = 'v1.0'", 'a = "x"; b = "v1.0";'):
            self.assertTrue(at(line), line)
        for line in ("s = 1.0;", 'a = "x"; b = 1.0;', 'f("a", 1.0, "b")', "n = 40'000 * 1.0;", "it's 1.0 here",
                     "v = '1.0", "v = 'x 1.0'", 'os << "\\"" << 1.0;'):
            self.assertFalse(at(line), line)

    def test_a_short_version_is_not_an_ordinary_number(self):
        # Plan item 88: with the version 1.0, the numbers of ordinary code are not copies of it.
        numbers = [
            "double w = 1.0;", "float f = 1.0f;", "x = y * 1.0 / 2;", "if (r >= 1.0) {}", "double e = 1.0e-3;",
            "f(a, 1.0, 3);", "std::string json_opt_num(double scale = 1.0, int decimals = 4);",
            "scale = 1.0", '{"clearance": 1.0}',
            # a number in a message is not a version: nothing on the line names one
            'res.error = "width_escalation_factor must be > 1.0";', 'push("min_routed_ratio must be within [0.0, 1.0]");',
            "# (e.g. '1.0')", '// keeps one decimal digit (e.g. "1.0").',
            # a line that names a version, and a number that is not text
            "double format_version = 1.0;", '{"format_version": 1.0}', "// version 1.0 of the format",
            "SCHEMA_VERSION = 1.0  # hyperroute", 'os << "(version " << 1.0 << ")";',
            # the version inside a longer number, in a string on a line that names one
            'os << "hyperroute 11.0";', '__version__ = "1.05"', '{"version": "1.0.3"}', 'v = "version 0.1.0"',
            # external wire/document standard declarations (XML 1.0 and ReqIF 1.0)
            'consume("<?xml version=\\"1.0\\"?>");',
            'require(trim(header.child("REQ-IF-VERSION").text) == "1.0", "unsupported ReqIF version");',
            'const char *fmi2GetVersion(void){return "2.0";}',
            's << "<fmiModelDescription fmiVersion=\\"2.0\\"";',
            'VersionedProcessProfile row{"wuerth_basic_2l_2oz_outer", "2.0", "Supplier", {}};',
        ]
        copies = ['out << "hyperroute 1.0";', "__version__ = '1.0'", 'VERSION = "v1.0"', '{"version": "1.0"}',
                  'os << "\\"version\\": \\"1.0\\"";', '#define KR_VERSION "1.0"', 'print("HyperRoute", "1.0")',
                  "tag = 'v1.0'  # the version"]
        for text in numbers:
            self.assertFalse(cv.spells_out(text, "1.0"), text)
            self.assertFalse(cv.spells_out("x = 0;\n" + text + "\ny = 0;\n", "1.0"), text)
        for text in copies:
            self.assertTrue(cv.spells_out(text, "1.0"), text)
            self.assertTrue(cv.spells_out("\n".join(numbers) + "\n" + text + "\n", "1.0"), text)
        # A version of one part is read the same way.
        self.assertFalse(cv.spells_out("int version = 2; n = 2;", "2"))
        self.assertTrue(cv.spells_out('const char* kVersion = "2";', "2"))
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "src"))
            files = {"num.cpp": "\n".join(numbers), "num.py": "scale = 1.0\nGAP_VERSION = 1.0\n",
                     "num.json": '{"clearance": 1.0, "format_version": 1.0}',
                     "v.cpp": 'out << "hyperroute 1.0";', "v.py": "__version__ = '1.0'", "v.json": '{"version": "1.0"}'}
            for name, text in files.items():
                with open(os.path.join(d, "src", name), "w") as f:
                    f.write(text)
            self.assertEqual(cv.spelled_out("1.0", d, dirs=("src",)), ["src/v.cpp", "src/v.json", "src/v.py"])

    def test_main_sources_with_a_short_version(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, version="1.0", source='#include "kr/version.hpp"\ndouble scale = 1.0;\nfloat half = 1.0f / 2;')
            self.assertEqual(run_main(cv, ["--tag", "v1.0", "--sources"], root=d), (0, "1.0\n"))
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, version="1.0", source='double scale = 1.0;\nout << "hyperroute 1.0";')
            code, out = run_main(cv, ["--sources"], root=d)
            self.assertEqual(code, 1)
            self.assertIn("FAIL: src/cli.cpp spells out the version 1.0", out)

    def test_this_repository_with_a_short_version(self):
        # The sources hold over a thousand ordinary 1.0 literals (74 files of them when this was
        # written); none is a copy of the version, whichever short version ships.
        for version in ("1.0", "2.0", "0.2", "0.5", "1.5", "10.0"):
            self.assertEqual(cv.spelled_out(version), [], version)

    def _tree(self, d, version="1.2.3", source='#include "kr/version.hpp"'):
        os.makedirs(os.path.join(d, "src"))
        with open(os.path.join(d, "CMakeLists.txt"), "w") as f:
            f.write("project(t VERSION %s)" % version if version else "project(t)")
        with open(os.path.join(d, "src", "cli.cpp"), "w") as f:
            f.write(source)

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            self.assertEqual(run_main(cv, [], root=d), (0, "1.2.3\n"))
            self.assertEqual(run_main(cv, ["--tag", "v1.2.3", "--sources"], root=d), (0, "1.2.3\n"))
            code, out = run_main(cv, ["--tag", "v1.2.4"], root=d)
            self.assertEqual(code, 1)
            self.assertIn("FAIL: tag v1.2.4 does not match the version 1.2.3", out)

    def test_main_sources(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, source='out << "hyperroute 1.2.3";')
            code, out = run_main(cv, ["--sources"], root=d)
            self.assertEqual(code, 1)
            self.assertIn("FAIL: src/cli.cpp spells out the version 1.2.3", out)

    def test_main_no_version(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, version=None)
            code, out = run_main(cv, [], root=d)
            self.assertEqual(code, 1)
            self.assertIn("no project(... VERSION x.y.z)", out)

    def test_main_bad_command_line(self):
        with redirect_stdout(io.StringIO()), unittest.mock.patch("sys.stderr", io.StringIO()):
            self.assertEqual(cv.main(["--nope"]), 64)
            self.assertEqual(cv.main(["--help"]), 0)

    def test_this_repository(self):
        code, out = run_main(cv, ["--sources"])
        self.assertEqual(code, 0, out)


class LocalPaths(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.allow = self.root / local.ALLOW
        self.allow.parent.mkdir()
        self.allow.write_bytes(b"")
        self.fixture = self.root / "example file.txt"
        self.home = "/" + "home/example"
        git = unittest.mock.patch.object(local.subprocess, "check_output")
        self.tracked = git.start()
        self.addCleanup(git.stop)
        self.tracked.return_value = os.fsencode(self.fixture.name) + b"\0"

    def check(self, expected):
        output = io.StringIO()
        with redirect_stderr(output):
            self.assertEqual(local.main(self.root), expected)
        self.assertNotIn("private", output.getvalue())
        return output.getvalue()

    def test_paths_and_safe_diagnostics(self):
        for path in (self.home, "file://" + self.home, "-I" + self.home, "/" + "Users/example", "D:" + r"\Users\example",
                     "c:" + r"\\USERS\\example", "E:/" + "users/example",
                     "/mnt/c/" + "Users/example/.t3/worktrees/repo", "file:///mnt/D/" + "users/example",
                     r"\\wsl.localhost\Ubuntu" + r"\home\example", r"\\wsl$\Ubuntu" + r"\home\example"):
            with self.subTest(path=path):
                self.fixture.write_bytes(("ok\nlog=" + path + "/private").encode())
                self.assertEqual(self.check(1), "example file.txt:2: user home path\n")
        self.tracked.assert_called_with(["git", "ls-files", "-z"], cwd=self.root)

    def test_text_formats_and_non_paths(self):
        self.fixture.write_bytes(self.home.encode("utf-16"))
        self.check(1)
        self.fixture.write_bytes(b"\xff" + b" " + self.home.encode())
        self.check(1)
        self.fixture.write_bytes(b"binary\0 " + self.home.encode())
        self.check(0)
        self.fixture.write_text("https://example.org/en_US" + self.home + "\nrelative" + self.home,
                                encoding="utf-8")
        self.check(0)

    def test_wsl_share_stops_at_the_end_of_a_string(self):
        self.fixture.write_bytes(rb'"\\wsl.localhost\Ubuntu" + "\home\example"')
        self.check(0)

    def test_exception_only_covers_the_original_matches(self):
        self.fixture.write_bytes(self.home.encode())
        fingerprint = local.digest(local.matches(self.fixture.read_bytes()))
        entry = f"{self.fixture.name}\t{fingerprint}\t"
        self.allow.write_text(entry + "  \n", encoding="utf-8")
        self.assertIn("reason", self.check(1))
        self.allow.write_bytes(b"\xff")
        self.assertIn("UTF-8", self.check(1))
        self.allow.write_text(entry + "Synthetic example\n", encoding="utf-8")
        self.fixture.write_bytes(("ok\r\n" + self.home + "\r\n").encode())
        self.check(0)
        self.fixture.write_bytes((self.home + "\n" + self.home + "/private").encode())
        self.check(1)
        self.fixture.write_bytes(b"removed")
        self.assertIn("unused exception", self.check(1))

    def test_only_the_corpus_directory_is_exempt(self):
        for folder, status in (("bench/corpus", 0), ("bench/corpus-copy", 1), ("docs/research", 1)):
            name = folder + "/board"
            path = self.root / name
            path.parent.mkdir(parents=True)
            path.write_bytes(self.home.encode())
            self.tracked.return_value = os.fsencode(name) + b"\0"
            self.check(status)

    def test_read_failure_is_not_a_clean_scan(self):
        self.assertIn("FileNotFoundError", self.check(1))
        self.tracked.side_effect = local.subprocess.CalledProcessError(1, "git")
        self.assertIn("CalledProcessError", self.check(1))


class FuzzRun(unittest.TestCase):
    """Plan item 88: CI's fuzz run is the same run each time, so nothing in it may depend on the
    clock. What makes it so is in two files, and a change to either can undo it silently."""

    def read(self, *parts):
        with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
            return f.read()

    def test_the_harness_limits_the_router_by_a_count_of_work(self):
        harness = self.read("fuzz", "fuzz_dsn.cpp")
        self.assertNotIn("time_limit_s", harness)
        self.assertIn("o.max_expansions = kMaxExpansions;", harness)
        # The limit is refused with more than one routing thread, where it would depend on timing.
        self.assertIn("o.threads = 1;", harness)

    def test_the_ci_step_gives_libfuzzer_nothing_that_differs_between_runs(self):
        ci = self.read(".github", "workflows", "ci.yml")
        step = ci[ci.index("- name: Mutate the corpus, fixed seed"):ci.index("- name: Keep the failing input")]
        command = step[step.index("run: |"):]
        for flag in ("-seed=1", "-runs=20000", "-use_cmp=0"):
            self.assertEqual(command.count(flag + " "), 1, flag)
        self.assertNotIn("-max_total_time", command)  # a count of runs, never a time


class Done:
    """What subprocess.run returns, as far as check_release_zip reads it."""
    def __init__(self, stdout="hyperroute 1.2.3\n", returncode=0):
        self.stdout, self.returncode = stdout, returncode


class ReleaseZips(unittest.TestCase):
    SOURCES = ["__init__.py", "action.py"]

    def _tree(self, d, version="1.2.3"):
        os.makedirs(os.path.join(d, "kicad_plugin", "hyperroute", "__pycache__"))
        with open(os.path.join(d, "CMakeLists.txt"), "w") as f:
            f.write("project(t VERSION %s)" % version if version else "project(t)")
        for name in self.SOURCES + ["notes.txt"]:
            open(os.path.join(d, "kicad_plugin", "hyperroute", name), "w").close()

    def _zip(self, d, name, members):
        import zipfile
        path = os.path.join(d, name)
        with zipfile.ZipFile(path, "w") as zf:
            for m in members:
                zf.writestr(m, "x")
        return path

    def _good(self, d, platform="linux-x86_64", tag="v1.2.3"):
        return [self._zip(d, "hyperroute-%s-%s.zip" % (tag, platform), cz.expected("cli", platform, self.SOURCES)),
                self._zip(d, "hyperroute-kicad-plugin-%s-%s.zip" % (tag, platform),
                          cz.expected("plugin", platform, self.SOURCES))]

    def test_parse_name(self):
        self.assertEqual(cz.parse_name("dist/hyperroute-v0.2.0-linux-x86_64.zip"), ("cli", "v0.2.0", "linux-x86_64"))
        self.assertEqual(cz.parse_name("hyperroute-kicad-plugin-v0.2.0-macos-arm64.zip"), ("plugin", "v0.2.0", "macos-arm64"))
        for bad in ("hyperroute-0.2.0-linux.zip", "hyperroute-v0.2.0.zip", "other-v0.2.0-linux.zip",
                    "hyperroute-v0.2.0-linux.tar", "hyperroute-kicad-plugin-linux.zip"):
            self.assertIsNone(cz.parse_name(bad), bad)

    def test_expected_contents_differ_by_kind_and_platform(self):
        from release_prompt_bundle import cli_files
        self.assertEqual(
            cz.expected("cli", "windows-x86_64", self.SOURCES),
            sorted(["LICENSE", "NOTICE", "README.md", "hyperroute.exe", *cli_files(Path(ROOT))]),
        )
        plugin = cz.expected("plugin", "macos-arm64", self.SOURCES)
        self.assertEqual(plugin, ["LICENSE", "NOTICE", "hyperroute/__init__.py", "hyperroute/action.py",
                                  "hyperroute/bin/hyperroute", "hyperroute/drc_physical_compare.py",
                                  "hyperroute/kicad_roundtrip.py"])
        self.assertNotIn("README.md", plugin)
        self.assertEqual(cz.binary_path("cli", "linux-x86_64"), "hyperroute")
        self.assertEqual(cz.binary_path("plugin", "windows-x86_64"), "hyperroute/bin/hyperroute.exe")

    def test_plugin_sources_are_the_python_files_only(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            self.assertEqual(cz.plugin_sources(d), self.SOURCES)

    def test_ipc_plugin_files_are_part_of_the_plugin_zip(self):
        ipc = ["hr_core.py", "plugin.json", "requirements.txt", "route_24.png"]
        plugin = cz.expected("plugin", "windows-x86_64", self.SOURCES, ipc)
        self.assertEqual([n for n in plugin if n.startswith("hyperroute_ipc/")],
                         ["hyperroute_ipc/bin/hyperroute.exe", "hyperroute_ipc/board_fact_verify.py",
                          "hyperroute_ipc/connectivity_diff.py", "hyperroute_ipc/connectivity_score.py",
                          "hyperroute_ipc/drc_physical_compare.py",
                          "hyperroute_ipc/hr_core.py", "hyperroute_ipc/kicad_noswig.py", "hyperroute_ipc/kicad_roundtrip.py",
                          "hyperroute_ipc/plugin.json", "hyperroute_ipc/requirements.txt", "hyperroute_ipc/route_24.png",
                          "hyperroute_ipc/session_copper.py"])
        self.assertEqual(cz.expected("cli", "linux-x86_64", self.SOURCES, ipc), cz.expected("cli", "linux-x86_64", self.SOURCES))
        old = cz.expected("plugin", "linux-x86_64", self.SOURCES)
        self.assertEqual(cz.content_problems(old, "plugin", "linux-x86_64", self.SOURCES, ipc),
                         ["lacks hyperroute_ipc/bin/hyperroute, hyperroute_ipc/board_fact_verify.py, "
                          "hyperroute_ipc/connectivity_diff.py, hyperroute_ipc/connectivity_score.py, "
                          "hyperroute_ipc/drc_physical_compare.py, "
                          "hyperroute_ipc/hr_core.py, hyperroute_ipc/kicad_noswig.py, hyperroute_ipc/kicad_roundtrip.py, "
                          "hyperroute_ipc/plugin.json, hyperroute_ipc/requirements.txt, hyperroute_ipc/route_24.png, "
                          "hyperroute_ipc/session_copper.py"])
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            self.assertEqual(cz.ipc_sources(d), [])
            folder = os.path.join(d, "kicad_plugin", "hyperroute_ipc")
            os.makedirs(os.path.join(folder, "__pycache__"))
            for name in ipc + ["notes.md"]:
                open(os.path.join(folder, name), "w").close()
            self.assertEqual(cz.ipc_sources(d), ipc)
            # main() reads the folder: a zip without the IPC plugin now fails, one with it passes
            zips = self._good(d)
            code, out = run_main(cz, zips, root=d)
            self.assertEqual(code, 1)
            self.assertIn("lacks hyperroute_ipc/bin/hyperroute", out)
            full = [zips[0], self._zip(d, "hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip",
                                       cz.expected("plugin", "linux-x86_64", self.SOURCES, ipc))]
            self.assertEqual(run_main(cz, full, root=d)[0], 0)

    def test_the_repository_ships_the_ipc_plugin(self):
        names = cz.ipc_sources()
        for want in ("plugin.json", "requirements.txt", "hr_core.py", "hr_bridge.py", "hr_kicad.py", "hr_ui.py",
                     "route_unrouted.py", "route_selected_nets.py", "reroute_selected_parts.py", "explain_unrouted.py",
                     "open_copilot.py", "ai_copilot.py", "open_copilot_24.png", "open_copilot_48.png"):
            self.assertIn(want, names)
        for shared in cz.IPC_SHARED:
            self.assertTrue(os.path.exists(os.path.join(cz.ROOT, "tools", shared)), shared)

    def test_imported_modules(self):
        source = ("import os, json.decoder\nimport numpy as np\nfrom collections import Counter\n"
                  "from . import sibling\nfrom .pkg import thing\n"
                  "def late():\n    import gap_report\n    from kicad_noswig import pads\n"
                  "text = 'import not_code'  # import in_a_comment\n")
        self.assertEqual(cz.imported_modules(source), {"os", "json", "numpy", "collections", "gap_report", "kicad_noswig"})
        self.assertEqual(cz.imported_modules(""), set())
        with self.assertRaises(SyntaxError):
            cz.imported_modules("def broken(:")

    def test_tool_modules(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(cz.tool_modules(d), set())  # no tools folder: nothing to look for
            os.makedirs(os.path.join(d, "tools", "dashboard"))
            for name in ("bench.py", "session_copper.py", "notes.md"):
                open(os.path.join(d, "tools", name), "w").close()
            self.assertEqual(cz.tool_modules(d), {"bench", "session_copper"})
        self.assertLessEqual({n[:-3] for n in cz.IPC_SHARED} | set(cz.NOT_SHIPPED), cz.tool_modules())

    def _source_zip(self, d, files, name="hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip"):
        import zipfile
        path = os.path.join(d, name)
        with zipfile.ZipFile(path, "w") as zf:
            for member, text in files.items():
                zf.writestr(member, text)
        return path

    def test_only_the_cli_board_selector_can_import_bench_in_the_score_module(self):
        import zipfile
        member = "hyperroute_ipc/connectivity_score.py"
        selector = "def _control_paths():\n    import bench\n"
        for path, source, allowed in [
            (member, selector, True),
            (member, "import bench\n" + selector, False),
            (member, selector + "def score():\n    import bench\n", False),
            ("hyperroute_ipc/hr_core.py", selector, False),
        ]:
            with self.subTest(path=path, source=source), tempfile.TemporaryDirectory() as d:
                with zipfile.ZipFile(self._source_zip(d, {path: source})) as zf:
                    expected = [] if allowed else [
                        f"{path} imports bench, and the zip holds no hyperroute_ipc/bench.py"]
                    self.assertEqual(cz.import_problems(zf, {"bench"}), expected)

    def test_import_problems(self):
        import zipfile
        tools = {"kicad_roundtrip", "session_copper", "connectivity_diff", "gap_report", "kicad_noswig", "bench"}
        files = {"LICENSE": "x", "hyperroute_ipc/plugin.json": "{}",
                 "hyperroute_ipc/hr_core.py": "import os\nimport kicad_roundtrip as rt\nimport route_preview\nimport wx\n",
                 "hyperroute_ipc/route_preview.py": "import connectivity_diff as cd\n",
                 # a function's import counts: it fails when the call reaches it
                 "hyperroute_ipc/kicad_roundtrip.py": "def run():\n    import gap_report\n    import bench\n"
                                                      "def _noswig():\n    import kicad_noswig\n",
                 # each plugin folder is judged by what is beside its own files
                 "hyperroute/action.py": "import kicad_roundtrip\nimport session_copper\n",
                 "hyperroute/kicad_roundtrip.py": ""}
        with tempfile.TemporaryDirectory() as d:
            with zipfile.ZipFile(self._source_zip(d, files)) as zf:
                self.assertEqual(cz.import_problems(zf, tools),
                                 ["hyperroute/action.py imports session_copper, and the zip holds no hyperroute/session_copper.py",
                                  "hyperroute_ipc/kicad_roundtrip.py imports bench, and the zip holds no hyperroute_ipc/bench.py",
                                  "hyperroute_ipc/kicad_roundtrip.py imports kicad_noswig, and the zip holds no "
                                  "hyperroute_ipc/kicad_noswig.py",
                                  "hyperroute_ipc/route_preview.py imports connectivity_diff, and the zip holds no "
                                  "hyperroute_ipc/connectivity_diff.py"])
                self.assertEqual(cz.import_problems(zf, set()), [])  # nothing of tools/ known: nothing to miss
            whole = dict(files, **{"hyperroute_ipc/connectivity_diff.py": "", "hyperroute_ipc/bench.py": "",
                                   "hyperroute_ipc/kicad_noswig.py": "", "hyperroute/session_copper.py": ""})
            with zipfile.ZipFile(self._source_zip(d, whole, "whole.zip")) as zf:
                self.assertEqual(cz.import_problems(zf, tools), [])
            bad = {"hyperroute_ipc/a.py": "def broken(:", "hyperroute_ipc/b.py": b"\xff\xfe not utf-8"}
            with zipfile.ZipFile(self._source_zip(d, bad, "bad.zip")) as zf:
                problems = cz.import_problems(zf, tools)
            self.assertEqual(len(problems), 2)
            self.assertTrue(problems[0].startswith("hyperroute_ipc/a.py cannot be read as Python: "), problems[0])
            self.assertTrue(problems[1].startswith("hyperroute_ipc/b.py cannot be read as Python: "), problems[1])

    def test_main_fails_a_plugin_zip_whose_files_import_what_it_lacks(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            os.makedirs(os.path.join(d, "tools"))
            open(os.path.join(d, "tools", "connectivity_diff.py"), "w").close()
            cli = self._good(d)[0]
            members = {m: "" for m in cz.expected("plugin", "linux-x86_64", self.SOURCES)}
            members["hyperroute/action.py"] = "import connectivity_diff\n"
            plugin = self._source_zip(d, members)
            code, out = run_main(cz, [cli, plugin], root=d)
            self.assertEqual(code, 1)
            self.assertIn("FAIL: hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip hyperroute/action.py imports "
                          "connectivity_diff, and the zip holds no hyperroute/connectivity_diff.py", out)
            # a cli zip holds no Python: it is not read for imports
            self.assertEqual(cz.zip_problems(cli, "1.2.3", self.SOURCES, tools={"connectivity_diff"}), [])

    def test_import_ipc_plugin(self):
        import zipfile
        files = {"hyperroute_ipc/hr_core.py": "", "hyperroute_ipc/route_preview.py": "", "hyperroute_ipc/plugin.json": "{}",
                 "hyperroute_ipc/bin/tool.py": "", "hyperroute/action.py": ""}
        with tempfile.TemporaryDirectory() as d:
            with zipfile.ZipFile(self._source_zip(d, files)) as zf:
                ran = []

                def runner(cmd, **kw):
                    ran.append((cmd, kw, sorted(os.listdir(cmd[4]))))
                    return Done()
                self.assertIsNone(cz.import_ipc_plugin(zf, runner, python="py"))
                (cmd, kw, unpacked), = ran
                # isolated: no PYTHONPATH, no user packages, no current folder; only the unpacked folder
                self.assertEqual(cmd[:4], ["py", "-I", "-c", cz.IMPORT_ALL])
                self.assertEqual(os.path.basename(cmd[4]), "hyperroute_ipc")
                self.assertEqual(cmd[5:], ["hr_core", "route_preview"])  # the folder's own modules, no other folder's
                self.assertEqual(unpacked, ["hr_core.py", "route_preview.py"])
                self.assertFalse(os.path.exists(cmd[4]))  # the unpacked copy is gone afterwards

                class Failed:
                    returncode, stdout = 1, ""
                    stderr = "Traceback (most recent call last):\n  ...\nModuleNotFoundError: No module named 'connectivity_diff'\n"
                self.assertEqual(cz.import_ipc_plugin(zf, lambda cmd, **kw: Failed()),
                                 "the IPC plugin does not import from the zip: ModuleNotFoundError: No module named "
                                 "'connectivity_diff'")
                self.assertEqual(cz.import_ipc_plugin(zf, lambda cmd, **kw: Done("", 9)),
                                 "the IPC plugin does not import from the zip: exit status 9")

                def no_start(cmd, **kw):
                    raise OSError("no such interpreter")
                self.assertEqual(cz.import_ipc_plugin(zf, no_start),
                                 "the IPC plugin could not be imported from the zip: no such interpreter")
            with zipfile.ZipFile(self._source_zip(d, {"hyperroute/action.py": ""}, "swig-only.zip")) as zf:
                self.assertIsNone(cz.import_ipc_plugin(zf, no_start))  # no IPC plugin inside: nothing to import

    def test_run_imports_the_ipc_plugin_of_a_plugin_zip(self):
        ipc = ["hr_core.py", "plugin.json"]
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            path = self._zip(d, "hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip",
                             cz.expected("plugin", "linux-x86_64", self.SOURCES, ipc))
            # hr_core.py holds "x": a name nothing defines, so a real import of it fails
            ran = []

            def runner(cmd, **kw):
                ran.append(cmd[1])
                return Done()
            self.assertEqual(cz.zip_problems(path, "1.2.3", self.SOURCES, run=True, runner=runner, ipc=ipc), [])
            self.assertEqual(ran, ["--version", "-I"])  # the binary, then the import
            self.assertEqual(cz.zip_problems(path, "1.2.3", self.SOURCES, run=False, runner=runner, ipc=ipc), [])
            self.assertEqual(len(ran), 2)  # without --run nothing is started
            problems = cz.zip_problems(path, "1.2.3", self.SOURCES, run=True, ipc=ipc,
                                       runner=lambda cmd, **kw: Done() if cmd[1] == "--version" else cz.run_hidden(cmd, **kw))
            self.assertEqual(problems, ["the IPC plugin does not import from the zip: NameError: name 'x' is not defined"])

    def _repository_plugin_zip(self, d, shared=None):
        """A plugin zip of this repository's own files, as release.yml's Package step lays them
        out, with a stand-in for the binary. `shared` replaces IPC_SHARED."""
        import zipfile
        path = os.path.join(d, "hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip")
        tools = os.path.join(cz.ROOT, "tools")
        with zipfile.ZipFile(path, "w") as zf:
            for name in ("LICENSE", "NOTICE"):
                zf.write(os.path.join(cz.ROOT, name), name)
            for name in cz.plugin_sources():
                zf.write(os.path.join(cz.ROOT, cz.PLUGIN_DIR, name), "hyperroute/" + name)
            zf.write(os.path.join(tools, "drc_physical_compare.py"), "hyperroute/drc_physical_compare.py")
            zf.write(os.path.join(tools, "kicad_roundtrip.py"), "hyperroute/kicad_roundtrip.py")
            for name in cz.ipc_sources():
                zf.write(os.path.join(cz.ROOT, cz.IPC_DIR, name), "hyperroute_ipc/" + name)
            for name in (cz.IPC_SHARED if shared is None else shared):
                zf.write(os.path.join(tools, name), "hyperroute_ipc/" + name)
            for folder in ("hyperroute", "hyperroute_ipc"):
                zf.writestr(folder + "/bin/hyperroute", "x")
        return path

    def test_the_repository_plugin_zip_holds_every_tools_module_its_files_import(self):
        # Plan item 88. The whole zip as the release lays it out, read and then really imported.
        import zipfile
        with tempfile.TemporaryDirectory() as d:
            path = self._repository_plugin_zip(d)
            with zipfile.ZipFile(path) as zf:
                self.assertEqual(cz.content_problems(zf.namelist(), "plugin", "linux-x86_64", cz.plugin_sources(),
                                                     cz.ipc_sources()), [])
                self.assertEqual(cz.import_problems(zf, cz.tool_modules()), [])
                self.assertIsNone(cz.import_ipc_plugin(zf))
                # the names left out on purpose are still imported by a shipped file, inside a function
                shipped = {n: cz.imported_modules(zf.read(n).decode("utf-8")) for n in zf.namelist() if n.endswith(".py")}
            for module in cz.NOT_SHIPPED:
                self.assertTrue(any(module in wanted for wanted in shipped.values()),
                                "%s is in NOT_SHIPPED and no shipped file imports it: drop the entry" % module)
                self.assertNotIn(module + ".py", cz.IPC_SHARED)

    def test_ipc_score_can_read_pads_from_the_plugin_zip(self):
        # A normal import does not load the board reader. Use only the files in the IPC folder.
        with tempfile.TemporaryDirectory() as d:
            plugin = os.path.join(self._repository_plugin_zip(d), "hyperroute_ipc")
            board = os.path.join(ROOT, "bench", "corpus", "krt", "cap_chain.kicad_pcb")
            script = ("import sys\n"
                      "sys.path.insert(0, sys.argv[1])\n"
                      "import connectivity_score as cs\n"
                      "pads = cs.rt._noswig().pads(sys.argv[2])\n"
                      "print(sum(map(len, pads.values())))\n")
            result = cz.run_hidden([sys.executable, "-I", "-c", script, plugin, board],
                                   capture_output=True, text=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), "8")

    def test_the_zip_main_built_does_not_import(self):
        # What the release held before plan item 88: the IPC plugin with kicad_roundtrip.py and
        # session_copper.py alone. hr_core imports route_preview, which imports connectivity_diff
        # as it loads, so no action started.
        import zipfile
        with tempfile.TemporaryDirectory() as d:
            path = self._repository_plugin_zip(d, shared=("kicad_roundtrip.py", "session_copper.py"))
            with zipfile.ZipFile(path) as zf:
                problems = cz.import_problems(zf, cz.tool_modules())
                failure = cz.import_ipc_plugin(zf)
            for module in ("board_fact_verify", "connectivity_diff", "connectivity_score"):
                self.assertIn("hyperroute_ipc/pad_explain.py imports %s, and the zip holds no hyperroute_ipc/%s.py"
                              % (module, module), problems)
            self.assertIn("hyperroute_ipc/kicad_roundtrip.py imports drc_physical_compare, and the zip holds no "
                          "hyperroute_ipc/drc_physical_compare.py", problems)
            self.assertIn("hyperroute_ipc/kicad_roundtrip.py imports kicad_noswig, and the zip holds no "
                          "hyperroute_ipc/kicad_noswig.py", problems)
            self.assertIn("hyperroute_ipc/hr_kicad.py imports kicad_noswig, and the zip holds no "
                          "hyperroute_ipc/kicad_noswig.py", problems)
            self.assertIn("hyperroute_ipc/open_connection_locator.py imports kicad_noswig, and the zip holds no "
                          "hyperroute_ipc/kicad_noswig.py", problems)
            self.assertIn("hyperroute_ipc/route_preview.py imports drc_physical_compare, and the zip holds no "
                          "hyperroute_ipc/drc_physical_compare.py", problems)
            self.assertEqual(len(problems), 10, problems)
            self.assertEqual(failure, "the IPC plugin does not import from the zip: ModuleNotFoundError: No module "
                                      "named 'drc_physical_compare'")
            # A successful import can still hide a missing module in a function.
            path = self._repository_plugin_zip(d, shared=("kicad_roundtrip.py", "drc_physical_compare.py",
                                                           "session_copper.py", "connectivity_diff.py",
                                                           "connectivity_score.py", "kicad_noswig.py"))
            with zipfile.ZipFile(path) as zf:
                self.assertEqual(cz.import_problems(zf, cz.tool_modules()),
                                 ["hyperroute_ipc/pad_explain.py imports board_fact_verify, and the zip holds no "
                                  "hyperroute_ipc/board_fact_verify.py"])
                self.assertIsNone(cz.import_ipc_plugin(zf))

    def test_the_release_workflow_copies_what_ipc_shared_names(self):
        import package_release as pr
        with open(os.path.join(cz.ROOT, ".github", "workflows", "release.yml"), encoding="utf-8") as f:
            text = f.read()
        self.assertIn("tools/package_release.py", text)
        entries = dict(pr.plugin_entries("dummy_bin", "linux-x86_64", root=cz.ROOT))
        ipc_tools = sorted(os.path.basename(src) for arc, src in entries.items()
                           if arc.startswith("hyperroute_ipc/")
                           and os.path.basename(os.path.dirname(src)) == "tools")
        self.assertEqual(ipc_tools, sorted(cz.IPC_SHARED))

    def test_the_install_steps_name_every_shared_module(self):
        # README.md and the user guide say what to put beside a copy of the IPC plugin made by hand.
        for doc in ("README.md", os.path.join("docs", "USER_GUIDE.md")):
            with open(os.path.join(cz.ROOT, doc), encoding="utf-8") as f:
                text = f.read()
            for shared in cz.IPC_SHARED:
                self.assertIn("`tools/%s`" % shared, text, doc)

    def test_content_problems(self):
        want = cz.expected("plugin", "linux-x86_64", self.SOURCES)
        self.assertEqual(cz.content_problems(want + ["hyperroute/", "hyperroute/bin/"], "plugin", "linux-x86_64", self.SOURCES), [])
        self.assertEqual(cz.content_problems([n for n in want if n != "NOTICE"], "plugin", "linux-x86_64", self.SOURCES),
                         ["lacks NOTICE"])
        self.assertEqual(cz.content_problems(want + ["README.md"], "plugin", "linux-x86_64", self.SOURCES),
                         ["holds README.md, which a plugin zip should not"])
        # a Windows zip with the Linux binary lacks one name and holds another
        self.assertEqual(len(cz.content_problems(cz.expected("cli", "linux-x86_64", []), "cli", "windows-x86_64", [])), 2)

    def test_reported_version(self):
        self.assertEqual(cz.reported_version("hyperroute 0.1.0\n"), "0.1.0")
        self.assertEqual(cz.reported_version("hyperroute 0.1.0\r\n"), "0.1.0")
        self.assertEqual(cz.reported_version("hyperroute 0.1.0\ncommit: 0123456789abcdef\n"), "0.1.0")
        self.assertEqual(cz.reported_version("hyperroute 0.1.0\r\ncommit: 0123456789abcdef-dirty\r\n"), "0.1.0")
        self.assertEqual(cz.reported_version("hyperroute 0.1.0\ncommit: unknown\n"), "0.1.0")
        self.assertEqual(cz.reported_commit("hyperroute 0.1.0\ncommit: unknown\n"), "unknown")
        self.assertEqual(cz.reported_commit("hyperroute 0.1.0\ncommit: 01234567\n"), "01234567")
        self.assertIsNone(cz.reported_commit("hyperroute 0.1.0\n"))
        for bad in ("", "0.1.0", "hyperroute", "hyperroute 0.1.0 beta", "usage: hyperroute 0.1.0\nmore",
                    "hyperroute 0.1.0\nnot-commit: abc\n", "hyperroute 0.1.0\ncommit: \n",
                    "hyperroute 0.1.0\ncommit: abc\nextra\n"):
            self.assertIsNone(cz.reported_version(bad), bad)

    def test_release_zip_refuses_unknown_commit(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            cli_zip = self._good(d)[0]
            def unknown_runner(cmd, **kw):
                return Done(stdout="hyperroute 1.2.3\ncommit: unknown\n")
            probs = cz.zip_problems(cli_zip, "1.2.3", self.SOURCES, run=True, runner=unknown_runner)
            self.assertEqual(len(probs), 1)
            self.assertIn("commit: unknown", probs[0])

    def test_main_passes_a_complete_set_and_runs_each_binary(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            zips = self._good(d)
            ran = []

            def runner(cmd, **kw):
                ran.append((os.path.basename(cmd[0]), cmd[1], os.access(cmd[0], os.X_OK)))
                return Done()
            self.assertEqual(run_main(cz, zips, root=d),
                             (0, "ok: hyperroute-v1.2.3-linux-x86_64.zip\nok: hyperroute-kicad-plugin-v1.2.3-linux-x86_64.zip\n"))
            self.assertEqual(ran, [])  # nothing is run unless asked
            buf = io.StringIO()
            with redirect_stdout(buf):
                self.assertEqual(cz.main(["--run"] + zips, root=d, runner=runner), 0)
            self.assertEqual(ran, [("hyperroute", "--version", True)] * 2)

    def test_main_reports_every_kind_of_fault(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            cli, plugin = self._good(d)

            def fails(zips, text, **kw):
                buf = io.StringIO()
                with redirect_stdout(buf):
                    code = cz.main(zips, root=d, **kw)
                self.assertEqual(code, 1, buf.getvalue())
                self.assertIn(text, buf.getvalue())
            fails([cli], "FAIL: linux-x86_64 has a cli zip and no plugin zip")
            fails([plugin], "FAIL: linux-x86_64 has a plugin zip and no cli zip")
            fails(self._good(d, tag="v1.2.4"), "tag v1.2.4 does not match the version 1.2.3")
            fails([self._zip(d, "notes.zip", [])], "FAIL: notes.zip is not named")
            readme = self._zip(d, "hyperroute-kicad-plugin-v1.2.3-windows-x86_64.zip",
                               cz.expected("plugin", "windows-x86_64", self.SOURCES) + ["README.md"])
            fails([readme], "holds README.md, which a plugin zip should not")
            broken = os.path.join(d, "hyperroute-v1.2.3-macos-arm64.zip")
            with open(broken, "w") as f:
                f.write("not a zip")
            fails([broken], "cannot be read")
            fails([os.path.join(d, "hyperroute-v1.2.3-gone-x86.zip")], "cannot be read")
            # --run: a binary that reports another version, one that fails, one that will not start
            fails(["--run", cli, plugin], "printed 'hyperroute 9.9.9', not hyperroute 1.2.3",
                  runner=lambda cmd, **kw: Done("hyperroute 9.9.9\n"))
            fails(["--run", cli, plugin], "hyperroute --version exited with 3", runner=lambda cmd, **kw: Done("", 3))

            def no_start(cmd, **kw):
                raise OSError("exec format error")
            fails(["--run", cli, plugin], "could not be run: exec format error", runner=no_start)
            empty = self._zip(d, "hyperroute-v1.2.3-solaris.zip", [])
            fails(["--run", empty], "has no hyperroute to run")

    def test_main_no_version_and_bad_command_line(self):
        with tempfile.TemporaryDirectory() as d:
            self._tree(d, version=None)
            code, out = run_main(cz, ["x.zip"], root=d)
            self.assertEqual(code, 1)
            self.assertIn("no project(... VERSION x.y.z)", out)
        with redirect_stdout(io.StringIO()), unittest.mock.patch("sys.stderr", io.StringIO()):
            self.assertEqual(cz.main(["--nope"]), 64)
            self.assertEqual(cz.main([]), 64)
            self.assertEqual(cz.main(["--help"]), 0)

    def test_a_real_binary_is_unpacked_and_run(self):
        # The one case with a real process: a script standing in for the router, on POSIX only.
        if os.name != "posix":
            self.skipTest("needs a shell script as the binary")
        import zipfile
        with tempfile.TemporaryDirectory() as d:
            self._tree(d)
            path = os.path.join(d, "hyperroute-v1.2.3-linux-x86_64.zip")
            with zipfile.ZipFile(path, "w") as zf:
                for m in cz.expected("cli", "linux-x86_64", self.SOURCES):
                    zf.writestr(m, "#!/bin/sh\necho hyperroute 1.2.3\n" if m == "hyperroute" else "x")
            self.assertEqual(cz.zip_problems(path, "1.2.3", self.SOURCES, run=True), [])
            self.assertEqual(cz.zip_problems(path, "1.2.4", self.SOURCES, run=True)[-1],
                             "hyperroute --version printed 'hyperroute 1.2.3', not hyperroute 1.2.4")


class BuildCommit(unittest.TestCase):
    """Plan item 362: cmake/build_commit.cmake resolution for clean, dirty, archive and override builds."""

    SCRIPT = os.path.join(ROOT, "cmake", "build_commit.cmake")
    TEMPLATE = os.path.join(ROOT, "include", "kr", "version.hpp.in")

    def _run_script(self, src_dir, out_file, override="", git_exe=None, env=None):
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("cmake not on PATH")
        cmd = [
            cmake,
            f"-DKR_SOURCE_DIR={src_dir}",
            f"-DKR_VERSION_IN={self.TEMPLATE}",
            f"-DKR_VERSION_OUT={out_file}",
            "-DPROJECT_VERSION=0.1.0",
            f"-DKR_BUILD_COMMIT_OVERRIDE={override}",
        ]
        if git_exe is not None:
            cmd.append(f"-DKR_GIT_EXECUTABLE={git_exe}")
        cmd += ["-P", self.SCRIPT]
        return subprocess.run(cmd, capture_output=True, text=True, env=dict(os.environ, **(env or {})))

    def _commit_of(self, src_dir, **kwargs):
        """The commit that the script gives for `src_dir`."""
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "version.hpp"
            res = self._run_script(src_dir, out, **kwargs)
            self.assertEqual(res.returncode, 0, res.stderr)
            return self._extract_commit(out)[1]

    def _extract_commit(self, header_path):
        text = Path(header_path).read_text(encoding="utf-8")
        m_ver = re.search(r'^#define KR_VERSION "([^"]+)"$', text, re.M)
        m_com = re.search(r'^#define KR_BUILD_COMMIT "([^"]+)"$', text, re.M)
        self.assertIsNotNone(m_ver, text)
        self.assertIsNotNone(m_com, text)
        return m_ver.group(1), m_com.group(1)

    def _git(self, repo, *args):
        git = shutil.which("git")
        if not git:
            self.skipTest("git not on PATH")
        # In a hook, GIT_DIR names the repository of the hook. Clear it, or this writes to that repository.
        local = subprocess.run([git, "rev-parse", "--local-env-vars"], capture_output=True, text=True, check=True)
        env = {k: v for k, v in os.environ.items() if k not in local.stdout.split()}
        env.update(GIT_AUTHOR_NAME="Test", GIT_AUTHOR_EMAIL="test@example.com",
                   GIT_COMMITTER_NAME="Test", GIT_COMMITTER_EMAIL="test@example.com",
                   GIT_CONFIG_NOSYSTEM="1")
        done = subprocess.run([git, "-C", str(repo), *args], capture_output=True, text=True, env=env)
        self.assertEqual(done.returncode, 0, done.stderr)
        return done.stdout.strip()

    def _repo(self, path, text):
        """A repository with one commit. Returns the commit."""
        path.mkdir()
        self._git(path, "init")
        (path / "tracked.txt").write_text(text, encoding="utf-8")
        self._git(path, "add", "tracked.txt")
        self._git(path, "commit", "-m", text)
        return self._git(path, "rev-parse", "HEAD")

    def test_git_variables_of_another_repository(self):
        # Git sets these for a hook, `rebase --exec` or an alias, and `git -C` does not override them.
        with tempfile.TemporaryDirectory() as d:
            source, other = Path(d) / "source", Path(d) / "other"
            head = self._repo(source, "source")
            self.assertNotEqual(self._repo(other, "another repository"), head)
            git_dir = str(other / ".git")
            for env in (dict(GIT_DIR=git_dir), dict(GIT_INDEX_FILE=str(other / ".git" / "index")),
                        dict(GIT_WORK_TREE=str(other)), dict(GIT_COMMON_DIR=git_dir),
                        dict(GIT_DIR=git_dir, GIT_WORK_TREE=str(other), GIT_PREFIX=""),
                        dict(GIT_DIR=str(Path(d) / "missing"))):
                with self.subTest(env=sorted(env)):
                    self.assertEqual(self._commit_of(source, env=env), head)
            (source / "tracked.txt").write_text("a local change", encoding="utf-8")
            self.assertEqual(self._commit_of(source, env=dict(GIT_DIR=git_dir)), head + "-dirty")

    @unittest.skipIf(os.name == "nt", "uses a shell script in place of Git")
    def test_unknown_if_git_cannot_list_its_variables(self):
        with tempfile.TemporaryDirectory() as d:
            source, other = Path(d) / "source", Path(d) / "other"
            self._repo(source, "source")
            self._repo(other, "another repository")
            stub = Path(d) / "git"
            stub.write_text('#!/bin/sh\ncase "$*" in *--local-env-vars*) exit 1;; esac\nexec "%s" "$@"\n'
                            % shutil.which("git"), encoding="utf-8")
            stub.chmod(0o755)
            self.assertEqual(self._commit_of(source, git_exe=stub, env=dict(GIT_DIR=str(other / ".git"))), "unknown")

    def test_linked_worktree(self):
        with tempfile.TemporaryDirectory() as d:
            main, linked = Path(d) / "main", Path(d) / "linked"
            head = self._repo(main, "main")
            self._git(main, "worktree", "add", "-b", "linked", str(linked))
            self.assertTrue((linked / ".git").is_file())
            (linked / "tracked.txt").write_text("linked change", encoding="utf-8")
            self.assertEqual(self._commit_of(linked), head + "-dirty")
            self._git(linked, "commit", "-am", "linked")
            linked_head = self._git(linked, "rev-parse", "HEAD")
            self.assertNotEqual(linked_head, head)
            self.assertEqual(self._commit_of(linked), linked_head)
            self.assertEqual(self._commit_of(main), head)

    def test_failed_status_is_dirty(self):
        # If Git cannot compare the files, the build must not claim a clean commit.
        with tempfile.TemporaryDirectory() as d:
            repo = Path(d) / "repo"
            head = self._repo(repo, "text")
            (repo / ".git" / "index").write_bytes(b"not an index")
            self.assertEqual(self._commit_of(repo), head + "-dirty")

    def test_each_build_checks_the_commit(self):
        """Build a small project with the commit block of CMakeLists.txt, then change its source tree."""
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("cmake not on PATH")
        text = Path(ROOT, "CMakeLists.txt").read_text(encoding="utf-8")
        block = text[text.index("# The version (project() above)"):text.index("find_package(Threads REQUIRED)")]
        with tempfile.TemporaryDirectory() as d:
            # Resolve 8.3 short paths (such as Windows RUNNER~1) and keep build outputs out of TEMP:
            # MSBuild FileTracker drops short-path /OUT writes from .tlog files and relinks every build.
            root = Path(d).resolve()
            tmp = root / "tmp"
            tmp.mkdir()
            source, build, other = root / "source", root / "build", root / "other"
            self._repo(other, "another repository")
            self._repo(source, "text")
            for path in ("cmake/build_commit.cmake", "include/kr/version.hpp.in"):
                (source / path).parent.mkdir(parents=True)
                shutil.copyfile(os.path.join(ROOT, path), source / path)
            (source / "core.cpp").write_text(
                '#include "kr/version.hpp"\nconst char* commit() { return KR_BUILD_COMMIT; }\n', encoding="utf-8")
            (source / "main.cpp").write_text(
                '#include <cstdio>\nconst char* commit();\nint main() { std::puts(commit()); }\n', encoding="utf-8")
            (source / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.20)\nproject(small VERSION 0.1.0 LANGUAGES CXX)\n"
                "set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/bin)\n"
                "add_library(kr_core STATIC core.cpp)\n" + block +
                "add_executable(small main.cpp)\ntarget_link_libraries(small PRIVATE kr_core)\n", encoding="utf-8")
            self._git(source, "add", ".")
            self._git(source, "commit", "-m", "project")
            head = self._git(source, "rev-parse", "HEAD")
            program = build / "bin" / ("small.exe" if os.name == "nt" else "small")

            def run(*cmd, **env):
                base_env = dict(os.environ)
                if os.name == "nt":
                    base_env["TEMP"] = base_env["TMP"] = str(tmp)
                base_env.update(env)
                done = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, env=base_env)
                self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
                return done.stdout.strip()

            def built(**env):
                run(cmake, "--build", build, "--config", "Release", **env)
                return run(program), program.stat().st_mtime_ns

            run(cmake, "-S", source, "-B", build, "-DCMAKE_BUILD_TYPE=Release")
            clean = built()
            self.assertEqual(clean[0], head)
            self.assertEqual(built(), clean)  # no change: the program is not linked again
            self.assertEqual(built(GIT_DIR=str(other / ".git")), clean)  # as in a hook of another repository
            (source / "tracked.txt").write_text("a local change", encoding="utf-8")
            dirty = built()
            self.assertEqual(dirty[0], head + "-dirty")
            self.assertEqual(built(), dirty)  # no change while dirty: not linked again
            self._git(source, "commit", "-am", "change")
            after = self._git(source, "rev-parse", "HEAD")
            self.assertNotEqual(after, head)
            committed = built()
            self.assertEqual(committed[0], after)
            self.assertEqual(built(), committed)  # no change after commit: not linked again

    def test_clean_dirty_staged_untracked_and_mtime_stability(self):
        with tempfile.TemporaryDirectory() as d:
            repo = Path(d) / "repo"
            repo.mkdir()
            out = Path(d) / "generated" / "kr" / "version.hpp"
            self._git(repo, "init")
            (repo / "tracked.txt").write_text("hello\n", encoding="utf-8")
            self._git(repo, "add", "tracked.txt")
            self._git(repo, "commit", "-m", "initial")
            head = self._git(repo, "rev-parse", "HEAD")
            self.assertRegex(head, r"^[0-9a-f]{40,}$")

            # Clean clone
            res = self._run_script(repo, out)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out), ("0.1.0", head))

            # Untracked file does not mark the build dirty, and unchanged content preserves mtime.
            (repo / "untracked.tmp").write_text("scratch\n", encoding="utf-8")
            before_ns = out.stat().st_mtime_ns
            res = self._run_script(repo, out)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out), ("0.1.0", head))
            self.assertEqual(out.stat().st_mtime_ns, before_ns)

            # Unstaged local modification -> -dirty, and mtime advances to a strictly newer integer second
            # even when SOURCE_DATE_EPOCH is set, so 1-second Make tools always recompile.
            before_sec = int(out.stat().st_mtime)
            (repo / "tracked.txt").write_text("changed\n", encoding="utf-8")
            res = self._run_script(repo, out, env=dict(SOURCE_DATE_EPOCH="1700000000"))
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out), ("0.1.0", head + "-dirty"))
            self.assertGreater(int(out.stat().st_mtime), before_sec)

            # Revert tracked edit, add a staged new file -> still -dirty, so mtime stays unchanged.
            dirty_ns = out.stat().st_mtime_ns
            (repo / "tracked.txt").write_text("hello\n", encoding="utf-8")
            (repo / "staged.txt").write_text("new\n", encoding="utf-8")
            self._git(repo, "add", "staged.txt")
            res = self._run_script(repo, out)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out), ("0.1.0", head + "-dirty"))
            self.assertEqual(out.stat().st_mtime_ns, dirty_ns)

            # Source tree copied without .git (even inside a parent git repo) -> unknown
            nested_archive = repo / "unpacked_archive"
            nested_archive.mkdir()
            (nested_archive / "tracked.txt").write_text("hello\n", encoding="utf-8")
            out_archive = Path(d) / "archive_version.hpp"
            res = self._run_script(nested_archive, out_archive)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out_archive), ("0.1.0", "unknown"))

            # Missing git executable -> unknown
            out_nogit = Path(d) / "nogit_version.hpp"
            res = self._run_script(repo, out_nogit, git_exe="KR_GIT_EXECUTABLE-NOTFOUND")
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out_nogit), ("0.1.0", "unknown"))

    def test_unborn_head_and_override(self):
        with tempfile.TemporaryDirectory() as d:
            repo = Path(d) / "empty_repo"
            repo.mkdir()
            out = Path(d) / "version.hpp"
            self._git(repo, "init")
            # Unborn HEAD has .git but no commit yet -> unknown
            res = self._run_script(repo, out)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out), ("0.1.0", "unknown"))

            # Explicit override takes precedence and stays clean/reproducible
            res = self._run_script(repo, out, override="0123456789abcdef0123456789abcdef01234567")
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(self._extract_commit(out), ("0.1.0", "0123456789abcdef0123456789abcdef01234567"))

            # Invalid override characters are rejected cleanly
            for bad in ('bad"quote', "has space", "line\nbreak", "a/b"):
                res = self._run_script(repo, out, override=bad)
                self.assertNotEqual(res.returncode, 0, bad)

    def test_configure_rejects_list_separator_in_override(self):
        # CMake list expansion must not silently truncate the override at a semicolon.
        cmake = shutil.which("cmake")
        if not cmake:
            self.skipTest("cmake not on PATH")
        with tempfile.TemporaryDirectory() as d:
            result = subprocess.run([cmake, "-S", ROOT, "-B", d, "-DKR_BUILD_TESTS=OFF",
                                     "-DKR_BUILD_COMMIT=abc;invalid"], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("KR_BUILD_COMMIT must match", result.stderr)

    def test_built_binary_version(self):
        router = os.environ.get("KR_ROUTER")
        if not router or not os.path.isfile(router):
            self.skipTest("KR_ROUTER not set")
        done = subprocess.run([router, "--version"], capture_output=True, text=True, check=False)
        self.assertEqual(done.returncode, 0, done.stderr)
        lines = done.stdout.strip().splitlines()
        self.assertEqual(len(lines), 2, done.stdout)
        cmake_file = Path(ROOT, "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertEqual(cz.reported_version(done.stdout), cv.cmake_version(cmake_file))
        self.assertTrue(lines[1].startswith("commit: "), lines[1])
        commit = lines[1].split("commit: ", 1)[1].strip()
        self.assertRegex(commit, r"^[A-Za-z0-9._+-]+$")


class ClangTidyDatabase(unittest.TestCase):
    def _make_tree(self, root):
        for rel, body in (
            ("include/kr/router.hpp", "#pragma once\n"),
            ("include/kr/region_infer.hpp", "#pragma once\n"),
            ("src/router.cpp", '#include "kr/router.hpp"\n'),
            ("src/router_internal.hpp", '#include "kr/router.hpp"\n'),
            ("src/exact_copper_simd_avx2.cpp", "void avx2() {}\n"),
            ("src/gui_app.cpp", '#include "gui_app.hpp"\n'),
            ("src/gui_app.hpp", '#include "imgui.h"\n'),
            ("src/gui_helper.hpp", "#pragma once\n"),
            ("src/imgui_only.hpp", '#include "imgui.h"\n'),
            ("tests/scene_cli_fixture.cpp", "int main() { return 0; }\n"),
            ("tests/test_region_infer.cpp", '#include "motor_trial.hpp"\n'),
            ("tests/verify_fixture.cpp", '#include "kr/router.hpp"\n'),
            ("tests/motor_trial.hpp", '#include "kr/region_infer.hpp"\n'),
            ("tests/pin_copper_audit.cpp", '#include "kr/router.hpp"\n'),
            ("third_party/imgui/imgui.h", "#pragma once\n"),
            ("build/generated/kr/version.hpp", "#pragma once\n"),
        ):
            path = root / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(body, encoding="utf-8")

    def _sample_db(self, root, include_gui=True, include_kr_tests=True):
        b = (root / "build").as_posix()
        r = root.as_posix()
        entries = [
            {
                "directory": b,
                "command": shlex.join([
                    "clang++-18",
                    f"-I{r}/include",
                    f"-I{r}/build/generated",
                    f"-I{r}/src",
                    "-mavx2",
                    "-std=c++20",
                    "-MD",
                    "-MF",
                    "avx2.d",
                    "-o",
                    "avx2.o",
                    "-c",
                    f"{r}/src/exact_copper_simd_avx2.cpp",
                ]),
                "file": f"{r}/src/exact_copper_simd_avx2.cpp",
            },
            {
                "directory": b,
                "command": shlex.join([
                    "clang++-18",
                    f"-I{r}/include",
                    f"-I{r}/build/generated",
                    f"-I{r}/src",
                    "-std=c++20",
                    "-ffp-contract=off",
                    "-o",
                    "router.o",
                    "-c",
                    f"{r}/src/router.cpp",
                ]),
                "file": f"{r}/src/router.cpp",
            },
            {
                "directory": f"{b}/tests",
                "command": shlex.join([
                    "clang++-18",
                    "-DKR_SCENE_DECOY",
                    "-O3",
                    "-std=c++20",
                    "-o",
                    "decoy.o",
                    "-c",
                    f"{r}/tests/scene_cli_fixture.cpp",
                ]),
                "file": f"{r}/tests/scene_cli_fixture.cpp",
            },
            {
                "directory": f"{b}/tests",
                "command": shlex.join([
                    "clang++-18",
                    "-I",
                    f"{r}/src",
                    "-I",
                    f"{r}/include",
                    "-I",
                    f"{r}/build/generated",
                    "-std=c++20",
                    "-o",
                    "verify.o",
                    "-c",
                    f"{r}/tests/verify_fixture.cpp",
                ]),
                "file": f"{r}/tests/verify_fixture.cpp",
            },
        ]
        if include_kr_tests:
            entries.append({
                "directory": f"{b}/tests",
                "arguments": [
                    "clang++-18",
                    f'-DKR_SOURCE_DIR="{r}"',
                    f"-I{r}/src",
                    f"-I{r}/include",
                    f"-I{r}/build/generated",
                    f"-isystem{r}/build/_deps/catch2",
                    "-std=c++20",
                    "-ffp-contract=off",
                    "-o", "test_region_infer.o",
                    "-c", f"{r}/tests/test_region_infer.cpp",
                ],
                "file": f"{r}/tests/test_region_infer.cpp",
            })
        if include_gui:
            entries.append({
                "directory": b,
                "command": shlex.join([
                    "clang++-18",
                    f"-I{r}/src",
                    f"-I{r}/include",
                    f"-I{r}/build/generated",
                    "-isystem",
                    f"{r}/third_party/imgui",
                    "-isystem",
                    f"{r}/third_party/imgui/backends",
                    "-std=c++20",
                    "-o",
                    "gui_app.o",
                    "-c",
                    f"{r}/src/gui_app.cpp",
                ]),
                "file": f"{r}/src/gui_app.cpp",
            })
        return entries

    def test_gui_source_and_header_use_one_command_with_imgui_paths(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d).resolve()
            self._make_tree(root)
            db = self._sample_db(root)
            gui = db[-1]
            # A target without ImGui precedes the app and a second GUI target.
            other = dict(gui, command=f'clang++ -I"{root.as_posix()}/src" -c "{gui["file"]}"')
            result = ctdb.build_database([other, *db, gui], root, ["src/gui_app.cpp", "src/gui_app.hpp"])
            source, header = result
            self.assertEqual(source, gui)
            for entry in (source, header):
                incs = ctdb.include_dirs(ctdb.entry_args(entry), entry["directory"])
                self.assertIn(root / "third_party/imgui", incs)
                self.assertIn(root / "third_party/imgui/backends", incs)

    def test_maps_gui_headers_test_headers_and_standalone_files(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d).resolve()
            self._make_tree(root)
            entries = self._sample_db(root)
            entries.append({
                "directory": (root / "build").as_posix(),
                "command": "clang++-18 -c /outside/other.cpp",
                "file": "/outside/other.cpp",
            })
            files = [
                "src/gui_app.hpp",
                "src/gui_app.cpp",
                "src/gui_helper.hpp",
                "src/imgui_only.hpp",
                "src/router_internal.hpp",
                "include/kr/router.hpp",
                "include/kr/region_infer.hpp",
                "tests/motor_trial.hpp",
                "tests/pin_copper_audit.cpp",
                "tests/scene_cli_fixture.cpp",
                "tests/motor_trial.hpp",  # duplicate ignored
            ]
            out = ctdb.build_database(entries, root, files)
            by_file = {Path(e["file"]).resolve(): e for e in out}
            self.assertEqual(len(out), 10)

            # GUI header gets sibling gui_app.cpp flags including third_party/imgui and header mode.
            gui_hdr = by_file[(root / "src/gui_app.hpp").resolve()]
            gui_incs = ctdb.include_dirs(ctdb.entry_args(gui_hdr), gui_hdr["directory"])
            self.assertIn((root / "third_party/imgui").resolve(), gui_incs)
            self.assertIn("-x", gui_hdr["arguments"])
            self.assertIn("c++-header", gui_hdr["arguments"])

            # Standalone GUI headers without a matching .cpp also use the GUI template.
            for name in ("src/gui_helper.hpp", "src/imgui_only.hpp"):
                entry = by_file[(root / name).resolve()]
                incs = ctdb.include_dirs(ctdb.entry_args(entry), entry["directory"])
                self.assertIn((root / "third_party/imgui").resolve(), incs, name)

            # Test header uses kr_tests (never scene_cli_fixture.cpp), gets tests/ and Catch2 includes.
            motor = by_file[(root / "tests/motor_trial.hpp").resolve()]
            motor_args = ctdb.entry_args(motor)
            motor_incs = ctdb.include_dirs(motor_args, motor["directory"])
            self.assertNotIn("-DKR_SCENE_DECOY", motor_args)
            self.assertIn((root / "include").resolve(), motor_incs)
            self.assertIn((root / "src").resolve(), motor_incs)
            self.assertIn((root / "tests").resolve(), motor_incs)
            self.assertIn((root / "build/_deps/catch2").resolve(), motor_incs)
            self.assertIn("-x", motor_args)

            # Standalone test .cpp gets kr_tests flags without -x c++-header.
            audit = by_file[(root / "tests/pin_copper_audit.cpp").resolve()]
            self.assertNotIn("-x", ctdb.entry_args(audit))
            self.assertIn((root / "tests").resolve(), ctdb.include_dirs(ctdb.entry_args(audit), audit["directory"]))

            # Core headers skip SIMD-only TUs.
            for name in ("src/router_internal.hpp", "include/kr/router.hpp", "include/kr/region_infer.hpp"):
                args = ctdb.entry_args(by_file[(root / name).resolve()])
                self.assertNotIn("-mavx2", args, name)

    def test_falls_back_to_verify_fixture_when_kr_tests_absent_and_handles_relative_paths(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d).resolve()
            self._make_tree(root)
            entries = self._sample_db(root, include_kr_tests=False)
            entries.append({
                "directory": (root / "build").as_posix(),
                "arguments": ["clang++-18", "/I../include", "/I", "../src", "-x", "c++", "-c",
                              "-oout.o", "../src/router.cpp"],
                "file": "../src/router.cpp",
            })
            out = ctdb.build_database(entries, root, ["tests/motor_trial.hpp"])
            args = ctdb.entry_args(out[0])
            incs = ctdb.include_dirs(args, out[0]["directory"])
            self.assertIn((root / "include").resolve(), incs)
            self.assertIn((root / "tests").resolve(), incs)
            # Standalone -c and attached -o are stripped cleanly when cloning.
            cloned = ctdb.clone_entry(entries[-1], (root / "src/router_internal.hpp").resolve())
            self.assertNotIn("-oout.o", cloned["arguments"])
            self.assertEqual(cloned["arguments"].count("-x"), 1)
            self.assertEqual(cloned["arguments"][-2:], ["-c", str((root / "src/router_internal.hpp").resolve())])

    def test_errors_loudly_on_missing_templates_missing_files_or_bad_db(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d).resolve()
            self._make_tree(root)
            db_path = root / "build/compile_commands.json"
            out_path = root / "build/clang-tidy/compile_commands.json"
            db_path.write_text(json.dumps(self._sample_db(root, include_gui=False)), encoding="utf-8")

            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(ctdb.main(["--root", str(root), "--db", str(db_path),
                                            "--out", str(out_path), "src/gui_app.hpp"]), 1)
            self.assertIn("-DKR_BUILD_GUI=ON", err.getvalue())

            with self.assertRaises(FileNotFoundError):
                ctdb.build_database(self._sample_db(root), root, ["src/does_not_exist.hpp"])
            other = tempfile.NamedTemporaryFile(delete=False)
            other.close()
            self.addCleanup(os.unlink, other.name)
            with self.assertRaisesRegex(ValueError, "outside repository root"):
                ctdb.build_database(self._sample_db(root), root, [other.name])
            with self.assertRaisesRegex(ValueError, "no kr_tests entry"):
                ctdb.build_database([], root, ["tests/motor_trial.hpp"])
            with self.assertRaisesRegex(ValueError, "no kr_core entry"):
                ctdb.build_database([], root, ["src/router_internal.hpp"])

            # Non-array JSON fails cleanly via main().
            db_path.write_text("{}", encoding="utf-8")
            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(ctdb.main(["--root", str(root), "--db", str(db_path),
                                            "--out", str(out_path), "src/router.cpp"]), 1)
            self.assertIn("JSON array", err.getvalue())

            # Happy path via main() writes valid JSON output.
            db_path.write_text(json.dumps(self._sample_db(root)), encoding="utf-8")
            self.assertEqual(ctdb.main(["--root", str(root), "--db", str(db_path),
                                        "--out", str(out_path), "src/gui_app.hpp", "tests/motor_trial.hpp"]), 0)
            written = json.loads(out_path.read_text(encoding="utf-8"))
            self.assertEqual(len(written), 2)

    def test_handles_spaces_in_root_build_and_file_paths(self):
        with tempfile.TemporaryDirectory() as d:
            root = (Path(d) / "repo with space").resolve()
            self._make_tree(root)
            spaced_hdr = root / "tests" / "motor trial.hpp"
            spaced_hdr.write_text('#include "kr/region_infer.hpp"\n', encoding="utf-8")
            build_dir = root / "build dir"
            build_dir.mkdir(parents=True, exist_ok=True)
            r = root.as_posix()
            b = build_dir.as_posix()
            # Exercise CMake-style double-quoted command strings and argument lists with spaces.
            entries = [
                {
                    "directory": b,
                    "command": (f'clang++-18 -I"{r}/include" -I"{r}/build/generated" -I"{r}/src" '
                                f'-std=c++20 -o router.o -c "{r}/src/router.cpp"'),
                    "file": f"{r}/src/router.cpp",
                },
                {
                    "directory": b,
                    "command": (f'clang++-18 -I"{r}/src" -I"{r}/include" -I"{r}/build/generated" '
                                f'-isystem "{r}/third_party/imgui" -isystem "{r}/third_party/imgui/backends" '
                                f'-std=c++20 -o gui_app.o -c "{r}/src/gui_app.cpp"'),
                    "file": f"{r}/src/gui_app.cpp",
                },
                {
                    "directory": f"{b}/tests",
                    "command": f'clang++-18 -DKR_SCENE_DECOY -std=c++20 -o decoy.o -c "{r}/tests/scene_cli_fixture.cpp"',
                    "file": f"{r}/tests/scene_cli_fixture.cpp",
                },
                {
                    "directory": f"{b}/tests",
                    "command": (f'clang++-18 -I "{r}/src" -I "{r}/include" -I "{r}/build/generated" '
                                f'-std=c++20 -o verify.o -c "{r}/tests/verify_fixture.cpp"'),
                    "file": f"{r}/tests/verify_fixture.cpp",
                },
            ]
            db_path = build_dir / "compile_commands.json"
            out_path = build_dir / "clang tidy" / "compile_commands.json"
            db_path.write_text(json.dumps(entries), encoding="utf-8")

            rc = ctdb.main([
                "--root", str(root),
                "--db", str(db_path),
                "--out", str(out_path),
                "src/gui_app.hpp",
                "src/gui_helper.hpp",
                "tests/motor_trial.hpp",
                "tests/motor trial.hpp",
            ])
            self.assertEqual(rc, 0)
            written = json.loads(out_path.read_text(encoding="utf-8"))
            by_file = {Path(e["file"]).resolve(): e for e in written}
            self.assertEqual(len(written), 4)

            for rel in ("src/gui_app.hpp", "src/gui_helper.hpp"):
                entry = by_file[(root / rel).resolve()]
                incs = ctdb.include_dirs(ctdb.entry_args(entry), entry["directory"])
                self.assertIn((root / "third_party/imgui").resolve(), incs, rel)
                self.assertEqual(entry["arguments"][-2:], ["-c", str((root / rel).resolve())])

            for rel in ("tests/motor_trial.hpp", "tests/motor trial.hpp"):
                entry = by_file[(root / rel).resolve()]
                args = ctdb.entry_args(entry)
                incs = ctdb.include_dirs(args, entry["directory"])
                self.assertNotIn("-DKR_SCENE_DECOY", args)
                self.assertIn((root / "include").resolve(), incs, rel)
                self.assertIn((root / "tests").resolve(), incs, rel)
                self.assertEqual(args[-2:], ["-c", str((root / rel).resolve())])


if __name__ == "__main__":
    unittest.main()
