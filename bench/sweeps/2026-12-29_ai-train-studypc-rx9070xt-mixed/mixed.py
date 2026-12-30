# SPDX-License-Identifier: AGPL-3.0-or-later
"""Local-only mixed StudyPC experiment. Run each stage in a fresh process."""
from collections import Counter, deque
from decimal import Decimal
import importlib.metadata
import json
import math
from pathlib import Path
import random
import re
import subprocess
import sys

from consent import HOME, MIX, REVIEW, ROOT, SOURCES, check, inventory
import numpy as np
import torch

sys.path.insert(0, str(Path(__file__).resolve().parent.with_name("2026-12-29_ai-train-studypc-rx9070xt")))
import train as original
from train import save, load, sha, gpu, metrics, rank, step, cache, logits
import ai_model_pack as pack
from kicad_noswig import parse_sexpr

DATA = MIX/"data"
T2 = MIX/"hyperroute_tier2_guidance_mixed_v1.onnx"
ADAPTER = MIX/"adapter"
# Reuse the frozen-base Qwen loader, DirectML loop and CPU workers from the control.
# BASE retains the original external snapshot. Keep all new outputs separate.
original.HOME, original.DATA, original.ADAPTER = MIX, DATA, ADAPTER
TRAIN = ("glasgow", "feast", "ng-rc")
VALID = ("usb-pd",)
SEALED = ("nxp-esc",)
SYNTH = ("inverting", "noninverting", "loaded_divider", "buck", "boost")
SCHEMA = dict(features=original.FEATURES, outputs=["reachable", "no_detour", "short"],
              scope="shared", output_multiplier=100000, masks="none")


def exclusions():
    """Use only reserved manifests. Fingerprint the three approved layouts locally."""
    from heldout_corpus import fingerprint_file
    reserved = []
    for folder in ("heldout", "heldout2"):
        reserved.extend(load(ROOT/"bench"/"corpus"/folder/"manifest.json")["boards"])
    keys = {r[k] for r in reserved for k in ("sha256", "project_sha256", "geometry_hash")}
    records = {}
    for family, source in inventory().items():
        check(not keys.intersection(source["files"].values()), "Reserved source")
        for file in source["files"]:
            if file.endswith(".kicad_pcb"):
                fingerprint = fingerprint_file(SOURCES/family/file)["geometry_hash"]
                check(fingerprint not in keys and fingerprint not in records.values(), "Reserved layout")
                records[family] = fingerprint
    check(len(records) == 3, "Unexpected board count")
    return dict(checked=len(reserved), geometry=records, matches=0)


def documents(key, suffix):
    for name in sorted(inventory()[key]["files"]):
        if name.endswith(suffix):
            yield name, (SOURCES/key/name).read_text(encoding="utf-8")


def properties(node):
    return {p.atom(1): p.atom(2) for p in node.find_all("property")}


def parts(key):
    """Use only placed, populated passives. Cross-check every sealed value on the PCB."""
    pcb = {}
    if key in SEALED:
        (_, text), = documents(key, ".kicad_pcb")
        board, = parse_sexpr(text)
        for part in board.find_all("footprint"):
            props = properties(part)
            if "Reference" in props:
                pcb[props["Reference"]] = props["Value"]
    for file, text in documents(key, ".kicad_sch"):
        sheet, = parse_sexpr(text)
        for symbol in sheet.find_all("symbol"):
            props = properties(symbol)
            ref, value = props.get("Reference", ""), props.get("Value", "")
            if not re.fullmatch(r"[RCL]\d+", ref) or value == "DNP":
                continue
            if symbol.find("dnp") and symbol.find("dnp").atom(1) == "yes":
                continue
            if key in SEALED:
                check(pcb.get(ref) == value, "PCB and schematic disagree")
            yield file, ref, value
    seen = set()
    for file, text in documents(key, ".sp"):
        for line in text.splitlines():
            if re.match(r"^[RCL]\d+\s", line, re.I):
                ref, a, b, value = line.split()
                row = ref.upper(), a, b, value
                if row not in seen:
                    seen.add(row)
                    yield file, ref.upper(), value


