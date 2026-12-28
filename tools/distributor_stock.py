# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Get stock for one exact part. Only Service can send a request."""

from __future__ import annotations

from dataclasses import asdict, dataclass
from email.utils import parsedate_to_datetime
import json
import re
import sqlite3
import time

from part_data_fetch import strict_json_loads
from service_isolation import Endpoint, HttpError, Service, ServiceError


@dataclass(frozen=True)
class Part:
    manufacturer: str
    mpn: str
    package: str
    seller: str
    region: str

    def __post_init__(self):
        if (not all(isinstance(s, str) and s.strip() and s == s.strip() and s.isprintable()
                    for s in vars(self).values()) or not re.fullmatch("[A-Z]{2}", self.region)):
            raise ValueError("Give all part fields and the two-letter country code.")


@dataclass(frozen=True)
class Contract:
    """Set the limits for the account and destination. Use seconds for both limits."""

    region: str
    permitted: bool = False
    retention: int = 0
    interval: int = 60
    client_id: str = ""
    store: str = ""
    rs_url: str = ""

    def __post_init__(self):
        if (type(self.retention) is not int or not 0 <= self.retention <= 2**31 - 1
                or type(self.interval) is not int or not 0 <= self.interval <= 2**31 - 1):
            raise ValueError("Use whole seconds for the contract limits.")


@dataclass(frozen=True)
class Offer:
    sku: str
    available: int
    expected: int | None = None

    def __post_init__(self):
        if not isinstance(self.sku, str) or not self.sku or self.sku != self.sku.strip():
            raise ValueError("No seller part number.")
        for n in (self.available, self.expected if self.expected is not None else 0):
            if type(n) is not int or n < 0:
                raise ValueError("Invalid unit count.")


@dataclass(frozen=True)
class Stock:
    part: Part
    source: str
    status: str
    reason: str = ""
    timestamp: int | None = None
    age: int | None = None
    offers: tuple[Offer, ...] = ()

    @property
    def dot(self):
        return {"unknown": "gray", "cached": "amber", "live": "green"}[self.status]

    @property
    def available(self):
        return sum(o.available for o in self.offers) if self.offers else None


def _unique(offers):
    result = {}
    for offer in offers:
        if result.setdefault(offer.sku, offer) != offer:
            raise ValueError("The same offer has different quantities.")
    if not result:
        raise ValueError("No exact offer.")
    return tuple(result.values())


def _package(rows, name, value):
    values = {row[value] for row in rows
              if row[name].strip() in ("Package / Case", "Package / Case Style", "Package / Case Type",
                               "Package/Case", "IC Case / Package", "case_package")}
    return values.pop() if len(values) == 1 else None


def _units(value):
    if isinstance(value, str) and re.fullmatch("[0-9]+", value):
        return int(value)
    return value


class DigiKey:
    endpoint = Endpoint("https://api.digikey.com/products/v4/search", "digikey", keyed=True)

    @staticmethod
    def fields(part, contract):
        if not re.fullmatch("[!-~]+", contract.client_id):
            raise ServiceError("Set the DigiKey client ID.")
        return dict(mpn=part.mpn, site="UK" if part.region == "GB" else part.region,
                    client_id=contract.client_id)

    @staticmethod
    def offers(data, part):
        p = data["Product"]
        package = _package(p["Parameters"], "ParameterText", "ValueText")
        if (p["Manufacturer"]["Name"] == part.manufacturer and p["ManufacturerProductNumber"] == part.mpn
                and package == part.package and p.get("Marketplace") is False):
            # The package options can use the same stock. Use the product total once.
            yield Offer(p["ManufacturerProductNumber"], p["QuantityAvailable"])


def _receipts(rows):
    if rows is None:
        return None
    receipts = {}
    for row in rows:
        count, date = row["Quantity"], row["Date"]
        if (type(count) is not int or count < 0 or not isinstance(date, str) or not date
                or receipts.setdefault(date, count) != count):
            raise ValueError("Invalid receipt.")
    return sum(receipts.values())


