# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The agent briefs and the plan stay consistent (no KiCad needed).

AGENTS.md, CLAUDE.md and docs/PLAN.md are maintained by hand. This fails when a brief is missing,
when one links to or names a file that is not there, when the plan's item numbers have a gap, or
when the plan's table and its item sections disagree about an item's status.
"""
import os
import re
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))

BRIEFS = ["AGENTS.md", "CLAUDE.md", os.path.join("docs", "PLAN.md")]
# A backticked word in a brief is taken as a repository path when it starts with one of these.
PATH_ROOTS = ("docs/", "tools/", "tests/", "src/", "include/", "kicad_plugin/", "bench/", "fuzz/", ".github/")
ROOT_FILES = re.compile(r"^[A-Za-z_]+\.(md|txt)$|^(LICENSE|NOTICE)$")
STATUS = re.compile(r"^(open|in progress|blocked|done \d{4}-\d{2}-\d{2})$")


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def strip_fences(text):
    """The text without fenced code blocks: what they hold is an example, not a reference."""
    out, fenced = [], False
    for line in text.splitlines():
        if line.lstrip().startswith("```"):
            fenced = not fenced
            continue
        if not fenced:
            out.append(line)
    return "\n".join(out)


def links(text):
    """Targets of the relative Markdown links in `text`, without anchors. A link may carry a
    title (`[a](b.md "Title")`) and may wrap its target in angle brackets."""
    found = []
    for target in re.findall(r"\]\(\s*<?([^)\s>]+)>?(?:\s+[^)]*)?\)", strip_fences(text)):
        if re.match(r"^[a-z][a-z0-9+.-]*:", target) or target.startswith("#"):
            continue  # a URL, or an anchor in the same page
        found.append(target.split("#", 1)[0])
    return found


def named_paths(text):
    """Backticked repository paths in `text`: a known top-level folder or a root document.
    Patterns and placeholders (`*`, `<`, `...`) are not paths."""
    found = []
    for word in re.findall(r"`([^`\s]+)`", strip_fences(text)):
        if any(c in word for c in "*<>") or "..." in word:
            continue
        if word.startswith(PATH_ROOTS) or ROOT_FILES.match(word):
            found.append(word.rstrip("/"))
    return found


def missing(rel, text, base=None, check_named=True):
    """Links and named paths in the brief `rel` that do not exist under `base`."""
    base = ROOT if base is None else base
    gone = []
    for target in links(text):
        if not os.path.exists(os.path.normpath(os.path.join(base, os.path.dirname(rel), target))):
            gone.append(target)
    if check_named:
        for word in named_paths(text):
            if not os.path.exists(os.path.join(base, *word.split("/"))):
                gone.append(word)
    return gone


def table_items(text):
    """{number: status} from the plan's item table: the table whose header row ends in a
    `status` column. Its rows start with the item's number and end with its status. Other
    tables are ignored. A number seen twice is reported as a ValueError."""
    items = {}
    in_table = wanted = False
    for line in text.splitlines():
        cells = [c.strip() for c in line.strip().split("|")]
        if len(cells) < 4 or cells[0] != "" or cells[-1] != "":
            in_table = wanted = False  # not a table row: the next one starts a new table
            continue
        if not in_table:
            in_table, wanted = True, cells[-2].lower() == "status"
            continue
        if not wanted or not cells[1].isdigit():
            continue
        n = int(cells[1])
        if n in items:
            raise ValueError("item %d is in the table twice" % n)
        items[n] = cells[-2]
    return items


def section_items(text):
    """{number: status} from the plan's item sections: a `### N. title` heading followed, before
    the next heading, by a `**Status:** ...` line. A section without one has status None."""
    items = {}
    current = None
    for line in text.splitlines():
        head = re.match(r"^###\s+(\d+)\.\s+\S", line)
        if head:
            current = int(head.group(1))
            if current in items:
                raise ValueError("item %d has two sections" % current)
            items[current] = None
            continue
        if line.startswith("#"):
            current = None
            continue
        status = re.match(r"^\*\*Status:\*\*\s*(.*?)\s*$", line)
        if status and current is not None and items[current] is None:
            items[current] = status.group(1)
    return items


def plan_problems(text):
    """Everything wrong with the plan's numbering and statuses (empty when it is consistent)."""
    try:
        table, sections = table_items(text), section_items(text)
    except ValueError as e:
        return [str(e)]
    problems = []
    if not table:
        return ["the plan has no item table"]
    want = list(range(1, max(max(table), max(sections, default=0)) + 1))
    for name, got in (("table", table), ("sections", sections)):
        lost = [n for n in want if n not in got]
        if lost or min(got, default=1) < 1:
            problems.append("the %s lack items %s (numbers must run from 1 with no gap)" % (name, lost or [0]))
    for n in sorted(set(table) & set(sections)):
        if sections[n] is None:
            problems.append("item %d's section has no **Status:** line" % n)
        elif table[n] != sections[n]:
            problems.append("item %d: the table says '%s', its section says '%s'" % (n, table[n], sections[n]))
        if not STATUS.match(table[n]):
            problems.append("item %d: '%s' is not a status (open, in progress, blocked, done YYYY-MM-DD)" % (n, table[n]))
    return problems


