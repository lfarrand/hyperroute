#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Preflight pinned PCB facts with item 623, before any question generation."""
import json
import re
import subprocess
import sys
from decimal import Decimal

from stage import M, ROOT, S, check, read, save, sha
from screen import exclusions

sys.path[:0] = [str(ROOT/"tools"), str(ROOT/"bench/sweeps/2026-12-29_ai-train-m5max-mlx-lora")]
import parents as lib
import circuit_memory as cm
import local_certification as cert
import design_query_mcp as query
import kicad_noswig as pcb
import heldout_corpus as corpus

BASES, encode, digest = lib.BASES, lib.encode, lib.digest
OWNER = "6d438acb28f2df3af4b21ed3ee23f37575493a7d3a62f44fc19e389bd49bfdba"
INVENTORY = "cd20135d33c6cbfa112801df0b220cb2833f9b3c4b8f4c8c64078e6e2bd33daa"
SPLIT = read(M/"owner.json")["split"] if (M/"owner.json").exists() else {}


def consent():
    check(digest(M/"owner.json") == OWNER and digest(M/"inventory.json") == INVENTORY, "Wrong scope")
    owner = read(M/"owner.json")
    check(owner["split"] == SPLIT and not owner["release_approved"] and owner["training_approved"]
          and owner["bases"] == lib.EXPECTED and owner["generator"] == digest(ROOT/"tools/ai_dpo_synthetic.py")
          and owner["screen"] == digest(M/"screen.json"), "Consent mismatch")
    jobs = {**{k: S/k for k in read(M/"inventory.json")}, **{k: lib.path(k) for k in BASES},
            "item633": M/"generator"}
    for key, path in jobs.items():
        ledger = cert.Ledger(cm.CircuitMemory(M/"final-ledger", path, allow_read=["v4-local"]))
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
        if "r2-pcb-inspector" in path.parts and re.fullmatch("[CL][0-9]+", ref):
            value = "-"
        elif ("r2-polymorphic-blocks" in path.parts and f.atom(1).startswith("Resistor_")
              and re.fullmatch("[a-zA-Z][a-zA-Z0-9_.]{0,60}", ref)):
            value = "-"
        elif not re.fullmatch("R[0-9]+", ref):
            continue
        if not re.fullmatch("[a-zA-Z0-9_./+-]{1,96}", value) or not resistance(value):
            value = "-"
        pads = [p for p in f.find_all("pad") if p.atom(1) or p.find("net")]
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
          and len(reviewed["verified_facts"]) == len(row["pins"])+int(row["value"] != "-"), "Stale evidence")
    return sha(encode(reviewed))


def collect(key, entry, count):
    path = S/key/entry["pcb"]
    for p, h in entry["files"].items():
        check(digest(S/key/p) == h, "File changed")
    fp = corpus.fingerprint_file(path)
    check(fp["pad_count"] > 0 and {fp["geometry_hash"], fp["sha256"]}.isdisjoint(exclusions()),
          "Reserved board "+key)
    project = query.DesignProject(str(path))
    candidates = sorted(parts(path), key=lambda v: (v["value"] == "-", -len(v["pins"]), v["ref"]))
    # Prefer distinct nominal values before repeated parts, without consulting any model.
    representatives = {}
    for row in candidates:
        if row["value"] != "-":
            representatives.setdefault(resistance(row["value"]), row)
    candidates = list(representatives.values()) + candidates
    if representatives:
        candidates = [v for v in candidates if v["value"] != "-"]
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
    from concurrent.futures import ProcessPoolExecutor
    keys = sum(SPLIT.values(), [])
    check(set(keys) == inventory.keys() and len(set(keys)) == len(keys), "Split mismatch")
    proof = {}
    with ProcessPoolExecutor(6) as pool:
        fps = list(pool.map(collect, keys, [inventory[k] for k in keys], [4]*len(keys)))
    for i, (key, fp) in enumerate(zip(keys, fps, strict=True)):
        check(all(corpus.compare_fingerprints(fp, prior)[0] == "distinct" for prior in fps[:i]), "Relative")
        proof[key] = digest(M/"facts"/(key+".json"))
    save(M/"evidence.json", proof)
