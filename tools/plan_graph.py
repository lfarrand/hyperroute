#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Write the plan's counts, order of work and dependency graph from its tables (plan item 219).

docs/PLAN.md has three tables that people edit: the items, the waves and the lanes. This tool
reads them and writes the text between its marker comments:

  docs/PLAN.md   order    the items that are not done, in their waves
                 graph    the same items in their lanes, with an arrow for each dependency
  STATUS.md      counts   how many items have each status
                 order    the same list as in the plan

Without an option it writes the blocks that are not current. --check writes nothing: it names
each stale block and exits with 1.

Two pull requests that complete different items must merge without a conflict in a block. Git
reports a conflict when two branches change lines that touch. Thus:
  - each line that can go away has an anchor before it that stays: `<!-- 218 -->` in a list and
    `%% 218` in the graph. The anchors depend on the tables, but not on a status;
  - a line in a list does not say if a different item is done.
Two branches that each complete an item give the same new count, and Git accepts it. The count is
then one too high or too low, --check fails, and one more run corrects it. If a block has a
conflict (three branches, or two different sets of counts), run this tool: it replaces the full
block. It stops if a conflict is outside the blocks, because the tables must be correct first.

Usage:
  python3 tools/plan_graph.py [--check] [--root DIR]
"""
import argparse
import os
import re
import sys
from typing import NamedTuple

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PLAN, STATUS = "docs/PLAN.md", "STATUS.md"
BLOCKS = {PLAN: ("order", "graph"), STATUS: ("counts", "order")}
BEGIN = "<!-- plan_graph: begin %s. Written by tools/plan_graph.py. Do not edit. -->"
END = "<!-- plan_graph: end %s -->"
BESIDE = "beside"  # the wave cell of the items that are worked beside the waves
LATER = "Boards, editor, power, release and demos"  # the subgraph of the items in no lane
UNFINISHED = ("in progress", "open", "blocked")


class PlanError(Exception):
    """The tables or the markers cannot be used. The message says what to correct."""


class Item(NamedTuple):
    title: str
    deps: tuple
    status: str

    @property
    def done(self):
        return self.status.startswith("done")


class Wave(NamedTuple):
    name: str
    subject: str
    items: tuple


class Lane(NamedTuple):
    name: str
    items: tuple


def table(text, *columns):
    """The rows, as lists of cells, of the one Markdown table whose header is `columns`."""
    rows, found, header = [], 0, None
    for number, line in enumerate(text.splitlines(), 1):
        if not line.startswith("|"):
            header = None
            continue
        cells = [c.strip() for c in re.split(r"(?<!\\)\|", line.strip())[1:-1]]
        if header is None:
            header = cells
            wanted = tuple(cells) == columns
            found += wanted
        elif wanted:
            if len(cells) != len(columns):
                raise PlanError("line %d has %d cells and its table has %d" % (number, len(cells), len(columns)))
            if not re.fullmatch(r"[-:]+", cells[0]):
                rows.append(cells)
    if found != 1:
        raise PlanError("the plan has %d tables with the columns %s, not 1" % (found, " | ".join(columns)))
    return rows


def numbers(cell):
    return tuple(int(n) for n in re.findall(r"\b\d+\b", cell))


def once(what, listed):
    twice = sorted({n for n in listed if listed.count(n) > 1})
    if twice:
        raise PlanError("%s items %s more than once" % (what, twice))


def read_items(plan):
    """{number: Item} from the item table."""
    items, listed = {}, []
    for number, title, _, _, deps, status in table(plan, "#", "item", "runs", "touches", "depends on", "status"):
        if not number.isdigit():
            raise PlanError("'%s' is not an item number" % number)
        if status not in UNFINISHED and not re.fullmatch(r"done \d{4}-\d{2}-\d{2}", status):
            raise PlanError("item %s: '%s' is not a status" % (number, status))
        listed.append(int(number))
        items[int(number)] = Item(title, numbers(deps), status)
    once("the item table has", listed)
    return items


def known(what, listed, items):
    once(what, listed)
    lost = sorted(set(listed) - set(items))
    if lost:
        raise PlanError("%s items %s, which are not in the item table" % (what, lost))


def read_waves(plan, items):
    """The rows of the wave table. Each item that is not done must be in one of them."""
    waves = [Wave(name, subject, numbers(cell)) for name, subject, cell, _ in table(plan, "wave", "subject", "items", "note")]
    names = [w.name for w in waves if w.name != BESIDE]
    if names != [str(n) for n in range(1, len(names) + 1)]:
        raise PlanError("the wave table must number its waves from 1 with no gap")
    listed = [n for w in waves for n in w.items]
    known("the wave table has", listed, items)
    lost = sorted(n for n, item in items.items() if not item.done and n not in listed)
    if lost:
        raise PlanError("the wave table has no row for items %s, which are not done" % lost)
    return waves


def read_lanes(plan, items):
    """The rows of the lane table. Only a number in bold is an item of the lane."""
    lanes = [Lane(row[0], tuple(int(n) for n in re.findall(r"\*\*(\d+)\*\*", row[2]))) 
             for row in table(plan, "lane", "files", "items, in the lane's order", "closes")]
    known("the lane table has", [n for lane in lanes for n in lane.items], items)
    return lanes


def counts_block(items):
    states = [item.status for item in items.values()]
    done = sum(item.done for item in items.values())
    lines = ["Items in the plan: %d." % len(items), "Done: %d." % done, "Not done: %d." % (len(items) - done)]
    lines += ["%s: %d." % (status.capitalize(), states.count(status)) for status in UNFINISHED]
    # The empty lines keep apart two counts that two branches change.
    return "\n\n".join("- " + line for line in lines)


def order_block(items, waves):
    ordered = {n for w in waves for n in w.items}
    lines = []
    for wave in waves:
        beside = wave.name == BESIDE
        lines.append("Beside the waves: %s." % wave.subject if beside
                     else "%s. **Wave %s.** %s." % (wave.name, wave.name, wave.subject))
        if all(items[n].done for n in wave.items):
            lines[-1] += " No open items."
        indent = "" if beside else "    "
        for n in wave.items:
            lines.append("%s<!-- %d -->" % (indent, n))
            if items[n].done:
                continue
            # Every dependency in the wave table is named, done or not: see the module's text.
            follows = [str(d) for d in items[n].deps if d in ordered]
            notes = [] if items[n].status == "open" else [items[n].status]
            notes += ["follows " + ", ".join(follows)] if follows else []
            lines.append("%s- **%d** %s%s." % (indent, n, items[n].title, " (%s)" % "; ".join(notes) if notes else ""))
        lines.append("")
    return "\n".join(lines[:-1])


def label(number, item):
    """The text of a node. Mermaid reads `#name;` as a character."""
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", item.title).replace("`", "").replace("#", "#35;")
    text = text.replace('"', "#quot;").replace("<", "#lt;").replace(">", "#gt;")
    return "%d %s%s" % (number, text, "" if item.status == "open" else " (%s)" % item.status)


def graph_block(items, waves, lanes):
    ordered = [n for w in waves for n in w.items]
    in_lane = {n for lane in lanes for n in lane.items}
    groups = [(re.sub(r"\W+", "_", lane.name.lower()), "Lane: " + lane.name, lane.items) for lane in lanes]
    groups.append(("later", LATER, tuple(n for n in ordered if n not in in_lane)))
    lines = ["```mermaid", "flowchart LR"]
    for name, title, members in groups:
        lines.append("  %%%% %s" % title)
        drawn = any(not items[n].done for n in members)
        if drawn:
            lines.append('  subgraph %s ["%s"]' % (name, title))
        for n in members:
            lines.append("    %%%% %d" % n)
            if not items[n].done:
                lines.append('    i%d["%s"]' % (n, label(n, items[n])))
        if drawn:
            lines.append("  end")
    for n in sorted(ordered):
        for d in items[n].deps:
            if d in ordered:
                lines.append("  %%%% %d follows %d" % (n, d))
                if not items[n].done and not items[d].done:
                    lines.append("  i%d --> i%d" % (d, n))
    return "\n".join(lines + ["```"])


def split_block(rel, text, name):
    """(text before the block, the block, text after it), without the marker lines' newlines."""
    begin, end = BEGIN % name, END % name
    if text.count(begin) != 1 or text.count(end) != 1 or text.index(end) < text.index(begin):
        raise PlanError("%s must have the markers of the block '%s' once, in order:\n  %s\n  %s" % (rel, name, begin, end))
    before, rest = text.split(begin)
    body, after = rest.split(end)
    return before + begin, body, end + after


