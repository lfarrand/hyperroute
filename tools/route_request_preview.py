# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Resolve local requests for a saved board (item 472).

Supply Revision.read(path) and KiCad's unconnected_items for that revision.
Show the candidates before confirmation. The trusted caller can use the returned
argv, job.dsn and nets.txt in a private directory, then review the local job.ses.
Only the separate RoutePreview.accept(names) operation can change the board.

No model transport lives here. An approved helper can supply a decoded reply
after consent for that transfer. It can select only indices in the displayed list.
"""
from __future__ import annotations

from collections import defaultdict
from dataclasses import dataclass
import hashlib
import re

from route_preview_select import Revision, RoutePreview, ns, ordered, rt


@dataclass(frozen=True, order=True)
class Pad:
    ref: str
    number: str
    uuid: str


@dataclass(frozen=True, order=True)
class Connection:
    pad_a: Pad
    pad_b: Pad
    net: str


@dataclass(frozen=True)
class Selection:
    revision: str
    candidates: tuple[Connection, ...]


@dataclass(frozen=True)
class Clarification:
    reason: str
    prompt: str
    candidates: tuple[Connection, ...]


def _connections(board, items):
    """Check that the reported edges form a tree over the actual groups of each net."""
    if ns.open_count(items) is None:
        raise ValueError("KiCad can truncate this report.")
    off = {id(p) for p, _ in ns.off_board_pads_from_board(board, rt.pad_place)}
    excluded = {i for i, p in enumerate(board["pads"]) if id(p) in off}
    groups = defaultdict(list)
    by_uuid = defaultdict(list)
    for net, (pads, copper, clusters) in ns._copper_clusters(board, excluded).items():
        for cluster in clusters:
            members = [board["pads"][pads[i]] for i in cluster if i < len(pads)]
            group = len(groups[net])
            if members:
                groups[net].append(group)
            for i in cluster:
                owner = copper[i].owner
                # A track or via identifies a pad only in a single-pad group.
                pad = owner if i < len(pads) else members[0] if len(members) == 1 else None
                uid = owner["node"].find("uuid") or owner["node"].find("tstamp")
                if uid and uid.atom(1):
                    by_uuid[uid.atom(1)].append((net, group, pad))

    def endpoint(end):
        matches = by_uuid.get(end.get("uuid"), ())
        if len(matches) != 1:
            raise ValueError("Cannot identify the endpoint UUID.")
        net, group, pad = matches[0]
        if pad is None:
            raise ValueError("Cannot identify one pad for the copper endpoint.")
        return net, group, Pad(pad["ref"], pad["number"], pad["uuid"])

    edges = defaultdict(list)
    result = []
    for item in items:
        if len(item["items"]) != 2:
            raise ValueError("Cannot identify both pads of an open connection.")
        (net, a, pad_a), (other, b, pad_b) = map(endpoint, item["items"])
        if net != other or a == b:
            raise ValueError("The endpoints must be separate pad groups of one net.")
        edges[net].append((a, b))
        result.append(Connection(pad_a, pad_b, net))
    for net, ids in groups.items():
        if ids and (len(edges[net]) != len(ids) - 1
                    or len(ordered.preview.cs.canonical_pad_groups(ids, edges[net])) != 1):
            raise ValueError("Incomplete or inconsistent open pad groups on " + net)
    return tuple(sorted(result))


def _digest(revision, connections):
    # Include missing rule files, the board identity and the exact index-to-pad map.
    digest = hashlib.sha256()
    for data in (str(revision.path).encode(), revision.board, *revision.rules,
                 repr(connections).encode()):
        digest.update((-1 if data is None else len(data)).to_bytes(8, "big", signed=True))
        if data is not None:
            digest.update(data)
    return digest.hexdigest()


@dataclass(frozen=True)
class PreviewPlan:
    revision: Revision
    nets: tuple[str, ...]
    argv: tuple[str, ...]
    dsn: bytes
    nets_txt: bytes

    def review(self, session_text, *, pairs=(), dependencies=()):
        """Check a local result. Each result needs its own choice of nets to accept."""
        self.revision.check()
        changes = ordered.session_copper.changes(self.dsn.decode(), session_text)
        names = {ns._dsn_net_name(n): n for n in self.nets}
        for item in changes["add"] + changes["remove"]:
            if item["net"] not in names:
                raise ValueError("The session changed an unselected net.")
            item["net"] = names[item["net"]]
        return RoutePreview(self.revision, changes, nets=self.nets, pairs=pairs, dependencies=dependencies)


class RouteRequests:
    def __init__(self, revision, unconnected_items):
        revision.check()
        self._revision = revision
        self._board = ns.parse_board(revision.board.decode(), str(revision.path))
        self.connections = _connections(self._board, unconnected_items)
        self.digest = _digest(revision, self.connections)
        revision.check()

    def last(self, text):
        """The only local text grammar. A count never selects an arbitrary suffix."""
        match = re.fullmatch(r"Route the last ([1-9][0-9]*) connections?", text, re.IGNORECASE)
        if not match:
            raise ValueError("Expected a route request with a positive count.")
        return self.resolve(count=int(match[1]))

    def resolve(self, *, count=None, nets=(), endpoints=()):
        """Match exact names or sheet-local names. Endpoints are displayed Connection values."""
        self._revision.check()
        if count is not None and (type(count) is not int or count < 1):
            raise ValueError("Expected a positive integer count.")
        if (type(nets) not in (tuple, list) or type(endpoints) not in (tuple, list)
                or any(type(n) is not str or not n for n in nets)
                or any(type(e) is not Connection for e in endpoints)
                or not (nets or endpoints or count)):
            raise ValueError("Expected a typed selection of open connections.")
        endpoints = set(endpoints)
        if not endpoints.issubset(self.connections):
            raise ValueError("Select endpoints from this revision.")
        named = set()
        ambiguous = False
        for name in nets:
            matches = {e.net for e in self.connections if name in (e.net, e.net.rsplit("/", 1)[-1])}
            if not matches:
                raise ValueError("No open net matches this name.")
            ambiguous |= len(matches) > 1
            named.update(matches)
        selected = named | {e.net for e in endpoints}
        candidates = tuple(e for e in self.connections if not selected or e.net in selected)
        if ambiguous:
            return Clarification("ambiguous", "Select the exact net names.", candidates)
        net_count = len({e.net for e in candidates})
        if count is not None and (count != len(candidates) or count != net_count):
            prompt = (f"You requested {count}. The board has {len(candidates)} matching connections "
                      f"on {net_count} nets. Select the exact nets.")
            return Clarification("count", prompt, candidates)
        # --only-nets cannot limit routing to one edge of a multi-group net.
        if endpoints and any(e not in endpoints and e.net not in named for e in candidates):
            return Clarification("whole_net", "Confirm all endpoints of each net.", candidates)
        return Selection(self.digest, candidates)

    def model_reply(self, reply, *, enabled=False, count=None):
        """Accept only a revision and zero-based integer indices. No actions or strings."""
        if enabled is not True:
            raise ValueError("The model is off.")
        if (type(reply) is not dict or set(reply) != {"revision", "connections"}
                or type(reply["revision"]) is not str or reply["revision"] != self.digest):
            raise ValueError("Invalid or stale model selection.")
        ids = reply["connections"]
        if (type(ids) is not list or not ids
                or any(type(i) is not int or not 0 <= i < len(self.connections) for i in ids)
                or len(set(ids)) != len(ids)):
            raise ValueError("Expected distinct open connection indices.")
        return self.resolve(endpoints=[self.connections[i] for i in ids], count=count)

    def confirm(self, selection, *, confirmed=False):
        """Prepare identical local inputs for a manual or translated selection."""
        self._revision.check()
        if (confirmed is not True or type(selection) is not Selection
                or selection.revision != self.digest or not selection.candidates
                or self.resolve(endpoints=selection.candidates) != selection):
            raise ValueError("Confirm a complete selection for the current revision.")
        rules = [{"net": c.net, "priority": 0} for c in selection.candidates]
        names = tuple(row["net_name"] for row in ordered.resolve_selection(self._board, rules))
        targets = [ns._dsn_net_name(n) for n in names]
        path = str(self._revision.path)
        text, _ = ns.strip_pcb_text(self._revision.board.decode(), keep_pours=True,
                                    keep_tracks=True, board_path=path)
        dsn = ns.export_dsn_text(text, "job.dsn", board_path=path, keep_pours=True, keep_tracks=True,
                                 hole_clearance_um=rt._project_hole_clearance_um(path))
        if not set(targets) <= ordered.session_copper.dsn_nets(dsn):
            raise ValueError("The DSN does not contain all selected nets.")
        _, argv = rt.router_command("hyperroute", "job.dsn", "job.ses", "job.route.json",
                                    rt.project_rules(path), ["--only-nets", "@nets.txt"])
        self._revision.check()
        return PreviewPlan(self._revision, names, tuple(argv), dsn.encode(),
                           "".join(n + "\n" for n in targets).encode())
