#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Read only the pinned hardware and grant evidence for the v3 local study."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import subprocess

R = Path.home() / "hr-ai-training/m5max"
M = R.parent / "m5max-v3"
S = M / "sources"
ROOT = Path(__file__).resolve().parents[3]
VERIFIER = "9f5214c32466672582064fc78fe53c24151950f3"
AUDITS = {"codex": "bba622607c975fdfc9d43417aeee773b005a2f0a",
          "neon": "32d9be5a5bd5311b76ee71b4ee26a79076cd3fb4"}
TRAIN = """cell-monitor benchrf motorboard r2-moteus r2-dual-sync-buck r2-power-elec-lib
twin-buck r2-haasoscope-pro r2-thunderscope polarfire ten-gbe si-coupon ov9281 sdi-csi
geomcu can485 chargebridge pedalboard pan-tilt r2-pollen-poulpe r2-pslab-v6 r2-vmum-v6x""".split()
VALID = "canbob sigmadsp g2 bipolar".split()
SEAL = "s1-ecg cap-sense sonatino ak4619 eth-pmod canbardo".split()
ALLOWED = TRAIN + VALID + SEAL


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
    rows = {}
    for audit, rev in AUDITS.items():
        folder = "docs/research/ai-training-sources-round2-"+audit+"-2026-12-29"
        for row in json.loads(pin(folder+"/new_sources_manifest.json", rev)):
            if row["id"] in ALLOWED:
                check(row["tier"] == "A" and row["redistributable_weights"] is True
                      and row["training_approved"] is False, "Audit")
                rows[row["id"]] = row
    check(set(rows) == set(ALLOWED), "Incomplete manifest")
    return rows


def stage(row):
    key, rev = row["id"], row["revision"]
    url = row["url"].split("/tree/"+rev)[0]
    db = M/"trees"/key
    db.mkdir(parents=True, exist_ok=True)

    def git(*args, **kw):
        return subprocess.check_output(["git", "-C", db, *args], **kw)

    if not (db/"HEAD").exists():
        git("init", "--bare", "-q")
        git("remote", "add", "origin", url+".git")
        git("config", "remote.origin.promisor", "true")
        git("config", "remote.origin.partialclonefilter", "blob:none")
    check(git("remote", "get-url", "origin").decode().strip() == url+".git", "Wrong origin")
    if not (db/"FETCH_HEAD").exists():
        git("fetch", "--depth=1", "--filter=blob:none", "-q", "origin", rev)
    check(git("rev-parse", rev+"^{commit}").decode().strip() == rev, "Wrong revision")
    paths = git("ls-tree", "-r", "--name-only", rev).decode().splitlines()
    notice = row["evidence_url"].split(rev+"/")[1]
    scope = row["scope"] or ""
    if "only. " in scope:
        boards = [scope.split("only. ")[1].split(" | ")[0]]
    else:
        prefixes = scope.replace(" and ", ", ").split(", ")
        boards = [p for p in paths if p.endswith(".kicad_pcb") and
                  any(not d or p.startswith(d+"/") for d in prefixes)]
    print(key, notice, boards, flush=True)
    hashes = {}
    extra = ["gen/rpi_minimal/LICENSE.txt"] if key == "benchrf" else []
    for p in [notice, *boards, *extra]:
        check(p in paths and ".." not in Path(p).parts and not p.startswith("/"), "Invalid "+p)
        obj = git("rev-parse", rev+":"+p).strip()
        raw = git("cat-file", "blob", obj)
        check(git("hash-object", "--stdin", input=raw).strip() == obj, "Blob mismatch")
        install(S/key/p, raw)
        hashes[p] = sha(raw)
    save(db/"meta.json", dict(url=url, revision=rev, files=hashes, boards=boards,
                              license=row["license"], notice=notice))


if __name__ == "__main__":
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(stage, manifest().values()))