def update(texts):
    """({path: new text}, [stale blocks]) for `texts`, the plan and the status page by path."""
    hand = {}
    for rel, names in BLOCKS.items():
        rest = texts[rel]
        for name in names:
            before, _, after = split_block(rel, rest, name)
            rest = before + "\n" + after
        if re.search(r"^(<{7}|>{7})( |$)", rest, re.M):
            raise PlanError("%s has a merge conflict outside the generated blocks: resolve it first" % rel)
        hand[rel] = rest
    items = read_items(hand[PLAN])
    waves = read_waves(hand[PLAN], items)
    bodies = {"counts": counts_block(items), "order": order_block(items, waves),
              "graph": graph_block(items, waves, read_lanes(hand[PLAN], items))}
    new, stale = dict(texts), []
    for rel, names in BLOCKS.items():
        for name in names:
            before, old, after = split_block(rel, new[rel], name)
            body = "\n\n%s\n\n" % bodies[name]
            if old != body:
                stale.append("%s: %s" % (rel, name))
                new[rel] = before + body + after
    return new, stale


def run(root, write):
    """The stale blocks of the two pages under `root`, which are written when `write` is true."""
    raw = {}
    for rel in BLOCKS:
        with open(os.path.join(root, rel), encoding="utf-8", newline="") as f:
            raw[rel] = f.read()
    new, stale = update({rel: text.replace("\r\n", "\n") for rel, text in raw.items()})
    for rel in BLOCKS if write else ():
        if any(block.startswith(rel + ":") for block in stale):
            # A Windows checkout can have CRLF line ends: keep them.
            newline = "\r\n" if "\r\n" in raw[rel] else "\n"
            with open(os.path.join(root, rel), "w", encoding="utf-8", newline=newline) as f:
                f.write(new[rel])
    return stale


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="write nothing; exit with 1 if a block is stale")
    parser.add_argument("--root", default=ROOT, help="the repository (default: the one this file is in)")
    args = parser.parse_args(argv)
    try:
        stale = run(args.root, write=not args.check)
    except PlanError as e:
        print("FAIL: %s" % e, file=sys.stderr)
        return 1
    for block in stale:
        print("%s %s" % ("STALE" if args.check else "wrote", block))
    if not stale:
        print("The generated blocks are current.")
    elif args.check:
        print("Run python3 tools/plan_graph.py and commit the result.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
