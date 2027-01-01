# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The workflows install KiCad from the package store, one pinned release (no KiCad needed).

The KiCad PPA's download server fails for minutes at a time and serves only the newest release, so
the jobs that need KiCad take it from lfarrand/kicad-packages instead. This fails when a workflow
goes back to the PPA, when two workflows name different KiCad versions or different commits of
the action, when the action is not pinned by commit, or when the version is not the one the
regression baselines were set with. It also holds the full gate (plan item 26) to its shape: weekly,
by hand, on pull requests that edit it or the baselines, all 8 demos against the "full" set.
"""
import os
import sys
import re
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
WORKFLOWS = os.path.join(ROOT, ".github", "workflows")
KICAD_JOBS = ["ci.yml", "planner-gate.yml", "incremental-gate.yml", "full-gate.yml", "benchmark.yml",
              "netlist-gate.yml", "offline.yml", "repeat-record.yml", "route-pictures.yml", "kicad-drift.yml"]

USES = re.compile(r"^\s*uses:\s*lfarrand/kicad-packages@(\S+)\s*\n\s*with:\s*\n\s*version:\s*(\S+)\s*\n"
                  r"\s*packages:\s*(.+?)\s*$", re.M)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def code(text):
    """The text without its comment lines: a comment may name the PPA, a step may not use it."""
    return "\n".join(line for line in text.splitlines() if not line.lstrip().startswith("#"))


def installs(text):
    """[(commit, version as written, packages)] of every use of the package store's action"""
    return USES.findall(text)


def pr_paths(text):
    """The paths of a workflow's `pull_request:` trigger, or None when it has no such trigger
    (an empty list: the trigger has no path filter)."""
    m = re.search(r"^  pull_request:[^\n]*\n((?:[ ]{4,}\S[^\n]*\n|\s*\n)*)", code(text) + "\n", re.M)
    if not m:
        return None
    return re.findall(r"^\s{6}-\s+(\S+)\s*$", m.group(1), re.M)


def triggers(text):
    """The names under a workflow's top-level `on:`"""
    m = re.search(r"^on:[^\n]*\n((?:[ ]+[^\n]*\n|\s*\n)*)", code(text) + "\n", re.M)
    return re.findall(r"^  (\w+):", m.group(1), re.M) if m else []


class Parsing(unittest.TestCase):
    WORKFLOW = ("name: x\non:\n  schedule:\n    - cron: \"1 2 * * 1\"\n  workflow_dispatch:\n  pull_request:\n"
                "    paths:\n      # why\n      - a/b.yml\n      - src/c.cpp\njobs:\n  j:\n    steps:\n      - run: x\n")

    def test_triggers_and_paths(self):
        self.assertEqual(triggers(self.WORKFLOW), ["schedule", "workflow_dispatch", "pull_request"])
        self.assertEqual(pr_paths(self.WORKFLOW), ["a/b.yml", "src/c.cpp"])
        self.assertEqual(pr_paths("on:\n  pull_request:\n  push:\n    branches: [main]\njobs:\n"), [])
        self.assertIsNone(pr_paths("on:\n  workflow_dispatch:\njobs:\n"))
        self.assertEqual(triggers("jobs:\n  j:\n"), [])

    def test_installs(self):
        text = ("      - uses: actions/checkout@v5\n      - name: Install KiCad 10\n        # why\n"
                "        uses: lfarrand/kicad-packages@abc\n        with:\n          version: \"1.2.3\"\n"
                "          packages: kicad kicad-demos\n")
        self.assertEqual(installs(text), [("abc", '"1.2.3"', "kicad kicad-demos")])
        self.assertEqual(installs("      - uses: actions/checkout@v5\n"), [])

    def test_code_drops_comment_lines_only(self):
        self.assertEqual(code("a: 1\n  # ppa:kicad\nrun: x # kept"), "a: 1\nrun: x # kept")


