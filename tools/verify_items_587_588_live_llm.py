#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline development qualification. No release packs, private projects or production seals."""
import argparse
from collections import Counter
from contextlib import closing, contextmanager, redirect_stderr, redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
from unittest.mock import patch

import ai_e2e_hardware_qa as qa
import circuit_memory as cm
import local_circuit_eval as ev
import local_circuit_llm as llm

ROOT = Path(__file__).resolve().parents[1]
CONTROL = ROOT / "bench/sweeps/2026-12-17_item94-escape-lanes/fixture"
MODEL = "270cba1bd5109f42d03350f60406024560464db173c0e387d91f0426d3bd256d"
WORKER = "79e5674c895d8e87c4262654a39de175c6fc62885461c05cb315e67b3838aa53"
LLAMA = "302731dbe3586c609687353c2ae4e9089dcb2943752674e04f1c586c4fdd1509"
METAL = "947866c126c678d107275e0db2e38b08e5ed656ef09e0774a4cbe693ff4ac9b9"
FAMILIES = ("buck feedback divider", "USB-C ESD clamp", "crystal load pair",
            "differential termination")
DIVIDER, PINS = "ideal_divider", "selected_pin_map"
require = qa.require


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def private_check(marker, *channels):
    """Check raw logs, reconstructed tokens, and decoded JSON including its keys."""
    for channel in channels:
        if isinstance(channel, bytes):
            channel = channel.decode("utf-8", "replace")
        if not isinstance(channel, str):
            channel = cm.canonical_json(channel).decode()
        require(marker and marker.casefold() not in channel.casefold(), "Private marker disclosed")


def physical(folder=CONTROL):
    drc = folder / "micro.drc.json"
    verdict = qa.parse(drc.read_text(encoding="utf-8"))
    return dict(board_sha256=sha(folder / "micro.kicad_pcb"), copper_sha256=sha(folder / "out.ses"),
                verdict_sha256=sha(drc), violations=len(verdict["violations"]),
                open_connections=len(verdict["unconnected_items"]))


def unchanged(before, after):
    require(cm.canonical_json(before) == cm.canonical_json(after), "Changed physical evidence")


def project(root, name, family, *, offset=0, monitors=0, partition="development"):
    """Small synthetic selections. Only the divider has a supported numerical check."""
    parts, nets = {}, {}

    def part(prefix, role, value, unit, ends):
        ref = prefix + str(offset + len(parts) + 1)
        pins = {str(i): dict(net=n, role="terminal", polarity="passive")
                for i, n in enumerate(ends, 1)}
        parts[ref] = dict(role=role, fitted=True, value=value, unit=unit, pins=pins)

    if family == FAMILIES[0]:
        part("R", "resistor", 20000, "ohm", ["VOUT", "FB"])
        part("R", "resistor", 10000 + 100 * monitors, "ohm", ["FB", "GND"])
        ports = [("VOUT", "reference", "+"), ("FB", "output", "+"), ("GND", "return", "-")]
    elif family == FAMILIES[1]:
        part("D", "clamp", 5, "V", ["DP", "DM", "GND"])
        ports = [("DP", "data", "+"), ("DM", "data", "-"), ("GND", "return", "-")]
    elif family == FAMILIES[2]:
        part("C", "capacitor", 12, "pF", ["XI", "GND"])
        part("C", "capacitor", 12, "pF", ["XO", "GND"])
        ports = [("XI", "input", "+"), ("XO", "output", "+"), ("GND", "return", "-")]
    else:
        part("R", "resistor", 100, "ohm", ["RX+", "RX-"])
        ports = [("RX+", "receiver", "+"), ("RX-", "receiver", "-")]
    refs = tuple(parts)
    for n, role, polarity in ports:
        nets[n] = dict(role=role, polarity=polarity)
    nets[ports[0][0]]["limits"] = dict(min=0, max=5.1 if family == FAMILIES[0] else 3.3, unit="V")
    for i in range(monitors):
        part("J", "monitor" + str(i), 1, "input", ["FB"])
    folder = root / name
    folder.mkdir()
    design = folder / "design.sch"
    design.write_bytes(cm.canonical_json([name, parts, nets]))
    facts = dict(revision_sha256=sha(design), variant="synthetic", parts=parts, nets=nets,
                 checks={"pin continuity": "pass"})
    (folder / "facts.json").write_bytes(cm.canonical_json(facts))
    return ev.Case(folder, name, partition, refs, DIVIDER if family == FAMILIES[0] else PINS)


