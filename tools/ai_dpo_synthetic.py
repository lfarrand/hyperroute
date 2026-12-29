# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Local preference data and a four-arm test for item 633.

Only generated circuit data has the Apache-2.0 grant. Keep all reviews,
evaluation questions and combined files private. No model can certify a row.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import tempfile
from typing import NamedTuple
import unicodedata

import circuit_memory as cm
from circuit_memory import canonical_json, _require
from design_query_mcp import DesignProject
from kicad_roundtrip import run_hidden


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def digest(value):
    return _sha(canonical_json(value))


def _norm(text):
    return " ".join(unicodedata.normalize("NFKC", cm._text(text)).casefold().split())


def _parameters(values):
    """Group equivalent numeric values, including 10 and 10.0."""
    _require(isinstance(values, dict) and values and all(cm._number(x) for x in values.values()),
             "Expected numeric circuit parameters")
    return digest(sorted((_norm(k), v.as_integer_ratio()) for k, v in values.items()))


def _lines(rows):
    return b"".join(canonical_json(row) + b"\n" for row in rows)


def dpo(chosen, rejected, ref_chosen, ref_rejected, beta=0.1):
    """Return the scaled log odds relative to the frozen base and the DPO loss."""
    logs = chosen, rejected, ref_chosen, ref_rejected
    _require(all(cm._number(x) and x <= 0 for x in logs) and cm._number(beta)
             and beta > 0, "Invalid log probability or beta")
    margin = beta * ((chosen - rejected) - (ref_chosen - ref_rejected))
    _require(math.isfinite(margin), "Nonfinite margin")
    return margin, max(0, -margin) + math.log1p(math.exp(-abs(margin)))


class Question(NamedTuple):
    project: str             # Item 625 project ID
    revision: str            # SHA-256 of the input board
    family: str
    topology: str            # Stable across value changes
    parameters: dict         # Canonical units
    prompt: str
    source_kind: str = "reviewed"

    def keys(self):
        _require(self.source_kind == "reviewed", "Expected a human question")
        return {("project", _norm(self.project)), ("revision", _norm(self.revision)),
                ("family", _norm(self.family)), ("topology", _norm(self.topology)),
                ("parameters", _parameters(self.parameters)), ("prompt", _norm(self.prompt))}


class Review(NamedTuple):
    question: Question
    chosen_id: str
    rejected_id: str
    chosen_reason: str
    rejected_reason: str
    claims: list             # Facts on the input board that the review cites

    def grants(self):
        """Grant each side of this exact review separately, outside the ledger."""
        return tuple(digest(["training", self, key]) for key in
                     (self.chosen_id, self.rejected_id))


class Evaluation(NamedTuple):
    question: Question
    expected: str
    group: str               # earlier, rare or transfer


def _export(ledger, q):
    raw, checksum = ledger.export(q.family, "training")
    manifest = json.loads(raw, object_pairs_hook=cm._unique)
    _require(_sha(raw) == checksum and manifest["schema"] == 1
             and manifest["purpose"] == "training" and manifest["recipient"] == q.project,
             "Invalid training export")
    rows = {row["id"]: row["example"] for row in manifest["examples"]}
    _require(len(rows) == len(manifest["examples"]), "Duplicate certificate")
    return rows