def nominal(value):
    """Decode decimal and embedded engineering prefixes without reading the voltage rating."""
    token = re.sub(r"^[RCL]_(Pol_)?", "", value).split("_")[0].split()[0].rstrip("FH")
    match = re.fullmatch(r"(\d*(?:\.\d+)?)([pnumRk]?)(\d*)", token)
    check(match and (match[1] or match[3]), "Unparsed nominal " + value)
    exponent = {"p": -12, "n": -9, "u": -6, "m": -3, "R": 0, "": 0, "k": 3}[match[2]]
    return Decimal((match[1] or "0") + ("."+match[3] if match[3] else "")) * Decimal(10)**exponent


def facts(families):
    rows = []
    for family in families:
        for path, ref, value in parts(family):
            limit, unit = {"R": ("1000", "ohm"), "C": ("0.000001", "F"), "L": ("0.00001", "H")}[ref[0]]
            question = (f"{family} {Path(path).stem} {ref} marked {value}. "
                        f"Is the nominal value at least {limit} {unit}? A = yes, B = no. Answer:")
            rows.append(dict(family=family, prompt=question, fault=nominal(value) < Decimal(limit),
                             source_kind="human_design", verifier_sha256=pack.digest(pack.encode(
                                 [REVIEW, family, path, ref, value, limit]))))
    return rows


def prompt(row):
    return row["prompt"] if row["source_kind"] == "human_design" else control_prompt(row)


control_prompt = original.prompt
original.prompt = prompt


def dataset():
    DATA.mkdir(parents=True, exist_ok=True)
    gen = original.pinned(original.GEN, "ai_dpo_synthetic")
    train = facts(TRAIN)
    count = len(train)//4
    for i in range(count):
        train.append(gen.circuit(SYNTH[i % len(SYNTH)], 31200+i, bool(i % 2)))
    random.Random(9070).shuffle(train)
    splits = dict(train=train, valid=facts(VALID), sealed_holdout=facts(SEALED))
    check(5*count <= len(train), "Synthetic share exceeded")
    seen, report = set(), {}
    for key, rows in splits.items():
        families = Counter(row["family"] for row in rows)
        check(rows and not seen.intersection(families), "Empty or leaking split")
        check(len({prompt(row) for row in rows}) == len(rows), "Duplicate prompt")
        seen.update(families)
        path = DATA/(key+".json")
        save(path, rows)
        report[key] = dict(families=families, sha256=sha(path), rows=len(rows),
                           synthetic=sum(r["source_kind"] == "synthetic_verified" for r in rows))
    check(not report["sealed_holdout"]["synthetic"], "Synthetic holdout")
    save(MIX/"splits.json", report)
    print(report)


def checked_splits():
    for key, row in load(MIX/"splits.json").items():
        check(sha(DATA/(key+".json")) == row["sha256"], "Changed split")


def tier3():
    checked_splits()
    check(sha(original.BASE/"tokenizer.json") ==
          "c0382117ea329cdf097041132f6d735924b697924d6f6fc3945713e96ce87539",
          "Changed tokenizer")
    original.tier3()


