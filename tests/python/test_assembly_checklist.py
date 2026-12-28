# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Set KR_ROUTER to hyperroute. Add KR_CHECKLIST_BROWSER=1 for offline Playwright Chromium."""
import contextlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import assembly_checklist as checklist


def board(reverse=False):
    footprints = []
    for i, ref in enumerate(("R1", "R2", "J1", "R3"), 1):
        layer = "B.Cu" if ref == "J1" else "F.Cu"
        value = "Socket" if ref == "J1" else "10k"
        uid = f"12345678-0123-4567-89ab-{i:012d}"
        footprints.append(f'''(footprint "Test:{value}" (layer "{layer}") (uuid "{uid}")
          (at {8*i} 10 0) (path "/{uid}")
          (property "Reference" "{ref}") (property "Value" "{value}")
          (property "MPN" "Part-{value}") (attr smd {"dnp" if i == 4 else "exclude_from_pos_files"})
          (variant (name "Empty") (dnp yes))
          (pad "1" smd rect (at -1 0) (size 1 1) (layers "{layer}"))
          (pad "2" smd rect (at 1 0) (size 1 1) (layers "{layer}")))''')
    if reverse:
        footprints.reverse()
    return f'''(kicad_pcb (version 20241229) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (variants (variant (name "Other")) (variant (name "Empty")))
      (gr_rect (start 0 0) (end 40 20) (layer "Edge.Cuts"))
      {" ".join(footprints)})'''


def pad_revisions():
    # A back-side connector as saved by KiCad 10.0.9. Its first pad has an absolute angle of zero.
    base = board().replace("24 10 0", "24 10 90").replace(
        '(pad "1" smd rect (at -1 0) (size 1 1) (layers "B.Cu"))',
        '(pad "1" smd roundrect (at -1 0) (size 1.6 0.5) (layers "B.Cu") (roundrect_rratio 0.1))')
    return base, {
        "angle": base.replace("roundrect (at -1 0)", "roundrect (at -1 0 90)"),
        "radius": base.replace("roundrect_rratio 0.1", "roundrect_rratio 0.4"),
        "layer": base.replace('(layers "B.Cu")', '(layers "F.Cu")', 1),
    }


def payload(page):
    return json.loads(re.search(r"const data = (.*);", page).group(1))