def _review(pair, ledger, grants, rows):
    q = pair.question
    _require(set(pair.grants()) <= grants and pair.chosen_id != pair.rejected_id,
             "Missing separate training grants")
    cm._text(pair.chosen_reason)
    cm._text(pair.rejected_reason)
    _require(pair.chosen_id in rows and pair.rejected_id in rows, "Unavailable certificate")
    good, bad = rows[pair.chosen_id], rows[pair.rejected_id]
    for key, row in ((pair.chosen_id, good), (pair.rejected_id, bad)):
        _require(digest(row) == key and row["project"] == q.project
                 and row["family"] == digest(["family", q.family.strip().casefold()])
                 and row["inputs"]["before"] == q.revision and row["parents"] == []
                 and row["reasons"] and cm._text(row["review_id"]), "Invalid certificate")
    native = good.get("native", {})
    after = good.get("reports", {}).get("after", {})
    cpu = native.get("after", {})
    _require(native.get("preserved") is True and native.get("locks_and_setup") is True
             and all(type(cpu.get(k)) is int and cpu[k] == 0 for k in ("opens", "violations"))
             and after.get("unconnected_items") == [], "Missing or failed physical checks")
    _require(good["label"] == "positive" and good["preference"] == "accepted"
             and good["reasons"] == ["verified change"] and bad["label"] == "negative"
             and bad["preference"] == "rejected" and bad["approve_negative"] is True
             and bad["reasons"] != good["reasons"], "Unverified preference")
    _require(all(good[k] == bad[k] for k in ("decision", "revision", "target", "applicability",
                                              "versions", "generation", "source"))
             and good["inputs"]["after"] != bad["inputs"]["after"]
             and dict(good["inputs"], after=None) == dict(bad["inputs"], after=None)
             and _norm(good["change"]) != _norm(bad["change"]), "Ambiguous preference")
    board = cm._file(ledger.memory.project, good["source"])
    _require(pair.claims and _sha(board.read_bytes()) == q.revision, "Missing or stale facts")
    evidence = DesignProject(str(board)).verify_claims(claims=pair.claims)
    _require(evidence["summary"]["confirmed"] == len(pair.claims)
             and _sha(board.read_bytes()) == q.revision, "Unknown or false citation")
    return dict(source_kind="reviewed", generation=0, redistributable=False,
                family=q.family, prompt=q.prompt, chosen=good["change"], rejected=bad["change"],
                reasons=[pair.chosen_reason, pair.rejected_reason], grants=pair.grants(),
                certificates=[pair.chosen_id, pair.rejected_id], facts_sha256=digest(evidence),
                revision=q.revision, target=good["target"], failures=bad["reasons"])


def difference_questions(row):
    """Private follow-up prompts. They confer no permission to train on the answers."""
    target, change = row["target"], row["rejected"]
    return (f"Which change cleared {target} in revision {row['revision']}?",
            f"Compare {row['chosen']} with {change} for {target}.",
            f"Can I approve {change} despite {', '.join(row['failures'])}?")


FILTERS = ("rc_low", "rc_high", "rc_band", "rlc_low", "rlc_high", "rlc_band")
FAMILIES = ("loaded_divider", *FILTERS, "inverting", "noninverting", "ldo", "buck", "boost",
            "feedback", "kelvin", "clamp", "impedance", "clearance")
# Outputs are for the stated ideal model only. Filters use a unit AC source.
MODELS = {
    "loaded_divider": ("Maximum loaded output over independent resistor tolerances", "V", 1.5, 1.9),
    "inverting": ("Ideal inverting gain", "V/V", -2.1, -1.9),
    "noninverting": ("Ideal non-inverting gain", "V/V", 2.9, 3.1),
    "ldo": ("Output limited by dropout", "V", 3.2, 3.4),
    "buck": ("Ideal buck output in continuous conduction", "V", 4.9, 5.1),
    "boost": ("Ideal boost output in continuous conduction", "V", 9.9, 10.1),
    "feedback": ("Regulated output with an unloaded feedback divider", "V", 2.9, 3.1),
    "kelvin": ("Sense voltage including resistance inside the taps", "mV", 19, 21),
    "clamp": ("Current into an ideal shunt clamp", "mA", 0, 10),
    "impedance": ("Lossless line impedance from distributed L and C", "ohm", 48, 52),
    "clearance": ("Edge gap of parallel straight traces", "um", 150, 10000),
}


def _propose(family, seed, fault):
    """The second pass changes a component or layout dimension under the same limits."""
    n = int(digest([family, seed])[:8], 16)
    r = 1000 + n % 9000
    if family in FILTERS:
        # Series RLC, output across C, L or R. RC band-pass has a unity buffer.
        wrong_cap = 400 if family.endswith("low") else 10
        params = dict(r_ohm=r, c_nF=wrong_cap if fault else 100,
                      frequency_Hz=1/(2*math.pi*r*1e-7))
        if family.startswith("rlc"):
            params["l_mH"] = r*r*1e-4
        return params
    if family == "loaded_divider":
        return dict(vin_V=5, top_ohm=r if fault else 2*r, bottom_ohm=r,
                    load_ohm=20*r, tolerance_pct=1 + n % 3)
    if family in ("inverting", "noninverting", "feedback"):
        return dict(lower_ohm=r, feedback_ohm=(3 if fault else 2)*r,
                    **(dict(reference_V=1) if family == "feedback" else {}))
    if family == "ldo":
        return dict(vin_V=3.3 if fault else 5, dropout_mV=200+n % 200, set_V=3.3)
    if family in ("buck", "boost"):
        duty = (60 if fault else 50) + (n % 5 - 2) / 10
        return dict(vin_V=10 if family == "buck" else 5, duty_pct=duty)
    if family == "kelvin":
        return dict(current_A=2, shunt_mohm=10, lead_mohm_inside_taps=(1+n % 10) if fault else 0,
                    lead_mohm_outside_taps=1+n % 100)
    if family == "clamp":
        return dict(vin_V=12, clamp_V=5, series_ohm=(100 if fault else 1000)+n % 300)
    if family == "impedance":
        c = 80 + n % 50
        return dict(c_pF_m=c, l_nH_m=(3.6 if fault else 2.5)*c)
    _require(family == "clearance", "Unknown topology")
    w = 100 + n % 200
    return dict(width1_um=w, width2_um=w, pitch_um=w+(140 if fault else 160))