class Briefs(unittest.TestCase):
    def test_briefs_exist(self):
        for rel in BRIEFS:
            self.assertTrue(os.path.isfile(os.path.join(ROOT, rel)), rel)

    def test_everything_a_brief_points_to_exists(self):
        # The plan names files its items will create, so only its links are checked.
        for rel in BRIEFS:
            plan = rel.endswith("PLAN.md")
            self.assertEqual(missing(rel.replace(os.sep, "/"), read(rel), check_named=not plan), [], rel)

    def test_the_briefs_point_to_each_other(self):
        self.assertIn("AGENTS.md", links(read("CLAUDE.md")))
        self.assertIn("docs/PLAN.md", links(read("AGENTS.md")))
        self.assertIn("../AGENTS.md", links(read(os.path.join("docs", "PLAN.md"))))

    def test_plan_is_consistent(self):
        self.assertEqual(plan_problems(read(os.path.join("docs", "PLAN.md"))), [])

    def test_readme_names_the_briefs_without_links(self):
        # README.md ships in the release zips, where these files are absent: plain text only.
        text = read("README.md")
        for name in ("AGENTS.md", "docs/PLAN.md"):
            self.assertIn("`%s`" % name, text)
            self.assertNotIn(name, links(text))


class Parsers(unittest.TestCase):
    PLAN = "\n".join([
        "| # | item | status |", "|---|---|---|",
        "| 1 | first | done 2026-11-18 |", "| 2 | second | open |",
        "### 1. First", "", "**Status:** done 2026-11-18", "",
        "### 2. Second", "**Status:** open  ", "text", "**Status:** ignored, the first one counts"])

    def test_links_skip_urls_anchors_and_fences(self):
        text = "[a](docs/A.md) [b](https://x.org/y.md) [c](#here) [d](B.md#part) [e](mailto:x@y.z)\n```\n[f](gone.md)\n```\n"
        self.assertEqual(links(text), ["docs/A.md", "B.md"])

    def test_links_with_titles_and_angle_brackets(self):
        text = '[a](gone.md "Guide") [b](<docs/B.md>) [c]( C.md#x \'t\' ) [d](https://x.org "T") [e](D.md "a b")'
        self.assertEqual(links(text), ["gone.md", "docs/B.md", "C.md", "D.md"])

    def test_a_titled_dead_link_is_reported(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(missing("AGENTS.md", '[guide](missing.md "Guide")', base=d), ["missing.md"])

    def test_strip_fences_keeps_text_after_a_closed_fence(self):
        self.assertEqual(strip_fences("a\n```sh\nb\n```\nc"), "a\nc")
        self.assertEqual(strip_fences("a\n  ```\nb"), "a")  # an unclosed fence hides the rest

    def test_named_paths(self):
        text = "`docs/PLAN.md` `tools/` `README.md` `LICENSE` `--flag` `kr_core` `bench/history/NNNN_*.json` `docs/<x>.md` `v0.2.0` `src/a...`"
        self.assertEqual(named_paths(text), ["docs/PLAN.md", "tools", "README.md", "LICENSE"])

    def test_missing_resolves_links_from_the_briefs_folder(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "docs"))
            for rel in ("AGENTS.md", os.path.join("docs", "PLAN.md")):
                open(os.path.join(d, rel), "w").close()
            text = "[up](../AGENTS.md) [gone](../NOPE.md) `docs/PLAN.md` `docs/NOPE.md`"
            self.assertEqual(missing("docs/PLAN.md", text, base=d), ["../NOPE.md", "docs/NOPE.md"])
            self.assertEqual(missing("docs/PLAN.md", text, base=d, check_named=False), ["../NOPE.md"])
            self.assertEqual(missing("AGENTS.md", "[p](docs/PLAN.md)", base=d), [])

    def test_table_and_sections(self):
        self.assertEqual(table_items(self.PLAN), {1: "done 2026-11-18", 2: "open"})
        self.assertEqual(section_items(self.PLAN), {1: "done 2026-11-18", 2: "open"})
        self.assertEqual(plan_problems(self.PLAN), [])

    def test_table_ignores_other_tables(self):
        other = "| # | decision | assumption |\n|---|---|---|\n| 1 | x | y |\n\n"
        self.assertEqual(table_items(other), {})
        self.assertEqual(table_items(other + self.PLAN), {1: "done 2026-11-18", 2: "open"})
        # a row that is not an item, a line that is not a row, and a table too narrow to be one
        self.assertEqual(table_items("| # | Status |\n|---|---|\n| F1 | open |\n| 4 | open |\nnot | a | row\n| 3 |"), {4: "open"})

    def test_a_status_under_another_heading_is_not_the_items(self):
        self.assertEqual(section_items("### 1. A\n## Next\n**Status:** open"), {1: None})
        self.assertEqual(section_items("### Phase A\n**Status:** open\n### 10. Ten\n**Status:** blocked"), {10: "blocked"})

    def test_problems(self):
        def swap(old, new):
            return plan_problems(self.PLAN.replace(old, new))
        self.assertIn("item 2: the table says 'done 2026-11-19', its section says 'open'", swap("| 2 | second | open |", "| 2 | second | done 2026-11-19 |"))
        self.assertTrue(any("not a status" in p for p in plan_problems(self.PLAN.replace("open", "finished"))))
        self.assertTrue(any("not a status" in p for p in plan_problems(self.PLAN.replace("done 2026-11-18", "done"))))
        self.assertEqual(swap("| 2 | second | open |\n", ""), ["the table lack items [2] (numbers must run from 1 with no gap)"])
        self.assertEqual(swap("### 2. Second", "### Second"), ["the sections lack items [2] (numbers must run from 1 with no gap)"])
        self.assertEqual(swap("**Status:** open  \n", "")[0], "item 2: the table says 'open', its section says 'ignored, the first one counts'")
        self.assertEqual(plan_problems(self.PLAN.split("### 2.")[0] + "### 2. Second\ntext"), ["item 2's section has no **Status:** line"])
        self.assertEqual(swap("| 2 | second", "| 1 | second"), ["item 1 is in the table twice"])
        self.assertEqual(swap("### 2. Second", "### 1. Again"), ["item 1 has two sections"])
        self.assertEqual(swap("| 1 | first", "| 3 | first")[0], "the table lack items [1] (numbers must run from 1 with no gap)")
        self.assertEqual(swap("| 1 | first", "| 0 | first")[0], "the table lack items [1] (numbers must run from 1 with no gap)")
        self.assertEqual(plan_problems("no table here"), ["the plan has no item table"])


if __name__ == "__main__":
    unittest.main()
