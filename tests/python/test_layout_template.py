#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests of the layout templates (plan item 388). Each datasheet here is synthetic. No test uses the network."""

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
import copy
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import layout_template as lt  # noqa: E402
import part_data_fetch as pdf  # noqa: E402

BUCK_PINS = """3 Pin Functions
NAME    NO.    TYPE    DESCRIPTION
GND    1    P    Ground
SW    2    O    Switch node
VIN    3    I    Input supply
FB    4    I    Feedback
EN    5    I    Enable
BOOT    6    O    Connect a 0.1 uF capacitor between BOOT and SW pins.
(1) Notes"""
BUCK_LAYOUT = """8.1 Layout Guidelines
\\225 Place the input capacitor within 2 mm of the VIN and GND pins.
\\225 Keep the SW trace short and wide.
\\225 The inductor should be placed close to the SW pin.
\\225 Place the output capacitor close to the inductor.
\\225 A separate VOUT path should be connected to the upper feedback resistor.
\\225 Keep the feedback resistors close to the FB pin and away from the inductor.
\\225 Use 6 thermal vias with 0.3 mm drill and a pitch of 1.2 mm around the device.
9 Mechanical Data
The output capacitor text here is not part of the layout section."""


def buck_doc(*extra: str) -> dict:
    return {"title": "ZX100 synthetic", "pages": [{"text": t.replace("\\225", "\u2022")} for t in
                                                ("ZX100 step-down converter", BUCK_PINS, BUCK_LAYOUT, *extra)]}


def build(document: dict, mpn: str = "ZX100ABC", codes=()) -> dict:
    return lt.build_template(document, mpn, codes, {"file": "ZX100.pdf", "provider": "local_pdf", "revision": "",
                                                   "sha256": "0" * 64, "source_url": ""})


