#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Read only the pinned hardware and grant evidence for the v2 local study."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess

R = Path.home() / "hr-ai-training/m5max"
M = R / "v2"
S = M / "sources"
ROOT = Path(__file__).resolve().parents[3]
PRIOR = "95c202b0c9bf7768175978232558887b8a47ae10"
HELPERS = "bench/sweeps/2026-12-29_ai-train-m5max-mlx-mixed"
RESEARCH = "fafabc734eb831b8686176a282d3b322b38969aa"
VERIFIER = "bf3391b710d64af0ec237b4a5af0318069fe5ad1"
SKIP = {"glasgow": "KRT Glasgow revision family", "ddr": "complex development suite",
        "ddr-module": "complex development suite and DDR tester relative",
        "thor": "large development suite", "ng-rc": "retired v1 seal",
        "feast": "retired v1 seal", "adi-fzz": "breadboards only", "spark": "unpinned"}
ALLOWED = ("usb-pd", "nxp-esc", "urti", "nxp-hub", "olimex", "hackrf", "poe",
           "jetson", "motor", "feather", "tinytapeout")


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def read(p):
    return json.loads(p.read_bytes())


def save(p, d):
    p.write_bytes(json.dumps(d, sort_keys=True, indent=2, allow_nan=False).encode()+b"\n")


def sha(b):
    return hashlib.sha256(b).hexdigest()


def pin(path, revision):
    return subprocess.check_output(["git", "show", revision+":"+path], cwd=ROOT)


def install(path, b):
    path.parent.mkdir(exist_ok=True, parents=True)
    if not path.exists():
        path.write_bytes(b)
        path.chmod(0o444)
    check(not path.is_symlink() and path.read_bytes() == b, "Changed file "+path.name)


def manifest():
    expected = pin("docs/research/ai-training-circuits-2026-12-29/training_sources_manifest.json", RESEARCH)
    check(expected == (R / "phase/training_sources_manifest.json").read_bytes(), "Research changed")
    return {r["id"]: r for r in json.loads(expected) if r["tier"] == "A" and r["priority"]}


def stage(row):
    key, rev = row["id"], row["revision"]
    check(key in ALLOWED and row["redistributable_weights"] is True and len(rev) == 40, "Scope")
    scope = row["scope"] or ""
    url, _ = row["url"].split("/tree/"+rev)
    check(url.startswith("https://github.com/"), "Host")
    if key in ("usb-pd", "nxp-esc"):
        db = R / "sources" / (key+".git")
    else:
        db = S / (url.split("/")[-1]+".git")

    def git(*args, **kw):
        return subprocess.check_output(["git", "-C", db, *args], **kw)

    if not db.exists():
        db.mkdir()
        git("init", "--bare", "-q")
        git("remote", "add", "origin", url+".git")
        git("config", "remote.origin.promisor", "true")
        git("config", "remote.origin.partialclonefilter", "blob:none")
    check(git("remote", "get-url", "origin").decode().strip() == url+".git", "Wrong origin")
    git("fetch", "--depth=1", "--filter=blob:none", "-q", "origin", rev)
    check(git("rev-parse", "FETCH_HEAD").decode().strip() == rev, "Wrong revision")
    paths = git("ls-tree", "-r", "--name-only", rev).decode().splitlines()
    licenses = {"hackrf": "hardware/hackrf-one/LICENSE", "feather": scope+"/LICENSE",
                "tinytapeout": scope+"/LICENSE.txt"}
    license_path = licenses.get(key, "LICENSE")
    keep = [license_path]
    if key in ("olimex", "motor", "jetson", "poe", "usb-pd"):
        keep.append("README.md")
    for p in paths:
        if scope and not p.startswith(scope+"/"):
            continue
        if key == "feather" and "/nfc_antenna/" in p:
            continue
        if p.endswith((".kicad_pcb", ".kicad_sch", ".sch")):
            keep.append(p)
    pcb, = [p for p in keep if p.endswith(".kicad_pcb")]
    hashes = {}
    for p in keep:
        check(".." not in Path(p).parts and not p.startswith("/"), "Invalid path")
        obj = git("rev-parse", rev+":"+p).strip()
        raw = git("cat-file", "blob", obj)
        check(git("hash-object", "--stdin", input=raw).strip() == obj, "Blob mismatch")
        install(S / key / p, raw)
        hashes[p] = sha(raw)
    choice = "Apache-2.0" if key == "nxp-esc" else row["license"]
    check(choice in ("Apache-2.0", "CERN-OHL-P-2.0"), "Unexpected grant")
    print(key, len(hashes), pcb, flush=True)
    return dict(url=url, revision=rev, files=hashes, pcb=pcb, license=choice, notice=license_path)


if __name__ == "__main__":
    S.mkdir(exist_ok=True, parents=True)
    rows = manifest()
    check(set(rows) == set(ALLOWED) | set(SKIP), "Re-audit sources")
    with ThreadPoolExecutor(4) as pool:
        inventory = dict(zip(ALLOWED[:-1], pool.map(stage, [rows[k] for k in ALLOWED[:-1]]), strict=True))
    inventory[ALLOWED[-1]] = stage(rows[ALLOWED[-1]])
    save(M / "inventory.json", inventory)
