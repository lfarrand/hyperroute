#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build a private Tier 3 pack and rehearse replay and rollback in a disposable store."""
import gzip
from pathlib import Path
import sys
import tempfile

from stage import AUDITS, VERIFIER
from evidence import BASES, M, S, check, consent, digest, encode, lib, read, save, sha
from data import split
import audit as provenance_checks
from qualify import E, ARMS, adapter, answer, key
from train import DATA, RUNS, choices, offline
import ai_model_pack as packs
import ai_model_qualify as gate

ID = "hyperroute-circuit-advisor-mlx-v4"
ARCHIVE = M/"model-packs"/(ID+".tar.gz")


def audit():
    check(digest(M/"dataset.json") == DATA, "Dataset changed")
    inventory = consent()
    check(inventory == read(M/"dataset.json")["sources"], "Source list changed")
    for family, row in inventory.items():
        for path, checksum in row["files"].items():
            check(digest(S/family/path) == checksum, "Source changed")
    history = gate.Gate(M/"item634").history()
    check([e["action"] for e in history] in (["opened", "qualified"], ["opened", "rejected"])
          and history[-1] == read(E/"gate.json"), "Missing gate result")
    frozen = read(E/"frozen.json")
    check(all(frozen[k] == v for k, v in choices().items()), "Selection changed")
    return frozen["winners"][frozen["primary"]]


def make():
    winner = audit()
    src = adapter(winner)
    name = winner["name"]
    base = lib.base_info(name)
    config = dict(read(src/"adapter_config.json"), peft_type="LORA", base_model_name_or_path=base["id"])
    decision = read(E/"gate.json")
    arm = ARMS[3*choices()["primary"]+2]
    labels = read(E/(arm+".json"))["choices"]
    vectors = split("validation")[:8]
    provenance = [base["id"]+"@"+base["revision"], "Item 633 "+lib.PINS["ai_dpo_synthetic"]]
    notices = ["Private MLX evaluation only. No release or distribution. Do not deploy.",
               "Qwen team. Apache-2.0. Requires the exact base, which is not included.",
               "HyperRoute, Lee Farrand. Generated Item 633 circuits. Apache-2.0.",
               "Derived PCB terminal and nominal value questions and ideal DC calculations.",
               "Uses restricted MLX choices and requires Item 623 checks before display.",
               "No approval of any physical design. No routing or safety claims."]
    for family, row in consent().items():
        origin = row["url"]+"/tree/"+row["revision"]+"/"+row["pcb"]
        provenance.append(origin+" SHA-256 "+row["files"][row["pcb"]])
        notices += [origin, row["license"], (S/family/row["notice"]).read_text()]
    rpi = S/"benchrf/gen/rpi_minimal/LICENSE.txt"
    check(digest(rpi) == "b01f852b57e955edeb4001c02fb3a204bd7309a19d8185a6312598f977d656cc", "Notice")
    notices.append(rpi.read_text())
    nested = S/"r2-openfasoc-tapeouts/intel16/testsetup/LICENSE"
    check(digest(nested) == "43070e2d4e532684de521b885f385d0841030efa2b1a20bafb76133a5e1379c1", "Licence")
    notices.append(nested.read_text())
    notices.append("Dual-licensed MIT or Apache-2.0 projects used under MIT. "
                   "OpenTitan USB PMOD via OpenFASOC test setup, Apache-2.0. "
                   "Only the adapter is included. SFT followed by DPO, beta 0.1.")
    files = {"LICENSE.txt": (lib.path(name)/"LICENSE").read_bytes(),
             "NOTICE.txt": "\n\n".join(notices).encode(),
             "adapter_model.safetensors": (src/"adapters.safetensors").read_bytes(),
             "adapter_config.json": encode(config)}
    summary = f"Private only. Item 634 {decision['action']}. {decision.get('reason') or ''}"
    meta = dict(pack_id=ID, pack_version="4.0.0", tier=3, base_model_id=base["id"],
                base_model_sha256=base["sha256"], runtime_targets=["MLX M5 Max, restricted token host"],
                license="Apache-2.0", notice_files=packs.NOTICES, source_provenance=provenance,
                evaluation_summary=dict(release_approved=False, report=summary),
                verify_vectors=dict(inputs=[r["prompt"] for r in vectors],
                                    outputs=[labels[key(r)] for r in vectors]), files=packs.hashes(files))
    frozen = read(E/"frozen.json")
    check(frozen["winners"][1]["adapter"]["adapters.safetensors"] ==
          sha(files["adapter_model.safetensors"]) == read(E/"plan.json")["candidate"], "Candidate")
    raw = gzip.compress(packs.archive(meta, files), mtime=0)
    packs.verify(raw, sha(raw), base["sha256"])
    ARCHIVE.parent.mkdir(exist_ok=True)
    with ARCHIVE.open("xb") as f:
        f.write(raw)
    save(M/"anchor.json", dict(archive=sha(raw), base=base["sha256"], manifest=sha(packs.encode(meta))))