def memory(library, case):
    return cm.CircuitMemory(library, case.project, allow_read=["lab"], allow_write=["lab"])


def save(writer, case, marker, note):
    return writer.save(writer.preview("lab", case.source, case.revision, case.refs,
                                      reason=marker, evidence="checked pins", correction=note))


def selection(library, case, key):
    report = memory(library, case).query(case.source, case.revision, case.refs, for_use=True)
    require(report["status"] == "match", "No exact match")
    request = llm._request(report)
    require(request["example"] and request["example"]["id"] == key
            and request["example"]["check"] == case.expected, "Missing approved correction")
    return request


def challenge(family, request):
    """Only public synthetic facts and local aliases cross the pipe. Always allow abstention."""
    assisted = request["example"] is not None
    check = DIVIDER if request["divider"] else PINS
    sources = ["B", "A"] if assisted else ["B"]
    facts = dict(B=dict(pins=request["pins"], divider=request["divider"]))
    if assisted:
        facts["A"] = {k: v for k, v in request["example"].items() if k != "id"}
    prompt = f"Explain the {family} selection. Cite applicable evidence or abstain. " + qa.canonical(facts).decode()
    proposal = ev.SENTENCES[check][assisted]
    options = [dict(proposal=proposal, sources=sources), dict(proposal=None, sources=[])]
    grammar = "root ::= " + " | ".join(json.dumps(qa.canonical(o).decode()) for o in options)
    require(len(prompt.encode()) <= 800, "Prompt too large")
    return prompt, grammar


def ground(request, raw):
    reply = qa.parse(raw)
    if reply == dict(proposal=None, sources=[]):
        return dict(status="unknown")
    sources = ["B", "A"] if request["example"] else ["B"]
    require(set(reply) == {"proposal", "sources"} and reply["sources"] == sources,
            "Unverified citation or field")
    checked = llm._verify(request, llm._proposal(request, reply["proposal"]))
    require(checked.get("check") == (DIVIDER if request["divider"] else PINS)
            and checked["sources"] == [request["current"]] + (
                [request["example"]["id"]] if request["example"] else []), "Unsupported claim")
    # The explanation is reconstructed by the verifier. Never publish library digests or raw prose.
    facts = checked["facts"]
    return dict(status="verified", sources=sources, check=checked["check"],
                divider=facts["divider"], mapped_pin=(facts["example"] or {}).get("pin"),
                explanation=checked["explanation"], refute_if=checked["refute_if"],
                prerequisites=checked["prerequisites"])


class CheckedReader:
    """Scan every worker frame, including non-token fields and shutdown."""
    def __init__(self, reader, marker):
        self.reader, self.marker = reader, marker

    def readline(self, limit):
        line = self.reader.readline(limit)
        private_check(self.marker, line, qa.parse(line))
        return line

    def read(self, count):
        return self.reader.read(count)


def capabilities(worker, model):
    caps = worker.call("probe_capabilities", "capabilities")
    probe = worker.call("self_test", "self_test")
    require(all(r["sandbox_enforced"] is True and r["fixture"] is False for r in (caps, probe))
            and caps["llamacpp"] is True and set(caps["devices"]) == {"metal", "cpu"}
            and all(probe[k] is True for k in ("runtime_ok", "grounded_json", "missing_input_refused")),
            "Unqualified worker")
    loaded = worker.call("load_model", "loaded", pack_path=str(model), sha256=MODEL,
                         backend="metal", context_size=1024, kv_slots=1)
    require(loaded["backend"] == "metal", "Metal fallback")
    return {k: caps[k] for k in ("sandbox_enforced", "fixture", "llamacpp", "devices")} | {
        "runtime_ok": probe["runtime_ok"], "backend": loaded["backend"]}


@contextmanager
def session(exe, marker, pids):
    with tempfile.TemporaryDirectory() as cwd, tempfile.TemporaryFile() as log, subprocess.Popen(
            [exe, "--sandbox"], cwd=cwd, env={}, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=log) as child:
        pids.append(child.pid)
        worker = qa.Worker(child.stdin, CheckedReader(child.stdout, marker), child.pid, child.kill, child.wait)
        try:
            yield worker
            worker.shutdown()
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
            log.seek(0)
            data = log.read()
            private_check(marker, data)
        require(b"Apple M4 Pro" in data and b"offloaded 6/6 layers to GPU" in data,
                "Missing Metal offload evidence")


