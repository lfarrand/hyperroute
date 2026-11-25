# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the reader and the boundary between local and hosted dashboards."""

import io
import json
import subprocess
import sys
import tempfile
import unittest
from datetime import datetime, timedelta
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import dev_dashboard as dash
import publish_dashboard as cloud


class DashboardTest(unittest.TestCase):
    def test_graph_sources(self):
        plan = dash.plan_items((ROOT / "docs/PLAN.md").read_text(encoding="utf8"))
        steps = dash.roadmap_items(
            (ROOT / "docs/NEXT_50.html").read_text(encoding="utf8")
        )
        for rows in (plan, steps):
            ids = {x["id"] for x in rows}
            self.assertEqual(len(ids), len(rows))
            for r in rows:
                self.assertLessEqual(set(r["deps"] + r["after"]), ids - {r["id"]})
        self.assertTrue(any(x["after"] for x in steps))
        self.assertTrue(any(x["deps"] for x in plan))

    def test_refresh_keeps_last_observation_when_github_is_down(self):
        def endpoint(path):
            if path.startswith("pulls?"):
                return [
                    {
                        "number": 89,
                        "title": "Roadmap",
                        "draft": False,
                        "head": {"sha": "head", "ref": "docs/next-50-status"},
                        "updated_at": "today",
                    }
                ]
            if path.startswith("commits?"):
                return [
                    {
                        "sha": "main",
                        "commit": {"message": "merge", "committer": {"date": "today"}},
                    }
                ]
            if "/jobs?" in path:
                return {
                    "jobs": [
                        {
                            "name": "Tests",
                            "status": "completed",
                            "conclusion": "success",
                            "html_url": "https://github.com/example",
                        }
                    ]
                }
            return {
                "workflow_runs": [
                    {
                        "id": 1,
                        "run_attempt": 1,
                        "status": "completed",
                        "head_sha": "main",
                        "html_url": "https://github.com/example",
                        "updated_at": "today",
                    }
                ]
            }

        with (
            patch.object(dash, "api", side_effect=endpoint),
            patch.object(dash, "git", return_value="head"),
            patch.object(
                dash,
                "text_at",
                side_effect=lambda rev, path: (ROOT / path).read_text(encoding="utf8"),
            ),
            patch.object(dash, "inspect_code", return_value=None),
        ):
            cache = {}
            state = dash.snapshot({}, cache)
            self.assertEqual(state["errors"], [])
            self.assertEqual(state["plans"]["branch"], "docs/next-50-status")
            self.assertTrue(state["ci"]["current"])
            self.assertEqual(state["ci"]["jobs"][0]["status"], "success")
            with patch.object(dash, "api", side_effect=RuntimeError("offline")):
                stale = dash.snapshot(state, cache)
            self.assertEqual(stale["pulls"], state["pulls"])
            self.assertEqual(stale["observed"]["pulls"], state["observed"]["pulls"])
            self.assertTrue(any(e.startswith("pulls:") for e in stale["errors"]))

    def test_snapshot_is_safe_to_embed_and_updates_on_second_write(self):
        with tempfile.TemporaryDirectory() as path:
            dest = Path(path)
            dash.publish(dest, {"text": "</script>first"}, 120)
            dash.publish(dest, {"text": "</script>second"}, 120)
            page = (dest / "index.html").read_text(encoding="utf8")
            self.assertIn("second", page)
            self.assertNotIn("</script>second", page)
            self.assertNotIn('first"', page)

    def test_local_command_publishes_committed_code_and_recovers_last_snapshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp) / "repo"
            site = Path(tmp) / "site"
            repo.mkdir()
            with patch.object(dash, "ROOT", repo):
                dash.git("init", "--quiet")
                for name in ("docs/PLAN.md", "docs/NEXT_50.html"):
                    target = repo / name
                    target.parent.mkdir(exist_ok=True)
                    target.write_bytes((ROOT / name).read_bytes())
                source = repo / "src/router.cpp"
                source.parent.mkdir()
                source.write_text("int version = 1;\n", encoding="utf8")
                dash.git("add", "docs", "src")
                dash.git(
                    "-c",
                    "user.name=Test",
                    "-c",
                    "user.email=test@example.invalid",
                    "-c",
                    "commit.gpgSign=false",
                    "commit",
                    "--quiet",
                    "-m",
                    "Initial router",
                )
                source.write_text("private local edit\n", encoding="utf8")
                args = ["dev_dashboard.py", "--output", str(site), "--once"]
                with (
                    patch.object(sys, "argv", args),
                    patch.object(dash, "api", side_effect=RuntimeError("offline")),
                ):
                    dash.main()

                    def saved_state():
                        sidecar = (site / "state.js").read_text(encoding="utf8")
                        return json.loads(
                            sidecar.removeprefix(
                                "window.receiveHyperRoute("
                            ).removesuffix(");\n")
                        )

                    state = saved_state()
                    self.assertEqual(
                        state["plans"]["sha"], dash.git("rev-parse", "HEAD").strip()
                    )
                    self.assertEqual(state["local"]["code"]["path"], "src/router.cpp")
                    self.assertIn("+int version = 1;", state["local"]["code"]["lines"])
                    self.assertNotIn(
                        "private local edit",
                        (site / "index.html").read_text(encoding="utf8"),
                    )
                    self.assertEqual(
                        datetime.fromisoformat(state["checked"]).utcoffset(),
                        timedelta(0),
                    )
                    with patch.object(
                        dash, "text_at", side_effect=RuntimeError("plan unavailable")
                    ):
                        dash.main()
                    persisted = saved_state()
                    self.assertEqual(state["plans"], persisted["plans"])
                    self.assertIn("plans: plan unavailable", persisted["errors"])

    def test_rejects_unsafe_startup_before_reading_sources(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp, "repo").resolve()
            site = Path(tmp, "site")
            site.mkdir()
            page = site / "index.html"
            page.write_text("unrelated", encoding="utf8")
            for dest, interval, message in (
                (site, "29", "at least 30 seconds"),
                (repo / "site", "30", "outside the checkout"),
                (site, "30", "unrelated index.html"),
            ):
                with (
                    self.subTest(message=message),
                    patch.object(dash, "ROOT", repo),
                    patch.object(sys, "argv", ["dash", "--output", str(dest),
                                               "--interval", interval, "--once"]),
                    patch.object(sys, "stderr", new_callable=io.StringIO) as err,
                    patch.object(dash, "snapshot") as read,
                ):
                    with self.assertRaises(SystemExit) as exit_:
                        dash.main()
                    self.assertEqual(exit_.exception.code, 2)
                    self.assertIn(message, err.getvalue())
                    read.assert_not_called()
            self.assertEqual(page.read_text(encoding="utf8"), "unrelated")
            self.assertFalse(repo.exists())

    def test_running_publisher_excludes_peer_and_stops_until_restart(self):
        with tempfile.TemporaryDirectory() as tmp:
            site = Path(tmp)
            stop = site / "STOP"
            args = ["dash", "--output", tmp]
            state = {"checked": "first", "errors": []}

            def try_peer_and_stop(_seconds):
                # The first publisher holds the OS lock while it waits for a refresh.
                self.assertFalse(stop.exists(), "publisher ignored STOP")
                peer = subprocess.run(
                    [sys.executable, "-c",
                     "import dev_dashboard as d, errno, sys\n"
                     "d.snapshot = lambda *_: sys.exit('unexpected refresh')\n"
                     "try: d.main()\n"
                     "except OSError as e:\n"
                     "    if e.errno not in (errno.EACCES, errno.EAGAIN, "
                     "errno.EWOULDBLOCK): raise\n"
                     "    sys.exit(42)",
                     "--output", tmp, "--once"],
                    cwd=ROOT / "tools", capture_output=True, text=True, timeout=10,
                )
                self.assertEqual(peer.returncode, 42, peer.stderr)
                stop.touch()

            with (
                patch.object(sys, "argv", args),
                patch.object(dash, "snapshot", return_value=state) as read,
                # subprocess may also sleep while waiting for the peer on POSIX.
                # Replace only the publisher's reference to the time module.
                patch.object(dash, "time") as publisher_clock,
            ):
                publisher_clock.sleep.side_effect = try_peer_and_stop
                dash.main()
                publisher_clock.sleep.assert_called_once_with(1)
                read.assert_called_once_with({}, {})
                with patch.object(sys, "stderr", new_callable=io.StringIO) as err:
                    with self.assertRaises(SystemExit) as exit_:
                        dash.main()
                    self.assertEqual(exit_.exception.code, 2)
                    self.assertIn("Remove the STOP file", err.getvalue())
                read.assert_called_once()
                stop.unlink()
                with patch.object(sys, "argv", args + ["--once"]):
                    dash.main()
                self.assertEqual(read.call_args.args[0], dict(state, interval=120))

    def test_command_failure_and_remote_text_fallback(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(dash, "ROOT", Path(tmp)):
            with self.assertRaisesRegex(RuntimeError, r"could not read -c \(exit 7\)"):
                dash.command([sys.executable, "-c", "raise SystemExit(7)"])
        with (
            patch.object(dash, "git", side_effect=RuntimeError("missing revision")) as git,
            patch.object(dash, "command", return_value="remote text") as remote,
        ):
            self.assertEqual(dash.text_at("topic/one", "docs/PLAN.md"), "remote text")
            git.assert_called_once_with("show", "topic/one:docs/PLAN.md")
            remote.assert_called_once_with([
                "gh", "api", "-H", "Accept: application/vnd.github.raw+json",
                f"repos/{dash.REPO}/contents/docs/PLAN.md?ref=topic%2Fone",
            ])

    def test_public_output(self):
        row = {
            "id": 1,
            "title": "Route",
            "lane": "Engine",
            "deps": [],
            "after": [],
            "status": "open",
            "evidence": "private",
        }
        data = {
            "plans": {"sha": "abc", "branch": "main", "plan": [row], "roadmap": [row]},
            "repository": "org/repo",
            "local": {
                "head": "abc",
                "loc": 123,
                "files": 2,
                "branch": "private",
                "code": {"sha": "abc", "lines": ["private"]},
            },
            "ci": None,
            "pulls": [{"id": 12, "title": "private", "draft": True}],
            "checked": "now",
            "activity": [{"sha": "abc", "when": "today", "title": "private (#12)"}],
            "errors": [],
        }
        with (
            tempfile.TemporaryDirectory() as path,
            patch.object(cloud, "snapshot", return_value=data),
            patch.object(cloud, "git", return_value="abc"),
        ):
            out = Path(path)
            cloud.build(out, "a" * 24)
            page = (out / "assets" / ("a" * 24) / "index.html").read_text(
                encoding="utf8"
            )
            side = (out / "assets" / ("a" * 24) / "state.js").read_text(encoding="utf8")
            state = json.loads(side.split("(", 1)[1].strip()[:-2])
            self.assertTrue(state["hosted"])
            self.assertNotIn("private", json.dumps(state))
            self.assertIn("Merged PR #12", page)
            self.assertNotIn("/* INITIAL_DATA */", page)
            self.assertTrue((out / "assets" / "404.html").is_file())
            self.assertFalse((out / "assets" / "index.html").exists())
            with self.assertRaises(ValueError):
                cloud.build(out, "a" * 24)
            with self.assertRaises(ValueError):
                cloud.build(out, "../outside")
        with self.assertRaises(ValueError):
            cloud.hosted_data(dict(data, errors=["ci: inaccessible"]))


if __name__ == "__main__":
    unittest.main()
