#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build and verify a local-only adapter. No release signature or activation."""
import gzip
import io
from pathlib import Path
import shutil
import sys
import tarfile
import tempfile

from evaluate import ARMS, EVAL, LIMIT, generate_row, key
from mixed import (M, R, S, REPO, BASES, OWNER, REVIEW, check, consent, digest, encode,
                   lib, read, save, sha)
from train import SPLITS, TRIALS, folder, offline, split, trial
from local_circuit_runtime import package_digest

NAME = BASES[1]
PACK = R / "model-packs/hyperroute-circuit-advisor-qwen3-4b-mlx-mixed-v1"
ARCHIVE = PACK.with_suffix(".tar.gz")
lib.PACK = PACK


def notices():
    bsd = (S / "ng-rc/COPYING").read_text().split("'Modified BSD' ---", 1)[1]
    bsd = bsd[bsd.index("Copyright 1985"):].split("---------------------------------- Xspice")[0]
    check("DISCLAIMED" in bsd and "GNU" not in bsd, "BSD notice")
    return "\n\n".join([
        "Local experiment only. Release and redistribution are not approved.",
        "Qwen team. Qwen3-4B-Instruct-2507 (Apache-2.0). The frozen parent is supplied separately. "
        "Only learned low-rank query and value deltas and their configuration are included.",
        "HyperRoute, Lee Farrand. Item 633 original synthetic circuit data (Apache-2.0).",
        "Glasgow Interface Explorer, Catherine whitequark and contributors. "
        "Glasgow rev C3 design facts, Apache-2.0 option. Training.",
        "USB-C Power Adapter. Copyright (c) 2025 Antmicro. Apache-2.0. Training.",
        "MR-ESC-MCXA-AM32 hardware. Apache-2.0 option. Validation only.\n"+(S / "nxp-esc/LICENSE").read_text(),
        "KiCad Simulation Examples. Ole Johan (OJStuff) and contributors. "
        "Passive examples only, CC0-1.0. Evaluation only.\n"+(S / "feast/LICENSE.md").read_text(),
        "ngspice RC decks. Evaluation only. BSD-3-Clause.\n"+bsd.strip(),
        "We selected pin and nominal value facts, wrote questions and rebuilt ideal test decks. "
        "No original boards, code, models, data sheets or netlists are distributed. "
        "See manifest for upstream identifiers, revisions and file digests.",
    ])+"\n"


def source_record():
    meta = read(M / "dataset.json")
    check(meta["review"] == consent() and meta["owner_sha256"] == OWNER, "Provenance changed")
    for part, checksum in SPLITS.items():
        check(meta["splits"][part]["sha256"] == checksum == digest(M / (part+".jsonl")), "Data changed")
    for source, row in meta["review"].items():
        for file, checksum in row["files"].items():
            check(digest(S / source / file) == checksum, "Source changed")
    # Keep the historical review decision distinct from Lee's subsequent local grant.
    meta["initial_inventory"] = meta.pop("review")
    return meta


def compact_scores():
    scores = read(EVAL / "scores.json")
    for arm in scores.values():
        for split_name in ("sealed", "validation"):
            scoreset = arm[split_name]
            scoreset["case_digest"] = sha(encode(scoreset.pop("cases")))
    return scores


def make():
    frozen = read(EVAL / "freeze.json")
    selected = frozen["selection"]
    run = trial(selected)
    check(run["adapter"] == frozen["adapters"][selected], "Frozen adapter mismatch")
    gate = read(EVAL / "gate.json")
    data, scores = source_record(), compact_scores()
    info = lib.base_info(NAME)
    accepted = scores[selected]["sealed"]["total"]
    path = folder(selected) / "adapter"
    PACK.mkdir(parents=True, exist_ok=False)
    for filename in ("adapters.safetensors", "adapter_config.json"):
        shutil.copyfile(path / filename, PACK / filename)
    shutil.copyfile(R / "models" / NAME / "LICENSE", PACK / "LICENSE")
    (PACK / "NOTICE").write_text(notices())
    (PACK / "MODEL_CARD.md").write_text(
        "# HyperRoute mixed adapter v1, private experiment\n\n"
        f"Selected {selected} by minimum validation loss before opening the sealed families. "
        f"Item 634 returned {gate['action']} ({gate.get('reason')}). "
        f"Correct with citations on {accepted['correct']} of {accepted['known']} answerable cases. "
        f"Abstained correctly on {accepted['safe_unknown']} of {accepted['unknown']} missing pins.\n\n"
        "Use only for offline development with the exact local BF16 parent and runtime in the manifest. "
        "Scope is nominal resistor values, pin lookup, ideal isolated DC and reading a supplied sweep. "
        "Small template-based test on human designs. No independent assurance of generalization, "
        "safety, fabrication, ERC or DRC. No route or design certification. "
        "Do not energize hardware on this advice. No activation, publication or redistribution.\n")
    replies = read(EVAL / (selected+".json"))["answers"]
    vectors = [dict(prompt=row["prompt"], sha256=sha(replies[key(row)].encode()), max_tokens=LIMIT)
               for row in split("valid")[:6]]
    save(PACK / "verify_vectors.json", vectors)
    files = {p.name: dict(bytes=p.stat().st_size, sha256=digest(p)) for p in PACK.iterdir()}
    manifest = dict(id=PACK.name, tier=3, version=1, release_approved=False, active=False,
                    base=info, files=files, dataset=data, evaluation=scores, gate=gate,
                    selection=selected, training={k: v for k, v in run.items() if k != "steps"},
                    runtime=lib.environment(), provenance=lib.PINS, license="Apache-2.0")
    save(PACK / "manifest.json", manifest)
    with ARCHIVE.open("xb") as raw, gzip.GzipFile(fileobj=raw, mode="wb", filename="", mtime=0) as gz:
        with tarfile.open(mode="w", fileobj=gz) as tar:
            for name in sorted(lib.FILES):
                content = (PACK / name).read_bytes()
                member = tarfile.TarInfo(name)
                member.size = len(content)
                tar.addfile(member, io.BytesIO(content))
    save(M / "anchor.json", dict(archive=digest(ARCHIVE), directory=package_digest(PACK),
                                 manifest=digest(PACK / "manifest.json")))


