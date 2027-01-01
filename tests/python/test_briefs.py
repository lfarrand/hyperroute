# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The agent briefs and the plan stay consistent (no KiCad needed).

AGENTS.md, CLAUDE.md, STATUS.md and docs/PLAN.md are maintained by hand. This fails when a brief is missing,
when one links to or names a file that is not there, when the plan's item numbers have a gap, when
the plan's table and its item sections disagree about an item's status, when its "Order of work"
list is not exactly the items that are not done, or when its dependency graph does not draw
exactly those items with exactly the table's dependencies between them. STATUS.md repeats the
order of work: this fails when its steps are not the plan's. tools/plan_graph.py writes the
counts, both lists and the graph: this fails when a generated block is not current.

docs/NEXT_STEPS.md is the queue of work and docs/NEXT_STEPS.html draws it as a graph. This fails
when the two disagree about a step, when a step depends on a step that is not there, or when the
dependencies make a loop.

It also checks three things written by hand in one place and true in another (plan item 21): the
required checks AGENTS.md counts are jobs of ci.yml, every source file is named in the
architecture page, and every folder of the research archive has a row in its README.
"""
import json
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import plan_graph  # noqa: E402

BRIEFS = ["AGENTS.md", "CLAUDE.md", "STATUS.md", os.path.join("docs", "PLAN.md")]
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


def order_items(text):
    """Item numbers in the plan's `### Order of work` section, in the order written: the numbers set
    in bold (`**7**`). The section ends at the next heading. None when there is no such section."""
    found, inside = None, False
    for line in text.splitlines():
        if line.startswith("#"):
            inside = re.match(r"^###\s+Order of work\s*$", line) is not None
            if inside and found is None:
                found = []
            continue
        if inside:
            found.extend(int(n) for n in re.findall(r"\*\*(\d+)\*\*", line))
    return found


def order_problems(text):
    """Everything wrong with the order of work: it must name each item that is not done exactly
    once, and no item that is done or that the table does not have."""
    order = order_items(text)
    if order is None:
        return ["the plan has no 'Order of work' section"]
    try:
        table = table_items(text)
    except ValueError as e:
        return [str(e)]
    problems = []
    twice = sorted({n for n in order if order.count(n) > 1})
    if twice:
        problems.append("the order of work names items %s more than once" % twice)
    todo = {n for n, status in table.items() if not status.startswith("done")}
    lost = sorted(todo - set(order))
    if lost:
        problems.append("the order of work lacks items %s, which are not done" % lost)
    extra = sorted(set(order) - todo)
    if extra:
        problems.append("the order of work names items %s, which are done or not in the table" % extra)
    return problems


def status_order_problems(status, plan):
    """Everything wrong with the order of work STATUS.md repeats (under a `## Order of work`
    heading, the items in bold as in the plan): it must have the plan's steps, each with the
    plan's items, and the same items outside the numbered list. The order inside a step is free."""
    page = re.sub(r"(?m)^##\s+Order of work\s*$", "### Order of work", status)
    mine, theirs = order_steps(page), order_steps(plan)
    if mine is None:
        return ["STATUS.md has no 'Order of work' section"]
    if theirs is None:
        return ["the plan has no 'Order of work' section"]
    problems = []
    if len(mine) != len(theirs):
        problems.append("STATUS.md's order of work has %d steps and the plan's has %d" % (len(mine), len(theirs)))
    for k, (a, b) in enumerate(zip(mine, theirs)):
        if sorted(a) != sorted(b):
            problems.append("step %d of STATUS.md's order of work holds items %s and the plan's holds %s"
                            % (k + 1, sorted(a), sorted(b)))
    a, b = sorted(order_items(page)), sorted(order_items(plan))
    if a != b:
        problems.append("STATUS.md's order of work names items %s and the plan's names %s" % (a, b))
    return problems


def table_depends(text):
    """{number: set of item numbers} from the "depends on" column of the plan's item table (the
    table whose header row ends in a `status` column). Words in the cell, such as "Lee", are not
    items and are left out. An item table with no such column gives an empty dict."""
    deps = {}
    in_table, column = False, None
    for line in text.splitlines():
        cells = [c.strip() for c in line.strip().split("|")]
        if len(cells) < 4 or cells[0] != "" or cells[-1] != "":
            in_table, column = False, None
            continue
        if not in_table:
            in_table = True
            heads = [c.lower() for c in cells]
            column = heads.index("depends on") if heads[-2] == "status" and "depends on" in heads else None
            continue
        if column is None or not cells[1].isdigit() or column >= len(cells):
            continue
        deps[int(cells[1])] = {int(n) for n in re.findall(r"\b\d+\b", cells[column])}
    return deps


def graph(text):
    """(nodes, arrows) of the plan's `### Dependency graph` section: the items drawn as `iN[...]`
    and the solid arrows `iA --> iB` as (A, B) pairs. Dotted arrows (`-.->`) are not
    dependencies and are left out. None when there is no such section."""
    nodes, arrows, inside, found = set(), set(), False, False
    for line in text.splitlines():
        if line.startswith("#"):
            inside = re.match(r"^###\s+Dependency graph\s*$", line) is not None
            found = found or inside
            continue
        if not inside:
            continue
        node = re.match(r"^\s*i(\d+)\[", line)
        if node:
            nodes.add(int(node.group(1)))
        arrow = re.match(r"^\s*i(\d+)\s*-->\s*i(\d+)\s*$", line)
        if arrow:
            arrows.add((int(arrow.group(1)), int(arrow.group(2))))
    return (nodes, arrows) if found else None