@unittest.skipUnless(os.environ.get("KR_ROUTER"), "Set KR_ROUTER to the router executable")
class Checklist(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        root = Path(work.name)
        self.pcb = root / "test.kicad_pcb"
        self.pcb.with_suffix(".kicad_pro").write_text("{}")
        self.audit = root / "audit.json"
        self.page = root / "assembly.html"

    def export(self, source, variant="", design="Unit"):
        self.pcb.write_bytes(source.encode())
        flags = ["--assembly-variant", variant] if variant else ["--assembly-list"]
        subprocess.run([os.environ["KR_ROUTER"], "--pcb-in", self.pcb, *flags,
                        "--audit-json", self.audit], check=True, stdout=subprocess.PIPE)
        checklist.main(["--pcb", str(self.pcb), "--audit-json", str(self.audit), "--out", str(self.page),
                        "--design", design, "--copy", "01", "--copy", "02"])
        self.assertEqual(self.pcb.read_bytes(), source.encode())
        return self.page.read_text(encoding="utf-8")

    def test_only_changed_marks_expire(self):
        def marks(source):
            return {p["reference"]: p["mark"] for p in payload(self.export(source))["parts"]}

        original = marks(board())
        self.assertEqual(set(original), {"J1", "R1", "R2"})
        self.assertEqual(len(set(original.values())), 3)
        for before, after in [("24 10 0", "24 10 90"), ('(layer "B.Cu")', '(layer "F.Cu")'),
                              ("Part-Socket", "Part-X"), ("Test:Socket", "Test:X"),
                              ('"Value" "Socket"', '"Value" "Y"'), ("24 10 0", "25 10 0")]:
            with self.subTest(change=after):
                revised = marks(board().replace(before, after))
                self.assertEqual([r for r in revised if revised[r] != original[r]], ["J1"])

    def test_export_and_rejected_inputs(self):
        page = self.export(board().replace("Part-Socket", "</script><script>"))
        data = payload(page)
        self.assertEqual(data["omitted"], 1)
        self.assertEqual(data["parts"][0]["side"], "Back")
        self.assertEqual(page.count("</script>"), 1)
        self.assertEqual(page.count('class="pin"'), 3)
        self.assertNotIn(str(self.pcb.parent), page)
        self.assertNotRegex(page, r"https?://")
        raw, report = self.pcb.read_bytes(), json.loads(self.audit.read_bytes())
        audit = report["assembly_variant"]
        with self.assertRaisesRegex(ValueError, "differ"):
            checklist.render(raw + b" ", report, "Unit", ["01"])
        with self.assertRaisesRegex(ValueError, "distinct"):
            checklist.render(raw, report, "Unit", ["01", "01"])
        template = self.page.with_name("template.html")
        template.write_bytes(checklist.TEMPLATE.read_bytes())
        for target in (self.pcb, self.audit, template):
            with mock.patch.object(checklist, "TEMPLATE", template), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit):
                    checklist.main(["--pcb", str(self.pcb), "--audit-json", str(self.audit), "--out", str(target),
                                    "--design", "Unit", "--copy", "01"])
        self.assertEqual(raw, self.pcb.read_bytes())
        rows = audit["parts"]
        rows.reverse()
        self.assertEqual(checklist.render(raw, report, "Unit", ["01", "02"]), page)
        rows[0]["fitted"] = rows[0]["dnp"]
        with self.assertRaisesRegex(ValueError, "fit decision"):
            checklist.render(raw, report, "Unit", ["01"])
        rows[0]["fitted"] = not rows[0]["dnp"]
        rows.append(rows[0])
        with self.assertRaisesRegex(ValueError, "duplicate"):
            checklist.render(raw, report, "Unit", ["01"])
        rows.pop()
        rows.pop()
        with self.assertRaisesRegex(ValueError, "identity"):
            checklist.render(raw, report, "Unit", ["01"])
        self.assertEqual(payload(self.export(board(), "Empty"))["parts"], [])

    def test_pad_changes_and_order(self):
        def marks(page):
            return {p["reference"]: p["mark"] for p in payload(page)["parts"]}

        base, revisions = pad_revisions()
        original = self.export(base)
        for change, source in revisions.items():
            with self.subTest(change=change):
                revised = marks(self.export(source))
                self.assertEqual([r for r, m in marks(original).items() if m != revised[r]], ["J1"])
        # The order of pads, layer tokens and footprints does not identify a part.
        multi = board().replace('(layers "B.Cu")', '(layers "B.Cu" "F.Cu")')
        swapped = board(reverse=True).replace('(layers "B.Cu")', '(layers "F.Cu" "B.Cu")')
        first = '(pad "1" smd rect (at -1 0) (size 1 1) (layers "F.Cu" "B.Cu"))'
        second = '(pad "2" smd rect (at 1 0) (size 1 1) (layers "F.Cu" "B.Cu"))'
        self.assertIn(first + "\n          " + second, swapped)
        swapped = swapped.replace(first + "\n          " + second, second + " " + first)
        self.assertEqual(marks(self.export(multi)), marks(self.export(swapped)))

    def test_pin_names_and_variant_override(self):
        alternate = '(variant (name "Other") (field (name "MPN") (value "Alternate")))'
        source = board().replace('(property "MPN" "Part-Socket")', alternate)
        page = self.export(source.replace('(pad "1"', '(pad "A1"'), "Other")
        self.assertEqual(payload(page)["parts"][0]["mpn"], "Alternate")
        self.assertEqual(payload(page)["parts"][0]["pin"], "A1")
        self.assertEqual(page.count('class="pin"'), 3)
        page = self.export(source.replace('(pad "1"', '(pad "3"'))
        self.assertNotIn('class="pin"', page)

    @unittest.skipUnless(os.environ.get("KR_CHECKLIST_BROWSER"), "Set KR_CHECKLIST_BROWSER for Chromium")
    def test_offline_pad_changes(self):
        from playwright.sync_api import sync_playwright

        base, revisions = pad_revisions()
        with sync_playwright() as driver:
            browser = driver.chromium.launch(executable_path=os.environ.get("KR_CHROMIUM"))
            tab = browser.new_page(offline=True)
            tab.set_default_timeout(4000)
            copy = tab.locator("#copy")
            boxes = [tab.get_by_label("Installed " + ref) for ref in ("J1", "R1", "R2")]
            for change, source in revisions.items():
                with self.subTest(change=change):
                    self.export(base, design=change)
                    tab.goto(self.page.as_uri())
                    copy.select_option("02")
                    boxes[2].check()
                    copy.select_option("01")
                    for box in boxes:
                        box.check()
                    pad = tab.locator("#fp2 rect[rx]:not(:first-child)")
                    self.assertIsNone(pad.get_attribute("transform"))
                    radius = float(pad.get_attribute("rx"))
                    with tab.expect_download() as download:
                        tab.locator("#save").click()
                    self.export(source, design=change)
                    tab.reload()
                    copy.select_option("01")
                    self.assertEqual([box.is_checked() for box in boxes], [False, True, True])
                    if change == "angle":
                        self.assertIn("rotate(-90 ", pad.get_attribute("transform"))
                    elif change == "radius":
                        self.assertAlmostEqual(float(pad.get_attribute("rx")), 4 * radius, delta=0.03)
                    else:
                        self.assertTrue(tab.locator("#fp2 .other-layer").is_visible())
                    boxes[1].uncheck()
                    boxes[2].uncheck()
                    tab.locator("#file").set_input_files(download.value.path())
                    tab.wait_for_selector("#notice:text('Backup open')")
                    self.assertEqual([box.is_checked() for box in boxes], [False, True, True])
                    copy.select_option("02")
                    self.assertEqual([box.is_checked() for box in boxes], [False, False, True])
            browser.close()

    @unittest.skipUnless(os.environ.get("KR_CHECKLIST_BROWSER"), "Set KR_CHECKLIST_BROWSER for Chromium")
    def test_offline(self):
        from playwright.sync_api import sync_playwright

        self.export(board())
        with sync_playwright() as driver:
            browser = driver.chromium.launch(executable_path=os.environ.get("KR_CHROMIUM"))
            tab = browser.new_page(offline=True)
            tab.set_default_timeout(4000)
            errors = []
            tab.on("pageerror", lambda error: errors.append(str(error)))
            tab.goto(self.page.as_uri())
            copy = tab.locator("#copy")
            box = lambda ref: tab.get_by_label("Installed " + ref)
            count = tab.locator("#count")
            self.assertTrue(box("R1").is_disabled())
            copy.select_option("01")
            tab.locator("#Front").click()
            tab.locator("#fp0").click()
            self.assertIn("R1", tab.locator("#selected").inner_text())
            box("R1").check()
            self.assertFalse(box("R2").is_checked())
            box("J1").check()
            self.assertTrue(tab.locator("#fp2.active .pin").is_visible())
            self.assertIn("scale(-1 1)", tab.locator("#board").get_attribute("transform"))
            tab.locator("#zoom").click()
            self.assertNotEqual(tab.locator("#view").get_attribute("viewBox"), "0 0 900 560")
            pin = tab.locator("#fp2 .pin").bounding_box()
            view = tab.locator("#view").bounding_box()
            self.assertTrue(view["x"] < pin["x"] < view["x"] + view["width"])
            tab.locator("#zoom").click()
            self.assertEqual(count.inner_text(), "2 of 3 installed · 1 omitted")
            with tab.expect_download() as download:
                tab.locator("#save").click()
            backup = download.value.path()
            copy.select_option("02")
            self.assertTrue(count.inner_text().startswith("0 of 3"))
            tab.locator("#file").set_input_files(backup)
            tab.wait_for_selector("#notice:text('Cannot restore')")
            self.assertTrue(count.inner_text().startswith("0 of 3"))
            box("R2").check()
            tab.reload()
            copy.select_option("02")
            self.assertTrue(box("R2").is_checked())
            self.assertTrue(count.inner_text().startswith("1 of 3"))
            copy.select_option("01")
            self.assertTrue(count.inner_text().startswith("2 of 3"))
            for variant, design in [("Other", "Unit"), ("", "Separate")]:
                self.export(board(), variant, design)
                tab.reload()
                copy.select_option("01")
                self.assertTrue(count.inner_text().startswith("0 of 3"))
            self.export(board().replace("24 10 0", "24 10 90"))
            tab.reload()
            copy.select_option("01")
            self.assertTrue(box("R1").is_checked())
            self.assertFalse(box("J1").is_checked())
            box("R1").uncheck()
            tab.locator("#file").set_input_files(backup)
            tab.wait_for_selector("#notice:text('Backup open')")
            self.assertTrue(box("R1").is_checked())
            self.assertFalse(box("J1").is_checked())
            copy.select_option("02")
            self.assertTrue(box("R2").is_checked())
            self.export(board(), "Empty")
            tab.reload()
            copy.select_option("01")
            tab.locator("#Back").click()
            self.assertEqual(count.inner_text(), "0 of 0 installed · 4 omitted")
            self.assertEqual(tab.get_by_role("checkbox").count(), 0)
            self.assertTrue(tab.locator("#zoom").is_disabled())
            self.assertIn("No parts", tab.locator("#selected").inner_text())
            self.export(board())
            tab.add_init_script("""Object.defineProperty(window, 'localStorage', {
                get() { throw Error('Storage disabled'); }
            });""")
            tab.reload()
            copy.select_option("01")
            self.assertIn("Storage disabled", tab.locator("#notice").inner_text())
            box("J1").check()
            self.assertIn("Use Save JSON", tab.locator("#notice").inner_text())
            copy.select_option("02")
            self.assertFalse(box("J1").is_checked())
            copy.select_option("01")
            self.assertTrue(box("J1").is_checked())
            self.assertEqual(errors, [])
            browser.close()


if __name__ == "__main__":
    unittest.main()