class Mouser:
    endpoint = Endpoint("https://api.mouser.com/api/v1/search/partnumber", "mouser", keyed=True)

    @staticmethod
    def fields(part, contract):
        if "|" in part.mpn:
            raise ServiceError("Mouser accepts only one part in this request.")
        return {"SearchByPartRequest": {"mouserPartNumber": part.mpn, "partSearchOptions": "1"}}

    @staticmethod
    def offers(data, part):
        if data.get("Errors"):
            raise ServiceError("Mouser returned an error.")
        for p in data["SearchResults"]["Parts"]:
            if (p["Manufacturer"] == part.manufacturer and p["ManufacturerPartNumber"] == part.mpn
                    and _package(p["ProductAttributes"], "AttributeName", "AttributeValue") == part.package):
                yield Offer(p["MouserPartNumber"], _units(p["AvailabilityInStock"]),
                            _receipts(p.get("AvailabilityOnOrder")))


class Farnell:
    endpoint = Endpoint("https://api.element14.com/catalog/products", "farnell", keyed=True)

    @staticmethod
    def fields(part, contract):
        country = "uk" if part.region == "GB" else part.region.lower()
        if contract.store != country + ".farnell.com":
            raise ServiceError("Set the Farnell store for the destination.")
        return {"term": "manuPartNum:" + part.mpn, "storeInfo.id": contract.store,
                "resultsSettings.responseGroup": "large", "callInfo.responseDataFormat": "json"}

    @staticmethod
    def offers(data, part):
        for p in data["manufacturerPartNumberSearchReturn"]["products"]:
            if (p["vendorName"] == part.manufacturer and p["translatedManufacturerPartNumber"] == part.mpn
                    and _package(p["attributes"], "attributeLabel", "attributeValue") == part.package
                    and p["unitOfMeasure"] == "EACH"):
                yield Offer(p["sku"], p["stock"]["level"])


class RSOnline:
    """Use only the JSON interface in the signed agreement. Do not read the shop page."""

    @staticmethod
    def fields(part, contract):
        return asdict(part)

    @staticmethod
    def offers(data, part):
        for row in data["offers"]:
            if all(row[k] == v for k, v in vars(part).items()):
                yield Offer(row["sku"], row["available"], row.get("expected"))


class Nexar:
    endpoint = Endpoint("https://api.nexar.com/graphql", "stock", keyed=True)

    @staticmethod
    def fields(part, contract, discovery=False):
        query = """query Stock($mpn: String!, $region: String!) {
          supSearchMpn(q: $mpn, country: $region) {
            results { part {
              mpn manufacturer { name } specs { attribute { shortname } displayValue }
              sellers { company { name } isAuthorized STOCK_FIELDS }
            } }
          }
        }"""
        query = query.replace("STOCK_FIELDS", "" if discovery else "offers { sku inventoryLevel }")
        return dict(query=query, variables=dict(mpn=part.mpn, region=part.region))

    @staticmethod
    def sellers(data, part):
        if data.get("errors"):
            raise ServiceError("Nexar returned an error.")
        for result in data["data"]["supSearchMpn"]["results"]:
            p = result["part"]
            packages = {s["displayValue"] for s in p["specs"] if s["attribute"]["shortname"] == "case_package"}
            if (p["mpn"] == part.mpn and p["manufacturer"]["name"] == part.manufacturer
                    and packages == {part.package}):
                for seller in p["sellers"]:
                    if seller["isAuthorized"] is True:
                        yield seller

    @staticmethod
    def offers(data, part):
        for seller in Nexar.sellers(data, part):
            if seller["company"]["name"] == part.seller:
                for row in seller["offers"]:
                    yield Offer(row["sku"], row["inventoryLevel"])