def graph_problems(text):
    """Everything wrong with the dependency graph: it must draw exactly the items not done, and
    its solid arrows must be exactly the table's dependencies between those items."""
    drawn = graph(text)
    if drawn is None:
        return ["the plan has no 'Dependency graph' section"]
    nodes, arrows = drawn
    try:
        table = table_items(text)
    except ValueError as e:
        return [str(e)]
    todo = {n for n, status in table.items() if not status.startswith("done")}
    want = {(d, n) for n, deps in table_depends(text).items() if n in todo for d in deps if d in todo}
    problems = []
    if sorted(todo - nodes):
        problems.append("the graph lacks items %s, which are not done" % sorted(todo - nodes))
    if sorted(nodes - todo):
        problems.append("the graph draws items %s, which are done or not in the table" % sorted(nodes - todo))
    if sorted(want - arrows):
        problems.append("the graph lacks the arrows %s, which the table's dependencies ask for" % sorted(want - arrows))
    if sorted(arrows - want):
        problems.append("the graph has the arrows %s, which are not dependencies in the table" % sorted(arrows - want))
    return problems


def order_steps(text):
    """The plan's `### Order of work` as steps: one list of item numbers (set in bold) for each
    entry of its numbered list, in the order written. An entry runs over its indented lines.
    Bold numbers outside the numbered list (the items worked beside it) belong to no step. None
    when there is no such section."""
    steps, inside, current = None, False, None
    for line in text.splitlines():
        if line.startswith("#"):
            inside = re.match(r"^###\s+Order of work\s*$", line) is not None
            current = None
            if inside and steps is None:
                steps = []
            continue
        if not inside:
            continue
        if re.match(r"^\d+\.\s", line):
            current = []
            steps.append(current)
        elif not line.startswith(" ") or not line.strip():
            current = None
        if current is not None:
            current.extend(int(n) for n in re.findall(r"\*\*(\d+)\*\*", line))
    return steps


def wave_problems(text):
    """Reject dependencies on later steps and cycles within a step. Allow chains in one step."""
    steps = order_steps(text)
    if steps is None:
        return ["the plan has no 'Order of work' section"]
    step_of = {}
    for k, items in enumerate(steps):
        for n in items:
            step_of.setdefault(n, k)
    problems = []
    dependencies = table_depends(text)
    for n, deps in sorted(dependencies.items()):
        for d in sorted(deps):
            if n in step_of and d in step_of and step_of[d] > step_of[n]:
                problems.append("item %d is in step %d of the order of work, before item %d (step %d), which it depends on"
                                % (n, step_of[n] + 1, d, step_of[d] + 1))
    for k in range(len(steps)):
        wave = {n for n in step_of if step_of[n] == k}
        # An item is in a cycle only if a path leads back to that item.
        cyclic = []
        for n in sorted(wave):
            pending = dependencies.get(n, set()) & wave
            seen = set()
            while pending:
                d = pending.pop()
                if d == n:
                    cyclic.append(n)
                    break
                seen.add(d)
                pending.update((dependencies.get(d, set()) & wave) - seen)
        if cyclic:
            problems.append("dependency cycle in step %d for items %s" % (k + 1, cyclic))
    return problems


def graph_groups(text):
    """{subgraph id: ordered list of items} for the nodes the `### Dependency graph` section draws inside
    `subgraph ID [...]` ... `end`. Nodes drawn outside any subgraph are left out. None when
    there is no such section."""
    groups, inside, found, current = {}, False, False, None
    for line in text.splitlines():
        if line.startswith("#"):
            inside = re.match(r"^###\s+Dependency graph\s*$", line) is not None
            found = found or inside
            current = None
            continue
        if not inside:
            continue
        opened = re.match(r"^\s*subgraph\s+([A-Za-z0-9_]+)", line)
        if opened:
            current = opened.group(1)
            groups.setdefault(current, [])
        elif re.match(r"^\s*end\s*$", line):
            current = None
        else:
            node = re.match(r"^\s*i(\d+)\[", line)
            if node and current is not None:
                groups[current].append(int(node.group(1)))
    return groups if found else None


def lane_rows(text):
    """[(lane, files, [items])] from the table under the plan's `### Lanes...` heading: the
    lane's name, the backticked paths of its files cell, and the item numbers set in bold in its
    third cell (a plain number there is a remark about another item). None when there is no
    such section."""
    rows, inside, found, header = [], False, False, 0
    for line in text.splitlines():
        if line.startswith("#"):
            inside = re.match(r"^###\s+Lanes\b", line) is not None
            found = found or inside
            header = 0
            continue
        if not inside:
            continue
        cells = [c.strip() for c in line.strip().split("|")]
        if len(cells) < 5 or cells[0] != "" or cells[-1] != "":
            header = 0  # not a table row: the next one starts a new table
            continue
        header += 1
        if header <= 2:  # the header row and the rule under it
            continue
        rows.append((cells[1], re.findall(r"`([^`\s]+)`", cells[2]),
                     [int(n) for n in re.findall(r"\*\*(\d+)\*\*", cells[3])]))
    return rows if found else None


LATER = "later"  # the graph's subgraph for items that are in no lane


def lane_problems(text, exists=None):
    """Everything wrong with the lane table: every lane names an item; no item is in two lanes;
    the lanes hold exactly the items the graph draws in its subgraphs other than `later`,
    in the same groups and order as the graph; and every file a lane names is there. An item that the
    item table marks as done can stay in its lane. `exists(path)` says whether a file or folder
    is in the repository; without it the files are not checked."""
    rows = lane_rows(text)
    if rows is None:
        return ["the plan has no 'Lanes' section"]
    groups = graph_groups(text)
    if groups is None:
        return ["the plan has no 'Dependency graph' section"]
    problems = ["the lane '%s' names no item in bold" % lane for lane, _, items in rows if not items]
    listed = [n for _, _, items in rows for n in items]
    twice = sorted({n for n in listed if listed.count(n) > 1})
    if twice:
        problems.append("the lanes name items %s more than once" % twice)
    done = {n for n, status in table_items(text).items() if status.startswith("done")}
    drawn = {n for name, items in groups.items() if name != LATER for n in items}
    if sorted(drawn - set(listed)):
        problems.append("the lanes lack items %s, which the graph draws in a lane" % sorted(drawn - set(listed)))
    if sorted(set(listed) - drawn - done):
        problems.append("the lanes name items %s, which the graph draws in no lane" % sorted(set(listed) - drawn - done))
    if not problems:
        want = {frozenset(items): items for name, items in groups.items() if name != LATER and items}
        for lane, _, items in rows:
            left = [n for n in items if n not in done]
            expected = want.get(frozenset(left))
            if left and expected is None:
                problems.append("the lane '%s' holds items %s, which are not one subgraph of the graph" % (lane, sorted(items)))
            elif left and left != expected:
                problems.append("the lane '%s' lists %s, but the graph shows %s" % (lane, left, expected))
    if exists is not None:
        problems += ["the lane '%s' names `%s`, which is not there" % (lane, f)
                     for lane, files, _ in rows for f in files if not exists(f.rstrip("/"))]
    return problems