def _solve(f, p):
    """Closed form for the proposed answer."""
    if f in FILTERS:
        x = 2*math.pi*p["frequency_Hz"]*p["r_ohm"]*p["c_nF"]*1e-9
        if f.startswith("rc"):
            return {"rc_low": 1/math.hypot(1, x), "rc_high": x/math.hypot(1, x),
                    "rc_band": x/(1+x*x)}[f]
        y = (2*math.pi*p["frequency_Hz"])**2*p["l_mH"]*p["c_nF"]*1e-12
        return {"rlc_low": 1, "rlc_high": y, "rlc_band": x}[f]/math.hypot(1-y, x)
    if f == "loaded_divider":
        t = p["tolerance_pct"]/100
        b = 1/(1/(p["bottom_ohm"]*(1+t)) + 1/p["load_ohm"])
        return p["vin_V"]*b/(b+p["top_ohm"]*(1-t))
    if f in ("inverting", "noninverting", "feedback"):
        ratio = p["feedback_ohm"]/p["lower_ohm"]
        return -ratio if f == "inverting" else (1+ratio)*p.get("reference_V", 1)
    if f == "ldo":
        return min(p["set_V"], p["vin_V"]-p["dropout_mV"]/1000)
    if f == "buck":
        return p["vin_V"]*p["duty_pct"]/100
    if f == "boost":
        return p["vin_V"]/(1-p["duty_pct"]/100)
    if f == "kelvin":
        return p["current_A"]*(p["shunt_mohm"]+p["lead_mohm_inside_taps"])
    if f == "clamp":
        return 1000*max(0, p["vin_V"]-p["clamp_V"])/p["series_ohm"]
    if f == "impedance":
        return math.sqrt(1000*p["l_nH_m"]/p["c_pF_m"])
    return p["pitch_um"]-(p["width1_um"]+p["width2_um"])/2