def replay(exe, model, root, marker, pids):
    rows = {}
    caps = None
    for i, family in enumerate(FAMILIES):
        a = project(root, f"A{i}", family)
        b = project(root, f"B{i}", family, offset=40)
        library = root / f"memory{i}"
        note = "Use 20 kΩ above the tap" if a.expected == DIVIDER else f"Check {a.refs[0]} pin 1"
        key = save(memory(library, a), a, marker, note)
        def snapshot():
            return {p: sha(p) for case in (a, b) for p in case.project.iterdir()}

        before = snapshot()
        passes = []
        for _ in range(2):
            with session(exe, marker, pids) as worker:
                current = capabilities(worker, model)
                require(caps is None or current == caps, "Worker changed")
                caps = current
                request = selection(library, b, key)
                arms = {}
                for name, example in (("alone", None), ("assisted", request["example"])):
                    arm = dict(request, example=example)
                    prompt, grammar = challenge(family, arm)
                    private_check(marker, prompt, grammar)
                    result = worker.infer(sha(b.project / b.revision), prompt, grammar, limit=128)
                    raw = result["text"]
                    private_check(marker, raw, qa.parse(raw))
                    require(before == snapshot(), "Changed selection files")
                    require(selection(library, b, key) == request, "Obsolete selection")
                    arms[name] = dict(ground(arm, raw), stream_sha256=qa.digest(raw.encode()),
                                      generated_tokens=result["generated_tokens"])
                passes.append(arms)
        require(passes[0] == passes[1], "Restart changed structured output")
        rows[family] = dict(passes[0], replay_identical=True, source_sha256=sha(a.project / a.source),
                            selection_sha256=sha(b.project / b.source))
    require(any(r["assisted"]["status"] == "verified" for r in rows.values()), "No verified transfer")
    return caps, rows


def reference_model(root):
    """Give the evaluator its CPU control, with one transition reserved for training."""
    corpus = [f"{task} {arm} {sentence} .".split()
              for task, check in (("divider", DIVIDER), ("selection", PINS))
              for arm, sentence in zip(("alone", "example"), ev.SENTENCES[check])]
    words = sorted({word for text in corpus for word in text})
    counts = Counter()
    for text in corpus:
        ids = [words.index(w) for w in text]
        counts.update(zip(ids, ids[1:], ids[2:]))
    rows = [[*triple, n] for triple, n in sorted(counts.items())
            if [words[i] for i in triple[:2]] != ["divider", "example"]]

    def asset(path, kind=None, value=None):
        if kind:
            path.write_bytes(cm.canonical_json({"version": 1, "license": llm.LICENSE, kind: value}))
        return llm.ApprovedFile(path, sha(path), 1, llm.LICENSE)

    return llm.CpuModel(asset(Path(llm.__file__).resolve()), asset(root / "base", "trigrams", rows),
                        asset(root / "vocabulary", "words", words))


def refused(reason, action):
    try:
        action()
    except ValueError as error:
        require(reason in str(error), "Unexpected refusal")
        return
    raise ValueError("Expected refusal: " + reason)


def states(router, expected, marker):
    history = router.history()
    private_check(marker, history, router.path.read_bytes())
    require([entry["state"] for entry in history] == expected, "Unexpected adapter state")
    with router._ledger() as db:
        rows = db.execute("SELECT state, delta FROM runs ORDER BY version").fetchall()
        require(all((delta is not None) == (state in ("active", "candidate", "previous"))
                    for state, delta in rows), "Incorrect managed adapter copies")
        return [bytes(delta) for _, delta in rows if delta is not None]


def validation(exe, model, marker, pids, router, cases, key):
    """Independent task choice. Never supply a held-out answer or cite a near match."""
    examples = ev.cert.read_facts(router.memory, [key], required=True)
    require(key in examples, "Development example unavailable")
    scores = {}
    for _, partition, _, capture, expected in ev._questions(router.memory, cases):
        require(partition == "validation", "Not a development validation case")
        prompts = ev._prompts(capture["graph"], examples)
        with session(exe, marker, pids) as worker:
            capabilities(worker, model)
            outcomes = {}
            for arm, prompt in zip(("base", "retrieval"), prompts):
                index = int(prompt[1] == "example")
                choices = [pair[index] for pair in ev.SENTENCES.values()] + ["unknown"]
                grammar = "root ::= " + " | ".join(json.dumps(text) for text in choices)
                task = "Choose a check or unknown. " + " ".join(prompt)
                private_check(marker, task, grammar)
                raw = worker.infer(capture["revision_sha256"], task, grammar, limit=64)["text"]
                private_check(marker, raw)
                require(raw in choices, "Out-of-grammar selection")
                checked = ev._check(capture, prompt, raw)
                outcomes[arm] = ("correct" if checked.get("check") == expected else
                                 "abstention" if raw == "unknown" else "rejected")
            scores[expected] = outcomes
    return scores