NUMBER_WORDS = {w: n for n, w in enumerate(
    "zero one two three four five six seven eight nine ten eleven twelve".split())}


def indent(line):
    return len(line) - len(line.lstrip(" "))


def matrix_size(body):
    """How many jobs a job's `strategy: matrix:` makes, from the job's lines: the length of an
    inline list (`os: [a, b, c]`) or the number of entries under `include:`; 1 with no matrix.
    Comment lines are ignored. Only these two shapes are read, which are the ones ci.yml uses."""
    lines = [l for l in body if l.strip() and not l.lstrip().startswith("#")]
    for i, line in enumerate(lines):
        if not re.match(r"^\s+matrix:\s*$", line):
            continue
        block = []
        for inner in lines[i + 1:]:
            if indent(inner) <= indent(line):
                break
            block.append(inner)
        size = 1
        for k, inner in enumerate(block):
            inline = re.match(r"^\s+[A-Za-z0-9_-]+:\s*\[([^\]]*)\]\s*$", inner)
            if inline:
                size *= len([v for v in inline.group(1).split(",") if v.strip()])
            elif re.match(r"^\s+include:\s*$", inner):
                entries = [e for e in block[k + 1:] if indent(e) > indent(inner)]
                first = min((indent(e) for e in entries if e.lstrip().startswith("- ")), default=None)
                size *= sum(1 for e in entries if indent(e) == first and e.lstrip().startswith("- "))
        return size
    return 1


def ci_jobs(text):
    """{job: how many checks it makes} for a workflow's text: the keys two spaces in under a
    top-level `jobs:`, each with its matrix_size."""
    bodies, current, inside = {}, None, False
    for line in text.splitlines():
        if re.match(r"^jobs:\s*$", line):
            inside = True
            continue
        if inside and line[:1] not in ("", " ", "#"):
            inside, current = False, None  # another top-level key ends the jobs
        if not inside:
            continue
        key = re.match(r"^  ([A-Za-z0-9_-]+):\s*(#.*)?$", line)
        if key:
            current = key.group(1)
            bodies[current] = []
        elif current is not None:
            bodies[current].append(line)
    return {name: matrix_size(body) for name, body in bodies.items()}


def required_checks(text):
    """(count, [job names]) from the brief's sentence "**Seven checks are required on `main`**:
    ...": the number it gives, and the backticked names up to the sentence's full stop. None when
    the brief has no such sentence or the count is not a word this knows."""
    m = re.search(r"\*\*(\w+) checks are required on `main`\*\*:(.*?)\.\s", text, re.S)
    if not m or m.group(1).lower() not in NUMBER_WORDS:
        return None
    return NUMBER_WORDS[m.group(1).lower()], re.findall(r"`([^`\s]+)`", m.group(2))


def check_problems(agents, workflow):
    """What the brief says about required checks that the workflow's jobs do not bear out."""
    found = required_checks(agents)
    if found is None:
        return ["the brief does not say how many checks are required on `main`"]
    count, names = found
    jobs = ci_jobs(workflow)
    problems = ["the brief names the check `%s`, which is not a job of the workflow" % n for n in names if n not in jobs]
    if not problems:
        made = sum(jobs[n] for n in names)
        if made != count:
            problems.append("the brief counts %d required checks; the jobs it names make %d" % (count, made))
    return problems


def unnamed_sources(page, files):
    """Source files the architecture page never names: a file counts as named when its name
    without the extension stands in the page as a word of its own (`dsn_reader`, `main.cpp`)."""
    gone = []
    for name in sorted(files):
        stem = name.rsplit(".", 1)[0]
        if not re.search(r"(?<![A-Za-z0-9_])" + re.escape(stem) + r"(?![A-Za-z0-9_])", page):
            gone.append(name)
    return gone


def folder_rows(readme):
    """Folders a README's tables give a row to: a first cell that is one backticked name ending
    in a slash."""
    return re.findall(r"^\|\s*`([^`/\s]+)/`\s*\|", readme, re.M)


def folder_problems(readme, folders):
    """Folders without a row, and rows without a folder."""
    rows = folder_rows(readme)
    problems = ["the folder %s/ has no row" % f for f in sorted(folders) if f not in rows]
    problems += ["the row for %s/ names no folder" % r for r in rows if r not in folders]
    problems += ["%s/ has %d rows" % (r, rows.count(r)) for r in sorted(set(rows)) if rows.count(r) > 1]
    return problems


NEXT_STATUS = ("open", "in progress", "waiting for Lee", "conditional", "done")


def step_cell(cell):
    """The steps one 'Needs' or 'After' cell names; a dash names none."""
    return [] if cell.strip() in ("", "—") else [s.strip() for s in cell.split(",")]


def next_step_rows(text):
    """The steps in the lane tables of docs/NEXT_STEPS.md: a list of (id, title, needs, after, status)."""
    rows = []
    for line in text.splitlines():
        cells = [c.strip() for c in line.strip().strip("|").split(" | ")]
        title = len(cells) == 6 and re.match(r"\*\*(.+?)\*\*<br>", cells[1])
        if title and re.match(r"[A-Z]+\d+$", cells[0]):
            rows.append((cells[0], title.group(1), step_cell(cells[3]), step_cell(cells[4]), cells[5]))
    return rows


