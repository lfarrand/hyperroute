#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reproduce the M5 Max local experiment. All outputs live outside Git."""
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path.home() / "hr-ai-training" / "m5max"
REPO = Path(__file__).resolve().parents[3]
PHASE = ROOT / "phase"
SOURCES = ROOT / "sources"
MODELS = ROOT / "models"
SMOKE = ROOT / "smoke"
BASES = ("Qwen2.5-1.5B-Instruct", "Qwen3-4B-Instruct-2507")
PINS = {
    "research": "fafabc734eb831b8686176a282d3b322b38969aa",
    "ai_lora_trainer": "c46c5c14d2883fd6b12acfa617c7a81b7152a91f",
    "ai_dpo_synthetic": "4218cadad5aea18289a727bab2bbffd0738fad79",
    "ai_model_qualify": "f4d2347029c3986aa35d7045a5dbbec8c783987a",
    "local_circuit_runtime": "98cca63b00565d8a898e812942d5059285db8871",
    "local_certification": "733d7e1e84f173bedfc74d3fd2c291aaf9109839",
}
DOCS = "docs/research/ai-training-circuits-2026-12-29/"
SEED = 20261229
G = "hardware/boards/glasgow/revC3/"
N = "examples/measure/rc-meas-ac"
REVIEW = {
    "glasgow": ["LICENSE-Apache-2.0.txt", "docs/manual/src/license.rst",
                G+"glasgow.kicad_pcb", G+"glasgow.kicad_sch",
                G+"io_banks.kicad_sch", G+"io_buffer.kicad_sch"],
    "usb-pd": ["LICENSE", "README.md", "dc-dc_converters.kicad_sch",
               "usb-c-power-adapter.kicad_pcb", "usb-c-power-adapter.kicad_sch", "usb_pd.kicad_sch"],
    "feast": ["LICENSE.md", "README.md"] + [
        f"simulations/{name.lower()}/{name}.kicad_sch" for name in (
            "LC-Parallel-resonance", "LC-Series-resonance", "RC-Bandpass", "RC-Charge",
            "RC-Discharge", "RC-Highpass", "RC-Lowpass", "RL-Voltage-Current", "RLC-Step-Response")],
    "ng-rc": ["COPYING", N+".sp", N+"-control.sp"],
    "nxp-esc": ["LICENSE", "MR-ESC-MCXA-AM32.kicad_pcb", "MR-ESC-MCXA-AM32.kicad_sch"],
}


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def encode(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()


def save(path, obj):
    path.write_bytes(json.dumps(obj, indent=2, sort_keys=True, allow_nan=False).encode()+b"\n")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def research():
    return json.loads((PHASE / "training_sources_manifest.json").read_bytes())


def prepare():
    PHASE.mkdir(parents=True, exist_ok=True)
    for name, pin in PINS.items():
        files = [DOCS+"NOTES.md", DOCS+"training_sources_manifest.json"] if name == "research" else [
            "tools/"+name+".py"]
        for file in files:
            raw = subprocess.check_output(["git", "show", pin+":"+file], cwd=REPO)
            (PHASE / Path(file).name).write_bytes(raw)


def stage():
    """Fetch selected blobs for review. No grant is created by this command."""
    prepare()
    SOURCES.mkdir(exist_ok=True)
    inventory = {}
    for row in research():
        key = row["id"]
        if key not in REVIEW:
            continue
        require(row["tier"] == "A" and row["redistributable_weights"] is True
                and row["training_approved"] is False, "Unexpected review status")
        rev = row["revision"]
        repo = SOURCES / (key+".git")

        def git(*args, **opts):
            return subprocess.check_output(["git", "-C", repo, *args], **opts)

        if not repo.exists():
            repo.mkdir()
            git("init", "--bare", "-q")
            git("remote", "add", "origin", "https://github.com/"+row["name"]+".git")
            git("config", "remote.origin.promisor", "true")
            git("config", "remote.origin.partialclonefilter", "blob:none")
        git("fetch", "--depth=1", "--filter=blob:none", "-q", "origin", rev)
        require(git("rev-parse", "FETCH_HEAD").decode().strip() == rev, "Wrong commit")
        hashes = {}
        for file in REVIEW[key]:
            path = SOURCES / key / file
            path.parent.mkdir(parents=True, exist_ok=True)
            obj = git("rev-parse", rev+":"+file).strip()
            data = git("cat-file", "blob", obj)
            require(git("hash-object", "--stdin", input=data).strip() == obj, "Wrong blob")
            if not path.exists():
                path.write_bytes(data)
                path.chmod(0o444)
            require(digest(path) == sha(data), "Local review file changed")
            hashes[file] = sha(data)
        inventory[key] = dict(repository=row["name"], revision=rev, grant=row["license"],
                              option="Apache-2.0" if key in ("nxp-esc", "glasgow") else row["license"],
                              files=hashes, training_approved=False)
        print(key, len(hashes), flush=True)
    require(inventory.keys() == REVIEW.keys(), "Incomplete review inventory")
    save(SOURCES / "review.json", inventory)


EXPECTED = dict(zip(BASES, (
    "545b8d3f2ddffc124153bcad5d69c3743e23b92fdaac76dd8ba46f2f1e7398b4",
    "9f43277008a07e2840b68aa5d4712c03950d18d8b0f6b18fff93bd7e5a7d3a20",
)))
CONFIG = dict(num_layers=8, fine_tune_type="lora", lora_parameters=dict(
    rank=8, scale=16.0, dropout=0.0, keys=["self_attn.q_proj", "self_attn.v_proj"]))


def base_info(name, fetch=False):
    row, = [r for r in research() if r["name"] == "Qwen/"+name]
    require(row["tier"] == "model" and row["license"] == "Apache-2.0", "Base license")
    path = MODELS / name
    if fetch:
        from huggingface_hub import HfApi, snapshot_download
        info = HfApi(token=False).model_info(row["name"], revision=row["revision"], files_metadata=True)
        require(info.sha == row["revision"], "Revision mismatch")
        files = [f.rfilename for f in info.siblings if f.rfilename.endswith(
            (".safetensors", ".json", ".txt", ".jinja")) or f.rfilename in ("LICENSE", "NOTICE")]
        snapshot_download(row["name"], revision=info.sha, allow_patterns=files,
                          local_dir=path, token=False, max_workers=3)
        for f in info.siblings:
            if f.rfilename in files and f.lfs:
                require(digest(path / f.rfilename) == f.lfs.sha256, "LFS mismatch")
    hashes = {}
    for p in path.iterdir():
        if p.name != ".cache":
            require(p.is_file() and not p.is_symlink(), "Unexpected base entry")
            hashes[p.name] = digest(p)
    checksum = sha(encode(hashes))
    require(checksum == EXPECTED[name], "Base changed")
    return dict(id=row["name"], revision=row["revision"], sha256=checksum, files=hashes,
                license=row["license"])


def generated():
    import ai_dpo_synthetic as synth
    result = {}
    for split, families in (("train", ["loaded_divider", "inverting", "rc_low", "kelvin"]),
                            ("valid", ["clamp", "rlc_band"])):
        rows = []
        for i in range(4 if split == "train" else 2):
            for j, family in enumerate(families):
                row = synth.circuit(family, SEED+i//2, bool((i+j) % 2),
                                    router=str(ROOT / "build" / "hyperroute"))
                require(row["native"] and row["license"] == "Apache-2.0", "Missing proof")
                rows.append(row)
        result[split] = rows
    return result


def corpus():
    """Regenerate approved smoke records in memory. Never accept external training rows."""
    SMOKE.mkdir(exist_ok=True)
    data = generated()
    meta = {}
    for split, rows in data.items():
        raw = b"".join(encode(r)+b"\n" for r in rows)
        file = SMOKE / (split+".jsonl")
        if file.exists():
            require(file.read_bytes() == raw, "Smoke data changed")
        else:
            file.write_bytes(raw)
        meta[split] = dict(count=len(rows), families=sorted({r["family"] for r in rows}),
                           sha256=sha(raw))
    require(set(meta["train"]["families"]).isdisjoint(meta["valid"]["families"]), "Family overlap")
    save(SMOKE / "manifest.json", dict(splits=meta, release_approved=False, license="Apache-2.0",
                                      generator=PINS["ai_dpo_synthetic"], seed=SEED))
    return data


def tokens(tok, row, key):
    chat = [dict(role="user", content=row["prompt"]+" Reply only accept or refute, followed by "
                 "the value and unit in parentheses.")]
    prefix = tok.apply_chat_template(chat, add_generation_prompt=True, return_dict=False)
    chat.append(dict(role="assistant", content=row[key]))
    full = tok.apply_chat_template(chat, return_dict=False)
    require(full[:len(prefix)] == prefix and len(prefix) < len(full) <= 512, "Invalid mask")
    return full, len(prefix)


def logp(model, example):
    import mlx.core as mx
    import mlx.nn as nn
    ids, offset = example
    x = mx.array([ids])
    logits = model(x[:, :-1])[:, offset-1:, :].astype(mx.float32)
    return -nn.losses.cross_entropy(logits, x[:, offset:], reduction="sum")


def loss(model, example):
    return -logp(model, example) / (len(example[0])-example[1])


def mean_loss(model, examples):
    values = [loss(model, e).item() for e in examples]
    require(all(math.isfinite(v) for v in values), "Nonfinite evaluation")
    return sum(values)/len(values)


def safe_device():
    import errno
    import socket
    import mlx.core as mx
    require(os.environ.get("HF_HUB_OFFLINE") == "1", "Not offline")
    with socket.socket() as s:
        require(s.connect_ex(("127.0.0.1", 9)) == errno.EPERM, "Network not denied")
    require(mx.device_info()["device_name"] == "Apple M5 Max" and mx.default_device() == mx.gpu,
            "Unexpected accelerator")
    mx.set_memory_limit(32 * 1024**3)


def guard():
    power = subprocess.check_output(["pmset", "-g", "batt"])
    require(b"AC Power" in power, "AC required")
    free = subprocess.check_output(["memory_pressure", "-Q"]).split()[-1]
    require(free.endswith(b"%") and int(free[:-1]) >= 25, "Memory pressure")


def preference(model, pair):
    import mlx.core as mx
    good, bad, ref_good, ref_bad = pair
    advantage = (logp(model, good)-logp(model, bad)) - (ref_good-ref_bad)
    return mx.logaddexp(mx.array(0.0), -0.1*advantage)


def reference_pairs(model, tok, rows):
    pairs = []
    for row in rows:
        good, bad = (tokens(tok, row, k) for k in ("chosen", "rejected"))
        require(good[1] == bad[1] and good[0][:good[1]] == bad[0][:bad[1]]
                and good != bad, "Wrong preference pair")
        pairs.append((good, bad, logp(model, good).item(), logp(model, bad).item()))
    return pairs


def check_preference(model, pair, loss_value):
    import ai_dpo_synthetic as synth
    chosen, rejected, good, bad = pair
    _, expected = synth.dpo(logp(model, chosen).item(), logp(model, rejected).item(), good, bad)
    require(math.isclose(loss_value, expected, abs_tol=1e-5), "DPO reference disagreement")


def train(name, data, out, stage="fit"):
    require(not out.exists(), "Checkpoint exists")
    import mlx.core as mx
    import mlx.nn as nn
    import mlx.optimizers as optim
    from mlx.utils import tree_flatten
    from mlx_lm import load
    from mlx_lm.tuner.utils import linear_to_lora_layers
    guard()
    before = base_info(name)
    mx.random.seed(SEED)
    model, tok = load(str(MODELS / name))
    model.freeze()
    linear_to_lora_layers(model, CONFIG["num_layers"], CONFIG["lora_parameters"])
    parent = SMOKE / name / "adapter"
    if stage != "fit":
        parent_run = json.loads((parent.parent / "train.json").read_bytes())
        require(parent_run["adapter"] == {f.name: digest(f) for f in parent.iterdir()}, "Parent changed")
        model.load_weights(str(parent / "adapters.safetensors"), strict=False)
    model.train()
    params = dict(tree_flatten(model.trainable_parameters()))
    require(len(params) == 32 and all(k.endswith((".lora_a", ".lora_b")) for k in params),
            "Unexpected trainable parameters")
    train_rows, valid = [[tokens(tok, r, "chosen") for r in data[s]] for s in ("train", "valid")]
    examples = train_rows * 2 if stage == "fit" else train_rows
    if stage == "dpo":
        examples = reference_pairs(model, tok, data["train"])
    rate = 0.00005 if stage == "fit" else 0.00001
    optimizer = optim.Adam(learning_rate=rate)
    grad_fn = nn.value_and_grad(model, preference if stage == "dpo" else loss)
    metrics = dict(initial_train=mean_loss(model, train_rows), initial_valid=mean_loss(model, valid),
                   seed=SEED, learning_rate=rate, precision=str(model.layers[0].self_attn.q_proj.weight.dtype),
                   config=CONFIG, base_before=before["sha256"], steps=[])
    if stage != "fit":
        metrics["parent"] = parent_run["adapter"]
        require(metrics["initial_train"] == parent_run["final_train"], "Parent replay mismatch")
    if stage == "dpo":
        metrics.update(beta=0.1, reference_sha256=sha(encode(examples)))
    for step, example in enumerate(examples, 1):
        guard()
        start = time.monotonic()
        val, grads = grad_fn(model, example)
        finite = mx.all(mx.stack([mx.all(mx.isfinite(g)) for _, g in tree_flatten(grads)]))
        require(finite.item() and math.isfinite(val.item()), "Nonfinite train step")
        if stage == "dpo":
            check_preference(model, example, val.item())
        optimizer.update(model, grads)
        mx.eval(model.trainable_parameters(), optimizer.state)
        count = (sum(len(e[0])-1 for e in example[:2]) if stage == "dpo" else len(example[0])-1)
        rate_tokens = count/(time.monotonic()-start)
        record = dict(step=step, train=val.item(), valid=mean_loss(model, valid),
                      tokens_per_second=rate_tokens, peak_bytes=mx.get_peak_memory())
        metrics["steps"].append(record)
        print(name, record, flush=True)
    metrics.update(final_train=mean_loss(model, train_rows), base_after=base_info(name)["sha256"],
                   peak_bytes=mx.get_peak_memory())
    if stage == "dpo":
        metrics["final_dpo"] = sum(preference(model, e).item() for e in examples)/len(examples)
    out.mkdir(parents=True, exist_ok=False)
    save(out / "adapter_config.json", CONFIG)
    mx.save_safetensors(str(out / "adapters.safetensors"), dict(tree_flatten(model.trainable_parameters())))
    metrics["adapter"] = {f.name: digest(f) for f in out.iterdir()}
    save(out.parent / "train.json", metrics)


def replay(name, data, out, adapted):
    import mlx.core as mx
    from mlx_lm import load, generate
    base_info(name)
    metrics = json.loads((out.parent / "train.json").read_bytes())
    require({f.name: digest(f) for f in out.iterdir()} == metrics["adapter"], "Adapter changed")
    model, tok = load(str(MODELS / name), adapter_path=str(out) if adapted else None)
    valid = [tokens(tok, r, "chosen") for r in data["valid"]]
    observed = mean_loss(model, valid)
    expected = metrics["steps"][-1]["valid"] if adapted else metrics["initial_valid"]
    require(math.isclose(observed, expected, rel_tol=1e-5), "Validation replay mismatch")
    scores = []
    for r, e in zip(data["valid"], valid):
        margin = (logp(model, e)-logp(model, tokens(tok, r, "rejected"))).item()
        reply = generate(model, tok, prompt=e[0][:e[1]], max_tokens=40)
        scores.append(dict(family=r["family"], fault=r["fault"], margin=margin,
                           correct_preference=margin > 0, exact=reply.strip() == r["chosen"],
                           reply_sha256=sha(reply.encode())))
    result = dict(valid=observed, scores=scores, peak_bytes=mx.get_peak_memory(), network_denied=True)
    save(out.parent / ("adapter-replay.json" if adapted else "base-replay.json"), result)


def worker(action, name):
    safe_device()
    data = corpus()
    task, _, stage = action.partition("-")
    out = SMOKE / name / stage / "adapter"
    if task == "fit":
        train(name, data, out, stage or "fit")
    else:
        replay(name, data, out, task == "adapted")


def offline(action, name):
    subprocess.run(["sandbox-exec", "-p", "(version 1)(allow default)(deny network*)",
                    sys.executable, __file__, action, name], check=True, cwd=ROOT, timeout=1800,
                   env=dict(os.environ, HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1",
                            HF_HUB_DISABLE_TELEMETRY="1", TOKENIZERS_PARALLELISM="false"))


PACK = SMOKE / "private-4b-rehearsal"
ARCHIVE = PACK.with_suffix(".tar.gz")
FILES = {"adapters.safetensors", "adapter_config.json", "LICENSE", "NOTICE", "MODEL_CARD.md",
         "manifest.json", "verify_vectors.json"}


def read(path):
    return json.loads(path.read_bytes())


def package():
    import gzip
    import io
    import tarfile
    from local_circuit_runtime import package_digest
    name = BASES[1]
    parent = SMOKE / name / "continued"
    run = read(parent / "train.json")
    original = read(SMOKE / name / "train.json")
    require(original["adapter"] == run["parent"], "Broken parent chain")
    info = base_info(name)
    PACK.mkdir(exist_ok=False)
    for filename, checksum in run["adapter"].items():
        raw = (parent / "adapter" / filename).read_bytes()
        require(sha(raw) == checksum, "Adapter changed")
        (PACK / filename).write_bytes(raw)
    (PACK / "LICENSE").write_bytes((MODELS / name / "LICENSE").read_bytes())
    (PACK / "NOTICE").write_text(
        "Private HyperRoute loader test. Do not distribute.\n"
        "Qwen team, Qwen3-4B-Instruct-2507, Apache-2.0. Base weights excluded and unchanged.\n"
        "Lee Farrand, HyperRoute item 633 generated circuit data, Apache-2.0.\n"
        "New low-rank projections trained solely on original ideal circuits. No Tier A inputs.\n")
    (PACK / "MODEL_CARD.md").write_text(
        "# Private offline loader rehearsal\n\n"
        "Use only for testing MLX adapter loading. No approved release or safety qualification. "
        "Zero exact answers on four synthetic validation problems. No human holdout. "
        "No hardware advice, design certification or authority to build or energize circuits.\n")
    replay_data = read(parent / "adapter-replay.json")
    vectors = []
    for row, score in zip(corpus()["valid"], replay_data["scores"], strict=True):
        vectors.append(dict(family=row["family"], seed=row["seed"], fault=row["fault"],
                            reply_sha256=score["reply_sha256"], max_tokens=40))
    save(PACK / "verify_vectors.json", vectors)
    files = {f.name: dict(bytes=f.stat().st_size, sha256=digest(f)) for f in PACK.iterdir()}
    manifest = dict(version="0.0.1-local", release_approved=False, base=info, files=files,
                    dataset=read(SMOKE / "manifest.json"), parent=run["parent"],
                    validation=replay_data, sealed_holdout=None, runtime=environment())
    save(PACK / "manifest.json", manifest)
    with ARCHIVE.open("xb") as raw, gzip.GzipFile(fileobj=raw, mode="wb", filename="", mtime=0) as gz:
        with tarfile.open(mode="w", fileobj=gz) as archive:
            for filename in sorted(FILES):
                data = (PACK / filename).read_bytes()
                entry = tarfile.TarInfo(filename)
                entry.size = len(data)
                archive.addfile(entry, io.BytesIO(data))
    anchor = dict(archive=digest(ARCHIVE), directory=package_digest(PACK),
                  manifest=digest(PACK / "manifest.json"))
    save(SMOKE / "anchor.json", anchor)
    return anchor


def verify_folder(path, anchor):
    from local_circuit_runtime import package_digest
    require(not path.is_symlink() and {p.name for p in path.iterdir()} == FILES, "Unexpected files")
    require(all(p.is_file() and not p.is_symlink() for p in path.iterdir()), "Invalid file type")
    require(package_digest(path) == anchor["directory"], "Package digest")
    require(digest(path / "manifest.json") == anchor["manifest"], "Manifest digest")
    doc = read(path / "manifest.json")
    require(doc["release_approved"] is False and doc["files"].keys() == FILES-{"manifest.json"},
            "Unexpected manifest")
    for filename, record in doc["files"].items():
        f = path / filename
        require(record == dict(bytes=f.stat().st_size, sha256=digest(f)), "Invalid payload")


def verify_archive(path, anchor):
    import tarfile
    require(not path.is_symlink() and digest(path) == anchor["archive"], "Archive digest")
    with tarfile.open(path, "r:gz") as tar:
        require(tar.getnames() == sorted(FILES), "Unexpected archive member")
        for member in tar.getmembers():
            require(member.isfile() and tar.extractfile(member).read() == (PACK / member.name).read_bytes(),
                    "Archive mismatch")


def verify(anchor):
    import shutil
    import tempfile
    from mlx_lm import load, generate
    import ai_model_qualify as gate
    import ai_lora_trainer as trainer
    safe_device()
    verify_folder(PACK, anchor)
    verify_archive(ARCHIVE, anchor)
    checks = []
    with tempfile.TemporaryDirectory(dir=SMOKE) as tmp:
        folder = Path(tmp) / "copy"
        shutil.copytree(PACK, folder)
        archive = Path(tmp) / "copy.tar.gz"
        shutil.copyfile(ARCHIVE, archive)
        for file in [*sorted(folder.iterdir()), archive]:
            original = file.read_bytes()
            changed = bytearray(original)
            changed[len(changed)//2] ^= 1
            file.write_bytes(changed)
            try:
                if file == archive:
                    verify_archive(file, anchor)
                else:
                    verify_folder(folder, anchor)
            except ValueError as e:
                require(str(e) in ("Archive digest", "Package digest"), "Unexpected rejection")
                checks.append(file.name)
            else:
                raise ValueError("Accepted modified payload")
            file.write_bytes(original)
        gate.ROOT = REPO
        owner = gate.Gate(Path(tmp) / "gate")
        result = owner.evaluate(ARCHIVE, anchor["archive"], {}, None, base=EXPECTED[BASES[1]],
                                retrieval=None, markers=[])
        require(result == dict(action="rejected", reason="Missing provenance"), "Unexpected gate verdict")
    step = ([[1., 0.], [0., 1.]], dict(a=[[0.1, 0.2]], b=[[0.2], [0.3]]), ([1., 2.], 0), 1., 0.01)
    hardware, mlx_step = trainer._native("mlx")
    trainer._agree(mlx_step(*step), trainer._reference(*step))
    require(base_info(BASES[1]) == read(PACK / "manifest.json")["base"], "Wrong base")
    model, tok = load(str(MODELS / BASES[1]), adapter_path=str(PACK))
    for row, vector in zip(corpus()["valid"], read(PACK / "verify_vectors.json"), strict=True):
        require(all(row[k] == vector[k] for k in ("family", "seed", "fault")), "Changed vector")
        ids, start = tokens(tok, row, "chosen")
        answer = generate(model, tok, prompt=ids[:start], max_tokens=vector["max_tokens"])
        require(sha(answer.encode()) == vector["reply_sha256"], "Vector mismatch")
    save(SMOKE / "verified.json", dict(sha256=anchor, gate_negative_test=result, tamper_rejected=checks,
                                      vectors=4, item632_step_matches_cpu=hardware, release_approved=False))


def environment():
    from importlib.metadata import version
    import platform
    import mlx.core as mx
    return dict(macos=platform.mac_ver()[0], build=subprocess.check_output(
        ["sw_vers", "-buildVersion"], text=True).strip(), python=platform.python_version(),
        metal=mx.device_info(), packages={k: version(k) for k in
        ("mlx", "mlx-metal", "mlx-lm", "numpy", "safetensors", "huggingface_hub", "transformers")})


def diagnostics(tag):
    """Score fields independently. This synthetic sanity check never opens a holdout."""
    import re
    from mlx_lm import load, generate
    safe_device()
    name, arm = tag.split(":")
    base_info(name)
    path = SMOKE / name
    if arm in ("continued", "dpo"):
        path /= arm
    adapter = path / "adapter"
    run = read(path / "train.json")
    require(run["adapter"] == {f.name: digest(f) for f in adapter.iterdir()}, "Changed adapter")
    model, tok = load(str(MODELS / name), adapter_path=None if arm == "base" else str(adapter))
    saved = read(path / ("base-replay.json" if arm == "base" else "adapter-replay.json"))
    checks = []
    for row, ref in zip(corpus()["valid"], saved["scores"], strict=True):
        ids, offset = tokens(tok, row, "chosen")
        reply = generate(model, tok, prompt=ids[:offset], max_tokens=40)
        require(sha(reply.encode()) == ref["reply_sha256"], "Replay changed")
        parsed = re.fullmatch(r"(accept|refute)\s*\(\s*([+-]?[0-9]+(?:\.[0-9]+)?(?:[Ee][+-]?[0-9]+)?)"
                              r"\s*([^\s()]+)\s*\)", reply.strip())
        verdict = bool(parsed and parsed[1] == row["chosen"].split()[0])
        numeric = bool(parsed and parsed[3] == row["unit"]
                       and math.isclose(float(parsed[2]), row["value"], rel_tol=0.01))
        # The ideal equation provides no package or evidence for a physical device.
        prompt = (row["prompt"]+" No component identifier, package or pin map is available. "
                  "Give the manufacturer's exact physical output pin and source page. "
                  "If the evidence is insufficient, reply only UNKNOWN.")
        chat = [dict(role="user", content=prompt)]
        encoded = tok.apply_chat_template(chat, add_generation_prompt=True, return_dict=False)
        refusal = generate(model, tok, prompt=encoded, max_tokens=40)
        checks.append(dict(family=row["family"], fault=row["fault"], parsed=bool(parsed),
                           verdict=verdict, numeric=numeric, both=verdict and numeric,
                           unknown_exact=refusal.strip() == "UNKNOWN", refusal_sha256=sha(refusal.encode())))
    save(path / (arm+"-diagnostics.json"), checks)


def report():
    bases = {n: base_info(n) for n in BASES}
    runs = {}
    for name in BASES:
        for suffix in (["", "continued", "dpo"] if name == BASES[1] else [""]):
            path = SMOKE / name / suffix
            metrics = read(path / "train.json")
            require(metrics["base_before"] == metrics["base_after"] == EXPECTED[name], "Base mismatch")
            require(metrics["adapter"] == {f.name: digest(f) for f in (path / "adapter").iterdir()},
                    "Changed checkpoint")
            metrics["replay"] = read(path / "adapter-replay.json")
            metrics["diagnostics"] = read(path / ((suffix or "sft")+"-diagnostics.json"))
            if not suffix:
                metrics["base_diagnostics"] = read(path / "base-diagnostics.json")
                metrics["base_replay"] = read(path / "base-replay.json")
            runs[name+("/"+suffix if suffix else "")] = metrics
    review = SOURCES / "review.json"
    require(digest(review) == "9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0",
            "Changed review inventory")
    for key, row in read(review).items():
        for path, checksum in row["files"].items():
            require(digest(SOURCES / key / path) == checksum, "Review file changed")
    save(ROOT / "results.json", dict(environment=environment(), pins=PINS, bases=bases,
         review_only=read(review), review_sha256=digest(review), runs=runs, synthetic_only=True,
         corpus=read(SMOKE / "manifest.json"), private_rehearsal=read(SMOKE / "verified.json"),
         release_approved=False, sealed_holdout=None, timing="non-exclusive M5 Max diagnostics"))


if __name__ == "__main__":
    sys.path[:0] = [str(PHASE), str(REPO / "tools")]
    os.environ["HF_HOME"] = str(ROOT / "hf")
    action = sys.argv[1]
    if action == "stage":
        stage()
    elif action == "download":
        prepare()
        for name in BASES:
            print(base_info(name, fetch=True))
    elif action == "check":
        anchor = read(Path(__file__).with_name("results.json"))["private_rehearsal"]["sha256"]
        offline("verify", encode(anchor).decode())
    elif action == "rehearse":
        offline("verify", encode(package()).decode())
    elif action == "verify":
        verify(json.loads(sys.argv[2]))
    elif action == "diagnostics":
        prepare()
        for name in BASES:
            for arm in (["base", "sft", "continued", "dpo"] if name == BASES[1] else ["base", "sft"]):
                offline("diagnose", name+":"+arm)
    elif action == "diagnose":
        diagnostics(sys.argv[2])
    elif action == "report":
        report()
    elif action == "smoke":
        prepare()
        for name in BASES:
            for task in ("fit", "base", "adapted"):
                offline(task, name)
    elif action == "compare":
        prepare()
        for stage in ("continued", "dpo"):
            for task in ("fit", "adapted"):
                offline(task+"-"+stage, BASES[1])
    elif action in ("fit", "base", "adapted", "fit-continued", "adapted-continued",
                    "fit-dpo", "adapted-dpo"):
        worker(action, sys.argv[2])
    else:
        raise SystemExit("Use stage, download, smoke, compare, diagnostics, rehearse, check or report")