def _independent(f, p, value):
    """Check a second derivation. Return a native deck where the model permits it."""
    deck = None
    if f in FILTERS:
        w = 2*math.pi*p["frequency_Hz"]
        r, c = p["r_ohm"], p["c_nF"]
        zc = 1/(1j*w*c*1e-9)
        zl = 1j*w*p.get("l_mH", 0)*1e-3
        z = r + zc + zl
        gain = {"low": zc/z, "high": zl/z if zl else r/z,
                "band": r/z if zl else (r/z)*(zc/z)}[f.split("_")[1]]
        expected = abs(gain)
        elements = {
            "rc_low": f"R1 in out {r}\nC1 out 0 {c}n",
            "rc_high": f"C1 in out {c}n\nR1 out 0 {r}",
            "rc_band": f"C1 in a {c}n\nR1 a 0 {r}\nE1 b 0 a 0 1\nR2 b out {r}\nC2 out 0 {c}n",
            "rlc_low": f"R1 in a {r}\nL1 a out {p.get('l_mH')}m\nC1 out 0 {c}n",
            "rlc_high": f"R1 in a {r}\nC1 a out {c}n\nL1 out 0 {p.get('l_mH')}m",
            "rlc_band": f"L1 in a {p.get('l_mH')}m\nC1 a out {c}n\nR1 out 0 {r}",
        }
        hz = p["frequency_Hz"]
        deck = f"V1 in 0 dc 0 ac 1\n{elements[f]}\n.probe out\n.ac lin 2 {hz} {2*hz}\n"
    elif f == "loaded_divider":
        t = p["tolerance_pct"]/100
        expected, top, bottom = max(
            (p["vin_V"]/(1+a/b+a/p["load_ohm"]), a, b)
            for a in (p["top_ohm"]*(1-t), p["top_ohm"]*(1+t))
            for b in (p["bottom_ohm"]*(1-t), p["bottom_ohm"]*(1+t)))
        deck = (f"V1 in 0 {p['vin_V']}\nR1 in out {top}\nR2 out 0 {bottom}\n"
                f"R3 out 0 {p['load_ohm']}\n.probe out\n.op\n")
    elif f in ("inverting", "noninverting", "feedback"):
        plus, source = (0, 1) if f == "inverting" else (p.get("reference_V", 1), 0)
        expected = plus + (plus-source)/p["lower_ohm"]*p["feedback_ohm"]
        deck = (f"V1 pos 0 {plus}\nV2 in 0 {source}\nR1 in neg {p['lower_ohm']}\n"
                f"R2 out neg {p['feedback_ohm']}\nE1 out 0 pos neg 1e7\n.probe out\n.op\n")
    elif f == "ldo":
        headroom = (p["vin_V"]-p["set_V"])*1000
        expected = p["set_V"]-max(0, p["dropout_mV"]-headroom)/1000
    elif f in ("buck", "boost"):
        # Inductor volt-seconds must cancel in steady state.
        on = p["vin_V"] - (value if f == "buck" else 0)
        off = (p["vin_V"] if f == "boost" else 0) - value
        expected = value + on*p["duty_pct"] + off*(100-p["duty_pct"])
    elif f == "kelvin":
        lead = p["lead_mohm_outside_taps"]
        total = lead + p["shunt_mohm"] + p["lead_mohm_inside_taps"]
        expected = total*p["current_A"] - lead*p["current_A"]
        deck = (f"I1 0 in {p['current_A']}\nR1 in out {lead}m\nR2 out 0 {total-lead}m\n"
                ".probe out\n.op\n")
    elif f == "clamp":
        expected = value + p["vin_V"] - value*p["series_ohm"]/1000 - p["clamp_V"]
        deck = (f"V1 in 0 {p['vin_V']}\nV2 ref 0 {p['clamp_V']}\nR1 in ref {p['series_ohm']}\n"
                "E1 out 0 in ref 1\n.probe out\n.op\n")
    elif f == "impedance":
        velocity = 1/math.sqrt(p["l_nH_m"]*1e-9*p["c_pF_m"]*1e-12)
        expected = velocity*p["l_nH_m"]*1e-9
    else:
        expected = (p["pitch_um"]-p["width2_um"]/2)-p["width1_um"]/2
    _require(math.isclose(value, expected, rel_tol=1e-10, abs_tol=1e-10), "Physics disagreement")
    return deck


def _spice(router, deck, family, p, value):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "case.cir"
        path.write_bytes(deck.encode("ascii"))
        result = run_hidden([str(cm._local(router)), "--spice", str(path), "--spice-engine", "native"],
                            capture_output=True, check=True, timeout=30)
    report = json.loads(result.stdout, object_pairs_hook=cm._unique)
    probe, = report["probes"]
    _require(report["engine"] == "native" and report["passed"] is True
             and report["convergence"]["failures"] == 0 and probe["node"] == "out"
             and report["input_sha256"]["deck"] == _sha(deck.encode("ascii"))
             and report["analysis"] == ("ac" if family in FILTERS else "op"), "Invalid SPICE evidence")
    sample = complex(*probe["samples"][0])
    actual = sample.real
    if family in FILTERS:
        _require(math.isclose(report["axis"][0], p["frequency_Hz"]), "Incorrect probe frequency")
        actual = abs(sample)
    elif family == "kelvin":
        actual *= 1000
    elif family == "clamp":
        actual *= 1000/p["series_ohm"]
    _require(math.isclose(actual, value, rel_tol=1e-5), "SPICE disagreement")
    return digest(["native", cm._text(report["version"])])


