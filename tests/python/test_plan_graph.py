# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""tools/plan_graph.py writes the plan's counts, order and graph from its tables (plan item 219)."""
import io
import itertools
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import plan_graph as pg  # noqa: E402


def empty(name):
    return "%s\n%s\n" % (pg.BEGIN % name, pg.END % name)


# Five items: 1 is done, 2 and 3 share a lane and a wave, 4 follows both, 5 is in no lane.
PLAN = """# Plan

## 4. The items

| # | item | runs | touches | depends on | status |
|---|---|---|---|---|---|
| 1 | First | CI | tools | | done 2026-01-01 |
| 2 | Second | CI | tools | 1 | in progress |
| 3 | Third `--x` | CI | tools | 2 | open |
| 4 | Fourth | CI | tools | 2, 3 | open |
| 5 | Fifth | PC, Lee | plugin | | open |

### Order of work

| wave | subject | items | note |
|---|---|---|---|
| 1 | Start | 1, 2, 3 | Item 9 is not an item of this wave. |
| 2 | Finish | 4 | |
| beside | item 5, alone | 5 | |

""" + empty("order") + """
### Dependency graph

""" + empty("graph") + """
### Lanes

| lane | files | items, in the lane's order | closes |
|---|---|---|---|
| tool work | `tools/` | **2**, **3**, not 5 | x |
| last | `docs/` | **4** | y |
"""
STATUS = "# Status\n\n" + empty("counts") + "\nA note by hand.\n\n## Order of work\n\n" + empty("order") + "\nThe end.\n"

ORDER = """1. **Wave 1.** Start.
    <!-- 1 -->
    <!-- 2 -->
    - **2** Second (in progress; follows 1).
    <!-- 3 -->
    - **3** Third `--x` (follows 2).

2. **Wave 2.** Finish.
    <!-- 4 -->
    - **4** Fourth (follows 2, 3).

Beside the waves: item 5, alone.
<!-- 5 -->
- **5** Fifth."""
GRAPH = """```mermaid
flowchart LR
  %% Lane: tool work
  subgraph tool_work ["Lane: tool work"]
    %% 2
    i2["2 Second (in progress)"]
    %% 3
    i3["3 Third --x"]
  end
  %% Lane: last
  subgraph last ["Lane: last"]
    %% 4
    i4["4 Fourth"]
  end
  %% Boards, editor, power, release and demos
  subgraph later ["Boards, editor, power, release and demos"]
    %% 1
    %% 5
    i5["5 Fifth"]
  end
  %% 2 follows 1
  %% 3 follows 2
  i2 --> i3
  %% 4 follows 2
  i2 --> i4
  %% 4 follows 3
  i3 --> i4
```"""


def texts(plan=PLAN, status=STATUS):
    return {pg.PLAN: plan, pg.STATUS: status}


def current(*args):
    return pg.update(texts(*args))[0]


def complete(pages, *done):
    """`pages` with the rows of the items `done` changed by hand and the blocks written again."""
    pages = dict(pages)
    for n in done:
        pages[pg.PLAN], found = re.subn(r"(?m)^(\| %d \|.*\| )(?:open|in progress|blocked) \|$" % n,
                                        r"\1done 2026-02-02 |", pages[pg.PLAN])
        assert found == 1, n
    return pg.update(pages)[0]


def block(pages, rel, name):
    return pg.split_block(rel, pages[rel], name)[1].strip("\n")