class Rules(unittest.TestCase):
    def test_buck_converter(self) -> None:
        t = build(buck_doc())
        self.assertEqual(t["device_kind"], "switching_regulator")
        self.assertEqual([(p["number"], p["function"]) for p in t["pins"]],
                         [("1", "ground"), ("2", "switch"), ("3", "supply_in"), ("4", "feedback"), ("5", "enable"), ("6", "boot")])
        parts = {p["id"]: p for p in t["parts"]}
        self.assertEqual(set(parts), {"input_capacitor", "inductor", "output_capacitor", "boot_capacitor",
                                      "feedback_top", "feedback_bottom"})
        cap = parts["input_capacitor"]
        self.assertEqual((cap["max_distance_mm"], cap["near_pins"]), (2.0, ["1", "3"]))
        self.assertEqual([x["node"] for x in cap["terminals"]], ["VIN", "GND"])
        self.assertEqual(cap["citations"][0]["page"], 3)
        self.assertEqual(cap["citations"][0]["section"], "8.1 Layout Guidelines")
        self.assertIn("within 2 mm", cap["citations"][0]["text"])
        self.assertEqual(parts["boot_capacitor"]["citations"][0]["page"], 2)
        self.assertEqual(parts["feedback_top"]["near_pins"], ["4"])
        for part in t["parts"]:  # The source gives no position. Nothing invents one.
            self.assertIsNone(part["position_mm"])
            self.assertIn(f"parts.{part['id']}.position_mm", t["unknown"])
        self.assertNotIn("parts.input_capacitor.max_distance_mm", t["unknown"])
        copper = {(c["type"], c.get("style"), c.get("node")): c for c in t["copper"]}
        self.assertIn(("path", "short_wide", "SW"), copper)
        index = t["copper"].index(copper[("path", "short_wide", "SW")])
        self.assertIn(f"copper[{index}].width_mm", t["unknown"])
        self.assertIn(("path", "kelvin", "VOUT"), copper)
        self.assertEqual(copper[("separation", None, "FB")]["from_node"], "SW")
        vias = copper[("thermal_vias", None, "GND")]
        self.assertEqual((vias["count"], vias["drill_mm"], vias["pitch_mm"], vias["where"]), (6, 0.3, 1.2, "around"))

    def test_text_after_the_section_is_not_used(self) -> None:
        sentences, _ = lt.layout_sentences([p["text"] for p in buck_doc()["pages"]])
        self.assertTrue(sentences)
        self.assertFalse(any("not part of" in s.text for s in sentences))
        self.assertEqual({s.page for s in sentences}, {3})

    def test_target_of_a_rule_is_not_its_subject(self) -> None:
        doc = buck_doc()
        doc["pages"][2]["text"] = "8.1 Layout Guidelines\nThe FB trace should connect close to the output capacitor."
        self.assertNotIn("output_capacitor", {p["id"] for p in build(doc)["parts"]})

    def test_shared_pin_table_uses_only_a_named_package(self) -> None:
        doc = buck_doc()
        doc["pages"][1]["text"] = "ABC Package\n6-Pin QFN\nDEF Package\n6-Pin SON\n" + BUCK_PINS
        self.assertEqual(build(doc, codes=["ABC", "QFN"])["package"], "ABC")
        self.assertEqual(build(doc, codes=["ABC", "DEF"])["package"], "")
        self.assertEqual(build(doc, codes=["XYZ"])["package"], "")

    def test_package_columns(self) -> None:
        pins = ("NAME    AAA    BBB    TYPE    DESCRIPTION\nEN    3    4    I    Enable\nGND    2    3    P    Ground\n"
                "IN    1    6    I    Input\nNC    \u2014    2, 5    \u2014    None\nOUT    5    1    O    Output\n"
                "Thermal pad    \u2014    Pad    \u2014    Connect to ground")
        layout = "7 Layout\nPlace input and output capacitors as close as possible to the device."
        doc = {"title": "", "pages": [{"text": pins}, {"text": layout}]}
        b = build(doc, codes=["BBB"])
        self.assertEqual(b["package"], "BBB")
        self.assertEqual([p["number"] for p in b["pins"]], ["1", "2", "3", "4", "5", "6", "EP"])
        self.assertEqual({p["id"] for p in b["parts"]}, {"input_capacitor", "output_capacitor"})
        a = build(doc, codes=["AAA"])
        self.assertEqual([p["number"] for p in a["pins"]], ["1", "2", "3", "5"])
        with self.assertRaisesRegex(lt.TemplateError, "does not select one"):
            build(doc, codes=["AAA", "BBB"])
        with self.assertRaisesRegex(lt.TemplateError, "does not select one"):
            build(doc)

    def test_oscillator_and_amplifier(self) -> None:
        osc = {"title": "", "pages": [{"text": "NAME    NO.\nXIN    1\nXOUT    2\nGND    3\nVDD    4"},
                                      {"text": "5 PCB Layout\nPlace the crystal close to the XIN and XOUT pins.\n\n"
                                               "- Put the load capacitors near the crystal."}]}
        t = build(osc)
        self.assertEqual(t["device_kind"], "oscillator")
        self.assertEqual({p["id"] for p in t["parts"]}, {"crystal", "load_capacitor_in", "load_capacitor_out"})
        amp = {"title": "", "pages": [{"text": "NAME    NO.\nOUT    1\nIN-    2\nIN+    3\nV+    5\nGND    4"},
                                      {"text": "Layout Guidelines\nPlace the bypass capacitor close to the V+ pin.\n"
                                               "- Keep the feedback resistor close to the IN- pin."}]}
        t = build(amp)
        self.assertEqual(t["device_kind"], "amplifier")
        self.assertEqual({p["id"]: [x["node"] for x in p["terminals"]] for p in t["parts"]},
                         {"supply_capacitor": ["V+", "GND"], "feedback_resistor": ["OUT", "IN-"]})

    def test_figure_labels(self) -> None:
        labels = [[53, 109, "1"], [54, 88, "2"], [54, 65, "3 4"], [155, 109, "6"], [155, 88, "5"], [193, 89, "C"],
                  [197, 88, "IN"], [6, 89, "C"], [10, 88, "OUT"], [137, 47, "EN"], [4, 124, "VOUT"]]
        doc = {"title": "", "pages": [
            {"text": "NAME    NO.\nOUT    1\nNC    2, 5\nGND    3\nEN    4\nIN    6"},
            {"text": "7 Layout\nPlace the input capacitor close to the device.\nFigure 7-8. Layout Example",
             "figures": [{"x": 100, "y": 200, "labels": labels}], "placed_text": [[190, 104, "Figure 7-8."]]}]}
        t = build(doc)
        self.assertEqual(t["figure"]["figure"], "Figure 7-8")
        parts = {p["id"]: p for p in t["parts"]}
        self.assertEqual(parts["input_capacitor"]["figure_xy"], [193.0, 89.0])
        self.assertEqual(parts["output_capacitor"]["figure_xy"], [6.0, 89.0])  # Only the figure names it.
        self.assertIn("label COUT", parts["output_capacitor"]["citations"][0]["text"])
        placed = {p["number"]: p["figure_xy"] for p in t["pins"] if "figure_xy" in p}
        self.assertEqual(set(placed), {"1", "2", "3", "5", "6"})  # Numbers win over the net labels.
        doc["pages"][1]["figures"][0]["y"] = 50  # The drawing is below its caption.
        self.assertIsNone(build(doc)["figure"])

    def test_two_figures_need_a_package(self) -> None:
        figures = [{"labels": [1], "text": "Layout for the DRV Package"}, {"labels": [1], "text": "Layout for the DBV Package"}]
        self.assertIs(lt._select_figure(figures, "DBV"), figures[1])
        self.assertIsNone(lt._select_figure(figures, "DYD"))
        self.assertIsNone(lt._select_figure(figures, ""))

    def test_no_pins_no_layout_no_rule(self) -> None:
        with self.assertRaisesRegex(lt.TemplateError, "no pin table"):
            build({"title": "", "pages": [{"text": "8 Layout\nKeep it short."}]})
        with self.assertRaisesRegex(lt.TemplateError, "no layout section"):
            build({"title": "", "pages": [{"text": BUCK_PINS}]})
        with self.assertRaisesRegex(lt.TemplateError, "no part and no copper"):
            build({"title": "", "pages": [{"text": BUCK_PINS.replace("Connect", "Join")}, {"text": "8 Layout\nThis text says nothing of use."}]})
        with self.assertRaisesRegex(lt.TemplateError, "two times"):
            lt.read_pins(["NAME    NO.\nA1B    1\nVIN    1"], [])

    def test_names_part(self) -> None:
        self.assertTrue(lt.names_part("The TPX62162 family", "TPX62162DSGR"))
        self.assertFalse(lt.names_part("The TPX621 family", "TPX62162DSGR"))
        self.assertFalse(lt.names_part("TPX621623", "TPX62162"))