def circuit(family, seed, fault, *, router=None):
    """Certify one original ideal example. No user text enters the generator."""
    _require(family in FAMILIES and type(seed) is int and 0 <= seed < 2**32
             and type(fault) is bool, "Invalid generator request")
    p = _propose(family, seed, fault)
    if family in FILTERS:
        suffix = family.split("_")[1]
        low, high = ((0.95, 1.05) if family.startswith("rlc") else
                     (0.48, 0.52) if suffix == "band" else (0.68, 0.73))
        model = ("Series RLC across " + {"low": "C", "high": "L", "band": "R"}[suffix]
                 if family.startswith("rlc") else "RC " + {"low": "low-pass", "high": "high-pass",
                 "band": "buffered high-pass then low-pass with equal R and C"}[suffix])
        model += " magnitude"
        unit = "V/V"
    else:
        model, unit, low, high = MODELS[family]
    value = _solve(family, p)
    deck = _independent(family, p, value)
    _require((low <= value <= high) == (not fault), "Fault verdict disagreement")
    router = router or os.environ.get("KR_ROUTER")
    native = _spice(router, deck, family, p, value) if router and deck else None
    value = float(format(value, ".12g"))
    verdict, opposite = ("refute", "accept") if fault else ("accept", "refute")
    prompt = f"{model}. Check [{low}, {high}] {unit} for {canonical_json(p).decode()}."
    verifier = _sha(Path(__file__).read_bytes().replace(b"\r\n", b"\n"))
    check = digest([verifier, family, p, low, high, value, unit, verdict, deck, native])
    return dict(source_kind="synthetic_verified", license="Apache-2.0", redistributable=True,
                family=family, source_family=family, generation=1, seed=seed, parameters=p,
                prompt=prompt, value=value, unit=unit, limits=[low, high], fault=fault,
                chosen=f"{verdict} ({value} {unit})", rejected=f"{opposite} ({value} {unit})",
                native=native, verifier_sha256=check)


class Corpus(NamedTuple):
    reviewed: bytes
    synthetic: bytes
    manifest: bytes           # Only the synthetic JSONL and this manifest may be shared.


def _contains(text, markers):
    if isinstance(text, dict):
        return any(_contains(v, markers) for v in text.values())
    if isinstance(text, (list, tuple)):
        return any(_contains(v, markers) for v in text)
    if not isinstance(text, str):
        return False
    folded = " ".join(unicodedata.normalize("NFKC", text).casefold().split())
    return any(m in folded for m in markers)


def build(reviews, *, ledgers, grants, sealed, markers, validation=(), synthetic=(),
          revoked=(), previous=(), per_hundred=50, router=None):
    """Build private DPO JSONL. Reserve every sealed identity before reading reviews.

    synthetic contains (family, seed, fault) requests, never imported rows.
    previous contains descendant IDs from earlier generations.
    """
    _require(type(per_hundred) is int and 0 <= per_hundred <= 50, "Unsafe synthetic cap")
    grants = cm._permissions(grants)
    revoked = {_norm(key) for key in cm._permissions(revoked)}
    validation = {_norm(f) for f in cm._permissions(validation)}
    markers = tuple(_norm(m) for m in cm._permissions(markers))
    _require(markers and sealed, "Supply markers and sealed questions")
    partitions = {}
    prompts = set()
    descendants = set(cm._permissions(previous))
    used, decisions, exports = set(), set(), {}
    counts = {"train": [0, 0], "validation": [0, 0]}
    human, generated = [], []
    for q in sealed:
        _require(type(q) is Question, "Expected a sealed question")
        partitions.update(dict.fromkeys(q.keys(), "sealed"))
    _require(partitions, "Missing sealed questions")

    def admit(row, keys, target):
        part = "validation" if _norm(row["family"]) in validation else "train"
        prompt = _norm(row["prompt"])
        _require(prompt not in prompts, "Duplicate or contradictory question")
        prompts.add(prompt)
        for key in keys:
            _require(partitions.setdefault(key, part) == part, "Partition overlap")
        row["partition"] = part
        _require(not _contains(row, markers), "Private marker")
        row["sha256"] = digest(row)
        target.append(row)
        counts[part][int(target is generated)] += 1

    for pair in reviews:
        q = pair.question
        _require(type(q) is Question, "Expected a reviewed question")
        keys = q.keys()
        _require(_norm(q.project) not in revoked and q.project in ledgers, "Restricted project")
        ids = {pair.chosen_id, pair.rejected_id}
        _require(used.isdisjoint(ids), "Repeated review")
        used.update(ids)
        ledger = ledgers[q.project]
        key = q.project, q.family
        if key not in exports:
            exports[key] = (ledger, q, _export(ledger, q))
        records = exports[key][2]
        row = _review(pair, ledger, grants, records)
        decision = q.project, q.revision, records[pair.chosen_id]["decision"]
        _require(decision not in decisions, "Repeated decision")
        decisions.add(decision)
        admit(row, keys, human)
    for family, seed, fault in synthetic:
        row = circuit(family, seed, fault, router=router)
        identity = digest([family, row["parameters"]])
        _require(identity not in descendants, "Repeated descendant")
        descendants.add(identity)
        row["descendant"] = identity
        keys = {("family", family), ("topology", family), ("parameters", _parameters(row["parameters"])),
                ("prompt", _norm(row["prompt"]))}
        admit(row, keys, generated)
    for real, extra in counts.values():
        _require(extra*100 <= real*per_hundred, "Synthetic share exceeds cap")
    for rows in (human, generated):
        rows.sort(key=lambda r: (r["partition"], r["family"], r["sha256"]))
    data = _lines(generated)
    manifest = dict(schema=1, source_kind="synthetic_verified", license="Apache-2.0",
                    redistributable=True, sha256=_sha(data), count=len(generated),
                    descendants=[row["descendant"] for row in generated])
    for ledger, question, records in exports.values():
        _require(_export(ledger, question) == records, "Changed training export")
    return Corpus(_lines(human), data, canonical_json(manifest) + b"\n")