def board_graphs(key, count, seed):
    """Sample distinct windows from actual top-layer centreline occupancy in 0.25 mm cells."""
    (_, text), = documents(key, ".kicad_pcb")
    board, = parse_sexpr(text)
    occupied = set()
    for segment in board.find_all("segment"):
        if segment.find("layer").atom(1) != "F.Cu":
            continue
        start, end = segment.find("start"), segment.find("end")
        x, y = start.num(1), start.num(2)
        dx, dy = end.num(1)-x, end.num(2)-y
        steps = max(1, math.ceil(8*math.hypot(dx, dy)))
        for j in range(steps+1):
            occupied.add((math.floor(4*(x+dx*j/steps)), math.floor(4*(y+dy*j/steps))))
    side = 12
    rng = random.Random(seed)
    xs, ys = zip(*occupied)
    cells = [(x, y) for x in range(side) for y in range(side)]
    windows = set()
    rows = []
    centres = sorted(occupied)
    rng.shuffle(centres)
    for x0, y0 in centres:
        left, top = x0-side//2, y0-side//2
        if left < min(xs) or top < min(ys) or left+side-1 > max(xs) or top+side-1 > max(ys):
            continue
        free = frozenset((x, y) for x, y in cells if (x+left, y+top) not in occupied)
        if not 65 <= len(free) <= 130 or free in windows:
            continue
        windows.add(free)
        start, *ends = rng.sample(sorted(free), 5)

        def near(x, y):
            return {(x-1, y), (x+1, y), (x, y-1), (x, y+1)} & free

        dist = {start: 0}
        queue = deque([start])
        while queue:
            node = queue.popleft()
            for adj in near(*node) - dist.keys():
                dist[adj] = dist[node] + 1
                queue.append(adj)
        a, b = start
        for x, y in ends:
            dx, dy = abs(x-a), abs(y-b)
            box = [(i, j) for i in range(min(x, a), max(x, a)+1)
                   for j in range(min(y, b), max(y, b)+1)]
            features = [1-len(free)/len(cells), dx/side, dy/side, len(near(a, b))/4,
                        len(near(x, y))/4, 1-len(free.intersection(box))/len(box),
                        ((a, y) not in free)/2 + ((x, b) not in free)/2]
            length = dist.get((x, y), side**2)
            rows.append((features, [length < side**2, length <= dx+dy, length <= side*.7], length))
        if len(windows) == count:
            break
    check(len(windows) == count, "Insufficient distinct windows on " + key)
    return [np.array(field, dtype=np.float32) for field in zip(*rows)]


def combine(*samples):
    return [np.concatenate(group) for group in zip(*samples)]


def tier2():
    import onnx
    import onnxruntime as ort
    from torch import nn
    dev = gpu()
    synthetic = original.graphs(10, 130, 1024)
    real = board_graphs("glasgow", 512, 91)
    x, y, _ = combine(real, synthetic)
    x, y = torch.tensor(x, device=dev), torch.tensor(y, device=dev)
    net = nn.Sequential(nn.Linear(7, 24), nn.Tanh(), nn.Linear(24, 3), nn.Sigmoid()).to(dev)
    curve = []
    for i in range(1201):
        loss = ((net(x)-y)**2).mean()
        if not i % 100:
            curve.append(float(loss.detach().cpu()))
        if i < 1200:
            step(loss, net.parameters(), 1.5)
    # DirectML reductions can move low bits. Export on a fixed binary grid.
    net.cpu().eval()
    with torch.no_grad():
        before = net(torch.from_numpy(synthetic[0]))
        for parameter in net.parameters():
            parameter.copy_(torch.round(parameter*4096)/4096)
        shift = float((before-net(torch.from_numpy(synthetic[0]))).abs().max())
        check(shift < .002, "Export rounding changed scores materially")
    torch.onnx.export(net, torch.tensor(synthetic[0][:4]), T2, input_names=["features"],
                      output_names=["scores"], dynamic_axes={"features": {0: "n"}, "scores": {0: "n"}},
                      opset_version=17)
    onnx.checker.check_model(str(T2))
    cpu = ort.InferenceSession(str(T2), providers=["CPUExecutionProvider"])
    options = ort.SessionOptions()
    options.enable_profiling = True
    options.profile_file_prefix = str(MIX/"ort")
    options.enable_mem_pattern = False
    options.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    options.add_session_config_entry("session.disable_cpu_ep_fallback", "1")
    dml = ort.InferenceSession(str(T2), options, providers=[("DmlExecutionProvider", {"device_id": 0})])
    report = {}
    for key, (features, labels, costs) in [
            ("usb-pd", board_graphs("usb-pd", 128, 92)),
            ("nxp-esc", board_graphs("nxp-esc", 128, 93)),
            ("synthetic", original.graphs(12, 131, 256))]:
        a, b = (session.run(None, {"features": features})[0] for session in (cpu, dml))
        np.testing.assert_allclose(a, b, atol=1e-5, rtol=0)
        report[key] = dict(graphs=len(costs)//4, metrics=metrics(a, labels, costs),
                           max_abs=float(np.max(np.abs(a-b))),
                           rank_agreement=float(np.mean((rank(a)==rank(b)).all(1))),
                           top1_agreement=float(np.mean(rank(a)[:, 0]==rank(b)[:, 0])))
    trace = load(Path(dml.end_profiling()))
    ops = Counter(x["args"]["provider"] for x in trace if x.get("args", {}).get("provider"))
    check(set(ops) == {"DmlExecutionProvider"} and curve[-1] < curve[0], "Provider or loss failure")
    prior = MIX/"tier2.json"
    identical = prior.exists() and load(prior)["onnx"] == sha(T2)
    save(prior, dict(train_mse=curve, finite_gradients=True, onnx=sha(T2), trace=ops, evaluation=report,
                     repeat_identical=identical, rounding_max_abs=shift,
                     training_maps=dict(glasgow=512, synthetic=1024)))
    vectors = synthetic[0][:4]
    save(MIX/"vectors2.json", dict(inputs=vectors.tolist(), outputs=np.rint(
        cpu.run(None, {"features": vectors})[0]*100000).astype(int).tolist()))