def reject(action):
    try:
        action()
    except ValueError:
        return
    raise ValueError("Tampering was accepted")


def verify(anchor):
    from mlx_lm import load
    lib.safe_device()
    name = audit()["name"]
    base = lib.base_info(name)
    raw = packs.bounded(ARCHIVE)
    expected = anchor["archive"]
    meta, files = packs.verify(raw, expected, base["sha256"])
    check(meta["evaluation_summary"]["release_approved"] is False
          and anchor["base"] == base["sha256"] and sha(packs.encode(meta)) == anchor["manifest"], "Anchor")
    reject(lambda: packs.verify(raw, expected, "0"*64))
    reject(lambda: packs.verify(raw[:-1]+bytes([raw[-1] ^ 1]), expected, anchor["base"]))
    for filename in files:
        changed = bytearray(gzip.decompress(raw))
        changed[changed.index(files[filename])] ^= 1
        forged = gzip.compress(changed, mtime=0)
        # Supply a recomputed outer checksum. Internal file hashes must still fail.
        reject(lambda: packs.verify(forged, sha(forged), anchor["base"]))
    with tempfile.TemporaryDirectory(dir=M) as tmp:
        store = packs.Store(Path(tmp)/"store", anchor["base"])
        store.stage(raw, expected)
        reject(lambda: store.switch(expected, lambda payload, prompts: ["wrong"]*len(prompts)))
        check(store.layers() is None, "Failed replay activated")

        def replay(payload, prompts):
            local = Path(tmp)/"mlx"
            local.mkdir()
            (local/"adapter_config.json").write_bytes(payload["adapter_config.json"])
            (local/"adapters.safetensors").write_bytes(payload["adapter_model.safetensors"])
            model, tok = load(str(lib.path(name)), adapter_path=str(local))
            model.eval()
            return answer(model, tok, [dict(prompt=p) for p in prompts])

        store.switch(expected, replay)
        check(store.layers() == (store.root/expected, None), "Temporary activation failed")
        store.switch(None, replay)
        check(store.layers() is None and store.current() == [None, expected], "Rollback failed")
    check(lib.base_info(name) == base and gate.Gate(M/"item634").read() is None, "Live state changed")
    result = dict(sha256=anchor, rejected=[*sorted(files), "archive", "parent", "wrong replay"],
                  offline_vectors=len(meta["verify_vectors"]["inputs"]), temporary_activation=True,
                  rolled_back_to_base=True, active=False, release_approved=False)
    check(result["offline_vectors"] == 8, "Replay count")
    if sys.argv[1:] == ["verify"]:
        save(M/"verified.json", result)
    elif sys.argv[1:] == ["repeat"]:
        save(M/"repeated.json", result)
    print(result)


def report():
    audit()
    training = {}
    for run in RUNS:
        metrics = read(M/"runs"/run/"metrics.json")
        provenance_checks.logs(metrics)
        steps = metrics["steps"]
        check(metrics["base"] == metrics["base_after"] == lib.EXPECTED[metrics["model"]], "Base change")
        training[run] = dict(metrics, updates=len(steps), log_sha256=digest(M/"runs"/run/"metrics.json"))
    sources = {}
    for key, records in read(M/"screen.json").items():
        entry = read(M/"trees"/key/"meta.json")
        sources[key] = dict(url=entry["url"], revision=entry["revision"], license=entry["license"],
                            notice=entry["notice"], notice_sha256=entry["files"][entry["notice"]],
                            boards=records)
    check(read(M/"verified.json") == read(M/"repeated.json"), "Replay changed")
    history = gate.Gate(M/"item634").history()
    save(M/"results.json", dict(id=ID, release_approved=False, active=False,
         intake=provenance_checks.sources(), ledger=[e["action"] for e in history],
         replay_counts=[read(M/p)["offline_vectors"] for p in ("verified.json", "repeated.json")],
         binaries={p.name: digest(p) for p in (M/"check", M/"build/hyperroute")},
         pins=dict(audits=AUDITS, source=VERIFIER), dataset=read(M/"dataset.json"),
         screening=sources, bases={k: lib.base_info(k) for k in BASES},
         training=training, runtime=lib.environment(), frozen=read(E/"frozen.json"),
         gate_plan=read(E/"plan.json"), gate=read(E/"gate.json"), scores=read(E/"scores.json"),
         verification=read(M/"verified.json")))


if __name__ == "__main__":
    if len(sys.argv) == 1:
        make()
        offline(__file__, "verify")
        offline(__file__, "repeat")
        report()
    elif sys.argv[1:] in (["verify"], ["repeat"]):
        verify(read(M/"anchor.json"))
    elif sys.argv[1:] == ["check"]:
        verify(read(Path(__file__).with_name("results.json"))["verification"]["sha256"])
    elif sys.argv[1:] == ["report"]:
        report()
    else:
        raise SystemExit("Unknown command")