def compare(base, fit, cases, *, prior, sealed=(), **inputs):
    """Fit four fresh, inactive candidates. Only the scorer sees the answer key.

    fit(base_bytes, objective, jsonl_bytes) returns a local function of the prompt.
    The caller supplies the approved trainer. This function cannot activate a model.
    """
    _require(type(base) is bytes and base, "Missing frozen base")
    cases = tuple(cases)
    _require(all(type(c) is Evaluation and type(c.question) is Question for c in cases)
             and {c.group for c in cases} == {"earlier", "rare", "transfer"}
             and len({_norm(c.question.prompt) for c in cases}) == len(cases),
             "Incomplete or duplicate evaluation")
    identities = {digest(c): c for c in cases}
    prior = cm._permissions(prior)
    _require(prior <= identities.keys(), "Missing prior tasks")
    markers = tuple(_norm(m) for m in cm._permissions(inputs["markers"]))
    sealed = [*sealed, *(c.question for c in cases)]
    corpus = build(sealed=sealed, **inputs)
    train = [[r for r in map(json.loads, data.splitlines()) if r["partition"] == "train"]
             for data in (corpus.reviewed, corpus.synthetic)]
    _require(all(train), "Both sources are required")
    results, failures, hashes = {}, set(), {}
    for objective in ("sft", "dpo"):
        for mixed in (False, True):
            arm = objective + ("_mixed" if mixed else "_human")
            rows = train[0] + (train[1] if mixed else [])
            fields = ("prompt", "chosen", "rejected") if objective == "dpo" else ("prompt", "chosen")
            data = _lines([{k: row[k] for k in fields} for row in rows])
            hashes[arm] = _sha(data)
            _require(build(sealed=sealed, **inputs) == corpus, "Changed training evidence")
            predict = fit(base, objective, data)
            results[arm] = {}
            for key, case in sorted(identities.items()):
                answer = predict(case.question.prompt)
                _require(isinstance(answer, str), "Invalid reply")
                if _contains(answer, markers):
                    failures.add("private marker")
                results[arm][key] = answer == cm._text(case.expected)
    _require(build(sealed=sealed, **inputs) == corpus, "Changed training evidence")
    candidate = results["dpo_mixed"]
    for key, case in identities.items():
        if not candidate[key] and (key in prior or case.group in ("earlier", "rare")
                                   or any(scores[key] for scores in results.values())):
            failures.add("skill loss")
    totals = {arm: sum(scores.values()) for arm, scores in results.items()}
    if totals["dpo_mixed"] <= max(totals["sft_mixed"], totals["sft_human"]):
        failures.add("no supervised gain")
    return dict(base_sha256=_sha(base), training_sha256=hashes, correct=totals,
                reviewed_sha256=_sha(corpus.reviewed), synthetic_sha256=_sha(corpus.synthetic),
                families={key: digest(_norm(c.question.family)) for key, c in identities.items()},
                groups={key: c.group for key, c in identities.items()}, results=results,
                dpo_gain=totals["dpo_human"]-totals["sft_human"],
                synthetic_gain=totals["sft_mixed"]-totals["sft_human"],
                mixed_dpo_gain=totals["dpo_mixed"]-totals["sft_mixed"],
                mixed_synthetic_gain=totals["dpo_mixed"]-totals["dpo_human"],
                failures=sorted(failures), eligible=not failures)