class ThisRepository(unittest.TestCase):
    def setUp(self):
        self.texts = {name: read(os.path.join(WORKFLOWS, name)) for name in KICAD_JOBS}

    def test_each_kicad_workflow_installs_once_from_the_store(self):
        for name, text in self.texts.items():
            found = installs(text)
            self.assertEqual(len(found), 1, name)
            self.assertEqual(found[0][2], "kicad kicad-demos", name)
            self.assertEqual(code(text).count("name: Install KiCad"), 1, name)

    def test_krt_reproductions_run_with_live_kicad_required(self):
        job = code(self.texts["ci.yml"]).split("\n  kicad-roundtrip:\n", 1)[1]
        job = re.split(r"\n  [\w-]+:\n", job, maxsplit=1)[0]
        steps = re.split(r"\n      - ", job)
        for suite in ("test_krt_drc_reproduction.py", "test_ulx3s_drc_repros.py"):
            with self.subTest(suite=suite):
                live_steps = [step for step in steps if 'KR_REQUIRE_LIVE: "1"' in step]
                self.assertTrue(any("tests/python/" + suite + " || rc=1" in step for step in live_steps))

    def test_one_version_and_one_commit_everywhere(self):
        found = [installs(text)[0] for text in self.texts.values()]
        self.assertEqual(len({(ref, version) for ref, version, _ in found}), 1)
        ref, version, _ = found[0]
        self.assertRegex(ref, r"^[0-9a-f]{40}$")              # a commit, not a branch or a tag
        self.assertRegex(version, r'^"\d+\.\d+\.\d+"$')        # exact, and quoted so YAML keeps it a string

    def test_the_version_is_the_one_the_baselines_were_set_with(self):
        version = installs(self.texts["ci.yml"])[0][1].strip('"')
        self.assertIn("KiCad %s" % version, read(os.path.join(ROOT, "tools", "ci_regression.py")))

    def test_the_full_gate_keeps_its_shape(self):
        text = self.texts["full-gate.yml"]
        self.assertEqual(sorted(triggers(text)), ["pull_request", "schedule", "workflow_dispatch"])
        # Not on every pull request: only one that edits the workflow or the baselines.
        self.assertEqual(pr_paths(text), [".github/workflows/full-gate.yml", "tools/ci_regression.py"])
        body = code(text)
        self.assertIn("tools/ci_regression.py --baselines full ", body)
        self.assertIn(" --demos", body)
        self.assertNotIn("--time-limit-s", body)  # a run cut short by time cannot be compared
        self.assertRegex(body, r"timeout-minutes: \d+")
        self.assertIn("actions/upload-artifact@", body)
        # It is not a job of ci.yml, so it cannot be one of the required checks AGENTS.md counts.
        self.assertNotIn("--baselines full", self.texts["ci.yml"])

    def test_the_netlist_gate_keeps_its_shape(self):
        text = self.texts["netlist-gate.yml"]
        self.assertEqual(sorted(triggers(text)), ["pull_request", "schedule", "workflow_dispatch"])
        body = code(text)
        # All 29 boards, and KiCad's own report of each beside the board.
        self.assertIn("boards: --demos", body)
        self.assertIn("boards: --boards bench/corpus/krt", body)
        self.assertRegex(body, r"tools/netlist_check\.py [^\n]*\.routed\.kicad_pcb --saved-drc")
        # One exact KLayout, and its cases fail there instead of a skip.
        self.assertRegex(body, r"klayout==\d+\.\d+\.\d+\b")
        self.assertIn('KR_REQUIRE_KLAYOUT: "1"', body)
        # Not a required check: AGENTS.md counts the jobs of ci.yml.
        self.assertNotIn("klayout", code(self.texts["ci.yml"]))

    def test_the_benchmark_runs_on_every_build_of_main_and_gates_nothing(self):
        text = self.texts["benchmark.yml"]
        self.assertEqual(sorted(triggers(text)), ["pull_request", "push", "workflow_dispatch"])
        self.assertRegex(code(text), r"push:\n\s+branches: \[main\]")
        self.assertEqual(pr_paths(text), [".github/workflows/benchmark.yml"])
        body = code(text)
        # One job per router, side by side (Lee, 2026-11-22): every router other_routers.py knows,
        # and hyperroute, in the matrix and in the order the table is joined in.
        sys.path.insert(0, os.path.join(ROOT, "tools"))
        import other_routers
        every = ["hyperroute"] + list(other_routers.ROUTERS)
        self.assertIn("router: [%s]" % ", ".join(every), body)
        self.assertIn("for r in %s; do" % " ".join(every), body)
        self.assertIn("fail-fast: false", body)
        self.assertIn('--only "${{ matrix.router }}"', body)   # the latest of each, never pinned
        self.assertNotIn("--releases", body)
        # One router failing to build is a line of the summary: update's exit code is not the step's.
        self.assertRegex(body, r"other_routers\.py update [^\n]*\\\n\s+\| tee update\.txt \|\| echo")
        self.assertIn(" --demos", body)
        # Two suites (Lee, 2026-11-23): KiCad's 8 demos, and the boards copied from KiCad Routing
        # Tools, a corpus in the repository. One job per router and suite; one table per suite.
        self.assertIn("suite: [demos, krt-boards]", body)
        self.assertIn(" --boards bench/corpus/krt", body)
        self.assertTrue(os.path.isfile(os.path.join(ROOT, "bench", "corpus", "krt", "corpus.json")))
        self.assertIn("for suite in demos krt-boards; do", body)
        self.assertIn("name: benchmark-${{ matrix.suite }}-${{ matrix.router }}${{ matrix.shard && format('--shard-{0}', matrix.shard) || '' }}", body)
        self.assertIn('rows_file="rows-${{ matrix.suite }}-${{ matrix.router }}${suffix}.json"', body)
        self.assertIn('"parts/benchmark-$suite-$r/rows-$suite-$r.json"', body)
        self.assertIn('parts/benchmark-"$suite"-"$r"--shard-*/rows-"$suite"-"$r"--shard-*.json', body)
        self.assertIn("--others ", body)
        self.assertIn("--route-timeout 1200", body)             # the cap of every comparison on record
        self.assertIn("bench.py --merge ", body)                # one table of all of them
        self.assertIn("needs: route", body)
        self.assertIn("GITHUB_STEP_SUMMARY", body)              # shown on the run's page
        self.assertNotIn("ci_regression.py", body)              # it gates nothing
        self.assertNotIn("bench_history.py", body)              # and files nothing
        self.assertRegex(body, r"timeout-minutes: \d+")
        # With more than one router bench.py writes each one's reports to OUT/<label>/.
        self.assertIn("bench-out/**/*.drc.json", body)
        self.assertIn("bench-out/**/*.route.json", body)
        # A run on main is never cut; a superseded pull-request run is.
        self.assertIn("cancel-in-progress: ${{ github.event_name == 'pull_request' }}", body)
        # Other people's unpinned code runs here: a read-only token, and none left on disk.
        self.assertRegex(body, r"(?m)^permissions:\n  contents: read\n")
        self.assertNotIn("write", re.sub(r"(?m)^\s*#.*$", "", body.split("jobs:")[0]))
        self.assertEqual(body.count("actions/checkout@"), body.count("persist-credentials: false"))
        self.assertNotIn("secrets.", body)
        self.assertNotIn("GITHUB_TOKEN", body)

    def test_benchmark_chart_only_publishes_the_table_jobs_artifact_on_main(self):
        body = code(self.texts["benchmark.yml"])
        readonly, publish = body.split("\n  publish:\n")
        self.assertIn("queue: ${{ github.event_name == 'pull_request' && 'single' || 'max' }}", readonly)
        self.assertNotIn("contents: write", readonly)
        self.assertNotIn("github.token", readonly)
        self.assertIn("python3 tools/benchmark_graph.py", readonly)
        self.assertIn("chart: ${{ steps.chart.outputs.artifact-id }}", readonly)
        self.assertIn("needs: table", publish)
        self.assertIn("github.event_name == 'push' && github.ref == 'refs/heads/main'", publish)
        self.assertIn("needs.table.result == 'success'", publish)
        self.assertIn("artifact-ids: ${{ needs.table.outputs.chart }}", publish)
        self.assertIn("contents: write", publish)
        self.assertNotIn("checkout@", publish)
        self.assertIn("ref=refs/heads/benchmark-results", publish)
        self.assertIn("git add -- summary.svg README.md", publish)
        self.assertIn('git push origin "HEAD:$ref"', publish)
        self.assertNotIn("--force", publish)

    def test_benchmark_shard_names_are_read_one_way_only(self):
        # Plan item 88. A shard's artefact was benchmark-<suite>-<router>-<shard>, and the table
        # job found a router's shards with benchmark-<suite>-<router>-*: the pattern of a router
        # "krt" also answered for the whole run of a router named "krt-fast". The delimiter is now
        # "--shard-", which no label, suite or shard can hold.
        import fnmatch
        text = self.texts["benchmark.yml"]
        body = code(text)
        delimiter = "--shard-"
        # Every place that writes or reads a shard's name uses the delimiter; the old form is gone.
        self.assertEqual(body.count("format('--shard-{0}', matrix.shard)"), 4)  # suffix, artefact, rows, runner
        self.assertNotIn("format('-{0}', matrix.shard)", body)
        for old in ('"$r"-*/', '"$r"-*)', '$r"-*)'):
            self.assertNotIn(old, body)
        self.assertEqual(body.count('"$r"--shard-*'), 3)  # the rows' folder and file, and update.txt
        self.assertIn('ufiles=(parts/benchmark-"$suite"-"$r"/update.txt parts/benchmark-"$suite"-"$r"--shard-*/update.txt)', body)
        self.assertIn('"parts/benchmark-$suite-$r"|"parts/benchmark-$suite-$r"--shard-*) r_skip=1 ;;', body)
        # No name that goes into an artefact holds two hyphens in a row.
        routers = re.search(r"(?m)^\s+router: \[([^\]]+)\]", body).group(1).split(", ")
        suites = re.search(r"(?m)^\s+suite: \[([^\]]+)\]", body).group(1).split(", ")
        shards = re.findall(r"(?m)^\s+shard:\s*(\S+)", body)
        self.assertIn("pcb-routing", routers)  # a label with a hyphen is in use today
        self.assertTrue(shards)
        for name in routers + suites + shards:
            self.assertNotIn("--", name)
            self.assertRegex(name, r"^[A-Za-z0-9][A-Za-z0-9_-]*$")

        def artefact(suite, router, shard=None, delimiter=delimiter):
            return "benchmark-%s-%s%s" % (suite, router, delimiter + shard if shard else "")

        def shard_pattern(suite, router, delimiter=delimiter):
            return "benchmark-%s-%s%s*" % (suite, router, delimiter)
        # A router whose label is another's plus a hyphen: each pattern finds its own shards only.
        labels = routers + ["krt-fast", "pcb"]
        produced = [artefact(s, r) for s in suites for r in labels] + \
                   [artefact(s, r, sh) for s in suites for r in labels for sh in shards]
        for suite in suites:
            for router in labels:
                found = fnmatch.filter(produced, shard_pattern(suite, router))
                self.assertEqual(sorted(found), sorted(artefact(suite, router, sh) for sh in shards), (suite, router))
        # The single hyphen it replaces did not: krt's pattern took krt-fast's run, pcb's took pcb-routing's.
        old = [artefact(s, r, delimiter="-") for s in suites for r in labels] + \
              [artefact(s, r, sh, delimiter="-") for s in suites for r in labels for sh in shards]
        self.assertIn("benchmark-demos-krt-fast", fnmatch.filter(old, shard_pattern("demos", "krt", "-")))
        self.assertIn("benchmark-demos-pcb-routing", fnmatch.filter(old, shard_pattern("demos", "pcb", "-")))

    def test_benchmark_tracemaker_demos_shards_cover_all_demos_and_guard_memory(self):
        body = code(self.texts["benchmark.yml"])
        sys.path.insert(0, os.path.join(ROOT, "tools"))
        import bench
        # Exclude the combined (tracemaker, demos) job and replace it with explicit shards.
        self.assertRegex(body, r"exclude:\n\s+- router: tracemaker\n\s+suite: demos\b")
        include_m = re.search(r"        include:\n((?:          [^\n]*\n|\s*\n)*)", body)
        self.assertIsNotNone(include_m, "benchmark.yml must define sharded matrix.include entries")
        entries = re.split(r"(?m)^          - ", include_m.group(1))[1:]
        shards = []
        seen_boards = []
        for entry in entries:
            router_m = re.search(r"(?m)^(?:          )?router:\s*(\S+)", entry)
            suite_m = re.search(r"(?m)^\s+suite:\s*(\S+)", entry)
            shard_m = re.search(r"(?m)^\s+shard:\s*(\S+)", entry)
            boards_m = re.search(r"(?m)^\s+boards:\s*(?:>-\s*\n((?:\s+/[^\n]+\n)+)|(/[^\n]+))", entry)
            self.assertIsNotNone(router_m)
            self.assertIsNotNone(suite_m)
            self.assertIsNotNone(shard_m)
            self.assertIsNotNone(boards_m, entry)
            if router_m.group(1) == "tracemaker" and suite_m.group(1) == "demos":
                shards.append(shard_m.group(1))
                raw_boards = boards_m.group(1) if boards_m.group(1) is not None else boards_m.group(2)
                seen_boards.extend(raw_boards.split())
        self.assertEqual(len(shards), len(set(shards)), "shard names must be distinct")
        self.assertGreaterEqual(len(shards), 2, "tracemaker demos must be split into shards")
        expected = [f"/usr/share/kicad/demos/{d}.kicad_pcb" for d in bench.DEMOS]
        self.assertEqual(len(seen_boards), len(set(seen_boards)), "no demo board may appear in two shards")
        self.assertEqual(sorted(seen_boards), sorted(expected), "shards must cover exactly bench.DEMOS")
        # video must be isolated in its own shard so an OOM on video never loses the other demos.
        video_entries = [e for e in entries if "/video/video.kicad_pcb" in e]
        self.assertEqual(len(video_entries), 1)
        self.assertEqual(re.findall(r"/usr/share/kicad/demos/\S+\.kicad_pcb", video_entries[0]),
                         ["/usr/share/kicad/demos/video/video.kicad_pcb"])
        # Cgroup memory cap keeps Runner.Worker alive when a router exhausts RAM on one board.
        self.assertIn("systemd-run --quiet --scope", body)
        self.assertIn('MemoryMax=${mem_max_mb}M', body)
        self.assertIn("OOMPolicy=continue", body)
        self.assertIn("setpriv --reuid=", body)
        self.assertIn("resources.txt", body)

    def test_no_workflow_uses_an_action_on_the_retired_node_20(self):
        # GitHub's warning of 2026-11: these majors and later run on Node 24.
        least = {"actions/upload-artifact": 7, "actions/download-artifact": 8, "actions/setup-python": 7,
                 "actions/checkout": 5, "actions/setup-java": 6, "actions/setup-node": 5}
        for name in sorted(os.listdir(WORKFLOWS)):
            text = read(os.path.join(WORKFLOWS, name))
            for action, major in re.findall(r"uses:\s*(actions/[\w-]+)@v(\d+)", code(text)):
                self.assertIn(action, least, "%s: %s has no recorded Node 24 major" % (name, action))
                self.assertGreaterEqual(int(major), least[action], "%s: %s@v%s" % (name, action, major))

    def test_the_repeat_record_workflow_keeps_its_shape(self):
        text = self.texts["repeat-record.yml"]
        self.assertEqual(sorted(triggers(text)), ["pull_request", "schedule", "workflow_dispatch"])
        body = code(text)
        self.assertIn("series: [pc, krt-boards]", body)
        self.assertIn("tools/bench_history.py repeat --series", body)
        self.assertNotIn("--allow-legacy", body)
        self.assertNotIn("repeat-record", code(self.texts["ci.yml"]))

    def test_the_weekly_gates_run_on_their_own_pull_requests_only(self):
        for name in ("planner-gate.yml", "incremental-gate.yml", "full-gate.yml", "netlist-gate.yml",
                     "repeat-record.yml"):
            paths = pr_paths(self.texts[name])
            self.assertTrue(paths, name)
            self.assertIn(".github/workflows/" + name, paths, name)

    def test_no_workflow_uses_the_ppa(self):
        for name in sorted(os.listdir(WORKFLOWS)):
            text = code(read(os.path.join(WORKFLOWS, name)))
            self.assertNotIn("add-apt-repository", text, name)
            self.assertNotIn("ppa:", text, name)
            self.assertIsNone(re.search(r"apt-get[^\n]*install[^\n]*\bkicad", text), name)


if __name__ == "__main__":
    unittest.main()
