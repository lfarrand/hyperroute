# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Request one suggestion from a selected, keyed JSON service. Default is off.

The endpoint accepts kind, description and optional mpn, package and pin.
It returns {"refused": true} or one flat object. All proposals need kind,
mpn, source (a local document ID) and page. A part needs package, attribute
and minimum (decimal text in SI units). A pin or net needs pin and class.
The editor supplies the target. No model field identifies a design object.

Use part_alternatives.compare independently for local search. Pass its
candidates and local evidence to suggest. For a part, supply the item 432
comparison report. For classes, supply permitted pin table rows only, with
the same part identity as item 432. Never supply document text as a query.
"""

from __future__ import annotations

from dataclasses import dataclass
from decimal import Decimal
import re
from typing import Literal

from part_data_fetch import strict_json_loads
from service_isolation import Service, ServiceError


@dataclass(frozen=True)
class Selection:
    """The editor resolves the selected pin and its net from the board."""
    kind: Literal["part", "pin", "net"]
    object_id: str
    mpn: str
    pin: str
    net: str


@dataclass(frozen=True)
class LocalFacts:
    catalog: list[dict]
    # Pin number to (function, net) for the selected component.
    board_pins: dict[str, tuple[str, str]]
    reports: list[dict]
    pin_rows: list[dict]
    # Additional board net names and terms that must stay local.
    private_terms: tuple[str, ...] = ()


@dataclass(frozen=True)
class Citation:
    source: str
    page: int


@dataclass(frozen=True)
class PartFilter:
    mpn: str
    package: str
    attribute: str
    minimum: Decimal
    citation: Citation

    def search_fields(self):
        """Return the exact code and limits for part_alternatives.compare."""
        return dict(mpn=self.mpn, required={"package": self.package,
                                            self.attribute: format(self.minimum, "f")})


@dataclass(frozen=True)
class ElectricalClass:
    kind: Literal["pin", "net"]
    mpn: str
    pin: str
    value: Literal["power", "signal"]
    citation: Citation


@dataclass(frozen=True)
class EditorPatch:
    target: Selection
    value: PartFilter | ElectricalClass


@dataclass(frozen=True)
class Review:
    status: str
    target: Selection
    proposal: PartFilter | ElectricalClass | None = None
    issues: tuple[str, ...] = ()

    @property
    def options(self):
        return ("reject", "approve") if self.status == "review" else ("reject",)

    def decide(self, action, *, selection, facts):
        """Return one editor input after explicit approval and a fresh local check."""
        if action == "reject":
            return None
        if action != "approve" or self.status != "review" or self.proposal is None:
            raise ValueError("Approve only a proposal with local evidence.")
        if selection != self.target or _check(selection, self.proposal, facts) != self:
            raise ValueError("The selection or evidence changed. Request a new review.")
        return EditorPatch(selection, self.proposal)


_UNITS = {"voltage_v": "V", "current_a": "A", "power_w": "W"}
_FIELDS = {"kind", "description", "mpn", "pin", "package"}


def _identifier(value):
    if type(value) is not str or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_+-]{0,63}", value):
        raise ValueError("Invalid identifier.")
    return value


def _payload(query, approved, restricted, target, facts):
    # Approval is a snapshot of exact values, separate from the query and
    # from the final one-use service consent. A restriction always wins.
    if not isinstance(query, dict) or not isinstance(approved, dict):
        raise ValueError("Supply the approved query fields.")
    names = _FIELDS.intersection(approved, query).difference(restricted)
    if not {"kind", "description"} <= names or query["kind"] != target.kind:
        raise ValueError("Check the query scope.")
    if target.kind not in ("part", "pin", "net") or not target.object_id:
        raise ValueError("Invalid scope.")
    fields = {}
    for name in sorted(names):
        value = query[name]
        if type(value) is not str or len(value) > 240 or value != approved[name]:
            raise ValueError("Check the approved value.")
        if name == "description":
            # One short line of prose. No paths, pasted files, markup or key/value pairs.
            prose = re.sub(r"(?<=[0-9])\.(?=[0-9])", "", value)
            if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9 ,+%?-]*", prose):
                raise ValueError("Use a public description.")
        else:
            _identifier(value)
        if re.search(r"\b(?:secret|password|token|key|bearer|restricted|sk-)\b", value, re.I):
            raise ValueError("Omit private data.")
        fields[name] = value
    if "pin" in fields and (target.kind == "part" or fields["pin"] != target.pin):
        raise ValueError("Check the selected pin.")
    if target.kind != "part" and fields.get("mpn", target.mpn) != target.mpn:
        raise ValueError("Check the selected part.")
    # Also refuse a copy of a private field inside an approved description.
    private = [value for key, value in query.items()
               if isinstance(value, str) and (key not in _FIELDS or key in restricted)]
    private.extend(facts.private_terms)
    text = "\n".join(v for k, v in fields.items() if k != "kind").casefold()
    if any(term and len(term) <= 240 and term.casefold() in text for term in private):
        raise ValueError("Omit private terms.")
    for _, net in facts.board_pins.values():
        if net and len(net) <= 240 and re.search(r"(?<!\w)" + re.escape(net.casefold()) + r"(?!\w)", text):
            raise ValueError("Omit net names.")
    return fields


def _parse(data):
    if len(data) > 4096:
        raise ValueError("Reply too large.")
    row = strict_json_loads(data.decode("utf-8"))
    if not isinstance(row, dict):
        raise ValueError("Expected one proposal.")
    if set(row) == {"refused"} and row["refused"] is True:
        return None
    common = {"kind", "source", "page", "mpn"}
    kind = row.get("kind")
    if kind not in ("part", "pin", "net"):
        raise ValueError("Unknown proposal.")
    extra = {"package", "attribute", "minimum"} if kind == "part" else {"pin", "class"}
    if set(row) != common | extra or type(row["page"]) is not int or row["page"] < 1:
        raise ValueError("Check the proposal fields.")
    citation = Citation(_identifier(row["source"]), row["page"])
    mpn = _identifier(row["mpn"])
    if kind == "part":
        attr, minimum = _identifier(row["attribute"]), row["minimum"]
        if (attr not in _UNITS or type(minimum) is not str
                or not re.fullmatch(r"[0-9]{1,16}(?:\.[0-9]{1,16})?", minimum)):
            raise ValueError("Invalid part limit.")
        return PartFilter(mpn, _identifier(row["package"]), attr, Decimal(minimum), citation)
    if row["class"] not in ("power", "signal"):
        raise ValueError("Unknown electrical class.")
    return ElectricalClass(kind, mpn, _identifier(row["pin"]), row["class"], citation)


def _part_issues(proposal, part, reports, identity, conflicts, unknown):
    if part.get("package") != proposal.package:
        conflicts.append("Package mismatch.")
    attr = proposal.attribute
    rating = part.get(attr)
    if type(rating) not in (int, str) or not re.fullmatch(r"[0-9]+(?:\.[0-9]+)?", str(rating)):
        unknown.append("No catalog rating.")
        return
    if Decimal(rating) < proposal.minimum:
        conflicts.append("Catalog rating below the filter minimum.")
    # An absolute rating is a part filter only. Never use it as a load.
    cited = False
    for report in reports:
        if report["part"] != identity:
            continue
        for result in report["results"]:
            if result["attribute"] != attr or result["limit"] != "max":
                continue
            if result["status"] == "conflict":
                conflicts.append("Conflicting datasheet values.")
            elif result["status"] != "match":
                unknown.append("Incomplete comparison.")
            for row in result["manufacturer"]:
                if row["si_unit"] != _UNITS[attr] or Decimal(row["si_value"]) != Decimal(rating):
                    conflicts.append("Datasheet and catalog ratings differ.")
                if (row["source"], row.get("page")) == (proposal.citation.source, proposal.citation.page):
                    cited = True
    if not cited:
        unknown.append("No matching datasheet citation.")


def _class_issues(proposal, part, target, facts, identity, conflicts, unknown):
    if proposal.kind != target.kind or proposal.mpn != target.mpn or proposal.pin != target.pin:
        conflicts.append("The proposal does not identify the selected pin and scope.")
    pin = proposal.pin
    pins = part.get("pin_map")
    function = pins.get(pin) if isinstance(pins, dict) else None
    if not function:
        conflicts.append("Pin absent from the catalog.")
    if not target.net or facts.board_pins.get(pin) != (function, target.net):
        conflicts.append("Board pin, function or net mismatch.")
    cited = False
    for row in facts.pin_rows:
        if row.get("permitted") is not True or row.get("part") != identity or row.get("pin") != pin:
            continue
        if set(row) != {"permitted", "part", "pin", "function", "class", "source", "page"}:
            conflicts.append("Unrecognized datasheet fields.")
            continue
        if row["function"] != function or row["class"] != proposal.value:
            conflicts.append("Datasheet pin function or class mismatch.")
        if (row["source"] == proposal.citation.source and type(row["page"]) is int
                and row["page"] == proposal.citation.page):
            cited = True
    if not cited:
        unknown.append("No matching pin citation.")


def _check(target, proposal, facts):
    matches = [part for part in facts.catalog if part.get("mpn") == proposal.mpn]
    if len(matches) != 1:
        return Review("unknown", target, proposal, ("No unique catalog part.",))
    part, = matches
    identity = dict(order_code=proposal.mpn, package=part.get("package"), revision=part.get("revision"))
    conflicts, unknown = [], []
    if not all(identity.values()):
        unknown.append("Incomplete part identity.")
    if isinstance(proposal, PartFilter):
        if target.kind != "part":
            conflicts.append("Expected an electrical class.")
        if target.kind == "part" and target.mpn and (
                not facts.board_pins
                or part.get("pin_map") != {p: f for p, (f, _) in facts.board_pins.items()}):
            conflicts.append("Incompatible replacement pin map.")
        _part_issues(proposal, part, facts.reports, identity, conflicts, unknown)
    else:
        _class_issues(proposal, part, target, facts, identity, conflicts, unknown)
    status = "conflict" if conflicts else "unknown" if unknown else "review"
    return Review(status, target, proposal, tuple(conflicts + unknown))


def suggest(selection: Selection, facts: LocalFacts, query: dict, *, approved: dict,
            restricted=(), service: Service | None = None) -> Review:
    """Send at most one request. Keep raw replies and credentials out of the review."""
    if service is None:
        return Review("off", selection)
    endpoint = service.endpoint
    if endpoint.protocol != "zenode" or not endpoint.keyed:
        return Review("invalid_profile", selection)
    try:
        fields = _payload(query, approved, restricted, selection, facts)
    except ValueError:
        return Review("invalid_query", selection)
    try:
        _, _, data = service.request(fields)
    except ServiceError as exc:
        return Review("unavailable", selection, issues=(str(exc),))
    except OSError:
        return Review("unavailable", selection, issues=("Cannot start the service.",))
    try:
        proposal = _parse(data)
    except (ValueError, RecursionError):
        return Review("invalid_reply", selection)
    if proposal is None:
        return Review("refused", selection)
    review = _check(selection, proposal, facts)
    if isinstance(proposal, PartFilter) and any(
            name in fields and fields[name] != getattr(proposal, name) for name in ("mpn", "package")):
        return Review("conflict", selection, proposal, review.issues + ("Query mismatch.",))
    return review
