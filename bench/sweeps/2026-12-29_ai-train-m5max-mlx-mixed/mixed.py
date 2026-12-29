#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline mixed circuit experiment. Never issues or renews owner grants."""
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import xml.etree.ElementTree as ET

REPO = Path(__file__).resolve().parents[3]
R = Path.home() / "hr-ai-training/m5max"
M = R / "mixed"
PHASE = R / "phase"
S = R / "sources"
ROUTER = R / "build/hyperroute"
REVIEW = "9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0"
OWNER = "80174e5f15a0b5dfca087026b01a687e297938302fc00289ed372347e5d0a5be"
PRIOR = "edf8f7e9ab1a8eb560bf2349111d30d31514acca"
LEDGER = "733d7e1e84f173bedfc74d3fd2c291aaf9109839"
SEED = 20261229


def check(ok, why):
    if not ok:
        raise ValueError(why)


def bootstrap():
    for dst, pin, path in [
        ("smoke_lib.py", PRIOR, "bench/sweeps/2026-12-29_ai-train-m5max-mlx-lora/train_m5max_mlx.py"),
        ("circuit_memory.py", LEDGER, "tools/circuit_memory.py"),
    ]:
        data = subprocess.check_output(["git", "show", pin+":"+path], cwd=REPO)
        if not (M / dst).exists():
            (M / dst).write_bytes(data)
        check((M / dst).read_bytes() == data, "Changed helper")
    sys.path[:0] = [str(M), str(PHASE), str(REPO / "tools")]
    import smoke_lib as lib
    for name, pin in lib.PINS.items():
        if name != "research":
            raw = subprocess.check_output(["git", "show", pin+":tools/"+name+".py"], cwd=REPO)
            check(raw == (PHASE / (name+".py")).read_bytes(), "Changed Phase BX file")
    return lib


lib = bootstrap()
save, read, digest, sha, encode = lib.save, lib.read, lib.digest, lib.sha, lib.encode
BASES = lib.BASES
BOARDS = {"glasgow": "glasgow", "usb-pd": "usb-c-power-adapter", "nxp-esc": "MR-ESC-MCXA-AM32"}
GROUPS = {
    "rc-single": ["RC-Charge", "RC-Discharge", "RC-Highpass", "RC-Lowpass"],
    "rc-band": ["RC-Bandpass", "rc-meas-ac"],
    "rl": ["RL-Voltage-Current"],
    "series-rlc": ["LC-Series-resonance", "RLC-Step-Response"],
    "parallel-lc": ["LC-Parallel-resonance"],
}


def consent():
    import circuit_memory as cm
    import local_certification as cert
    check(digest(M / "owner.json") == OWNER and digest(S / "review.json") == REVIEW, "Consent changed")
    review = read(S / "review.json")
    projects = {**{k: S / k for k in review}, **{k: R / "models" / k for k in BASES}, "item633": PHASE}
    for key, path in projects.items():
        ledger = cert.Ledger(cm.CircuitMemory(M / "ledger", path, allow_read=["mixed-local"]))
        event, = ledger.audit()
        grant = event["grant"]
        check(event["generation"] == 1 and grant and grant["rights"] == cert.digest(OWNER)
              and grant["family"] == cert.family_id(key) and grant["recipients"] == []
              and cert.permits(grant, "capture", "evaluation", "use")
              and grant["training"] == (key not in ("feast", "ng-rc", "nxp-esc")), "Missing grant")
        with ledger._ledger() as db:
            check(not db.execute("SELECT 1 FROM revoked LIMIT 1").fetchone(), "Revoked")
    return review


def lines(path):
    return [json.loads(line) for line in path.read_bytes().splitlines()]


def write_lines(path, rows):
    data = b"".join(encode(row)+b"\n" for row in rows)
    if path.exists():
        check(path.read_bytes() == data, "Changed partition")
    else:
        path.write_bytes(data)
    return sha(data)


def scalar(text):
    t = text.split()[0]
    if t.startswith("R_"):
        t = t.split("_")[1]
    a, prefix, b = re.fullmatch(r"(\d+(?:\.\d+)?)([Rkmunp]?)(\d*)", t).groups()
    return float(a+("."+b if b else ""))*{"R": 1, "": 1, "k": 1e3, "m": 1e-3,
                                         "u": 1e-6, "n": 1e-9, "p": 1e-12}[prefix]


def netlist(path):
    xml = M / "xml" / (path.stem+".xml")
    xml.parent.mkdir(exist_ok=True)
    with (M / "export.log").open("ab") as log:
        subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml",
                        "-o", xml, path], check=True, stderr=log)
    tree = ET.parse(xml)
    pins = {}
    for net in tree.findall(".//net"):
        for node in net.findall("node"):
            ref, pin = node.get("ref"), node.get("pin")
            check(pin not in pins.setdefault(ref, {}), "Repeated pin")
            pins[ref][pin] = net.get("name")
    return {c.get("ref"): (c.findtext("value"), pins.get(c.get("ref"), {}))
            for c in tree.findall(".//comp")}