class Cache(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)

    def test_round_trip_and_user_template(self) -> None:
        cache = lt.LayoutTemplateCache()
        t = build(buck_doc())
        self.assertTrue(cache.put(t))
        self.assertFalse(cache.put(t))
        path = self.folder / "layouts.json"
        cache.save(path)
        first = path.read_bytes()
        again = lt.LayoutTemplateCache()
        again.load(path)
        again.save(path)
        self.assertEqual(first, path.read_bytes())
        self.assertEqual([p.name for p in self.folder.iterdir()], ["layouts.json"])
        mine = {**t, "reviewed": True}
        again.templates[again.key(mine)] = mine
        self.assertFalse(again.put(t))  # A template that a person reviewed stays.
        self.assertTrue(again.find("zx100abc")[0]["reviewed"])

    def test_absolute_template(self) -> None:
        t = build(buck_doc())
        for pin, at in zip(t["pins"][:2], ([-1.0, 1.0], [-1.0, 0.0])):
            pin["position_mm"] = at
        part = t["parts"][0]
        part.update(position_mm=[-3.0, 0.5], angle_deg=90, side="same")
        t["copper"].append({"type": "pour", "node": "GND", "layer": "same", "polygon_mm": [[0, 0], [1, 0], [1, 1]],
                            "citations": part["citations"]})
        t["copper"].append({"type": "keepout", "blocks": ["tracks"], "polygon_mm": [[0, 0], [1, 0], [1, 1]],
                            "citations": part["citations"]})
        t["unknown"] = lt.unknown_values(t)
        self.assertEqual(lt.canonical_template(t)["parts"][0]["position_mm"], [-3.0, 0.5])
        for pin in t["pins"]:
            pin.pop("position_mm", None)
        with self.assertRaisesRegex(lt.TemplateError, "two or more pins"):
            lt.canonical_template(t)

    def test_thermal_via_count(self) -> None:
        template = build(buck_doc())
        via = next(row for row in template["copper"] if row["type"] == "thermal_vias")
        for count in (1, 400):
            via["count"] = count
            self.assertEqual(lt.canonical_template(template), template)
        for count in (0, -1, 401, 1.5, True, "2"):
            via["count"] = count
            with self.subTest(count=count), self.assertRaisesRegex(lt.TemplateError, "bad count"):
                lt.canonical_template(template)

    def test_bad_templates(self) -> None:
        good = build(buck_doc())

        def change(path, value):
            t = copy.deepcopy(good)
            row = t
            for key in path[:-1]:
                row = row[key]
            row[path[-1]] = value
            return t
        for path, value, message in (
            (("extra",), 1, "unknown key"), (("provider",), "web", "provider"), (("reviewed",), 1, "true or false"),
            (("document", "file"), "../x.pdf", "file name"), (("pins",), [], "2 to 2000"),
            (("pins", 0, "number"), "2", "two times"), (("pins", 0, "function"), "x", "function"),
            (("parts", 0, "kind"), "x", "kind"), (("parts", 0, "id"), "Bad Id", "bad id"),
            (("parts", 0, "near_pins"), ["99"], "pin numbers"), (("parts", 0, "max_distance_mm"), -1, "number"),
            (("parts", 0, "max_distance_mm"), True, "number"), (("parts", 0, "angle_deg"), 90, "needs position_mm"),
            (("parts", 0, "citations"), [], "citations"), (("parts", 0, "terminals"), [], "terminals"),
            (("parts", 0, "side"), "left", "side"), (("parts", 0, "citations", 0, "page"), 0, "page"),
            (("copper", 0, "type"), "x", "type"), (("copper", 0, "node"), "XX", "node"),
            (("copper", 0, "style"), "x", "style"), (("unknown",), [], "unknown does not agree"),
            (("mpn",), "", "text"), (("mpn",), "A\nB", "control"), (("package",), 3, "text"),
        ):
            with self.subTest(path=path, value=value), self.assertRaisesRegex(lt.TemplateError, message):
                lt.canonical_template(change(path, value))

    def test_bad_files(self) -> None:
        path = self.folder / "x.json"
        good = {"kind": lt.TEMPLATE_KIND, "schema_version": 1, "templates": []}
        t = build(buck_doc())
        for text, message in (("{", "cannot read"), ("[]", "object"), ('{"kind": 1, "kind": 2}', "duplicate"),
                              ('{"kind": NaN}', "not permitted"), (json.dumps({**good, "schema_version": 2}), "schema_version"),
                              (json.dumps({**good, "kind": "x"}), "kind"), (json.dumps({**good, "templates": 1}), "list"),
                              (json.dumps({**good, "templates": [t, t]}), "two times"), ("[" * 100000, "cannot read")):
            path.write_text(text, encoding="utf-8")
            with self.subTest(text=text[:30]), self.assertRaisesRegex(lt.TemplateError, message):
                lt.LayoutTemplateCache().load(path)
        with mock.patch.object(lt, "MAX_CACHE_BYTES", 10), self.assertRaisesRegex(lt.TemplateError, "too large"):
            lt.LayoutTemplateCache().load(path)
        with mock.patch.object(lt.os, "replace", side_effect=OSError), self.assertRaises(OSError):
            lt.LayoutTemplateCache().save(self.folder / "y.json")
        self.assertEqual([p.name for p in self.folder.iterdir()], ["x.json"])