CONNECTORS = {"DigiKey": DigiKey, "Mouser": Mouser, "Farnell": Farnell, "RS Online": RSOnline,
              "Nexar": Nexar}


def _date(value):
    parsed = parsedate_to_datetime(value)
    if parsed.tzinfo is None:
        raise ValueError("The date has no time zone.")
    return int(parsed.timestamp())


def _retry(value, now):
    if value:
        try:
            if re.fullmatch("[0-9]+", value):
                return min(2**63 - 1, now + int(value))
            return max(now, _date(value))
        except (ValueError, OverflowError, TypeError):
            return now + 60
    return now + 60


def _expiry(headers, timestamp, retention):
    limit = timestamp + retention
    for directive in headers.get("cache-control", "").lower().split(","):
        name, _, value = directive.strip().partition("=")
        if name in ("no-store", "no-cache"):
            return timestamp
        if name == "max-age":
            limit = min(limit, timestamp + int(value.strip('"')))
    if "expires" in headers:
        limit = min(limit, _date(headers["expires"]))
    return limit


class StockCache:
    """Use one local database per account. Load its valid rows once."""

    def __init__(self, path, clock=time.time):
        self.clock = clock
        self.db = sqlite3.connect(path)
        with self.db:
            self.db.execute("CREATE TABLE IF NOT EXISTS stock "
                            "(id TEXT PRIMARY KEY, stamp INTEGER, expires INTEGER, offers TEXT)")
            self.db.execute("CREATE TABLE IF NOT EXISTS limits (origin TEXT PRIMARY KEY, until INTEGER)")
            now = int(clock())
            self.db.execute("DELETE FROM stock WHERE expires <= ? OR stamp > ?", (now, now))
            self.rows = {key: (stamp, expires, offers) for key, stamp, expires, offers
                         in self.db.execute("SELECT id, stamp, expires, offers FROM stock")}

    def close(self):
        self.db.close()

    def reserve(self, origin, now, interval):
        # Share the limit across parts, destinations and processes.
        with self.db:
            self.db.execute("INSERT OR IGNORE INTO limits VALUES (?, 0)", (origin,))
            until, = self.db.execute("SELECT until FROM limits WHERE origin = ?", (origin,)).fetchone()
            if now >= until:
                self.db.execute("UPDATE limits SET until = ? WHERE origin = ?", (now + interval, origin))
            return until

    def delay(self, origin, until):
        with self.db:
            self.db.execute("UPDATE limits SET until = max(until, ?) WHERE origin = ?", (until, origin))

    def discard(self, key):
        self.rows.pop(key, None)
        with self.db:
            self.db.execute("DELETE FROM stock WHERE id = ?", (key,))

    def save(self, key, stamp, expires, offers):
        row = (stamp, expires, json.dumps([asdict(o) for o in offers]))
        with self.db:
            self.db.execute("INSERT OR REPLACE INTO stock VALUES (?, ?, ?, ?)", (key, *row))
        self.rows[key] = row