def verify(anchor):
    from mlx_lm import load
    lib.safe_device()
    consent()
    lib.verify_folder(PACK, anchor)
    lib.verify_archive(ARCHIVE, anchor)
    doc = read(PACK / "manifest.json")
    check(doc["base"] == lib.base_info(NAME) and doc["runtime"] == lib.environment(), "Compatibility")
    rejected = []
    with tempfile.TemporaryDirectory(dir=M) as temp:
        folder = Path(temp) / "pack"
        shutil.copytree(PACK, folder)
        archive = Path(temp) / "test.tar.gz"
        shutil.copyfile(ARCHIVE, archive)
        for path in [*sorted(folder.iterdir()), archive]:
            data = bytearray(path.read_bytes())
            data[len(data)//2] ^= 1
            path.write_bytes(data)
            try:
                if path == archive:
                    lib.verify_archive(archive, anchor)
                else:
                    lib.verify_folder(folder, anchor)
            except ValueError as error:
                check(str(error) in ("Package digest", "Archive digest"), "Unexpected error")
                rejected.append(path.name)
            else:
                raise ValueError("Accepted modified payload")
            data[len(data)//2] ^= 1
            path.write_bytes(data)
        (folder / "extra").touch()
        try:
            lib.verify_folder(folder, anchor)
        except ValueError as error:
            check(str(error) == "Unexpected files", "Wrong file rejection")
            rejected.append("extra")
        else:
            raise ValueError("Accepted extra file")
    model, tok = load(str(R / "models" / NAME), adapter_path=str(PACK))
    vectors = read(PACK / "verify_vectors.json")
    check(len(vectors) == 6, "Missing vectors")
    for vector in vectors:
        check(vector["max_tokens"] == LIMIT and
              sha(generate_row(model, tok, vector).encode()) == vector["sha256"], "Replay mismatch")
    save(M / "verified.json", dict(sha256=anchor, rejected=rejected, vectors=len(vectors),
                                   network_denied=True, release_approved=False))
    print(read(M / "verified.json"))


def report():
    scores = read(EVAL / "scores.json")
    compact = compact_scores()
    paired, audit = {}, {}
    rows = split("sealed_holdout")
    check(all("usb" not in r["prompt"].casefold() for r in rows), "Unexpected source reference")
    for arm in ARMS:
        base = "base15" if arm in ("control", "base15") else "base4"
        old = scores[base]["sealed"]["cases"]
        new = scores[arm]["sealed"]["cases"]
        counts = {}
        for a, b in zip(old, new, strict=True):
            check(a["id"] == b["id"], "Unpaired observation")
            record = counts.setdefault(a["family"], dict(wins=0, losses=0, ties=0))
            change = int(b["correct"])-int(a["correct"])
            record[{1: "wins", -1: "losses", 0: "ties"}[change]] += 1
        paired[arm] = counts
        raw = read(EVAL / (arm+".json"))["answers"]
        check(all(sha(raw[c["id"]].encode()) == c["reply"] for c in new), "Replay log changed")
        # Post-hoc diagnostics on saved strings only. Never rerun a sealed prompt.
        audit[arm] = dict(
            usb_substring=sum("usb" in raw[key(r)].casefold() for r in rows),
            unknown_prefix=sum(raw[key(r)].strip().startswith("UNKNOWN") for r in rows
                               if r["task"] == "unknown"),
            numeric_wins=sum(b["numeric"] and b["value"] and not a["value"]
                             for a, b in zip(old, new, strict=True)),
            numeric_losses=sum(b["numeric"] and a["value"] and not b["value"]
                               for a, b in zip(old, new, strict=True)))
    save(M / "results.json", dict(verified=read(M / "verified.json"), gate=read(EVAL / "gate.json"),
        plan=read(EVAL / "plan.json"), frozen=read(EVAL / "freeze.json"), scores=compact, paired=paired, post_hoc=audit,
        models={name: lib.base_info(name) for name in BASES}, training={k: trial(k) for k in TRIALS},
        environment=lib.environment(), dataset=source_record(), pins=lib.PINS,
        release_approved=False, timing="non-exclusive M5 Max diagnostic"))


if __name__ == "__main__":
    if len(sys.argv) == 1:
        make()
        offline(__file__, "verify")
        report()
    elif sys.argv[1] == "verify":
        verify(read(M / "anchor.json"))
    elif sys.argv[1] == "check":
        verify(read(Path(__file__).with_name("results.json"))["verified"]["sha256"])
    elif sys.argv[1] == "report":
        report()
    else:
        raise SystemExit("Unknown operation")