def checked_resistors(path, circuit):
    from kicad_noswig import parse_sexpr
    pcb, = parse_sexpr(path.read_text())
    rows = {}
    for fp in pcb.find_all("footprint"):
        fields = {t.atom(1).title(): t.atom(2) for k in ("property", "fp_text") for t in fp.find_all(k)}
        ref = fields.get("Reference", "")
        if ref not in circuit or not re.fullmatch(r"R\d+", ref):
            continue
        value, pins = circuit[ref]
        pads = {p.atom(1): p.find("net").atom(2) for p in fp.find_all("pad") if p.find("net")}
        if (value == fields.get("Value") and pins == pads and set(pins) == {"1", "2"}
                and pins["1"] != pins["2"] and value != "DNP" and scalar(value) > 0):
            rows[ref] = value, pins
    return sorted(rows, key=lambda r: int(r[1:]))


def spice(deck, expected):
    raw = deck.encode("ascii")
    path = M / "decks" / (sha(raw)+".cir")
    path.parent.mkdir(exist_ok=True)
    path.write_bytes(raw)
    out = json.loads(subprocess.check_output([ROUTER, "--spice", path, "--spice-engine", "native"]))
    check(out["input_sha256"]["deck"] == sha(raw) and out["passed"] and out["engine"] == "native"
          and out["convergence"]["failures"] == 0 and out["probes"][0]["node"] == "out", "SPICE")
    values = [complex(*v) for v in out["probes"][0]["samples"]]
    check(len(values) == len(expected) and all(abs(a-b) < 1e-7*max(abs(b), 1e-6)
                                               for a, b in zip(values, expected)), "Solver mismatch")
    return sha(raw)


def ac(circuit):
    """Only ideal passives. Rebuild the circuit without upstream commands or models."""
    import numpy as np
    check(circuit["V1"][1] == {"1": "In", "2": "GND"}, "Unverified drive")
    nets = sorted({n for _, pins in circuit.values() for n in pins.values()}-{"In", "GND"})
    output = "Out" if "Out" in nets else "Out_U"
    names = {n: "n"+str(i) for i, n in enumerate(nets)}
    names.update({"GND": "0", "In": "in", output: "out"})
    deck = "V1 in 0 dc 0 ac 1\n"
    parts = []
    for ref, (value, pins) in sorted(circuit.items()):
        if ref == "V1":
            continue
        check(re.fullmatch("[RCL][0-9]+", ref) and set(pins) == {"1", "2"}, "Unexpected element")
        a, b, q = pins["1"], pins["2"], scalar(value)
        parts.append((ref[0], a, b, q))
        deck += f"{ref} {names[a]} {names[b]} {q:.12g}\n"
    values = []
    for hz in (1000, 2000):
        w = 2j*math.pi*hz
        mat = np.zeros((len(nets), len(nets)), complex)
        rhs = np.zeros(len(nets), complex)
        for kind, a, b, q in parts:
            y = {"R": 1/q, "C": w*q, "L": 1/(w*q)}[kind]
            for src, dst in ((a, b), (b, a)):
                if src not in nets:
                    continue
                i = nets.index(src)
                mat[i, i] += y
                if dst in nets:
                    mat[i, nets.index(dst)] -= y
                if dst == "In":
                    rhs[i] += y
        values.append(np.linalg.solve(mat, rhs)[nets.index(output)])
    proof = spice(deck+".probe out\n.ac lin 2 1000 2000\n", values)
    return output, [format(abs(x), ".6g") for x in values], proof


def rc_decks(files):
    graphs = []
    for path in files:
        graph = {}
        for line in path.read_text().splitlines():
            if line.lower().startswith(".ac "):
                break
            if re.match(r"^[rRcC][12]\s", line):
                ref, a, b, value = line.split()
                graph[ref.upper()] = value, {"1": a.title(), "2": b.title().replace("Gnd", "GND")}
            if line.lower().strip() == "vin in gnd  dc 0 ac 1":
                graph["V1"] = "AC1", {"1": "In", "2": "GND"}
        check(set(graph) == {"R1", "C1", "R2", "C2", "V1"}, "Unexpected deck")
        graphs.append(graph)
    check(graphs[0] == graphs[1], "RC variants differ")
    return graphs[0]


def identity(family, name, files, shape):
    return dict(project=name, family=family, revision=sha(encode(files)),
                shape=sha(encode(shape)), ancestors=[])