class Reply:
    def __init__(self, status: int = 200, body: bytes = b"%PDF-1.4 x", location: str = "") -> None:
        self.status, self.body, self.location = status, io.BytesIO(body), location

    def read(self, n: int) -> bytes:
        return self.body.read(n)

    def getheader(self, name: str):
        return self.location if name == "Location" else None


class Download(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name) / "sheets"
        self.requests: list = []

    def get(self, url: str, *replies: Reply, mpn: str = "ZX100/A"):
        queue = list(replies)

        def connect(host, timeout):
            connection = mock.Mock()
            connection.request.side_effect = lambda m, target, headers: self.requests.append((host, target, headers))
            connection.getresponse.side_effect = lambda: queue.pop(0)
            return connection
        return lt.download_pdf(url, self.folder, mpn, connect=connect)

    def test_wrapped_address_and_redirect(self) -> None:
        path, url = self.get("https://a.example/x?gotoUrl=http%253A%252F%252Fb.example%252Flit%252Fzx100",
                             Reply(302, location="/lit/ds/zx100.pdf?ts=1"), Reply())
        self.assertEqual((path.name, url), ("ZX100_A.pdf", "https://b.example/lit/ds/zx100.pdf?ts=1"))
        self.assertEqual(path.read_bytes(), b"%PDF-1.4 x")
        self.assertEqual([r[:2] for r in self.requests], [("b.example", "/lit/zx100"), ("b.example", "/lit/ds/zx100.pdf?ts=1")])
        self.assertEqual(self.requests[0][2], {"Accept": "application/pdf", "User-Agent": "hyperroute-part-data"})
        self.assertEqual([p.name for p in self.folder.iterdir()], ["ZX100_A.pdf"])

    def test_refused_addresses(self) -> None:
        for url in ("https://a.example/?gotoUrl=https%25invalid", "https://[invalid/",
                    "ftp://a.example/x", "file:///etc/passwd", "https://u:p@a.example/x", "https://a.example:8443/x",
                    "https://a.example:bad/x", "https:///x", "https://a.example/a b", "https://a.example/\r\nX: y"):
            with self.subTest(url=url), self.assertRaisesRegex(lt.TemplateError, "address"):
                self.get(url, Reply())
        for host in ("127.0.0.1", "10.0.0.1", "::1", "169.254.169.254"):
            with self.subTest(host=host), self.assertRaisesRegex(lt.TemplateError, "not a public address"), \
                    mock.patch.object(lt.socket, "getaddrinfo", return_value=[(0, 0, 0, "", (host, 443))]):
                lt._public_address("a.example")
        with mock.patch.object(lt.socket, "getaddrinfo", side_effect=OSError), self.assertRaisesRegex(lt.TemplateError, "Cannot find"):
            lt._public_address("a.example")
        self.assertEqual(self.requests, [])

    def test_the_checked_address_is_used(self) -> None:
        with (mock.patch.object(lt.socket, "getaddrinfo", return_value=[(0, 0, 0, "", ("93.184.216.34", 443))]),
              mock.patch.object(lt.socket, "create_connection") as create):
            connection = lt._open("a.example", 5)
            connection._context = mock.Mock()
            connection.connect()
        create.assert_called_once_with(("93.184.216.34", 443), 5)
        connection._context.wrap_socket.assert_called_once_with(create.return_value, server_hostname="a.example")

    def test_failures_leave_no_file(self) -> None:
        for replies, message in (((Reply(403),), "HTTP 403"), ((Reply(body=b"<html>"),), "did not give a PDF"),
                                 (tuple(Reply(301, location="/again") for _ in range(9)), "too many redirects")):
            with self.subTest(message=message), self.assertRaisesRegex(lt.TemplateError, message):
                self.get("https://a.example/x", *replies)
        with mock.patch.object(lt, "MAX_PDF_BYTES", 4), self.assertRaisesRegex(lt.TemplateError, "larger than"):
            self.get("https://a.example/x", Reply())
        broken = Reply()
        broken.read = mock.Mock(side_effect=TimeoutError)
        with self.assertRaisesRegex(lt.TemplateError, "Cannot read from a.example"):
            self.get("https://a.example/x", broken)
        with mock.patch.object(lt.time, "monotonic", side_effect=[0.0, 1e6]), self.assertRaisesRegex(lt.TemplateError, "not complete"):
            self.get("https://a.example/x", Reply())
        self.assertFalse(self.folder.exists())
        for mpn in ("", "..."):
            with self.assertRaises(lt.TemplateError):
                lt.pdf_name(mpn)
        self.assertEqual(lt.pdf_name("../../etc/x"), "_.._ETC_X.pdf")


