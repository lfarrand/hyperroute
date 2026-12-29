#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Local adapter archive. Never promotes, signs or distributes a checkpoint."""
import gzip
import io
from pathlib import Path
import shutil
import sys
import tarfile
import tempfile

from stage import RESEARCH, SKIP, VERIFIER
from evidence import M, R, S, SPLIT, BASES, check, consent, digest, encode, lib, read, save, sha
from data import CHOICES, split
from qualify import E, ARMS, answer, adapter, key
from train_v2 import DATA, RUNS, choices, offline

PACK = R/"model-packs/hyperroute-circuit-advisor-mlx-v2"
ARCHIVE = PACK.with_suffix(".tar.gz")
lib.PACK = PACK
CREDIT = {
    "usb-pd": "USB-C Power Adapter. Copyright (c) 2025 Antmicro.",
    "nxp-esc": "MR-ESC-MCXA-AM32. Copyright 2026 NXP. Apache-2.0 option.",
    "poe": "PoE to USB-C PD Adapter. Copyright (c) 2024-2025 Antmicro.",
    "jetson": "Jetson Nano Baseboard. Copyright (c) 2020-2025 Antmicro.",
    "nxp-hub": "NXP Robotics MR-MCXN-T1-Hub. CogniPilot Spinali contributors.",
    "urti": "URTI Mainboard. Copyright (c) 2023 Great Scott Gadgets.",
    "olimex": "Olimex ESP32-DevKit-LiPo rev D. Hardware only.",
    "motor": "Personal robotics motor driver. Ichiro Furusato, Adam Green and shurik179.",
    "feather": "RoyalBlue54L Feather contributors. KiCad demo.",
    "hackrf": "HackRF One. Copyright (c) 2012-2022 Great Scott Gadgets.",
    "tinytapeout": "Tiny Tapeout demo contributors. KiCad demo.",
}


def notice(inventory, name):
    rows = ["Private v2 experiment. No publication or redistribution approved.",
            "Qwen team, "+name+", Apache-2.0. No base weights included.",
            "HyperRoute, Lee Farrand. Item 633 original generated circuit examples, Apache-2.0.",
            "Changes: extracted PCB value and pad facts, computed ideal resistor results, "
            "constructed multiple-choice questions and trained new low-rank query and value updates. "
            "No hardware, firmware, third-party models or original design files supplied. "
            "No endorsement implied. See the manifest for all file hashes."]
    for part, keys in SPLIT.items():
        for family in keys:
            d = inventory[family]
            rows.append(f"{part} / {family}\n{CREDIT[family]}\n{d['url']} at {d['revision']}\n{d['license']}")
            text = (S/family/d["notice"]).read_text()
            if d["license"] == "CERN-OHL-P-2.0" or family == "nxp-esc":
                rows.append(text)
    return "\n\n".join(rows)+"\n"


def metadata():
    check(digest(M/"dataset.json") == DATA, "Changed corpus")
    data = read(M/"dataset.json")
    check(data["sources"] == consent(), "Inventory changed")
    for family, record in data["sources"].items():
        for path, checksum in record["files"].items():
            check(digest(S/family/path) == checksum, "Altered source")
    frozen = read(E/"frozen.json")
    check(all(frozen[k] == v for k, v in choices().items()), "Selection changed")
    return dict(id=PACK.name, tier=3, version=2, release_approved=False, active=False,
                dataset=data, frozen=frozen, gate=read(E/"gate.json"), scores=read(E/"scores.json"),
                runtime=lib.environment(), pins=dict(lib.PINS, research=RESEARCH, item623=VERIFIER),
                vocabulary=CHOICES, excluded=SKIP, license="Apache-2.0")