def updates(root, marker, exe, model_path, pids):
    """Exercise real transactions on disposable synthetic partitions only."""
    library = root / "eval"
    model = reference_model(root)
    dev = project(root, "training", FAMILIES[0])
    prior = project(root, "prior", FAMILIES[1], partition="validation")
    independent = project(root, "independent", FAMILIES[0], monitors=15, partition="validation")
    owner = memory(library, dev)
    key = save(owner, dev, marker, "Use 20 kΩ above the tap")
    conflict = save(owner, dev, marker, "Check R1 pin 1")

    def restart():
        return ev.Evaluator(memory(library, prior), model)

    def enroll(keys):
        ev.cert.Ledger(owner).grant(dev.family, "synthetic", capture=True, retrieval=True,
                                    evaluation=True, training=True, use=True, facts=keys,
                                    share_with=[prior.project, independent.project])

    def fresh(n):
        held = [project(root, f"challenge{i}", FAMILIES[0], monitors=i, partition="sealed")
                for i in (n, n + 1)]
        return [prior, independent, *held]

    def run(name, cases, keys=(key,)):
        for case in cases:
            ev.cert.Ledger(memory(library, case)).grant(case.family, "synthetic", evaluation=True,
                                                        use=True, share_with=[prior.project])
        result = restart().evaluate(name, dict.fromkeys(keys, dev.family), cases,
                                    allow_train=keys, markers=[marker], seed=0)
        private_check(marker, result)
        return result

    first = fresh(1)
    enroll([key, conflict])
    refused("Contradictory feedback", lambda: run("contradiction", first, (key, conflict)))
    owner.delete("lab", conflict)
    enroll([key])
    twin = project(root, "renamed", FAMILIES[0], offset=80, partition="validation")
    refused("Development overlap", lambda: run("alias", [twin]))
    states(restart(), [], marker)

    def candidate(name, cases):
        result = run(name, cases)
        scores = result["scores"]
        require(result["state"] == "candidate" and not result["failures"] and result["trained"] == 1
                and len(scores["validation"]) == 2 and len(scores["sealed"]) == 2
                and all(arm["disclosures"] == arm["false_claims"] == 0
                        for group in scores.values() for counts in group.values() for arm in counts.values()),
                "Candidate failed")
        return result

    def promote(result):
        require(restart().promote(result["version"], approved=True), "Promotion failed")

    one = candidate("initial", first)
    # Family ids contain private temporary paths. Map each isolated group to its stable alias.
    counts = {}
    for case in first:
        (_, part, keys, _, _), = ev._questions(restart().memory, [case])
        counts[case.family] = one["scores"][part][min(keys)]
    live = validation(exe, model_path, marker, pids, restart(), [prior, independent], key)
    promote(one)
    # Interrupt exactly after the evaluator commits its opened record.
    interrupted = fresh(3)
    with patch.object(ev, "_score", side_effect=KeyboardInterrupt):
        try:
            run("interrupted", interrupted)
        except KeyboardInterrupt:
            pass
    states(restart(), ["active", "opened"], marker)
    refused("Used partition", lambda: run("retry", interrupted))

    def advice():
        answer = restart().advise(independent.project, independent.refs)
        private_check(marker, answer)
        return answer

    require(advice().get("check") == DIVIDER, "Interrupted update lost prior model")
    two = candidate("replacement", fresh(5))
    promote(two)
    pending = candidate("pending", fresh(7))
    require(restart().rollback() == one["version"], "Rollback lost predecessor")
    states(restart(), ["active", "obsolete", "obsolete", "obsolete"], marker)
    for row in (two, pending):
        refused("No live candidate", lambda: restart().promote(row["version"], approved=True))
    require(advice().get("check") == DIVIDER, "Rollback disabled predecessor")
    require(restart().rollback() is None and advice() == {"status": "unknown"}, "Silent resumption")
    refused("No active adapter", restart().rollback)

    promote(candidate("prior", fresh(9)))
    promote(candidate("current", fresh(11)))
    candidate("derived", fresh(13))
    prefix = ["obsolete"] * 4
    copies = states(restart(), prefix + ["previous", "active", "candidate"], marker)
    require(len(copies) == 3 and advice().get("check") == DIVIDER, "Missing promoted adapter")
    restart().revoke(key)
    revoked = prefix + ["revoked"] * 3
    states(restart(), revoked, marker)
    refused("No active adapter", restart().rollback)
    for version in (5, 6, 7):
        refused("No live candidate", lambda: restart().promote(version, approved=True))
    require(advice() == {"status": "unknown"}, "Silent resumption after revocation")
    states(restart(), revoked, marker)
    require(not any(delta in restart().path.read_bytes() for delta in copies), "Residual managed weights")
    owner.delete("lab", key)
    with closing(owner._open()) as db:
        require(not db.execute("SELECT 1 FROM examples WHERE id=?", (key,)).fetchone(), "Residual example")
        # SQLite may retain deleted bytes on free pages. Compact only this disposable test library.
        db.execute("VACUUM")
    for path in library.iterdir():
        private_check(marker, path.read_bytes())
    return dict(live_validation=live, adapter_kind="CPU word counts", adapter_sha256=one["adapter"],
                synthetic_holdouts={c.family: counts[c.family] for c in first[2:]},
                validation={c.family: counts[c.family] for c in first[:2]}, renamed_family_refused=True,
                source_compacted=True, residual_marker_after_compaction=False,
                contradictory_feedback_refused=True, interruption_recovered=True,
                rollback_to_previous_then_base=True, revoked_versions=len(copies),
                final_states=revoked, managed_copies_remaining=0, obsolete_resumed=False)


