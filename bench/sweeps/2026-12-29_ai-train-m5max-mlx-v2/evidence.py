#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Preflight pinned PCB facts with item 623, before any question generation."""
import json
import re
import subprocess
import sys
from decimal import Decimal
from pathlib import Path

from stage import M, R, ROOT, S, PRIOR, HELPERS, ALLOWED, check, install, pin, read, save, sha

sys.path[:0] = [str(R / "mixed"), str(R / "phase"), str(ROOT / "tools")]
install(R/"mixed/smoke_lib.py", pin("bench/sweeps/2026-12-29_ai-train-m5max-mlx-lora/train_m5max_mlx.py",
                                  "edf8f7e9ab1a8eb560bf2349111d30d31514acca"))
install(R/"mixed/circuit_memory.py", pin("tools/circuit_memory.py", "733d7e1e84f173bedfc74d3fd2c291aaf9109839"))
import smoke_lib as lib
for name, commit in lib.PINS.items():
    if name != "research":
        install(R/"phase"/(name+".py"), pin("tools/"+name+".py", commit))
import circuit_memory as cm
import local_certification as cert
import design_query_mcp as query
import kicad_noswig as pcb
import heldout_corpus as corpus

BASES, encode, digest = lib.BASES, lib.encode, lib.digest
OWNER = "9beae67ec15b54bd2beed60484e24d3a3991499f6eb5afd0e350a7c7f5cd3003"
INVENTORY = "7648468ecf962bc3e4958b5015703cbe81480b883c155883a81e80cf4da47fd0"
SPLIT = dict(train=["usb-pd", "nxp-esc", "poe", "jetson"], validation=["nxp-hub", "urti"],
             sealed=["olimex", "hackrf", "feather", "motor", "tinytapeout"])


def consent():
    check(digest(M/"owner.json") == OWNER and digest(M/"inventory.json") == INVENTORY, "Wrong scope")
    jobs = {**{k: S/k for k in ALLOWED}, **{k: R/"models"/k for k in BASES}, "item633": R/"phase"}
    for key, path in jobs.items():
        ledger = cert.Ledger(cm.CircuitMemory(M/"ledger", path, allow_read=["v2-local"]))
        event, = ledger.audit()
        grant = event["grant"]
        check(grant and grant["rights"] == cert.digest(OWNER) and event["generation"] == 1
              and grant["family"] == cert.family_id(key) and grant["recipients"] == []
              and cert.permits(grant, "capture", "evaluation", "use")
              and grant["training"] == (key in (*SPLIT["train"], *BASES, "item633")), "Consent")
        with ledger._ledger() as db:
            check(not db.execute("SELECT 1 FROM revoked LIMIT 1").fetchone(), "Revoked")
    return read(M/"inventory.json")


def resistance(raw):
    text = raw.split("/")[0]
    if text.startswith("R_"):
        text = text.split("_")[1]
    if text.endswith(("kR", "KR")):
        text = text[:-1]
    match = re.fullmatch(r"(\d+(?:\.\d+)?)([RkKM]?)(\d*)", text)
    if not match:
        return None
    a, scale, b = match.groups()
    if b and "." in a:
        return None
    result = Decimal(a+("."+b if b else ""))*{"": 1, "R": 1, "k": 1000, "K": 1000, "M": 1000000}[scale]
    return str(int(result)) if result == int(result) and 1 <= result <= 1000000 else None