def next_step_page(page):
    """The same list, from the data block of docs/NEXT_STEPS.html; None when the page has no block."""
    block = re.search(r'<script id="plan" type="application/json">(.*?)</script>', page, re.S)
    if not block:
        return None
    return [(s["id"], s["title"], s["needs"], s["after"], s["status"]) for s in json.loads(block.group(1))["steps"]]


def next_step_problems(rows, drawn):
    """What is wrong with the queue of work: its tables against its graph page, then the dependencies."""
    if drawn is None:
        return ["the graph page has no plan block"]
    problems = []
    ids = [r[0] for r in rows]
    twice = sorted({i for i in ids if ids.count(i) > 1})
    if twice:
        problems.append("the tables hold steps %s more than once" % twice)
    table, page = {r[0]: r[1:] for r in rows}, {r[0]: r[1:] for r in drawn}
    one_side = sorted(set(table) ^ set(page))
    if one_side:
        problems.append("steps %s are in the tables or on the graph page, not in both" % one_side)
    for i in sorted(set(table) & set(page)):
        if table[i] != page[i]:
            problems.append("step %s differs between the tables and the graph page" % i)
    for i, (_, needs, after, status) in sorted(table.items()):
        if status not in NEXT_STATUS:
            problems.append("step %s has the status '%s'" % (i, status))
        unknown = sorted(d for d in needs + after if d not in table or d == i)
        if unknown:
            problems.append("step %s depends on %s, which is not another step" % (i, unknown))
    # A queue with no loop empties when the steps that wait for nothing are taken out, again and again.
    left = {i: {d for d in r[1] + r[2] if d in table and d != i} for i, r in table.items()}
    while True:
        free = [i for i, deps in left.items() if not deps]
        if not free:
            break
        for i in free:
            del left[i]
        for deps in left.values():
            deps.difference_update(free)
    if left:
        problems.append("steps %s depend on each other in a loop" % sorted(left))
    return problems