class Sheets(unittest.TestCase):
    """The complete path: a synthetic PDF, the child process, the cache file."""

    def setUp(self) -> None:
        try:
            import pypdf  # noqa: F401
        except ImportError:
            self.skipTest("PDF tests need pypdf")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.cache = self.folder / "layouts.json"

    def sheet(self, name: str, pages, figure=None) -> Path:
        from pypdf import PdfWriter
        from pypdf.generic import (ArrayObject, DecodedStreamObject, DictionaryObject, FloatObject, NameObject)
        writer = PdfWriter()
        fonts = DictionaryObject({NameObject("/F1"): DictionaryObject({NameObject(k): NameObject(v) for k, v in (
            ("/Type", "/Font"), ("/Subtype", "/Type1"), ("/BaseFont", "/Courier"), ("/Encoding", "/WinAnsiEncoding"))})})
        for number, text in enumerate(pages):
            page = writer.add_blank_page(width=800, height=800)
            page["/Resources"][NameObject("/Font")] = fonts
            y, commands = 750, []
            for line in text.splitlines():
                commands.append(f"BT /F1 9 Tf 1 0 0 1 30 {y} Tm ({line}) Tj ET")
                y -= 14
            if figure and number == len(pages) - 1:
                form = DecodedStreamObject()
                form.set_data("\n".join(f"BT /F1 8 Tf 1 0 0 1 {a} {b} Tm ({t}) Tj ET" for a, b, t in figure).encode())
                form.update({NameObject("/Type"): NameObject("/XObject"), NameObject("/Subtype"): NameObject("/Form"),
                             NameObject("/BBox"): ArrayObject([FloatObject(v) for v in (0, 0, 300, 200)]),
                             NameObject("/Resources"): DictionaryObject({NameObject("/Font"): fonts})})
                page["/Resources"][NameObject("/XObject")] = DictionaryObject({NameObject("/X1"): writer._add_object(form)})
                commands.append(f"q 1 0 0 1 100 {y - 200} cm /X1 Do Q")
                commands.append(f"BT /F1 9 Tf 1 0 0 1 120 {y - 220} Tm (Figure 8-1. Layout Example) Tj ET")
            stream = DecodedStreamObject()
            stream.set_data("\n".join(commands).encode("ascii"))
            page[NameObject("/Contents")] = stream
        writer.write(str(self.folder / name))
        return self.folder / name

    def run_tool(self, mpns, *options) -> tuple:
        queries = self.folder / "q.json"
        queries.write_text(json.dumps([{"mpn": m} for m in mpns]), encoding="utf-8")
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = pdf.main(["--queries", str(queries), "--layout-cache", str(self.cache), *options])
        return rc, out.getvalue(), err.getvalue()

    def test_pdf_to_cache_to_offline(self) -> None:
        figure = [(20, 90, "1"), (20, 60, "2"), (20, 30, "3"), (120, 90, "6"), (120, 30, "4"), (5, 60, "CIN")]
        self.sheet("ZX100.pdf", ["ZX100 converter", BUCK_PINS, BUCK_LAYOUT.split("9 Mech")[0]], figure)
        rc, out, err = self.run_tool(["ZX100ABC", "ZX100ABC", ""], "--datasheet-dir", str(self.folder), "--json")
        self.assertEqual((rc, err), (0, ""))
        self.assertEqual(json.loads(out)["made"], ["ZX100ABC"])
        self.assertEqual(json.loads(out)["kept"], [])  # A duplicate query has no second result.
        first = self.cache.read_bytes()
        t = json.loads(first)["templates"][0]
        self.assertEqual(t["figure"]["figure"], "Figure 8-1")
        self.assertEqual({p["id"]: p["figure_xy"] for p in t["parts"]}["input_capacitor"], [5.0, 60.0])
        self.assertNotIn(str(self.folder), first.decode())
        rc, out, _ = self.run_tool(["ZX100ABC"], "--datasheet-dir", str(self.folder))
        self.assertIn("made=0 kept=1", out)
        (self.folder / "ZX100.pdf").unlink()
        with mock.patch.object(pdf, "PcbPartsClient") as client:  # A cached template needs no PDF and no network.
            rc, out, _ = self.run_tool(["ZX100ABC"], "--offline")
            client.assert_not_called()
        self.assertEqual((rc, first), (0, self.cache.read_bytes()))
        rc, _, err = self.run_tool(["OTHER1"], "--offline")
        self.assertEqual(rc, 1)
        self.assertIn("OTHER1: no PDF and no cached layout template", err)

    def test_ambiguous_and_wrong_files(self) -> None:
        self.sheet("ZX100.pdf", ["ZX100", BUCK_PINS, BUCK_LAYOUT])
        self.sheet("ZX100AB.pdf", ["ZX100", BUCK_PINS, BUCK_LAYOUT])
        rc, _, err = self.run_tool(["ZX100ABC"], "--datasheet-dir", str(self.folder))
        self.assertEqual(rc, 1)
        self.assertIn("more than one PDF matches: ZX100.pdf, ZX100AB.pdf", err)
        self.sheet("QQ555.pdf", ["A different device", BUCK_PINS, BUCK_LAYOUT])
        self.assertIn("QQ555.pdf: The PDF does not name QQ555", self.run_tool(["QQ555"], "--datasheet-dir", str(self.folder))[2])
        self.sheet("QQ666.pdf", ["QQ666"])
        self.assertIn("QQ666.pdf: The PDF has no pin table", self.run_tool(["QQ666"], "--datasheet-dir", str(self.folder))[2])
        self.assertFalse(self.cache.exists())

    def test_hostile_files(self) -> None:
        good = self.sheet("OK.pdf", ["ZX100"]).read_bytes()
        for name, data, message in (("A.pdf", b"not a pdf", "not a PDF"), ("B.pdf", b"%PDF-1.7\n" + b"\0" * 500, "cannot be read"),
                                    ("C.pdf", good[:len(good) // 2], "cannot be read|no pages|"), ("D.pdf", b"", "not a PDF")):
            path = self.folder / name
            path.write_bytes(data)
            with self.subTest(name=name), self.assertRaisesRegex(lt.TemplateError, message):
                lt.template_from_pdf(path, "ZX100", pdf._order_rows)
        with self.assertRaisesRegex(lt.TemplateError, "was not read in"):
            lt.read_pdf(self.folder / "OK.pdf", timeout_s=0.001)
        with mock.patch.object(lt, "MAX_PDF_BYTES", 10), self.assertRaisesRegex(lt.TemplateError, "larger than"):
            lt.read_pdf(self.folder / "OK.pdf")
        with self.assertRaisesRegex(lt.TemplateError, "cannot open"):
            lt.read_pdf(self.folder / "missing.pdf")
        with mock.patch.object(lt.subprocess, "run", return_value=mock.Mock(stdout=b"", returncode=-9)), \
                self.assertRaisesRegex(lt.TemplateError, "stopped .exit code -9"):
            lt.read_pdf(self.folder / "OK.pdf")
        for limit in ("MAX_PDF_PAGES", "MAX_TEXT_CHARS"):
            with mock.patch.object(lt, limit, 0), self.assertRaisesRegex(lt.TemplateError, "more than|too much"):
                lt._child_read(str(self.folder / "OK.pdf"))

    def test_child_reads_in_process(self) -> None:
        figure = [(20, 90, "1"), (20, 60, "2"), (20, 30, "3")]
        path = self.sheet("ZX100.pdf", ["8 Layout"], figure)
        page = lt._child_read(str(path))["pages"][0]
        self.assertEqual([x[2] for x in page["figures"][0]["labels"]], ["1", "2", "3"])
        out = io.StringIO()
        with redirect_stdout(out), mock.patch.dict(sys.modules, {"resource": None}):
            self.assertEqual(lt._child_main(str(path)), 0)
        self.assertTrue(json.loads(out.getvalue())["ok"])
        for error, message in ((lt.TemplateError("x"), "x"), (ImportError(), "needs pypdf"), (RecursionError(), "RecursionError")):
            out = io.StringIO()
            with redirect_stdout(out), mock.patch.dict(sys.modules, {"resource": None}), \
                    mock.patch.object(lt, "_child_read", side_effect=error):
                lt._child_main("x")
            self.assertIn(message, json.loads(out.getvalue())["error"])

    def test_network_lookup_is_opt_in(self) -> None:
        for bad in (["--offline"], ["--datasheet-dir", str(self.folder)]):
            rc, _, err = self.run_tool(["ZX100ABC"], "--fetch-datasheets", str(self.folder / "new"), *bad)
            self.assertEqual(rc, 2)
            self.assertIn("--fetch-datasheets needs", err)
        source = self.sheet("source.pdf", ["ZX100", BUCK_PINS, BUCK_LAYOUT])
        client = mock.Mock(calls_made=0)

        def lookup(mpn: str) -> str:
            client.calls_made += 1
            return "https://a.example/zx100"
        client.datasheet_url.side_effect = lookup
        cache = lt.LayoutTemplateCache()
        report = pdf.resolve_layouts([{"mpn": "ZX100ABC", "value": "secret", "references": ["U7"]}], cache, client=client,
                                     download_dir=self.folder, download=lambda url, folder, mpn: (source, url))
        self.assertEqual((report.made, report.provider_calls), (["ZX100ABC"], 1))
        client.datasheet_url.assert_called_once_with("ZX100ABC")  # Only the part number.
        t = cache.find("ZX100ABC")[0]
        self.assertEqual((t["provider"], t["document"]["source_url"]), ("network_pdf", "https://a.example/zx100"))
        report = pdf.resolve_layouts([{"mpn": "ZX100ABC"}], cache, client=client, download_dir=self.folder)
        self.assertEqual((report.kept, client.calls_made), (["ZX100ABC"], 1))


class Provider(unittest.TestCase):
    def test_datasheet_url(self) -> None:
        client = pdf.PcbPartsClient(max_digikey_calls=3)
        client._initialized = True
        row = {"mfr_part_number": "ZX100", "datasheet_url": " https://a.example/x "}
        with mock.patch.object(client, "_rpc") as rpc, mock.patch.object(pdf, "_extract_mcp_tool_payload") as body:
            body.return_value = {"results": [row, {**row, "mfr_part_number": "OTHER", "datasheet_url": "https://b.example"}]}
            self.assertEqual(client.datasheet_url("ZX100"), "https://a.example/x")
            rpc.assert_called_once_with("tools/call", {"name": "digikey_get_part", "arguments": {"part_number": "ZX100"}})
            body.return_value = {"results": []}
            with self.assertRaisesRegex(pdf.ProviderError, "has no datasheet"):
                client.datasheet_url("ZX100")
            body.return_value = {"results": [row, {**row, "datasheet_url": "https://b.example"}]}
            with self.assertRaisesRegex(pdf.ProviderError, "more than one"):
                client.datasheet_url("ZX100")
            with self.assertRaisesRegex(pdf.ProviderError, "limit"):
                client.datasheet_url("ZX100")
        for mpn in ("", "generic", "X" * 101):
            with self.assertRaisesRegex(pdf.ProviderError, "part number"):
                client.datasheet_url(mpn)


class LayoutDrcComparison(unittest.TestCase):
    def setUp(self):
        import runpy

        with mock.patch.object(sys, "path", sys.path.copy()):
            self.compare = runpy.run_path(str(ROOT / "bench/sweeps/2026-12-24_item388-datasheet-layout/run.py"))["compare"]
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def report(self, name, *rows):
        path = self.root / name
        path.write_text(json.dumps({"violations": rows}))
        return path

    def test_only_reference_warnings_are_advisory(self):
        empty = self.report("control")
        for kind in ("silk_overlap", "silk_over_copper"):
            for severity, description, advisory in (
                ("warning", "Reference field of U1", True),
                ("error", "Reference field of U1", False),
                ("warning", "Value field of U1", False),
                ("warning", "Text Reference field of U1", False),
            ):
                with self.subTest(kind=kind, severity=severity, description=description):
                    item = {"description": description, "pos": {"x": 10, "y": 12}}
                    row = {"type": kind, "severity": severity, "items": [item]}
                    expected = ({}, {kind: 1}) if advisory else ({kind: 1}, {})
                    self.assertEqual(self.compare(empty, self.report("trial", row)), expected)

    def test_severity_changes_at_the_same_place_and_duplicate_findings(self):
        for kind in ("silk_overlap", "silk_over_copper", "clearance"):
            with self.subTest(kind=kind):
                item = {"description": "Reference field of U1", "pos": {"x": 10, "y": 12}}
                warning = {"type": kind, "severity": "warning", "items": [item]}
                error = dict(warning, severity="error")
                before = self.report("control", warning)
                self.assertEqual(self.compare(before, self.report("trial", error)), ({kind: 1}, {}))
                before = self.report("control", warning, error)
                self.assertEqual(self.compare(before, self.report("trial", error, warning)), ({}, {}))
                trial = self.report("trial", error, error, warning)
                self.assertEqual(self.compare(before, trial), ({kind: 1}, {}))


if __name__ == "__main__":
    unittest.main()