class Feed:
    """Use lookup for an offline search. Call refresh for one new request."""

    def __init__(self, source, contract, cache, *, consent=None, vault=None):
        self.source = source
        self.contract = contract
        self.cache = cache
        self.adapter = CONNECTORS[source]
        if self.adapter is RSOnline:
            self.endpoint = Endpoint(contract.rs_url, "stock", keyed=True) if contract.rs_url else None
        else:
            self.endpoint = self.adapter.endpoint
        self.service = Service(self.endpoint, consent=consent, vault=vault) if self.endpoint else None

    def _key(self, part):
        return json.dumps([self.source, self.endpoint.url, self.contract.store, asdict(part)], sort_keys=True)

    def _blocked(self, part):
        if self.contract.permitted is not True:
            return "The contract does not permit this request."
        if not self.service or self.service.endpoint != self.endpoint:
            return "No approved endpoint."
        if self.contract.region != part.region:
            return "The contract does not cover this destination."
        if self.adapter is not Nexar and self.source != part.seller:
            return "The seller does not match."
        return ""

    def lookup(self, part):
        reason = self._blocked(part)
        if reason:
            return Stock(part, self.source, "unknown", reason)
        key = self._key(part)
        row = self.cache.rows.get(key)
        if row is None:
            return Stock(part, self.source, "unknown", "No stock in the cache.")
        stamp, expires, raw = row
        age = int(self.cache.clock()) - stamp
        if 0 <= age < min(expires - stamp, self.contract.retention):
            try:
                offers = _unique(Offer(**o) for o in strict_json_loads(raw))
                return Stock(part, self.source, "cached", timestamp=stamp, age=age, offers=offers)
            except (TypeError, ValueError, RecursionError):
                reason = "Invalid stock in the cache."
        else:
            reason = "The stock record expired."
        self.cache.discard(key)
        return Stock(part, self.source, "unknown", reason)

    def _request(self, part, discovery=False):
        reason = self._blocked(part)
        if reason:
            raise ServiceError(reason)
        fields = (Nexar.fields(part, self.contract, discovery=True) if discovery
                  else self.adapter.fields(part, self.contract))

        def reserve(origin):
            now = int(self.cache.clock())
            until = self.cache.reserve(origin, now, self.contract.interval)
            if until > now:
                raise ServiceError(f"Rate limit. Wait {until - now} s.")

        try:
            return self.service.request(fields, before_send=reserve)
        except HttpError as error:
            if error.status in (429, 503):
                now = int(self.cache.clock())
                until = _retry(error.retry_after, now)
                self.cache.delay(self.endpoint.origin, until)
                raise ServiceError(f"HTTP {error.status}. Wait {until - now} s.") from None
            raise

    def discover(self, part):
        """Return authorized sellers for the exact part. Do not ask for stock."""
        if self.adapter is not Nexar:
            raise ServiceError("Select Nexar for discovery.")
        _, _, raw = self._request(part, discovery=True)
        try:
            data = strict_json_loads(raw.decode("utf-8"))
            names = {s["company"]["name"] for s in Nexar.sellers(data, part)}
            if not names or any(not isinstance(n, str) or not n.strip() for n in names):
                raise ValueError("Missing seller.")
            return sorted(names)
        except (ValueError, TypeError, KeyError, AttributeError, RecursionError):
            raise ServiceError("Cannot verify the part and seller.") from None

    def refresh(self, part):
        def unknown(reason):
            return Stock(part, self.source, "unknown", reason)

        try:
            _, headers, raw = self._request(part)
        except ServiceError as error:
            return unknown(str(error))

        key = self._key(part)
        now = int(self.cache.clock())
        self.cache.discard(key)
        try:
            data = strict_json_loads(raw.decode("utf-8"))
            offers = _unique(self.adapter.offers(data, part))
            age = int(headers.get("age", "0"))
            if age < 0:
                raise ValueError("Invalid age.")
            stamp = min(now - age, _date(headers["date"]) if "date" in headers else now)
            expires = _expiry(headers, stamp, self.contract.retention)
            status = "cached" if "age" in headers else "live"
            if status == "cached" and expires <= now:
                return unknown("The service cache expired.")
            if expires > now:
                self.cache.save(key, stamp, expires, offers)
            return Stock(part, self.source, status, timestamp=stamp, age=now - stamp, offers=offers)
        except ServiceError as error:
            return unknown(str(error))
        except (ValueError, TypeError, KeyError, AttributeError, OverflowError, RecursionError):
            return unknown("Cannot verify the exact offer, quantity or time.")


def by_seller(results):
    """Keep one report per part and seller. The same stock can occur in two feeds."""
    best = {}
    for result in results:
        rank = (result.status == "live", result.timestamp is not None, result.timestamp)
        if result.part not in best or rank > best[result.part][0]:
            best[result.part] = (rank, result)
    return [result for _, result in best.values()]