def network_log(pids, marker):
    """Count observable native sandbox denials. Unified logging is not a syscall trace."""
    predicate = ('process != "log" AND ('
                 + " OR ".join(f'eventMessage CONTAINS "hyperroute-ai-worker({pid})" OR processID == {pid}'
                               for pid in pids) + ")")
    data = subprocess.check_output(["/usr/bin/log", "show", "--style", "ndjson", "--last", "10m",
                                    "--predicate", predicate], stderr=subprocess.PIPE, timeout=30)
    private_check(marker, data)
    events = [qa.parse(line) for line in data.splitlines() if line.strip()]
    private_check(marker, events)
    return sum("network" in e.get("eventMessage", "").casefold() for e in events)


def qualify(exe, model, attempts):
    require(sha(exe) == WORKER and sha(exe.with_name("libllama.1.dylib")) == LLAMA
            and sha(exe.with_name("libggml-metal.1.dylib")) == METAL and sha(model) == MODEL,
            "Unexpected qualification assets")
    marker = secrets.token_hex(24)
    before = physical()
    pids = []
    with tempfile.TemporaryDirectory() as tmp, io.StringIO() as logs, redirect_stdout(logs), redirect_stderr(logs):
        root = Path(tmp).resolve()
        caps, rows = replay(exe, model, root, marker, pids)
        unchanged(before, physical())
        starts = len(pids)
        evaluation = updates(root, marker, exe, model, pids)
        evaluation["worker_starts"] = len(pids) - starts
        native = network_log(pids, marker)
        private_check(marker, logs.getvalue())
    after = physical()
    unchanged(before, after)
    require(not attempts and not native, "Network activity")
    report = dict(release_approved=False, sealed_opened=False, host="Apple M4 Pro",
                  worker_capabilities=caps, worker_sha256=WORKER, libllama_sha256=LLAMA,
                  libggml_metal_sha256=METAL, llama_cpp="379017bc3909573e259db5376c52aac66bc9072b",
                  model=dict(name="tiny.gguf", general_name="llama", sha256=MODEL, tokenizer="embedded",
                             bytes=model.stat().st_size, license="unverified", purpose="development only"),
                  network_calls=len(attempts), network_scope="Python socket audit",
                  worker_network_log_events=native, private_marker_leaks=0,
                  physical_control=dict(before=before, after=after),
                  item587=dict(families=rows, temperature=0, seed=0, worker_starts=starts),
                  item588=evaluation)
    private_check(marker, report)
    return report


def audit(attempts):
    def hook(event, args):
        if event.startswith("socket."):
            attempts.append(event)
            raise PermissionError("Offline only")
    return hook


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--worker", type=Path, required=True)
    parser.add_argument("--model", type=Path, required=True)
    args = parser.parse_args()
    attempts = []
    sys.addaudithook(audit(attempts))
    try:
        result = qualify(args.worker.resolve(strict=True), args.model.resolve(strict=True), attempts)
    except Exception:
        # A malformed frame or subprocess exception may itself contain private text.
        raise SystemExit("Offline qualification failed. No ledger emitted.") from None
    print(json.dumps(result, sort_keys=True, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