def parts(path):
    board, = pcb.parse_sexpr(path.read_text())
    for f in board.find_all("footprint")+board.find_all("module"):
        fields = {v.atom(1).lower(): v.atom(2) for t in ("property", "fp_text") for v in f.find_all(t)}
        ref, value = fields.get("reference", ""), fields.get("value", "")
        if not re.fullmatch("R[0-9]+", ref) or not re.fullmatch("[a-zA-Z0-9_./+-]+", value):
            continue
        if not resistance(value):
            continue
        pads = f.find_all("pad")
        if len(pads) != 2 or {p.atom(1) for p in pads} != {"1", "2"}:
            continue
        pins = {}
        for pad in pads:
            n = pad.find("net")
            net = (n.atom(2) or n.atom(1)) if n else ""
            if re.fullmatch("[a-zA-Z0-9_./+-]{1,96}", net) and not net.isdigit():
                pins[pad.atom(1)] = net
        if pins and len(set(pins.values())) == len(pins):
            yield dict(ref=ref, value=value, pins=pins)


def receipt(project, row, grant=OWNER):
    files, manifest = project.input_files_metadata()
    revision, = [f["sha256"] for f in files if f["role"] == "pcb"]
    ident = sha(encode([manifest, row, grant]))
    args = [M/"check", project.root_dir, manifest, ident, revision, grant, row["ref"], row["value"]]
    for pair in sorted(row["pins"].items()):
        args.extend(pair)
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as link:
        request = json.loads(link.stdout.readline())
        check(isinstance(request, list), "Item 623 refused table")
        result = project.verify_claims(claims=request)
        answer, _ = link.communicate(encode(result).decode()+"\n", timeout=30)
        check(link.returncode == 0, "Verifier failed")
    reviewed = json.loads(answer)
    if reviewed.get("status") != "review":
        return None
    check(reviewed["manifest"] == manifest and reviewed["turn"] == ident
          and len(reviewed["verified_facts"]) == len(row["pins"])+1, "Stale evidence")
    return sha(encode(reviewed))


def exclusions():
    blocked = set()
    for suite in ("heldout", "heldout2"):
        doc = read(ROOT/"bench/corpus"/suite/"manifest.json")
        for group in [doc, *doc["reference_suites_checked"]]:
            for board in group["boards"]:
                blocked.update(board.get(field) for field in ("sha256", "geometry_hash", "project_sha256"))
    return blocked - {None}


def collect(key, entry, count):
    path = S/key/entry["pcb"]
    for p, h in entry["files"].items():
        check(digest(S/key/p) == h, "File changed")
    fp = corpus.fingerprint_file(path)
    check(fp["pad_count"] > 0 and {fp["geometry_hash"], fp["sha256"]}.isdisjoint(exclusions()),
          "Reserved board "+key)
    project = query.DesignProject(str(path))
    candidates = sorted(parts(path), key=lambda v: (-len(v["pins"]), int(v["ref"][1:])))
    # Prefer distinct nominal values before repeated parts, without consulting any model.
    representatives = {}
    for row in candidates:
        representatives.setdefault(resistance(row["value"]), row)
    candidates = list(representatives.values()) + candidates
    seen, accepted = set(), []
    for row in candidates:
        if row["ref"] in seen:
            continue
        stamp = receipt(project, row)
        if not stamp:
            continue
        accepted.append(dict(row, receipt=stamp))
        seen.add(row["ref"])
        if len(accepted) == count:
            break
    check(accepted, "No accepted values "+key)
    bad = dict(accepted[0], value="123456789")
    del bad["receipt"]
    check(receipt(project, bad) is None, "Accepted altered part")
    print(key, len(accepted), len(candidates), fp["pad_count"], flush=True)
    save(M/"facts"/(key+".json"), dict(rows=accepted, pcb=fp["sha256"], geometry=fp["geometry_hash"]))
    return fp


if __name__ == "__main__":
    inventory = consent()
    (M/"facts").mkdir(exist_ok=True)
    fps, proof = [], {}
    for part, keys in SPLIT.items():
        for key in keys:
            fp = collect(key, inventory[key], 6 if part == "train" else 4)
            check(all(corpus.compare_fingerprints(fp, prior)[0] == "distinct" for prior in fps), "Relative")
            fps.append(fp)
            proof[key] = digest(M/"facts"/(key+".json"))
    save(M/"evidence.json", proof)