def examples(family, name, graph, ref, i, files, board):
    value, pins = graph[ref]
    ohm = scalar(value)
    pin = "1" if i % 2 else "2"
    other = "2" if pin == "1" else "1"
    source = name+"#"+ref
    facts = f"Source {name}. {ref} {ohm:g} ohm. Pin 1 = {pins['1']}. Pin 2 = {pins['2']}."
    ident = identity(family, name, files, graph)
    dc = spice(f"I1 0 out 0.002\nR1 out 0 {ohm:g}\n.probe out\n.op\n", [0.002*ohm])
    rows = []

    def add(kind, question, answer, wrong, cite, proof=None):
        prompt = (facts+" "+question+" Reply with only the answer followed by | and the citation "
                  "source#ref (append .pin for a pin question). If unavailable reply only UNKNOWN.")
        expected = answer+" | "+cite if cite else "UNKNOWN"
        rejected = wrong+" | "+cite if cite else wrong+" | "+source+".3"
        check(expected != rejected, "Contradiction")
        rows.append(dict(family=family, identity=ident, source=name, task=kind, prompt=prompt,
                         chosen=expected, rejected=rejected, answer=answer, citation=cite, proof=proof))

    add("pin", f"Which net is on {ref} pin {pin}?", pins[pin], pins[other], source+"."+pin)
    add("bom", "Give the nominal resistance in ohms as a number.", f"{ohm:g}", f"{ohm*10:g}", source)
    match = i % 3 == 0
    proposed = pins[pin if match else other]
    add("review", f"Does pin {pin} of {ref} connect to {proposed}? Answer YES or NO.",
        "YES" if match else "NO", "NO" if match else "YES", source+"."+pin)
    add("dc", "For this resistor alone at 2 mA DC, give the drop in mV as a number.",
        f"{2*ohm:g}", f"{ohm:g}", source, dc)
    add("unknown", f"Which net is on pin 3 of this two-pin {ref}?", "UNKNOWN", pins[pin], "")
    if board:
        levels = [f"{x*ohm:g}" for x in (1, 2)]
        proof = spice(f"I1 0 out 0.001\nR1 out 0 {ohm:g}\n.probe out\n.op\n", [0.001*ohm])
        label = f"Isolated {ref} sweep in mV at 1 and 2 mA"
        target = f"{1+i%2} mA"
    else:
        output, levels, proof = ac(graph)
        label = f"AC magnitude at {output} in V/V at 1 and 2 kHz"
        target = f"{1+i%2} kHz"
    add("trace", f"{label}, respectively {levels[0]}, {levels[1]}. Read the number at {target}.",
        levels[i%2], levels[1-i%2], source, proof)
    return rows


def build():
    import ai_dpo_synthetic as synth
    import ai_model_qualify as gate
    review = consent()
    check(subprocess.check_output(["kicad-cli", "version"], text=True).strip() == "10.0.9", "KiCad")
    gate.ROOT = REPO
    held, public = gate._exclusions()
    for key, info in review.items():
        for path, expected in info["files"].items():
            check(digest(S / key / path) == expected and expected not in held | public, "Invalid source")
    data = dict(train=[], valid=[], sealed_holdout=[])
    sources = {}
    for key, name in BOARDS.items():
        files = {p: h for p, h in review[key]["files"].items() if ".kicad_" in p}
        sources[name] = dict(key=key, files=files)
        pcb, = [S / key / f for f in files if f.endswith(".kicad_pcb")]
        graph = netlist(pcb.with_suffix(".kicad_sch"))
        refs = checked_resistors(pcb, graph)
        count = 3 if key == "nxp-esc" else 8
        check(len(refs) >= count, "Insufficient verified pins")
        for i, ref in enumerate(refs[::len(refs)//count][:count]):
            part = "valid" if key == "nxp-esc" else "train"
            data[part].extend(examples(key, name, graph, ref, i, files, True))
            if part == "train":
                j = len(data[part])//7
                family = ("kelvin", "inverting", "clamp", "loaded_divider")[j%4]
                row = synth.circuit(family, SEED+j+100, bool((j//4)%2), router=str(ROUTER))
                check(row["native"] and row["license"] == "Apache-2.0", "Unverified original")
                row.update(source="item633", task="synthetic", identity=identity(
                    family, family, [row["verifier_sha256"]], row["parameters"]))
                data[part].append(row)
    for group, names in GROUPS.items():
        for i, name in enumerate(names):
            key = "ng-rc" if name == "rc-meas-ac" else "feast"
            files = {p: h for p, h in review[key]["files"].items()
                     if Path(p).stem == name or key == "ng-rc" and p.endswith(".sp")}
            sources[name] = dict(key=key, files=files)
            paths = [S / key / p for p in files]
            graph = rc_decks(paths) if key == "ng-rc" else netlist(paths[0])
            data["sealed_holdout"].extend(examples(group, name, graph, "R1", i, files, False))
    meta = dict(review=review, sources=sources, splits={}, seed=SEED, owner_sha256=OWNER,
                training_approved=True, release_approved=False, generator=lib.PINS["ai_dpo_synthetic"])
    seen, prompts = set(), set()
    for part, rows in data.items():
        families = sorted({r["family"] for r in rows})
        check(seen.isdisjoint(families), "Family overlap")
        seen.update(families)
        for row in rows:
            check(row["prompt"] not in prompts, "Repeated prompt")
            prompts.add(row["prompt"])
            check(gate._keys(row["identity"], held).isdisjoint(public), "Benchmark")
        meta["splits"][part] = dict(rows=len(rows), families=families,
            synthetic=sum(r["task"] == "synthetic" for r in rows),
            sha256=write_lines(M / (part+".jsonl"), rows))
    print(meta["splits"])
    save(M / "dataset.json", meta)


if __name__ == "__main__":
    build()