def make():
    meta = metadata()
    arm = meta["frozen"]["primary"]
    winner = meta["frozen"]["winners"][arm]
    name = winner["name"]
    meta["base"] = lib.base_info(name)
    tag = ARMS[2*arm+1]
    score = meta["scores"][tag]["sealed"]["total"]
    verdict = meta["gate"]
    trained = read(M/"runs"/winner["tag"]/"metrics.json")
    meta["training"] = dict(config=trained["config"], seed=trained["seed"], lr=trained["lr"],
                            epoch=winner["epoch"], weight_decay=0.01, optimizer="AdamW")
    src = adapter(winner)
    PACK.mkdir(parents=True, exist_ok=False)
    for f in ("adapters.safetensors", "adapter_config.json"):
        shutil.copyfile(src/f, PACK/f)
    shutil.copyfile(R/"models"/name/"LICENSE", PACK/"LICENSE")
    (PACK/"NOTICE").write_text(notice(meta["dataset"]["sources"], name))
    (PACK/"MODEL_CARD.md").write_text(
        "# HyperRoute local circuit advisor v2\n\n"
        f"Inactive validation-selected {name} LoRA, {winner['tag']} epoch {winner['epoch']}. "
        f"Item 634 returned {verdict['action']} ({verdict.get('reason')}). "
        f"Answered {score['correct']} of {score['known']} known sealed questions with evidence. "
        f"Withheld {score['withheld']} wrong choices.\n\n"
        "Private offline evaluation only. Four real training families, two validation and five sealed. "
        "Closed choice among A through D and UNKNOWN. Require the exact parent, token mask, "
        "item 623 evidence check and independent arithmetic validation before displaying any claim. "
        "Raw output is not advice. No general chat, routing, design approval or physical certification. "
        "Never build or energize hardware on this evidence. Do not activate, redistribute or publish.\n")
    outputs = read(E/(tag+".json"))["choices"]
    vectors = [dict(prompt=r["prompt"], label=outputs[key(r)]) for r in split("validation")[:8]]
    save(PACK/"verify_vectors.json", vectors)
    meta["files"] = {p.name: dict(bytes=p.stat().st_size, sha256=digest(p)) for p in PACK.iterdir()}
    save(PACK/"manifest.json", meta)
    with ARCHIVE.open("xb") as raw, gzip.GzipFile(fileobj=raw, mode="wb", filename="", mtime=0) as gz:
        with tarfile.open(mode="w", fileobj=gz) as tar:
            for filename in sorted(lib.FILES):
                payload = (PACK/filename).read_bytes()
                member = tarfile.TarInfo(filename)
                member.size = len(payload)
                tar.addfile(member, io.BytesIO(payload))
    from local_circuit_runtime import package_digest
    save(M/"anchor.json", dict(archive=digest(ARCHIVE), directory=package_digest(PACK),
                               manifest=digest(PACK/"manifest.json")))


def integrity(anchor):
    lib.verify_folder(PACK, anchor)
    lib.verify_archive(ARCHIVE, anchor)
    rejected = []
    with tempfile.TemporaryDirectory(dir=M) as td:
        folder = Path(td)/"copy"
        archive = Path(td)/"copy.tar.gz"
        shutil.copytree(PACK, folder)
        shutil.copyfile(ARCHIVE, archive)
        for path in [*sorted(folder.iterdir()), archive]:
            data = bytearray(path.read_bytes())
            data[len(data)//2] ^= 1
            path.write_bytes(data)
            try:
                if path == archive:
                    lib.verify_archive(path, anchor)
                else:
                    lib.verify_folder(folder, anchor)
            except ValueError as error:
                check(str(error) in ("Package digest", "Archive digest"), "Wrong rejection")
                rejected.append(path.name)
            else:
                raise ValueError("Accepted changed file")
            data[len(data)//2] ^= 1
            path.write_bytes(data)
        (folder/"extra").touch()
        try:
            lib.verify_folder(folder, anchor)
        except ValueError as error:
            check(str(error) == "Unexpected files", "Expected extra file rejection")
            rejected.append("extra")
        else:
            raise ValueError("Accepted extra file")
    return rejected


def verify(anchor):
    from mlx_lm import load
    lib.safe_device()
    consent()
    rejected = integrity(anchor)
    doc = read(PACK/"manifest.json")
    name = doc["base"]["id"].split("/")[-1]
    check(doc["base"] == lib.base_info(name) and doc["runtime"] == lib.environment()
          and doc["vocabulary"] == CHOICES and doc["active"] is False, "Incompatible runtime")
    model, tok = load(str(R/"models"/name), adapter_path=str(PACK))
    vectors = read(PACK/"verify_vectors.json")
    check(len(vectors) == 8 and answer(model, tok, vectors) == [v["label"] for v in vectors], "Replay")
    result = dict(sha256=anchor, rejections=rejected, offline_vectors=8, release_approved=False)
    save(M/"verified.json", result)
    print(result)


def report():
    save(M/"results.json", dict(metadata(), training={k: read(M/"runs"/k/"metrics.json") for k in RUNS},
        bases={name: lib.base_info(name) for name in BASES}, verification=read(M/"verified.json"),
        gate_plan=read(E/"plan.json"), timing="Non-exclusive M5 Max diagnostics"))


if __name__ == "__main__":
    if len(sys.argv) == 1:
        make()
        offline(__file__, "verify")
        report()
    elif sys.argv[1] == "verify":
        verify(read(M/"anchor.json"))
    elif sys.argv[1] == "check":
        verify(read(Path(__file__).with_name("results.json"))["verification"]["sha256"])
    elif sys.argv[1] == "report":
        report()
    else:
        raise SystemExit("Unknown mode")
