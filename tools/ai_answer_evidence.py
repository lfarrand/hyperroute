# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Local readers for AnswerHost.evidence. Supply current host records only.

Return an empty reply on missing evidence. Never pass a model document path,
quotation, circuit condition, route request or command to these functions.
"""

import hashlib
import json
from pathlib import Path

import datasheet_claim_check as sheets
import route_request_preview as routes


def _receipt(turn, board, **fields):
    return json.dumps(dict(turn=turn, revision_sha256=hashlib.sha256(board).hexdigest(),
                           **fields), sort_keys=True, separators=(",", ":"))


def sheet_fault(turn, board, snapshot, review, root, finding_id):
    """Bind the approved finding to its actual page, document and circuit."""
    report = sheets.check(snapshot, review, root=root)
    for row in report["findings"]:
        if row["id"] != finding_id or row["status"] != "confirmed":
            continue
        claim = row["claim"]
        # Use the same local document checks and page extraction as item 481.
        digest, pages = sheets._document(Path(root), claim["document"])
        if digest != row["document_sha256"]:
            return ""
        page = pages[claim["page"] - 1]
        return _receipt(turn, board, id=finding_id, ref=claim["ref"], pin=claim["pin"],
                        net=claim["net"], page=claim["page"], document_sha256=digest,
                        page_sha256=hashlib.sha256(page.encode()).hexdigest(),
                        page_check=row["page_check"], circuit_check=row["circuit_check"],
                        status=row["status"])
    return ""


def check_opens(turn, revision, unconnected_items, net):
    """Resolve all open groups of one exact net. Never confirm or run a route."""
    job = routes.RouteRequests(revision, unconnected_items)
    selection = job.resolve(nets=[net])
    if (not isinstance(selection, routes.Selection) or not selection.candidates
            or any(edge.net != net for edge in selection.candidates)):
        return ""
    return _receipt(turn, revision.board, net=net, selection_sha256=selection.revision,
                    status="resolved")


def check_pin_class(turn, board, target, proposal, facts, root, documents):
    """Use item 434 locally. The host keys pin selections by ref and pin number.

    documents maps approved source IDs to (local name, approved SHA-256).
    Do not ask the service for a suggestion or produce an editor patch.
    """
    import ai_part_class_suggest as parts

    if (not isinstance(proposal, parts.ElectricalClass) or proposal.kind != "pin"
            or proposal.value not in ("power", "signal")
            or parts._check(target, proposal, facts).status != "review"):
        return ""
    source, page = proposal.citation.source, proposal.citation.page
    if source not in documents or type(page) is not int or page < 1:
        return ""
    name, approved = documents[source]
    digest, pages = sheets._document(Path(root), name)
    if not digest or digest != approved or page > len(pages):
        return ""
    return _receipt(turn, board, id=source, ref=target.object_id, pin=target.pin, net=target.net,
                    page=page, document_sha256=digest, status="review",
                    page_sha256=hashlib.sha256(pages[page - 1].encode()).hexdigest(),
                    **{"class": proposal.value})
