# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 458. Set KR_CHECKLIST_BROWSER=1 to run the offline Chromium checks."""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import cable_assembly as assembly
import cable_check


def manifest(*pairs):
    modules = {part: {pin: {"role": "supply", "rail": "V"} for pin in "123"} for part in "AB"}
    return dict(rails={"V": 5}, modules=modules,
                wires={f"W{i:02}": {"from": a, "to": b} for i, (a, b) in enumerate(pairs)})


CROSS = (("A.1", "B.2"), ("A.2", "B.1"))
BRANCH = (*CROSS, ("A.1", "B.3"))
BLOCKED = (("B.3", "B.2"), ("B.2", "B.3"), ("B.1", "A.3"), ("B.3", "A.3"),
           ("A.2", "A.3"), ("A.1", "B.1"), ("A.3", "B.1"), ("B.1", "B.3"),
           ("A.2", "B.1"), ("A.1", "B.2"), ("A.2", "A.1"), ("A.3", "B.3"), ("A.2", "B.2"))


def reload_checklist(tab):
    tab.reload()
    tab.locator("#step:not(:empty)").wait_for()


class Assembly(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.page = self.root / "unit.html"
        self.source = self.root / "manifest.json"
        self.steps = self.root / "steps.json"

    def diagram(self, data, steps=None):
        report = cable_check.check(data, self.root, None)
        return assembly.diagram(report, "Unit", "A", steps)

    def export(self, data, steps=None, revision="A", expected=0, out=None):
        self.source.write_text(json.dumps(data))
        args = [str(self.source), "--out", str(out or self.page), "--design", "Unit", "--revision", revision,
                "--router", os.environ.get("KR_ROUTER", "hyperroute")]
        if steps is not None:
            self.steps.write_text(json.dumps(steps))
            args.extend(["--steps", str(self.steps)])
        stdout, stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            self.assertEqual(assembly.main(args), expected, stderr.getvalue())
        if expected == 2:
            return stderr.getvalue()
        self.assertEqual(stdout.getvalue().strip(), "incomplete" if expected else "complete")
        return self.page.read_bytes()

    def test_board_audit_and_removed_connector(self):
        if not os.environ.get("KR_ROUTER"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER for the assembly check.")
            self.skipTest("Set KR_ROUTER for the assembly check.")
        from test_cable_check import BOARD

        pcb = self.root / "unit.kicad_pcb"
        pcb.write_text(BOARD)
        pcb.with_suffix(".kicad_pro").write_text('{"schematic":{"variants":[{"name":"omit"}]}}')
        data = manifest(("board.J1.1", "A.1"))
        board = dict(pcb=pcb.name, variant="", connectors={"J1": {"1": {"role": "passive"}}})
        data["boards"] = {"board": board}
        page = self.export(data)
        self.assertIn(b"board.J1.1", page)
        self.assertIn(b"3V3", page)
        self.assertEqual(self.export(data), page)
        board["variant"] = "omit"
        self.assertIn("cable faults", self.export(data, expected=2))
        self.assertEqual(pcb.read_text(), BOARD)

    def test_exact_crossing_and_late_joint(self):
        data = self.diagram(manifest(*CROSS))
        a, b = data["rows"]
        self.assertFalse(a["dots"] or b["dots"])  # Even though both use V.
        point, = set(a["path"]) & set(b["path"])
        axes = set()
        for row in (a, b):
            path = row["path"]
            self.assertEqual(len(path), len(set(path)))
            for p, q in zip(path, path[1:]):
                self.assertEqual(abs(p[0]-q[0]) + abs(p[1]-q[1]), 1)
            i = path.index(point)
            axes.add(tuple(abs(u-v) for u, v in zip(path[i-1], path[i+1])))
        self.assertEqual(axes, {(2, 0), (0, 2)})
        self.assertEqual(a["path"][:3], [(0, 4), (1, 4), (2, 4)])
        self.assertEqual(a["path"][-1], (data["span"], 7))
        data = self.diagram(manifest(*BRANCH), [["W00", "W01"], ["W02"]])
        first, second, branch = data["rows"]
        self.assertEqual([r["step"] for r in data["rows"]], [1, 1, 2])
        self.assertEqual(branch["path"][:3], first["path"][:3])
        self.assertFalse(first["dots"] or second["dots"])
        self.assertEqual(branch["dots"], [(2, 4)])

    def test_costs_blocked_exit_and_corner(self):
        path = assembly._path
        self.assertFalse(path((0, 0), (2, 0), (3, 1), set(), {(0, 0): assembly.VERTICAL}))
        self.assertFalse(path((0, 0), (2, 0), (3, 2), {(1, 0), (0, 1)}, {}))
        self.assertFalse(path((0, 0), (2, 0), (3, 1), set(), {(1, 0): 0}))
        self.assertFalse(path((0, 0), (2, 0), (3, 1), set(), {(1, 0): assembly.HORIZONTAL}))
        # Four bends cost more than one crossing. Changing only its price reroutes the wire.
        args = ((0, 1), (6, 1), (7, 3), {(0, 0), (0, 2), (6, 0), (6, 2)}, {(3, 1): assembly.VERTICAL})
        self.assertIn((3, 1), path(*args))
        with mock.patch.object(assembly, "CROSS", 30):
            self.assertNotIn((3, 1), path(*args))

    def test_retry_and_incomplete(self):
        data = manifest(("A.3", "B.2"), ("A.1", "A.3"), ("A.2", "B.2"),
                        ("A.1", "B.1"), ("B.2", "B.3"), ("A.3", "A.2"))
        with mock.patch.object(assembly, "PASSES", 1):
            self.assertFalse(self.diagram(data)["rows"][2]["path"])
        self.assertEqual(self.diagram(data)["status"], "complete")
        with mock.patch.object(assembly, "_path", wraps=assembly._path) as route:
            result = self.diagram(manifest(*BLOCKED))
        self.assertEqual(route.call_count, 3 * len(BLOCKED))
        missing = [row for row in result["rows"] if not row["path"]]
        self.assertEqual([row["name"] for row in missing], ["W09"])
        self.assertEqual(missing[0]["ends"], ["A.1", "B.2"])
        self.assertFalse(missing[0]["dots"])
        self.export(manifest(*BLOCKED), expected=1)

    def test_reject_faults_and_bad_order(self):
        for steps in ([], [[]], [["W00"]], [["W00", "W00"]], [["W00", 1]], {"W00": 1}):
            self.assertIn("each wire once", self.export(manifest(*CROSS), steps, expected=2))
        data = manifest(*CROSS)
        data["modules"]["A"]["1"] = {"role": "ground"}
        self.assertIn("cable faults", self.export(data, expected=2))
        del data["modules"]["A"]["1"]
        self.assertIn("cable faults", self.export(data, expected=2))
        self.assertIn("revision", self.export(manifest(), revision=" ", expected=2))
        self.assertIn("separate", self.export(manifest(), out=self.source, expected=2))
        self.assertIn("separate", self.export(manifest(), out=assembly.TEMPLATE, expected=2))

    def test_sorted_export_and_pin_identity(self):
        data = manifest(*BRANCH)
        data["wires"]["</script>"] = data["wires"].pop("W00")
        page = self.export(data)
        self.assertEqual(page.count(b"</script>"), 1)
        self.assertNotIn(str(self.root).encode(), page)
        data["wires"] = dict(reversed(list(data["wires"].items())))
        data["modules"] = dict(reversed(list(data["modules"].items())))
        self.assertEqual(self.export(data), page)
        before = self.diagram(data)
        data["modules"]["A"]["1"]["min_v"] = 1
        after = self.diagram(data)
        self.assertEqual(before["key"], after["key"])
        self.assertEqual([a["name"] for a, b in zip(before["rows"], after["rows"])
                          if a["mark"] != b["mark"]], ["</script>", "W02"])

    @unittest.skipUnless(os.environ.get("KR_CHECKLIST_BROWSER"), "Set KR_CHECKLIST_BROWSER for Playwright")
    def test_two_tabs_and_unavailable_storage(self):
        from playwright.sync_api import sync_playwright

        data = manifest(*BRANCH, ("A.3", "B.3"))
        order = [list(data["wires"])]
        self.export(data, order)

        def values(page):
            return [box.is_checked() for box in page.locator("input").all()]

        with sync_playwright() as driver:
            context = driver.chromium.launch_persistent_context(
                self.root / "profile", offline=True, executable_path=os.environ.get("KR_CHROMIUM"))
            context.set_default_timeout(4000)
            a, b = context.new_page(), context.new_page()
            a.goto(self.page.as_uri())
            a.locator("#step:not(:empty)").wait_for()
            for box in a.locator("input").all():
                box.check()
            b.goto(self.page.as_uri())
            b.locator("#step:not(:empty)").wait_for()
            reload_checklist(a)
            self.assertEqual(values(a), [True]*4)
            self.assertEqual(values(b), [True]*4)
            a.get_by_label("W00").uncheck()
            b.get_by_label("W03").uncheck()
            for tab in (a, b):
                reload_checklist(tab)
                self.assertEqual(values(tab), [False, True, True, False])

            for box in a.locator("input").all():
                box.check()
            data["modules"]["A"]["1"]["min_v"] = 1
            self.export(data, order)
            reload_checklist(b)
            self.assertEqual(values(b), [False, True, False, True])
            a.get_by_label("W03").uncheck()
            del data["modules"]["A"]["1"]["min_v"]
            self.export(data, order)
            reload_checklist(b)
            self.assertEqual(values(b), [False, True, False, False])
            # An old snapshot must stay invalid even after the pins revert.
            self.assertTrue(a.get_by_label("W00").is_disabled())
            self.assertTrue(a.get_by_label("W02").is_disabled())
            self.assertFalse(a.get_by_label("W03").is_disabled())

            self.export(data, order, revision="B")
            reload_checklist(b)
            self.assertEqual(values(b), [False]*4)
            b.get_by_label("W03").check()
            self.export(data, order)
            reload_checklist(a)
            self.assertEqual(values(a), [False, True, False, False])

            b.add_init_script("""Object.defineProperty(window, 'localStorage', {
                get() { throw new Error('Storage unavailable'); }
            });""")
            reload_checklist(b)
            self.assertIn("Storage unavailable", b.locator("#storage").inner_text())
            self.assertEqual(values(b), [False]*4)
            b.get_by_label("W00").check()
            self.assertEqual(values(b), [True, False, False, False])
            reload_checklist(a)
            self.assertEqual(values(a), [False, True, False, False])
            context.close()

    @unittest.skipUnless(os.environ.get("KR_CHECKLIST_BROWSER"), "Set KR_CHECKLIST_BROWSER for Playwright")
    def test_offline_page(self):
        from playwright.sync_api import sync_playwright

        with sync_playwright() as driver:
            context = driver.chromium.launch_persistent_context(
                self.root / "profile", offline=True, executable_path=os.environ.get("KR_CHROMIUM"))
            tab = context.new_page()
            tab.set_default_timeout(4000)
            errors = []
            tab.on("pageerror", lambda e: errors.append(str(e)))
            tab.on("request", lambda r: errors.append(r.url) if not r.url.startswith("file:") else None)
            self.export(manifest())
            tab.goto(self.page.as_uri())
            tab.locator("#step:not(:empty)").wait_for()
            self.assertEqual(tab.locator("#step").inner_text(), "No wires")
            self.assertTrue(tab.locator("#next").is_disabled())
            data = manifest(*BRANCH)
            order = [["W00", "W01"], ["W02"]]
            self.export(data, order)
            reload_checklist(tab)
            rows = tab.locator(".row:visible")
            self.assertEqual(rows.count(), 2)
            self.assertEqual(tab.locator(".join:visible").count(), 0)
            self.assertEqual(tab.locator(".gap:visible").count(), 2)
            self.assertEqual(tab.locator(".rail").first.text_content(), "V · 5 V")
            for row, pair in zip(rows.all(), CROSS):
                self.assertEqual(row.locator("a").all_inner_texts(), list(pair))
                for link in row.locator("a").all():
                    link.click()
                    self.assertEqual(tab.locator(".pin:focus").get_attribute("aria-label"), link.inner_text())
                    self.assertEqual(tab.locator(".pin.active").count(), 2)
            tab.get_by_role("button", name="A", exact=True).click()
            self.assertEqual(tab.locator(".part.selected").get_attribute("aria-label"), "A")
            self.assertEqual(tab.locator(".wire.selected:visible").count(), 2)
            tab.locator("#clear").click()
            self.assertEqual(tab.locator(".part.selected").count(), 0)
            tab.locator("#next").click()
            self.assertEqual(tab.locator(".join:visible").count(), 1)
            self.assertEqual(rows.count(), 3)
            self.assertTrue(tab.locator("#next").is_disabled())
            boxes = tab.locator("input")
            for box in boxes.all():
                box.check()
            tab.locator("#back").click()
            self.assertEqual(tab.locator(".join:visible").count(), 0)
            reload_checklist(tab)
            tab.locator("#next").click()
            self.assertEqual([b.is_checked() for b in boxes.all()], [True]*3)
            data["wires"]["W02"]["to"] = "A.3"
            self.export(data, order)
            reload_checklist(tab)
            tab.locator("#next").click()
            self.assertEqual([b.is_checked() for b in boxes.all()], [True, True, False])
            self.export(manifest(*BRANCH), order)
            reload_checklist(tab)
            self.assertFalse(boxes.last.is_checked())  # No resurrection on revert.
            data["modules"]["A"]["1"]["min_v"] = 1
            self.export(data, order)
            reload_checklist(tab)
            self.assertEqual([b.is_checked() for b in boxes.all()], [False, True, False])
            self.export(data, order, revision="B")
            reload_checklist(tab)
            self.assertFalse(any(b.is_checked() for b in boxes.all()))
            self.export(manifest(*BLOCKED), [[f"W{i:02}" for i in range(len(BLOCKED))]], expected=1)
            reload_checklist(tab)
            self.assertIn("Incomplete", tab.locator("#warning").inner_text())
            self.assertTrue(tab.get_by_label("W09").is_disabled())
            self.assertEqual(rows.nth(9).locator("a").all_inner_texts(), list(BLOCKED[9]))
            self.assertEqual(errors, [])
            context.close()


if __name__ == "__main__":
    unittest.main()