class Folder(unittest.TestCase):
    def setUp(self):
        # Git makes its objects read-only. On Windows only TemporaryDirectory can delete them.
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = folder.name
        os.mkdir(os.path.join(self.dir, "docs"))

    def put(self, pages, newline="\n"):
        for rel, text in pages.items():
            with open(os.path.join(self.dir, rel), "w", encoding="utf-8", newline=newline) as f:
                f.write(text)

    def get(self, rel):
        with open(os.path.join(self.dir, rel), encoding="utf-8", newline="") as f:
            return f.read()

    def tool(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = pg.main(["--root", self.dir, *args])
        return code, out.getvalue(), err.getvalue()


class Blocks(unittest.TestCase):
    def test_the_blocks_of_five_items(self):
        pages, stale = pg.update(texts())
        self.assertEqual(stale, ["docs/PLAN.md: order", "docs/PLAN.md: graph", "STATUS.md: counts", "STATUS.md: order"])
        self.assertEqual(block(pages, pg.STATUS, "counts"),
                         "- Items in the plan: 5.\n\n- Done: 1.\n\n- Not done: 4.\n\n- In progress: 1.\n\n- Open: 3.\n\n- Blocked: 0.")
        self.assertEqual(block(pages, pg.PLAN, "order"), ORDER)
        self.assertEqual(block(pages, pg.STATUS, "order"), ORDER)
        self.assertEqual(block(pages, pg.PLAN, "graph"), GRAPH)
        self.assertEqual(pg.update(pages), (pages, []))

    def test_a_status_changes_the_counts_the_order_and_the_graph(self):
        pages = complete(current(), 2)
        self.assertIn("- Done: 2.\n\n- Not done: 3.\n\n- In progress: 0.", block(pages, pg.STATUS, "counts"))
        self.assertEqual(block(pages, pg.STATUS, "order"), ORDER.replace("    - **2** Second (in progress; follows 1).\n", ""))
        self.assertEqual(block(pages, pg.PLAN, "graph"),
                         GRAPH.replace('    i2["2 Second (in progress)"]\n', "").replace("  i2 --> i3\n", "").replace("  i2 --> i4\n", ""))

    def test_a_wave_and_a_lane_with_no_open_item(self):
        pages = complete(current(), 4)
        self.assertIn("2. **Wave 2.** Finish. No open items.\n    <!-- 4 -->\n\nBeside", block(pages, pg.PLAN, "order"))
        self.assertIn("  %% Lane: last\n    %% 4\n  %% Boards", block(pages, pg.PLAN, "graph"))

    def test_text_outside_the_blocks_stays(self):
        pages = complete(current(), 2, 3)
        for rel, before in ((pg.PLAN, PLAN), (pg.STATUS, STATUS)):
            for name in pg.BLOCKS[rel]:
                pages[rel] = pages[rel].replace("\n\n%s\n\n" % block(pages, rel, name), "\n")
            before = before.replace("| in progress |", "| done 2026-02-02 |").replace("| 2 | open |", "| 2 | done 2026-02-02 |")
            self.assertEqual(pages[rel], before)

    def test_labels(self):
        item = pg.Item('Say "a" <b> in [c](d.md) for `e` #1', (), "blocked")
        self.assertEqual(pg.label(7, item), "7 Say #quot;a#quot; #lt;b#gt; in c for e #35;1 (blocked)")


class Errors(unittest.TestCase):
    def refused(self, message, plan=PLAN, status=STATUS):
        with self.assertRaisesRegex(pg.PlanError, message):
            pg.update(texts(plan, status))

    def test_items(self):
        self.refused("0 tables", PLAN.replace("| # | item |", "| # | name |"))
        self.refused("line 7 has 5 cells", PLAN.replace("| 1 | First | CI |", "| 1 | First |"))
        self.refused("'x' is not an item number", PLAN.replace("| 1 | First", "| x | First"))
        self.refused("item 3: 'finished' is not a status", PLAN.replace("| 2 | open |", "| 2 | finished |"))
        self.refused(r"the item table has items \[1\] more than once", PLAN.replace("| 2 | Second", "| 1 | Second"))

    def test_waves(self):
        self.refused(r"no row for items \[5\]", PLAN.replace("| 5 | |", "| | |"))
        self.refused(r"the wave table has items \[4\] more than once", PLAN.replace("1, 2, 3 |", "1, 2, 3, 4 |"))
        self.refused(r"the wave table has items \[8\], which are not", PLAN.replace("1, 2, 3 |", "1, 2, 3, 8 |"))
        self.refused("from 1 with no gap", PLAN.replace("| 2 | Finish", "| 3 | Finish"))

    def test_lanes(self):
        self.refused(r"the lane table has items \[3\] more than once", PLAN.replace("| **4** |", "| **3** **4** |"))
        self.refused(r"the lane table has items \[8\], which are not", PLAN.replace("| **4** |", "| **4** **8** |"))

    def test_markers(self):
        for bad in (STATUS.replace(pg.END % "counts", ""), STATUS + empty("counts"),
                    STATUS.replace(empty("counts"), "%s\n%s\n" % (pg.END % "counts", pg.BEGIN % "counts"))):
            self.refused("STATUS.md must have the markers of the block 'counts' once", status=bad)

    def test_a_conflict_outside_the_blocks(self):
        self.refused("docs/PLAN.md has a merge conflict", PLAN.replace("| 1 | First", "<<<<<<< HEAD\n| 1 | First"))
        self.refused("STATUS.md has a merge conflict", status=STATUS + ">>>>>>> branch\n")


class CommandLine(Folder):
    def test_check_names_the_stale_block_and_writes_nothing(self):
        pages = current()
        pages[pg.STATUS] = pages[pg.STATUS].replace("- Open: 3.", "- Open: 4.")
        self.put(pages)
        self.assertEqual(self.tool("--check"),
                         (1, "STALE STATUS.md: counts\nRun python3 tools/plan_graph.py and commit the result.\n", ""))
        self.assertEqual(self.get(pg.STATUS), pages[pg.STATUS])
        self.assertEqual(self.tool(), (0, "wrote STATUS.md: counts\n", ""))
        self.assertEqual(self.tool("--check"), (0, "The generated blocks are current.\n", ""))
        self.assertEqual(self.get(pg.STATUS), current()[pg.STATUS])

    def test_windows_line_ends_stay(self):
        self.put(texts(), newline="\r\n")
        self.assertEqual(self.tool()[0], 0)
        self.assertEqual(self.get(pg.PLAN), current()[pg.PLAN].replace("\n", "\r\n"))
        self.assertEqual(self.tool("--check")[0], 0)

    def test_an_error_writes_nothing(self):
        pages = texts(status="# Status\n")
        self.put(pages)
        code, out, err = self.tool()
        self.assertEqual((code, out), (1, ""))
        self.assertTrue(err.startswith("FAIL: STATUS.md must have the markers"), err)
        self.assertEqual({rel: self.get(rel) for rel in pages}, pages)


@unittest.skipUnless(shutil.which("git"), "needs git")
class Merges(Folder):
    def merge(self, base, ours, theirs):
        """(conflicts, text) of git's three-way merge of three texts."""
        names = []
        for name, text in (("ours", ours), ("base", base), ("theirs", theirs)):
            names.append(os.path.join(self.dir, name))
            with open(names[-1], "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
        run = subprocess.run(["git", "merge-file", "-p", *names], capture_output=True, encoding="utf-8")
        return run.returncode, run.stdout

    def merge_blocks(self, base, a, b):
        """Merge the blocks (not the tables, whose rows can touch) of two branches."""
        for rel, names in pg.BLOCKS.items():
            for name in names:
                conflicts, _ = self.merge(*(block(p, rel, name) + "\n" for p in (base, a, b)))
                self.assertEqual(conflicts, 0, "%s: %s" % (rel, name))

    def test_two_branches_that_complete_an_item_merge_in_either_order(self):
        base = current()
        for a, b in itertools.permutations((2, 3, 4, 5), 2):
            with self.subTest(first=a, second=b):
                self.merge_blocks(base, complete(base, a), complete(base, b))

    def test_the_real_plan_merges_for_items_that_are_neighbours(self):
        base = {}
        for rel in pg.BLOCKS:
            with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
                base[rel] = f.read()
        items = pg.read_items(base[pg.PLAN])
        waves = [n for w in pg.read_waves(base[pg.PLAN], items) for n in w.items if not items[n].done]
        # Three neighbours at each end and in the middle: each merge starts a process.
        for k in {0, len(waves) // 2, max(0, len(waves) - 3)}:
            near = waves[k:k + 3]
            for a, b in itertools.combinations(near, 2):
                with self.subTest(first=a, second=b):
                    self.merge_blocks(base, complete(base, a), complete(base, b))

    def git(self, *args, check=True):
        run = subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "core.autocrlf=false",
                              "-c", "commit.gpgsign=false", *args], cwd=self.dir, capture_output=True, encoding="utf-8")
        if check:
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        return run.returncode

    def commit(self, message):
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message)

    def test_git_merge_then_the_tool_gives_the_same_pages_in_either_order(self):
        # Items 2 and 4: their rows do not touch. Both branches write "Done: 2.", which is stale after the merge.
        base = current()
        want = complete(base, 2, 4)
        self.git("init", "-q", "-b", "main")
        self.put(base)
        self.commit("base")
        for n in (2, 4):
            self.git("checkout", "-q", "-b", "item-%d" % n, "main")
            self.put(complete(base, n))
            self.commit("item %d" % n)
        for first, second in ((2, 4), (4, 2)):
            with self.subTest(first=first):
                self.git("checkout", "-q", "-B", "merged", "item-%d" % first)
                self.git("merge", "-q", "--no-edit", "item-%d" % second)
                self.assertEqual(self.tool("--check")[:2],
                                 (1, "STALE STATUS.md: counts\nRun python3 tools/plan_graph.py and commit the result.\n"))
                self.assertEqual(self.tool()[0], 0)
                self.assertEqual({rel: self.get(rel) for rel in pg.BLOCKS}, want)
                self.git("checkout", "-q", "-f", "main")

    def test_the_tool_replaces_a_block_that_has_a_conflict(self):
        # main completed two items since the branch that completes a third: the counts differ.
        base = current()
        main, branch = complete(base, 2, 3), complete(base, 5)
        conflicts, merged = self.merge(base[pg.STATUS], main[pg.STATUS], branch[pg.STATUS])
        self.assertGreater(conflicts, 0)
        self.assertIn("<<<<<<<", merged)
        want = complete(base, 2, 3, 5)
        self.assertEqual(pg.update({pg.PLAN: want[pg.PLAN], pg.STATUS: merged})[0], want)


if __name__ == "__main__":
    unittest.main()
