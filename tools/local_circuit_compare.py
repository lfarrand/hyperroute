# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Common evidence and parity checks for optional local circuit advice backends."""
import re
import sqlite3
import subprocess
import tempfile

import local_circuit_llm as cpu
from local_circuit_llm import _json, _require


ARMS = ("without_example", "with_example")


def _authority(read):
    snapshot = read()
    routes = snapshot["route_hashes"]
    _require(isinstance(routes, dict) and routes
             and all(re.fullmatch("[0-9a-f]{64}", value) for value in routes.values())
             and isinstance(snapshot["verdicts"], dict) and snapshot["verdicts"],
             "Missing route hashes or reference verdicts")
    return _json(snapshot)


def prompts_for(evidence):
    request = cpu._request(evidence)
    requests = [dict(request, example=None), request]
    prompts = [("divider" if request["divider"] else "selection", "alone"),
               ("divider" if request["example"]["check"] == "ideal_divider" else "selection", "example")]
    return requests, prompts


def _check(requests, sentences, control):
    """Rebuild both replies. A partial match cannot release either answer."""
    _require(isinstance(sentences, list) and len(sentences) == 2
             and all(isinstance(sentence, str) for sentence in sentences)
             and len(_json(sentences)) <= cpu.MAX_OUTPUT, "Invalid reply")
    checked = [cpu._verify(req, cpu._proposal(req, sentence))
               for req, sentence in zip(requests, sentences)]
    return sum(answer["status"] == "verified" and _json(answer) == _json(control[arm])
               for arm, answer in zip(ARMS, checked))


def compare_backend(memory, selection, model, authoritative, host, run):
    """Read route hashes and all reference verdicts from a trusted caller at each boundary."""
    rows = []
    report = dict(status="unknown", host=host, variants=rows)
    try:
        evidence = memory.query(*selection)
        report["evidence"] = evidence
        if host["status"] not in ("available", "unprobed"):
            return report
        baseline = _authority(authoritative)

        def check_current():
            fresh = memory.query(*selection)
            report["evidence"] = fresh
            _require(_json(evidence) == _json(fresh), "Obsolete selection")
            _require(_authority(authoritative) == baseline, "Route hashes or verdicts changed")

        control = cpu.explain_selection(memory, *selection, model=model)
        check_current()
        _require(control["status"] == "verified" and control["without_example"]["status"] == "verified"
                 and _json(control["evidence"]) == _json(evidence), "No verified portable control")
        report["control_verified"] = 2
        report["authority_sha256"] = cpu._digest(baseline)
        with tempfile.TemporaryDirectory() as folder:
            run(folder, host, model, control, rows, check_current)
        check_current()
        if rows and all(row["status"] == "verified" for row in rows):
            report.update(status="verified", **{arm: control[arm] for arm in ARMS})
    except (OSError, sqlite3.Error, subprocess.SubprocessError, ValueError, TypeError, RuntimeError,
            RecursionError, KeyError) as exc:
        report["reason"] = str(exc)
        try:
            report["evidence"] = memory.query(*selection)
        except (OSError, sqlite3.Error, ValueError, RecursionError) as error:
            return dict(status="unknown", reason=type(error).__name__)
    return report