def compare(rows, base, candidate):
    """Call the pinned item 634 scorer once on human data, with no board operation."""
    gate = original.pinned(original.GATE, "ai_model_qualify")
    plan = dict(controls=["base"], route=False, retrieval=None, metric="correct")
    cases, families, results = {}, {}, {}
    check(rows == facts(SEALED), "Evidence changed")
    for row, x, y in zip(rows, base, candidate, strict=True):
        key = row["verifier_sha256"]
        check(key not in cases and row["source_kind"] == "human_design", "Duplicate or synthetic")
        cases[key] = dict(split="sealed", unknown=False)
        families[key] = row["family"]
        results[key] = {}
        for arm, choice in (("base", x), ("candidate", y)):
            results[key][arm] = dict(text=["A", "B"][choice], correct=bool(choice)==row["fault"],
                citation=False, abstained=False, connected=0, unsupported=0, drc=0, steps=1,
                verifier=True, retrieval=None)
    output = dict(plan=gate._hash(plan), cases=results, boards={})
    save(MIX/"private-observations.json", output)
    try:
        verdict = gate._score(plan, cases, families, [], output)
    except ValueError as error:
        if str(error) != "Regression in correct":
            raise
        verdict = dict(reason=str(error))
    hits = {key: sum(r[key]["correct"] for r in results.values()) for key in ("base", "candidate")}
    lost = sum(r["base"]["correct"] and not r["candidate"]["correct"] for r in results.values())
    return dict(correct=hits, losses=lost, wins=hits["candidate"]-hits["base"]+lost, cases=len(rows),
                families=sorted(set(families.values())), item634_score=verdict, retired=True)


def replay():
    from safetensors.torch import load_file
    checked_splits()
    check(not (MIX/"private-observations.json").exists(), "Already evaluated. Retire this holdout.")
    model, tokenizer = original.qwen()
    rows = load(DATA/"train.json") + load(DATA/"valid.json")
    weights = load_file(ADAPTER/"adapter_model.safetensors")
    a, b = [weights[original.KEY+i+".weight"] for i in "AB"]
    scores = logits(*cache(model, tokenizer, list(map(prompt, rows))), a, b)
    reference = torch.tensor(load(MIX/"logits.json"))
    torch.testing.assert_close(scores, reference, rtol=0, atol=.0001)
    check(torch.equal(scores.argmax(1), reference.argmax(1)), "CPU replay changed answer")
    # Publish only original synthetic vectors. No source-specific or held-out prompts.
    texts = [prompt(r) for r in rows if r["source_kind"] == "synthetic_verified"][:4]
    expected = logits(*cache(model, tokenizer, texts), a, b)
    save(MIX/"vectors3.json", dict(inputs=texts, outputs=torch.round(expected*1000).int().tolist()))
    sealed = load(DATA/"sealed_holdout.json")
    features = cache(model, tokenizer, list(map(prompt, sealed)))
    base = logits(*features, a, torch.zeros_like(b)).argmax(1).tolist()
    candidate = logits(*features, a, b).argmax(1).tolist()
    result = compare(sealed, base, candidate)
    save(MIX/"replay.json", dict(cpu_max_abs=float((scores-reference).abs().max()),
         agreement=len(rows), comparison=result, unchanged_base=sha(original.BASE/"model.safetensors")==original.WEIGHT))


