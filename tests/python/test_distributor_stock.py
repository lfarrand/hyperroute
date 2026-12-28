# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Use local examples only. No test can contact a distributor."""

from dataclasses import replace
from email.utils import formatdate
import json
from pathlib import Path
import socket
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import distributor_stock as stock
import service_isolation as svc


PART = stock.Part("Maker", "AB-1/A", "QFN-16", "RS Online", "GB")
TERMS = stock.Contract("GB", permitted=True, retention=120, interval=0, client_id="public-id",
                       store="uk.farnell.com", rs_url="https://rs.example/approved")
ROW = dict(vars(PART), sku="44", available=0, expected=8)
KEY = "test+origin/credential"


def nexar():
    seller = dict(company=dict(name="RS Online"), isAuthorized=True, offers=[dict(sku="44", inventoryLevel=9)])
    part = dict(mpn=PART.mpn, manufacturer=dict(name=PART.manufacturer),
                specs=[dict(attribute=dict(shortname="case_package"), displayValue=PART.package)],
                sellers=[seller, seller, dict(seller, company=dict(name="Other")),
                         dict(seller, isAuthorized=False, company=dict(name="Excluded"))])
    return dict(data=dict(supSearchMpn=dict(results=[dict(part=part)])))


class OfflineStock(unittest.TestCase):
    def setUp(self):
        for target in ("getaddrinfo", "socket", "create_connection"):
            guard = mock.patch.object(socket, target, side_effect=AssertionError("Network attempt"))
            blocked = guard.start()
            self.addCleanup(guard.stop)
            self.addCleanup(blocked.assert_not_called)
        start = mock.patch.object(svc.subprocess, "Popen")
        self.start = start.start()
        self.addCleanup(start.stop)
        self.start.side_effect = AssertionError("Unexpected helper")
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.file = Path(folder.name) / "stock.db"
        self.now = 1800000000
        self.cache = self.open_cache()
        self.vault = mock.Mock()
        self.vault.read.return_value = KEY
        self.consent = mock.Mock(return_value=True)
        self.feed = self.make()

    def open_cache(self):
        cache = stock.StockCache(self.file, lambda: self.now)
        self.addCleanup(cache.close)
        return cache

    def make(self, source="RS Online", terms=TERMS):
        return stock.Feed(source, terms, self.cache, consent=self.consent, vault=self.vault)

    def reply(self, body, status=200, **headers):
        self.start.side_effect = None
        child = self.start.return_value
        child.returncode = 0
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        child.communicate.return_value = (json.dumps([status, headers]).encode() + b"\n" + data, None)

    def sent(self):
        self.assertNotIn(KEY, str(self.start.call_args))
        self.assertNotIn(KEY, str(self.consent.call_args))
        packet = self.start.return_value.communicate.call_args.args[0]
        config, headers, body, _, target = json.loads(packet)
        preview = json.loads(self.consent.call_args.args[0])
        self.assertEqual(preview["method"], "POST" if body else "GET")
        self.vault.read.assert_called_with(preview["origin"])
        self.assertEqual(preview["origin"], svc.Endpoint(**config).origin)
        if body:
            self.assertEqual(json.loads(body), preview["fields"])
        return target, headers, preview["fields"]

    def unknown(self, report, reason):
        self.assertEqual((report.status, report.dot, report.available, report.age),
                         ("unknown", "gray", None, None))
        self.assertIn(reason, report.reason)

    def test_offline_defaults_and_disabled_service(self):
        for source in stock.CONNECTORS:
            part = replace(PART, seller=source)
            feed = stock.Feed(source, stock.Contract("GB"), self.cache)
            self.unknown(feed.lookup(part), "contract")
            self.unknown(feed.refresh(part), "contract")
            feed = stock.Feed(source, TERMS, self.cache, vault=self.vault)
            self.unknown(feed.lookup(part), "No stock")
            self.unknown(feed.refresh(part), "off")
        self.feed.service.disable()
        self.unknown(self.feed.refresh(PART), "off")
        self.start.assert_not_called()
        self.vault.read.assert_not_called()

    def test_access_and_approval(self):
        self.unknown(self.make(terms=replace(TERMS, permitted=False)).refresh(PART), "contract")
        self.unknown(self.make(terms=replace(TERMS, rs_url="")).refresh(PART), "endpoint")
        self.unknown(self.feed.refresh(replace(PART, seller="Other")), "seller")
        self.unknown(self.feed.refresh(replace(PART, region="US")), "destination")
        self.consent.assert_not_called()
        self.consent.return_value = False
        self.unknown(self.feed.refresh(PART), "approve")
        self.vault.read.assert_not_called()
        self.consent.return_value = True
        self.vault.read.return_value = None
        self.unknown(self.feed.refresh(PART), "valid key")
        self.vault.read.side_effect = RuntimeError(KEY)
        result = self.feed.refresh(PART)
        self.unknown(result, "locked")
        self.assertNotIn(KEY, str(result))
        self.feed.service.change_endpoint(svc.Endpoint("https://other.example", "stock", keyed=True))
        self.unknown(self.feed.refresh(PART), "endpoint")
        self.start.assert_not_called()

    def test_zero_receipts_duplicates_and_cache(self):
        self.reply(dict(offers=[ROW, ROW]))
        report = self.feed.refresh(PART)
        self.assertEqual((report.source, report.status, report.dot, report.timestamp, report.age),
                         ("RS Online", "live", "green", self.now, 0))
        self.assertEqual(report.offers, (stock.Offer("44", 0, 8),))
        self.assertEqual(report.available, 0)
        target, headers, fields = self.sent()
        self.assertEqual((target, fields, headers["Authorization"]), ("/approved", vars(PART), "Bearer " + KEY))
        self.now += 15
        queries = []
        self.cache.db.set_trace_callback(queries.append)
        cached = self.feed.lookup(PART)
        self.assertEqual((cached.status, cached.age, cached.dot), ("cached", 15, "amber"))
        self.assertEqual(queries, [])
        self.cache = self.open_cache()
        self.assertEqual(self.make().lookup(PART), cached)
        self.assertNotIn(KEY.encode(), self.file.read_bytes())
        self.now += 105
        self.unknown(self.make().lookup(PART), "expired")
        self.assertFalse(self.open_cache().rows)
        self.start.assert_called_once()

    def test_region_and_identity(self):
        self.reply(dict(offers=[ROW]))
        self.feed.refresh(PART)
        us = self.make(terms=replace(TERMS, region="US"))
        other = replace(PART, region="US")
        self.unknown(us.lookup(other), "No stock")
        self.unknown(us.refresh(other), "exact")
        self.reply(dict(offers=[dict(ROW, region="US", available=3)]))
        self.assertEqual(us.refresh(other).available, 3)
        self.assertEqual(self.feed.lookup(PART).available, 0)
        for key in vars(PART):
            for value in (None, vars(PART)[key] + "X"):
                self.reply(dict(offers=[dict(ROW, **{key: value})]))
                self.unknown(self.feed.refresh(PART), "exact")
        self.unknown(self.feed.lookup(PART), "No stock")
        self.assertEqual(self.start.call_count, self.consent.call_count)

    def test_invalid_offers(self):
        for row in (dict(ROW, sku=""), dict(ROW, available=True), dict(ROW, available=-1),
                    dict(ROW, expected=-1), dict(ROW, available=2.5), dict(ROW, available=None)):
            self.reply(dict(offers=[row]))
            self.unknown(self.feed.refresh(PART), "exact")
        for data in (b'{"offers":[],"offers":[]}', b'\xff', {}, dict(offers=[ROW, dict(ROW, available=1)])):
            self.reply(data)
            self.unknown(self.feed.refresh(PART), "exact")
        with self.assertRaises(ValueError):
            replace(PART, package="")
        with self.assertRaises(ValueError):
            replace(TERMS, retention=-1)
        with self.assertRaises(svc.ServiceError):
            svc.Endpoint("https://rs.example", "stock")

    def test_http_and_contract_limits(self):
        self.reply({}, 429, **{"retry-after": "70"})
        self.unknown(self.feed.refresh(PART), "429. Wait 70")
        self.now += 69
        self.cache = self.open_cache()
        self.unknown(self.make().refresh(replace(PART, mpn="X")), "Wait 1 s")
        self.start.assert_called_once()
        self.now += 1
        self.reply({}, 503, **{"retry-after": formatdate(self.now + 8, usegmt=True)})
        self.unknown(self.feed.refresh(PART), "503. Wait 8")
        self.now += 8
        self.reply({}, 403)
        self.unknown(self.make(terms=replace(TERMS, interval=20)).refresh(PART), "403")
        self.unknown(self.feed.refresh(PART), "Wait 20 s")
        for header in ("bad", None):
            self.now += 60
            self.reply({}, 429, **{"retry-after": header})
            self.unknown(self.feed.refresh(PART), "Wait 60 s")

    def test_transport_returns_only_retry_header(self):
        with mock.patch.object(svc, "_Connection") as connection:
            conn = connection.return_value
            response = conn.getresponse.return_value
            response.status = 429
            response.getheader.return_value = "36"
            result = svc._send(self.feed.endpoint, {}, None, 2, "/approved")
            self.assertEqual(result, (429, {"retry-after": "36"}, b""))
            conn.request.assert_called_once_with("GET", "/approved", body=None, headers={})
            response.read.assert_not_called()
            response.getheader.assert_called_once_with("Retry-After")

    def test_server_cache_and_retention(self):
        self.reply(dict(offers=[ROW]), age="2", **{"cache-control": "max-age=5"})
        report = self.feed.refresh(PART)
        self.assertEqual((report.status, report.age), ("cached", 2))
        self.now += 3
        self.unknown(self.feed.lookup(PART), "expired")
        self.unknown(self.make(terms=replace(TERMS, retention=1)).refresh(PART), "expired")
        for header in ({"cache-control": "private, no-store"}, {"cache-control": "no-cache"},
                       {"expires": formatdate(self.now, usegmt=True)}):
            self.reply(dict(offers=[ROW]), **header)
            self.assertEqual(self.feed.refresh(PART).available, 0)
            self.assertFalse(self.open_cache().rows)
        self.reply(dict(offers=[ROW]))
        self.make(terms=replace(TERMS, retention=0)).refresh(PART)
        self.assertFalse(self.cache.rows)
        self.feed.refresh(PART)
        self.now += 10
        self.unknown(self.make(terms=replace(TERMS, retention=10)).lookup(PART), "expired")
        self.feed.refresh(PART)
        self.cache.db.execute("UPDATE stock SET offers = 'bad'")
        self.cache.db.commit()
        self.cache = self.open_cache()
        self.unknown(self.make().lookup(PART), "Invalid stock")

    def test_refusal_does_not_use_rate_allowance(self):
        feed = self.make(terms=replace(TERMS, interval=60))
        self.consent.return_value = False
        self.unknown(feed.refresh(PART), "approve")
        self.consent.return_value = True
        self.vault.read.return_value = None
        self.unknown(feed.refresh(PART), "valid key")
        self.vault.read.return_value = KEY
        self.reply(dict(offers=[ROW]))
        self.assertEqual(feed.refresh(PART).available, 0)
        self.unknown(feed.refresh(PART), "Wait 60")
        self.start.assert_called_once()

    def test_transport_cache_controls_and_invalid_time(self):
        with mock.patch.object(svc, "_Connection") as connection:
            response = connection.return_value.getresponse.return_value
            response.status = 200
            response.getheaders.return_value = [("Cache-Control", "no-store"), ("Cache-Control", "private"),
                                                ("Age", "7"), ("Cookie", KEY)]
            response.getheader.return_value = "no-store, private"
            response.read.return_value = b"{}"
            _, headers, _ = svc._send(self.feed.endpoint, {}, "{}", 2)
            self.assertEqual(headers, {"age": "7", "cache-control": "no-store, private"})
        for header in (dict(age="-1"), dict(date="Tue, 01 Dec 2026 15:20:00")):
            self.reply(dict(offers=[ROW]), **header)
            self.unknown(self.feed.refresh(PART), "time")
        self.reply(dict(offers=[]))
        self.unknown(self.feed.refresh(PART), "exact")
        self.reply(dict(offers=[ROW]), date=formatdate(self.now - 3, usegmt=True))
        self.assertEqual(self.feed.refresh(PART).age, 3)

    def test_encoded_key_cannot_enter_the_cache(self):
        self.reply(dict(message="test%2Borigin%2Fcredential"))
        self.unknown(self.make("Mouser").refresh(replace(PART, seller="Mouser")), "credential")
        self.assertFalse(self.cache.rows)

    def test_digikey(self):
        part = replace(PART, seller="DigiKey")
        feed = self.make("DigiKey")
        product = dict(Manufacturer=dict(Name="Maker"), ManufacturerProductNumber=PART.mpn,
                       Marketplace=False, Parameters=[dict(ParameterText="Package / Case", ValueText=PART.package)],
                       QuantityAvailable=11)
        self.reply(dict(Product=product))
        self.assertEqual(feed.refresh(part).available, 11)
        target, headers, fields = self.sent()
        self.assertEqual(target, "/products/v4/search/AB-1%2FA/productdetails")
        self.assertEqual(headers["X-DIGIKEY-Locale-Site"], "UK")
        self.assertEqual(headers["X-DIGIKEY-Client-Id"], TERMS.client_id)
        self.assertEqual(fields["mpn"], PART.mpn)
        self.reply(dict(Product=dict(product, Marketplace=True)))
        self.unknown(feed.refresh(part), "exact")
        self.unknown(self.make("DigiKey", replace(TERMS, client_id="")).refresh(part), "client ID")

    def test_mouser(self):
        part = replace(PART, seller="Mouser")
        feed = self.make("Mouser")
        receipt = dict(Quantity=4, Date="2027-01-11")
        row = dict(Manufacturer="Maker", ManufacturerPartNumber=PART.mpn, MouserPartNumber="M44",
                   ProductAttributes=[dict(AttributeName="Package/Case", AttributeValue=PART.package)],
                   AvailabilityInStock="0", AvailabilityOnOrder=[receipt, receipt], FactoryStock="200")
        self.reply(dict(SearchResults=dict(Parts=[row, row])))
        self.assertEqual(feed.refresh(part).offers, (stock.Offer("M44", 0, 4),))
        target, headers, fields = self.sent()
        self.assertEqual(target, "/api/v1/search/partnumber?apiKey=test%2Borigin%2Fcredential")
        self.assertNotIn("Authorization", headers)
        self.assertEqual(fields["SearchByPartRequest"]["mouserPartNumber"], part.mpn)
        self.unknown(feed.refresh(replace(part, mpn="AB|CD")), "one part")
        self.reply(dict(Errors=["Bad request"]))
        self.unknown(feed.refresh(part), "Mouser")
        for receipts in (None, [dict(Quantity=-1, Date="2027-01-11")]):
            self.reply(dict(SearchResults=dict(Parts=[dict(row, AvailabilityOnOrder=receipts)])))
            if receipts is None:
                self.assertIsNone(feed.refresh(part).offers[0].expected)
            else:
                self.unknown(feed.refresh(part), "exact")

    def test_farnell(self):
        part = replace(PART, seller="Farnell")
        feed = self.make("Farnell")
        row = dict(vendorName="Maker", translatedManufacturerPartNumber=part.mpn, sku="836",
                   attributes=[dict(attributeLabel=" IC Case / Package", attributeValue=part.package)],
                   unitOfMeasure="EACH", stock=dict(level=21))
        self.reply(dict(manufacturerPartNumberSearchReturn=dict(products=[row])))
        self.assertEqual(feed.refresh(part).available, 21)
        target, headers, fields = self.sent()
        self.assertIn("storeInfo.id=uk.farnell.com", target)
        self.assertIn("callInfo.apiKey=test%2Borigin%2Fcredential", target)
        self.assertNotIn("Authorization", headers)
        self.assertEqual(fields["term"], "manuPartNum:" + part.mpn)
        self.unknown(self.make("Farnell", replace(TERMS, store="fr.farnell.com")).refresh(part), "store")

    def test_nexar_and_direct_stock(self):
        feed = self.make("Nexar")
        self.reply(nexar())
        self.assertEqual(feed.discover(PART), ["Other", "RS Online"])
        self.assertNotIn("inventoryLevel", self.sent()[2]["query"])
        result = feed.refresh(PART)
        self.assertEqual(result.available, 9)
        fields = self.sent()[2]
        self.assertIn("inventoryLevel", fields["query"])
        self.assertEqual(fields["variables"], dict(mpn=PART.mpn, region="GB"))
        self.assertEqual(self.consent.call_count, 2)
        self.unknown(feed.refresh(replace(PART, seller="Excluded")), "exact")
        self.reply(dict(offers=[dict(ROW, available=9)]))
        direct = self.feed.refresh(PART)
        self.assertEqual(stock.by_seller([feed.lookup(PART), direct, result]), [direct])
        with self.assertRaises(svc.ServiceError):
            self.feed.discover(PART)
        self.reply(nexar())
        with self.assertRaises(svc.ServiceError):
            feed.discover(replace(PART, package="QFN"))
        self.reply(dict(errors=[{}]))
        self.unknown(feed.refresh(PART), "Nexar")


if __name__ == "__main__":
    unittest.main()