class Briefs(unittest.TestCase):
    def test_next_steps_tables_and_graph_agree(self):
        rows = next_step_rows(read("docs/NEXT_STEPS.md"))
        self.assertTrue(rows, "docs/NEXT_STEPS.md has no step tables")
        self.assertEqual(next_step_problems(rows, next_step_page(read("docs/NEXT_STEPS.html"))), [])

    def test_status_roadmap_sections_exist(self):
        roadmap = read("docs/NEXT_50.md")
        headings = re.findall(r"^#+ (.+)$", roadmap, re.M)
        anchors = {re.sub(r"[^\w -]", "", h.lower()).replace(" ", "-") for h in headings}
        for target in re.findall(r"docs/NEXT_50\.md#([\w-]+)", read("STATUS.md")):
            self.assertIn(target, anchors)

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
        self.assertIn("STATUS.md", links(read("AGENTS.md")))
        self.assertIn("AGENTS.md", links(read("STATUS.md")))
        self.assertIn("docs/PLAN.md", links(read("STATUS.md")))

    def test_status_says_what_it_describes(self):
        # The page is dated: its head names a commit of main and the day it was read.
        head = read("STATUS.md").split("\n## ", 1)[0]
        self.assertRegex(head, r"`[0-9a-f]{7,40}`")
        self.assertRegex(head, r"\b\d{4}-\d{2}-\d{2}\b")

    def test_status_repeats_the_plans_order_of_work(self):
        self.assertEqual(status_order_problems(read("STATUS.md"), read(os.path.join("docs", "PLAN.md"))), [])

    def test_generated_blocks_are_current(self):
        self.assertEqual(plan_graph.run(ROOT, write=False), [], "run python3 tools/plan_graph.py")

    def test_current_work_counts_match_the_plan(self):
        # Read with this file's own parsers, to check the tool. Older dated notes keep their counts.
        head = read("STATUS.md").split("\n## ", 1)[0]
        counts = {name: int(n) for name, n in re.findall(r"^- ([A-Z][a-z ]+): (\d+)\.$", head, re.M)}
        states = list(table_items(read(os.path.join("docs", "PLAN.md"))).values())
        done = sum(state.startswith("done") for state in states)
        self.assertEqual(counts, {"Items in the plan": len(states), "Done": done, "Not done": len(states) - done,
                                  "In progress": states.count("in progress"), "Open": states.count("open"),
                                  "Blocked": states.count("blocked")})

    def test_release_waits_for_live_plugin_and_packaging(self):
        # The dashboard reads this column, not the notes in the order of work.
        deps = table_depends(read(os.path.join("docs", "PLAN.md")))
        self.assertLessEqual({7, 88}, deps[20])

    def test_plan_is_consistent(self):
        self.assertEqual(plan_problems(read(os.path.join("docs", "PLAN.md"))), [])

    def test_order_of_work_is_the_items_not_done(self):
        self.assertEqual(order_problems(read(os.path.join("docs", "PLAN.md"))), [])

    def test_dependency_graph_is_the_table(self):
        self.assertEqual(graph_problems(read(os.path.join("docs", "PLAN.md"))), [])

    def test_no_item_is_ordered_before_one_it_depends_on(self):
        self.assertEqual(wave_problems(read(os.path.join("docs", "PLAN.md"))), [])

    def test_lanes_are_the_graphs_subgraphs_and_their_files_exist(self):
        text = read(os.path.join("docs", "PLAN.md"))
        self.assertGreater(len(lane_rows(text)), 2)
        self.assertEqual(lane_problems(text, exists=lambda rel: os.path.exists(os.path.join(ROOT, rel))), [])

    def test_required_checks_are_jobs_of_the_workflow(self):
        workflow = read(os.path.join(".github", "workflows", "ci.yml"))
        self.assertEqual(check_problems(read("AGENTS.md"), workflow), [])

    def test_kicad_drift_workflow_is_weekly_and_non_required(self):
        drift = read(os.path.join(".github", "workflows", "kicad-drift.yml"))
        ci = read(os.path.join(".github", "workflows", "ci.yml"))
        self.assertEqual(check_problems(read("AGENTS.md"), ci), [])
        self.assertNotIn("kicad-drift", ci)
        self.assertIn("schedule:", drift)
        self.assertIn("cron:", drift)
        self.assertIn("workflow_dispatch:", drift)
        self.assertNotIn("pull_request:", drift)
        self.assertRegex(drift, r"(?m)^permissions:\n  contents: read\n")
        self.assertIn("persist-credentials: false", drift)
        self.assertIn("kicad/kicad:nightly", drift)
        self.assertIn("tools/drc_defect_parity.py --drift", drift)
        self.assertIn("actions/upload-artifact@", drift)
        self.assertEqual(ci_jobs(drift), {"compare": 1})

    def test_every_source_file_is_named_in_the_architecture_page(self):
        files = [n for n in os.listdir(os.path.join(ROOT, "src")) if n.endswith((".cpp", ".hpp"))]
        self.assertGreater(len(files), 10)
        self.assertEqual(unnamed_sources(read(os.path.join("docs", "ARCHITECTURE.md")), files), [])

    def test_every_research_folder_has_a_row(self):
        base = os.path.join(ROOT, "docs", "research")
        folders = [n for n in os.listdir(base) if os.path.isdir(os.path.join(base, n))]
        self.assertGreater(len(folders), 2)
        self.assertEqual(folder_problems(read(os.path.join("docs", "research", "README.md")), folders), [])

    def test_readme_names_the_briefs_without_links(self):
        # README.md ships in the release zips, where these files are absent: plain text only.
        text = read("README.md")
        for name in ("AGENTS.md", "STATUS.md", "docs/PLAN.md"):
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

    WORKFLOW = "\n".join([
        "name: ci", "on:", "  push:", "jobs:",
        "  build-test:", "    strategy:", "      fail-fast: false", "      matrix:",
        "        # os: [not, this, one, either]", "        os: [ubuntu-latest, windows-latest, macos-latest]",
        "    runs-on: ${{ matrix.os }}", "    steps:", "      - name: Build", "        run: make",
        "  coverage:  # one job", "    runs-on: ubuntu-latest", "    steps:", "      - name: a", "      - name: b",
        "  sanitizers:", "    strategy:", "      matrix:", "        include:",
        "          - name: asan-ubsan", "            flags: -fsanitize=address", "            tests: \"\"",
        "          - name: tsan", "            flags: -fsanitize=thread",
        "    name: sanitizers (${{ matrix.name }})", "    steps:", "      - name: Configure",
        "  kicad-roundtrip:", "    steps:", "      - uses: x",
        "env:", "  not-a-job:", ""])
    AGENTS = ("- **Seven checks are required on `main`**: the three `build-test` jobs, `coverage`, both\n"
              "  `sanitizers` jobs and `kicad-roundtrip`. The branch must be up to date with `main`.\n")

    def test_ci_jobs_and_matrix_sizes(self):
        self.assertEqual(ci_jobs(self.WORKFLOW), {"build-test": 3, "coverage": 1, "sanitizers": 2, "kicad-roundtrip": 1})
        self.assertEqual(ci_jobs("name: x\non: push\n"), {})
        self.assertEqual(matrix_size([]), 1)
        self.assertEqual(matrix_size(["    strategy:", "      matrix:", "        os: [a, b]", "        cc: [gcc, clang, msvc]"]), 6)
        self.assertEqual(matrix_size(["      matrix:", "        include:", "          - os: a", "            cc: x",
                                      "          - os: b", "    steps:", "      - name: not an entry"]), 2)
        self.assertEqual(matrix_size(["      matrix:", "        include:"]), 0)  # an empty matrix makes no job

    def test_required_checks(self):
        self.assertEqual(required_checks(self.AGENTS), (7, ["build-test", "coverage", "sanitizers", "kicad-roundtrip"]))
        self.assertIsNone(required_checks("Checks are required."))
        self.assertIsNone(required_checks(self.AGENTS.replace("Seven", "Several")))

    def test_check_problems(self):
        self.assertEqual(check_problems(self.AGENTS, self.WORKFLOW), [])
        self.assertEqual(check_problems("nothing", self.WORKFLOW), ["the brief does not say how many checks are required on `main`"])
        self.assertEqual(check_problems(self.AGENTS, self.WORKFLOW.replace("  coverage:", "  cover:")),
                         ["the brief names the check `coverage`, which is not a job of the workflow"])
        self.assertEqual(check_problems(self.AGENTS, self.WORKFLOW.replace(", macos-latest]", "]")),
                         ["the brief counts 7 required checks; the jobs it names make 6"])
        self.assertEqual(check_problems(self.AGENTS.replace("Seven", "Eight"), self.WORKFLOW),
                         ["the brief counts 8 required checks; the jobs it names make 7"])

    def test_unnamed_sources(self):
        page = "| `dsn_reader` | reads | and `main.cpp` only calls run; router_grid, (smooth)."
        self.assertEqual(unnamed_sources(page, ["dsn_reader.cpp", "main.cpp", "router_grid.cpp", "smooth.cpp"]), [])
        # part of a longer word does not count, and neither does a different extension's stem
        self.assertEqual(unnamed_sources(page, ["router.cpp", "reader.cpp", "dsn.cpp", "grid.hpp"]),
                         ["dsn.cpp", "grid.hpp", "reader.cpp", "router.cpp"])
        self.assertEqual(unnamed_sources("a+b", ["a+b.cpp", "a.b.cpp"]), ["a.b.cpp"])  # names are not patterns

    def test_folder_rows_and_problems(self):
        readme = "| Folder | Contents |\n|---|---|\n| `a/` | first |\n| `b-2/` | second, see `c/` |\n| plain | no |\n| `d/e/` | nested |\n"
        self.assertEqual(folder_rows(readme), ["a", "b-2"])
        self.assertEqual(folder_problems(readme, ["a", "b-2"]), [])
        self.assertEqual(folder_problems(readme, ["a", "b-2", "c"]), ["the folder c/ has no row"])
        self.assertEqual(folder_problems(readme, ["a"]), ["the row for b-2/ names no folder"])
        self.assertEqual(folder_problems(readme + "| `a/` | again |\n", ["a", "b-2"]), ["a/ has 2 rows"])

    ORDER = PLAN + "\n### Order of work\n\nNumbers are names.\n\n1. First **2**, a note with a plain 1 and **bold words**.\n"

    GRAPH = ("| # | item | depends on | status |\n|---|---|---|---|\n"
             "| 1 | first | | done 2026-01-01 |\n| 2 | second | 1, Lee | open |\n"
             "| 3 | third | 1, 2 | in progress |\n| 4 | fourth | 2, 3 | blocked |\n\n"
             "### Dependency graph\n\ntext with i9 --> i8 in a sentence\n```mermaid\nflowchart LR\n"
             "  subgraph one [A lane]\n    i2[2 second]\n    i3[3 third]\n  end\n  i4[4 fourth]\n"
             "  i2 --> i3\n  i2 --> i4\n  i3 --> i4\n  i3 -.-> i2\n```\n\n### Next\n  i7[7 other]\n  i7 --> i2\n")

    def test_table_depends(self):
        self.assertEqual(table_depends(self.GRAPH), {1: set(), 2: {1}, 3: {1, 2}, 4: {2, 3}})
        # A table with no "depends on" column, a table that is not the item table, and a short row.
        self.assertEqual(table_depends("| # | item | status |\n|---|---|---|\n| 1 | a | open |\n"), {})
        self.assertEqual(table_depends("| # | depends on | why |\n|---|---|---|\n| 1 | 2 | x |\n"), {})
        self.assertEqual(table_depends("| # | item | depends on | status |\n|---|---|---|---|\n| x | a | 1 | open |\n"), {})

    def test_graph(self):
        self.assertEqual(graph(self.GRAPH), ({2, 3, 4}, {(2, 3), (2, 4), (3, 4)}))
        self.assertIsNone(graph("### Dependency graph, old\n  i1 --> i2\n"))
        self.assertEqual(graph("### Dependency graph\n"), (set(), set()))

    def test_graph_problems(self):
        self.assertEqual(graph_problems(self.GRAPH), [])
        self.assertEqual(graph_problems("| # | item | status |\n|---|---|---|\n| 1 | a | open |\n"),
                         ["the plan has no 'Dependency graph' section"])
        self.assertEqual(graph_problems(self.GRAPH.replace("    i3[3 third]\n", "")),
                         ["the graph lacks items [3], which are not done"])
        self.assertEqual(graph_problems(self.GRAPH.replace("  i4[4 fourth]", "  i4[4 fourth]\n  i1[1 first]")),
                         ["the graph draws items [1], which are done or not in the table"])
        self.assertEqual(graph_problems(self.GRAPH.replace("  i2 --> i4\n", "")),
                         ["the graph lacks the arrows [(2, 4)], which the table's dependencies ask for"])
        self.assertEqual(graph_problems(self.GRAPH.replace("  i3 -.-> i2", "  i4 --> i2")),
                         ["the graph has the arrows [(4, 2)], which are not dependencies in the table"])
        # An arrow from a done item is not drawn, and a done item's own dependencies are not asked for.
        self.assertEqual(graph_problems(self.GRAPH.replace("| 4 | fourth | 2, 3 | blocked |", "| 4 | fourth | 2, 3 | done 2026-01-02 |")
                                        .replace("  i4[4 fourth]\n", "").replace("  i2 --> i4\n", "").replace("  i3 --> i4\n", "")), [])
        self.assertEqual(graph_problems(self.GRAPH.replace("| 2 | second", "| 1 | second")), ["item 1 is in the table twice"])

    def test_order_items(self):
        self.assertIsNone(order_items(self.PLAN))
        self.assertEqual(order_items(self.ORDER), [2])
        # the section ends at the next heading, whatever its level; a list number is not an item
        self.assertEqual(order_items("### Order of work\n1. **3** then **1**\n## Next\n**9**\n### 2. Two\n**8**"), [3, 1])
        self.assertEqual(order_items("### Order of work\nnothing yet"), [])
        self.assertIsNone(order_items("### Order of work, old\n**4**"))

    def test_order_problems(self):
        self.assertEqual(order_problems(self.ORDER), [])
        self.assertEqual(order_problems(self.PLAN), ["the plan has no 'Order of work' section"])
        self.assertEqual(order_problems(self.ORDER.replace("**2**", "**2** **2**")), ["the order of work names items [2] more than once"])
        self.assertEqual(order_problems(self.ORDER.replace("**2**", "two")), ["the order of work lacks items [2], which are not done"])
        self.assertEqual(order_problems(self.ORDER.replace("**2**", "**2** **1** **7**")), ["the order of work names items [1, 7], which are done or not in the table"])
        # an item in progress or blocked is still to do
        for status in ("in progress", "blocked"):
            self.assertEqual(order_problems(self.ORDER.replace("| 2 | second | open |", "| 2 | second | %s |" % status)), [])
        self.assertEqual(order_problems(self.ORDER.replace("| 2 | second", "| 1 | second")), ["item 1 is in the table twice"])

    WAVES = ("| # | item | depends on | status |\n|---|---|---|---|\n"
             "| 1 | first | | done 2026-01-01 |\n| 2 | second | 1 | open |\n| 3 | third | 2 | open |\n"
             "| 4 | fourth | 3, 5 | open |\n| 5 | fifth | | in progress |\n\n"
             "### Order of work\n\nNumbers such as **9** in the opening words are in no step.\n\n"
             "1. **Wave 1:** **2**.\n2. **Wave 2:** **3**,\n   and on its second line **4**.\n\n"
             "Beside it: **5**.\n\n### Next\n1. **7**\n")

    def test_status_order_problems(self):
        status = "# Status\n\n## Order of work\n\nIn short; **9** is in no step.\n\n1. **2**.\n2. **4**, **3**.\n\nBeside it: **5**.\n\n## Next\n**9**\n"
        self.assertEqual(status_order_problems(status, self.WAVES), [])
        self.assertEqual(status_order_problems("# Status\n", self.WAVES), ["STATUS.md has no 'Order of work' section"])
        self.assertEqual(status_order_problems(status, self.PLAN), ["the plan has no 'Order of work' section"])
        # a third-level heading is the plan's, not the status page's
        self.assertEqual(status_order_problems(status.replace("## Order", "#### Order"), self.WAVES),
                         ["STATUS.md has no 'Order of work' section"])
        # an item in the wrong step
        self.assertEqual(status_order_problems(status.replace("1. **2**.\n2. **4**, **3**.", "1. **2**, **3**.\n2. **4**."), self.WAVES),
                         ["step 1 of STATUS.md's order of work holds items [2, 3] and the plan's holds [2]",
                          "step 2 of STATUS.md's order of work holds items [4] and the plan's holds [3, 4]"])
        # a step missing, and with it an item
        self.assertEqual(status_order_problems(status.replace("2. **4**, **3**.\n", ""), self.WAVES),
                         ["STATUS.md's order of work has 1 steps and the plan's has 2",
                          "STATUS.md's order of work names items [2, 5, 9] and the plan's names [2, 3, 4, 5, 9]"])
        # the item worked beside the list is compared too
        self.assertEqual(status_order_problems(status.replace("Beside it: **5**.", "Beside it: nothing."), self.WAVES),
                         ["STATUS.md's order of work names items [2, 3, 4, 9] and the plan's names [2, 3, 4, 5, 9]"])

    def test_order_steps(self):
        self.assertEqual(order_steps(self.WAVES), [[2], [3, 4]])
        self.assertIsNone(order_steps(self.PLAN))
        self.assertEqual(order_steps("### Order of work\nnothing yet"), [])
        # a line that is not indented ends the entry; a blank line does too
        self.assertEqual(order_steps("### Order of work\n1. **1**\nloose **2**\n2. **3**\n\n   **4**\n"), [[1], [3]])
        self.assertIsNone(order_steps("### Order of work, old\n1. **4**"))

    def test_wave_problems(self):
        self.assertEqual(wave_problems(self.WAVES), [])
        self.assertEqual(wave_problems(self.PLAN), ["the plan has no 'Order of work' section"])
        # item 3 moved ahead of item 2, which it depends on
        self.assertEqual(wave_problems(self.WAVES.replace("**2**.", "**3**.").replace("2:** **3**,", "2:** **2**,")),
                         ["item 3 is in step 1 of the order of work, before item 2 (step 2), which it depends on"])
        # the same step is allowed, and so is a dependency outside the list (5) or done (1)
        self.assertEqual(wave_problems(self.WAVES.replace("**2**.", "**2**, **3**, **4**.").replace("**3**,\n", "\n").replace("line **4**", "line")), [])
        # an item named twice counts where it first stands
        self.assertEqual(wave_problems(self.WAVES.replace("line **4**", "line **4** **2**")), [])

    def test_cycles_in_one_wave(self):
        chain = self.WAVES.replace("**2**.\n2. **Wave 2:**", "**2**,")
        self.assertEqual(order_steps(chain), [[2, 3, 4]])
        self.assertEqual(wave_problems(chain), [])
        # Item 4 depends on the pair. Only items 2 and 3 form the cycle.
        for dep, cycle in [(2, [2]), (3, [2, 3]), (4, [2, 3, 4])]:
            with self.subTest(dep=dep):
                loop = chain.replace("second | 1", "second | 1, %d" % dep)
                self.assertEqual(wave_problems(loop), ["dependency cycle in step 1 for items %s" % cycle])

    LANES = ("### Dependency graph\n```mermaid\nflowchart LR\n"
             "  subgraph study [Study]\n    i2[2 second]\n  end\n"
             "  subgraph search [Lane: search]\n    i3[3 third]\n    i4[4 fourth]\n  end\n"
             "  subgraph later [Later]\n    i5[5 fifth]\n  end\n  i6[6 loose]\n  i2 --> i3\n```\n\n"
             "### Lanes, and what each gap waits for\n\n"
             "| lane | files | items | closes |\n|---|---|---|---|\n"
             "| study | `tools/`, `docs/` | **2** | tells item 3 what to build |\n"
             "| search | `src/a.cpp`, the report | **3**, then **4**, after item 2 | time |\n\n"
             "prose | that | is | not | a row\n\n### Next\n| x | `gone/` | **9** | y |\n")

    def test_graph_groups(self):
        self.assertEqual(graph_groups(self.LANES), {"study": [2], "search": [3, 4], "later": [5]})
        self.assertIsNone(graph_groups("### Lanes\n"))
        self.assertEqual(graph_groups("### Dependency graph\n  i1[1 loose]\n"), {})
        self.assertEqual(graph_groups(self.GRAPH), {"one": [2, 3]})

    def test_lane_rows(self):
        self.assertEqual(lane_rows(self.LANES), [("study", ["tools/", "docs/"], [2]), ("search", ["src/a.cpp"], [3, 4])])
        self.assertIsNone(lane_rows(self.GRAPH))
        self.assertEqual(lane_rows("### Lanes\nno table"), [])
        # a second table under the heading has a header of its own
        self.assertEqual(lane_rows("### Lanes\n| a | b | c | d |\n|---|---|---|---|\n| l | `f` | **1** | x |\n\n"
                                   "| a | b | c | d |\n|---|---|---|---|\n| m | | **2** | y |\n"), [("l", ["f"], [1]), ("m", [], [2])])

    def test_lane_problems(self):
        self.assertEqual(lane_problems(self.LANES), [])
        self.assertEqual(lane_problems(self.LANES.replace("**3**, then **4**", "**4**, then **3**")),
                         ["the lane 'search' lists [4, 3], but the graph shows [3, 4]"])
        self.assertEqual(lane_problems(self.LANES, exists=lambda rel: rel in ("tools", "docs", "src/a.cpp")), [])
        self.assertEqual(lane_problems(self.LANES, exists=lambda rel: rel != "src/a.cpp"),
                         ["the lane 'search' names `src/a.cpp`, which is not there"])
        self.assertEqual(lane_problems(self.GRAPH), ["the plan has no 'Lanes' section"])
        self.assertEqual(lane_problems(self.LANES.split("### Dependency graph")[1].split("```\n\n")[1]),
                         ["the plan has no 'Dependency graph' section"])
        self.assertEqual(lane_problems(self.LANES.replace("**3**, then **4**", "3, then 4")),
                         ["the lane 'search' names no item in bold", "the lanes lack items [3, 4], which the graph draws in a lane"])
        self.assertEqual(lane_problems(self.LANES.replace("| **2** |", "| **2** **3** |")), ["the lanes name items [3] more than once"])
        # an item the graph keeps for later, one it draws outside every subgraph, and one that is done
        for n in (5, 6, 1):
            self.assertEqual(lane_problems(self.LANES.replace("| **2** |", "| **2** **%d** |" % n)),
                             ["the lanes name items [%d], which the graph draws in no lane" % n])
        # an item that the table marks as done can stay in a lane, alone or beside others
        table = "| # | item | status |\n|---|---|---|\n| 1 | first | done 2026-01-01 |\n| 2 | second | open |\n\n"
        self.assertEqual(lane_problems(table + self.LANES.replace("| **2** |", "| **1** **2** |")), [])
        self.assertEqual(lane_problems(table + self.LANES.replace("| time |\n", "| time |\n| old | `docs/` | **1** | z |\n")), [])
        # the same items, grouped otherwise than the graph groups them
        self.assertEqual(lane_problems(self.LANES.replace("| **2** |", "| **2** **3** |").replace("**3**, then **4**", "**4**")),
                         ["the lane 'study' holds items [2, 3], which are not one subgraph of the graph",
                          "the lane 'search' holds items [4], which are not one subgraph of the graph"])

    STEPS = ("| Step | Action and exit evidence | Plan item | Needs | After | Status |\n|---|---|---|---|---|---|\n"
             "| H1 | **First**<br>Do it. | none | — | — | in progress |\n"
             "| S2 | **Second**<br>Then this. | 12 | H1 | — | open |\n"
             "| S3 | **Third**<br>Last. | 64 | H1, S2 | S2 | waiting for Lee |\n\n"
             "| Step | What is needed |\n|---|---|\n| S3 | Third |\n")
    PAGE = ('<script id="plan" type="application/json">{"steps": ['
            '{"id": "H1", "title": "First", "needs": [], "after": [], "status": "in progress"}, '
            '{"id": "S2", "title": "Second", "needs": ["H1"], "after": [], "status": "open"}, '
            '{"id": "S3", "title": "Third", "needs": ["H1", "S2"], "after": ["S2"], "status": "waiting for Lee"}]}</script>')

    def test_next_steps(self):
        rows = next_step_rows(self.STEPS)
        self.assertEqual(rows, [("H1", "First", [], [], "in progress"), ("S2", "Second", ["H1"], [], "open"),
                                ("S3", "Third", ["H1", "S2"], ["S2"], "waiting for Lee")])
        self.assertEqual(next_step_page(self.PAGE), rows)
        self.assertIsNone(next_step_page("<script>no block</script>"))
        self.assertEqual(next_step_problems(rows, rows), [])
        self.assertEqual(next_step_problems(rows, None), ["the graph page has no plan block"])
        self.assertEqual(next_step_problems(rows, rows[:2]), ["steps ['S3'] are in the tables or on the graph page, not in both"])
        self.assertEqual(next_step_problems(rows + rows[:1], rows), ["the tables hold steps ['H1'] more than once"])
        moved = rows[:1] + [("S2", "Second", [], ["H1"], "open")] + rows[2:]
        self.assertEqual(next_step_problems(rows, moved), ["step S2 differs between the tables and the graph page"])
        loop = [("H1", "First", ["S3"], [], "open")] + rows[1:]
        self.assertEqual(next_step_problems(loop, loop), ["steps ['H1', 'S2', 'S3'] depend on each other in a loop"])
        done_steps = self.STEPS.replace("| in progress |", "| done |")
        done_page = self.PAGE.replace('"in progress"', '"done"')
        done_rows = next_step_rows(done_steps)
        self.assertEqual(done_rows[0][4], "done")
        self.assertEqual(next_step_page(done_page), done_rows)
        self.assertEqual(next_step_problems(done_rows, done_rows), [])
        lost = rows[:2] + [("S3", "Third", ["H9"], ["S3"], "finished")]
        self.assertEqual(next_step_problems(lost, lost),
                         ["step S3 has the status 'finished'", "step S3 depends on ['H9', 'S3'], which is not another step"])
        # Multi-letter lane codes (such as MC1) parse identically from the tables and the graph page.
        mc_steps = self.STEPS + "| MC1 | **Multi**<br>Scale workers. | 73 | S2 | — | in progress |\n"
        mc_page = self.PAGE.replace(
            "]}</script>",
            ', {"id": "MC1", "title": "Multi", "needs": ["S2"], "after": [], "status": "in progress"}]}</script>',
        )
        mc_rows = next_step_rows(mc_steps)
        self.assertEqual(mc_rows[-1], ("MC1", "Multi", ["S2"], [], "in progress"))
        self.assertEqual(next_step_page(mc_page), mc_rows)
        self.assertEqual(next_step_problems(mc_rows, mc_rows), [])


if __name__ == "__main__":
    unittest.main()