def answer_counts():
    observations = load(MIX/"private-observations.json")["cases"].values()
    return {key: dict(Counter(r[key]["text"] for r in observations)) for key in ("base", "candidate")}


def package(tier):
    directory = HOME/"model-packs"
    directory.mkdir(exist_ok=True)
    public = MIX/f"public{tier}"
    public.mkdir(exist_ok=True)
    vectors = load(MIX/f"vectors{tier}.json")
    sources = ["Inventory SHA-256 "+REVIEW]
    for key, row in inventory().items():
        if tier == 2 and key not in ("glasgow", "usb-pd", "nxp-esc"):
            continue
        role = "train" if key in TRAIN else "validation" if key in VALID else "evaluation"
        sources.append(f"{role} {row['repository']}@{row['revision']} ({row['option']})")
    if tier == 2:
        stats = load(MIX/"tier2.json")
        check(stats["repeat_identical"] and sha(T2) == stats["onnx"], "Unconfirmed export")
        name = "hyperroute-tier2-guidance-mixed"
        base_id, base = "hyperroute-grid-features-v1", pack.digest(pack.encode(SCHEMA))
        files = {"features.json": pack.encode(SCHEMA), "guidance.onnx": T2.read_bytes()}
        sources.append("Original unit BFS maps, training seed 130")
        report = ("512 evaluation windows including 256 synthetic. "
                  "See the accompanying metrics for held-out ranking and score agreement.")
        use = ("Rank four candidate terminals on 12 by 12 front-track centreline grids. "
               "512 Glasgow windows and 1024 synthetic training maps. "
               "No pad, clearance, DRC, connectivity or route guarantee. "
               "CPU replay rounds scores times 100000.")
        worker = original.onnx_replay
        runtimes = ["onnxruntime-cpu", "onnxruntime-directml"]
    else:
        stats = load(MIX/"tier3.json")
        check(sha(ADAPTER/"adapter_model.safetensors") == stats["adapter_sha256"], "Changed adapter")
        name = "hyperroute-tier3-advisor-dml-mixed"
        base_id, base = original.MODEL, original.WEIGHT
        files = {f: (ADAPTER/f).read_bytes() for f in pack.PAYLOAD[3]}
        sources.extend([base_id+"@"+original.REV, "tokenizer.json sha256 "+stats["tokenizer_sha256"],
                        "Item 633 synthetic circuits @"+original.GEN,
                        "training sha256 "+sha(DATA/"train.json")])
        comparison = load(MIX/"replay.json")["comparison"]
        score = comparison["correct"]
        counts = answer_counts()
        report = (f"Human design holdout n={comparison['cases']}, one family. "
                  f"Base {score['base']}, candidate {score['candidate']}. "
                  f"Answer counts (A yes, B no) {counts}. Do not deploy. "
                  f"Item 634: {comparison['item634_score']['reason']}.")
        use = ("Binary component threshold questions only. Rank 8 final down projection, "
               "CPU frozen backbone and DirectML adapter updates. 138 human design facts and "
               "34 synthetic training cases. Replay rounds A/B logits times 1000. "
               "No open-ended, safety, manufacturing or design authority.")
        worker = original.peft_replay
        runtimes = ["transformers-peft-cpu"]
    card = "\n\n".join(["# "+name+" 1.0.0", "Local experiment only. No release or redistribution approval.",
                        use, report, "Parent "+base_id+" SHA-256 "+base, "StudyPC RX 9070 XT, PC in use. "
                        "No timing claim. Keep the prior approved version. Verify hashes independently.",
                        "## Sources and credits", "\n".join("- "+line for line in sources)])+"\n"
    license_parts = [("Apache-2.0", (original.BASE/"LICENSE").read_bytes())]
    for key, row in inventory().items():
        if tier == 2 and key not in ("glasgow", "usb-pd", "nxp-esc"):
            continue
        for file in row["files"]:
            if "license" in file.lower() or file == "COPYING":
                license_parts.append((key+"/"+file, (SOURCES/key/file).read_bytes()))
    files["NOTICE.txt"] = card.encode()
    files["LICENSE.txt"] = b"\n\n".join(label.encode()+b"\n"+raw for label, raw in license_parts)
    for filename, data in files.items():
        (public/filename).write_bytes(data)
    meta = dict(pack_id=name, pack_version="1.0.0", tier=tier, base_model_id=base_id,
                base_model_sha256=base, runtime_targets=runtimes, license="Apache-2.0",
                notice_files=pack.NOTICES, source_provenance=sources, verify_vectors=vectors,
                evaluation_summary=dict(release_approved=False, report=report),
                public_sha256={n: pack.digest(data) for n, data in files.items()})
    save(MIX/f"metadata{tier}.json", meta)
    raw = pack.create(meta, public)
    key = pack.digest(raw)
    path = directory/(name+"-v1.tar.gz")
    path.write_bytes(raw)
    sidecar = directory/(name+"-v1")
    sidecar.mkdir(exist_ok=True)
    (sidecar/"MODEL_CARD.md").write_bytes(card.encode())
    for file in pack.NOTICES:
        (sidecar/file).write_bytes(files[file])
    _, verified = pack.verify(path.read_bytes(), key, base)
    check(verified == files and verified["NOTICE.txt"] == (sidecar/"MODEL_CARD.md").read_bytes(),
          "Changed pack content")
    store = pack.Store(MIX/f"store{tier}", base)
    store.stage(raw, key)
    check(store.layers() is None, "Must stage inactive")
    try:
        store.stage(raw[:-1]+bytes([raw[-1]^1]), key)
    except ValueError:
        pass
    else:
        raise RuntimeError("Tampered pack accepted")
    store.switch(key, worker)
    check(store.layers()[0].read_bytes() == raw, "Wrong activation")
    store.switch(None, worker)
    check(store.layers() is None, "Failed rollback")
    return dict(name=path.name, sha256=key, bytes=len(raw), base_sha256=base, model_card=sha(sidecar/"MODEL_CARD.md"),
                replay=True, tamper_rejected=True, rolled_back=True)


def packs():
    checked_splits()
    check(load(MIX/"replay.json")["unchanged_base"], "Changed base")
    save(MIX/"results.json", dict(exclusions=exclusions(), tier2=load(MIX/"tier2.json"), tier3=load(MIX/"tier3.json"),
         replay=load(MIX/"replay.json"), answer_counts=answer_counts(),
         splits=load(MIX/"splits.json"), release_approved=False,
         review_sha256=REVIEW, review_files=29, training_approved=True, device="AMD Radeon RX 9070 XT",
         directml_device=0, environment="PC in use, training and qualification only, no timing claim",
         versions={k: importlib.metadata.version(k) for k in ("torch", "torch-directml", "onnx",
                   "onnxruntime-directml", "numpy", "peft", "transformers", "safetensors")},
         packs=[package(2), package(3)]))


if __name__ == "__main__":
    subprocess.run([sys.executable, str(Path(__file__).with_name("consent.py"))], check=True)
    stages = {f.__name__: f for f in (dataset, tier2, tier3, replay, packs)}
    if sys.argv[1] != "packs":
        exclusions()
    stages[sys.argv[1]]()
