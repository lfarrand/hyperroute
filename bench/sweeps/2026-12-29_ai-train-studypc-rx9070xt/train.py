# SPDX-License-Identifier: AGPL-3.0-or-later
"""StudyPC qualification. Run stages separately, using a fresh external work directory."""
import hashlib
import importlib.metadata
import json
import os
from collections import Counter, deque
from pathlib import Path
import random
import subprocess
import sys

import numpy as np
import torch

ROOT = Path(__file__).resolve().parents[3]
HOME = Path(os.environ["HR_AI_HOME"]).resolve()
if HOME == ROOT or ROOT in HOME.parents:
    raise ValueError("Choose storage outside the checkout")
sys.path.insert(0, str(ROOT / "tools"))
DATA = HOME / "data"
BASE = HOME / "base"
T2 = HOME / "hyperroute_tier2_guidance_dml_v1.onnx"
MODEL = "Qwen/Qwen2.5-1.5B-Instruct"
REV = "989aa7980e4cf806f80c7fef2b1adb7bc71aa306"
GEN = "4218cadad5aea18289a727bab2bbffd0738fad79"
GATE = "f4d2347029c3986aa35d7045a5dbbec8c783987a"
FEATURES = ["blocked_fraction", "dx/side", "dy/side", "source_degree/4",
            "target_degree/4", "box_blocked_fraction", "blocked_elbow_fraction"]
torch.set_num_threads(8)
torch.manual_seed(9070)


def save(path, data):
    path.write_bytes((json.dumps(data, sort_keys=True, indent=2, allow_nan=False) + "\n").encode())


def load(path):
    return json.loads(path.read_bytes())


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def gpu():
    import torch_directml as dml
    name = dml.device_name(0).rstrip("\0")
    if name != "AMD Radeon RX 9070 XT":
        raise RuntimeError(name)
    return dml.device(0)


def step(loss, weights, lr):
    loss.backward()
    with torch.no_grad():
        for w in weights:
            if w.grad.device != w.device or not torch.isfinite(w.grad.cpu()).all():
                raise RuntimeError("Bad gradient")
            w.sub_(w.grad * lr)
            w.grad = None


def graphs(side, seed, count):
    """Four placement / repair candidates per blockage map. Labels from exact unit BFS."""
    rng = random.Random(seed)
    cells = [(x, y) for x in range(side) for y in range(side)]
    rows = []
    for _ in range(count):
        density = rng.uniform(.12, .48)
        start, *ends = rng.sample(cells, 5)
        free = {c for c in cells if rng.random() >= density} | {start, *ends}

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
    return [np.array(a, dtype=np.float32) for a in zip(*rows)]


def rank(pred):
    return np.argsort(-pred.sum(1).reshape(-1, 4), kind="stable")


def metrics(pred, labels, lengths):
    result = {}
    for key, scores, target in zip(["reachable", "no_detour", "short"], pred.T, labels.T):
        diff = scores[target == 1, None] - scores[target == 0]
        result[key] = dict(brier=float(np.mean((scores-target)**2)),
                           auc=float(np.mean((diff > 0) + .5*(diff == 0))))
    costs = lengths.reshape(-1, 4)
    for k in (1, 2):
        picked = np.take_along_axis(costs, rank(pred)[:, :k], axis=1)
        result[f"top{k}"] = float(np.mean(picked.min(1) == costs.min(1)))
    return result


def tier2():
    import onnx
    import onnxruntime as ort
    from torch import nn
    dev = gpu()
    x, y, _ = graphs(10, 31, 1024)
    x, y = torch.tensor(x, device=dev), torch.tensor(y, device=dev)
    net = nn.Sequential(nn.Linear(7, 24), nn.Tanh(), nn.Linear(24, 3), nn.Sigmoid()).to(dev)
    curve = []
    for i in range(1201):
        loss = ((net(x)-y)**2).mean()
        if not i % 100:
            curve.append(float(loss.detach().cpu()))
        if i < 1200:
            step(loss, net.parameters(), 1.5)
    features, labels, costs = graphs(12, 72, 256)
    torch.onnx.export(net.cpu().eval(), torch.tensor(features), T2, input_names=["features"],
                      output_names=["scores"], dynamic_axes={"features": {0: "n"}, "scores": {0: "n"}},
                      opset_version=17)
    onnx.checker.check_model(str(T2))
    cpu = ort.InferenceSession(str(T2), providers=["CPUExecutionProvider"])
    options = ort.SessionOptions()
    options.enable_profiling = True
    options.profile_file_prefix = str(HOME / "ort")
    options.enable_mem_pattern = False
    options.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    options.add_session_config_entry("session.disable_cpu_ep_fallback", "1")
    dml = ort.InferenceSession(str(T2), options, providers=[("DmlExecutionProvider", {"device_id": 0})])
    a, b = (s.run(None, {"features": features})[0] for s in (cpu, dml))
    trace = load(Path(dml.end_profiling()))
    ops = Counter(x["args"]["provider"] for x in trace if x.get("args", {}).get("provider"))
    if set(ops) != {"DmlExecutionProvider"} or curve[-1] >= curve[0]:
        raise RuntimeError((ops, curve))
    np.testing.assert_allclose(a, b, atol=1e-5, rtol=0)
    prior = HOME/"tier2.json"
    repeated = prior.exists() and load(prior)["onnx"] == sha(T2)
    save(prior, dict(train_mse=curve, finite_gradients=True, onnx=sha(T2), repeat_identical=repeated,
         metrics=metrics(a, labels, costs), heldout_graphs=len(costs)//4, trace=ops,
         max_abs=float(np.max(np.abs(a-b))), rank_agreement=float(np.mean((rank(a)==rank(b)).all(1))),
         top1_agreement=float(np.mean(rank(a)[:, 0]==rank(b)[:, 0]))))
    save(HOME/"vectors2.json", dict(inputs=features[:4].tolist(), outputs=a[:4].tolist()))


def pinned(commit, name):
    import importlib.util
    raw = subprocess.check_output(["git", "show", f"{commit}:tools/{name}.py"], cwd=ROOT)
    path = HOME / (name + ".py")
    path.write_bytes(raw)
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def dataset():
    gen = pinned(GEN, "ai_dpo_synthetic")
    DATA.mkdir(exist_ok=True)
    splits = {"train": ["rc_low", "rc_high", "rc_band", "rlc_low", "rlc_high", "rlc_band",
                        "loaded_divider", "buck", "boost"],
              "valid": ["inverting", "noninverting"],
              "sealed_holdout": ["ldo", "feedback", "kelvin", "clamp", "impedance", "clearance"]}
    if set.union(*map(set, splits.values())) != set(gen.FAMILIES) or sum(map(len, splits.values())) != len(gen.FAMILIES):
        raise ValueError("Check family split")
    for key, families in splits.items():
        rows = []
        seen = set()
        for family in families:
            for i in range(8):
                seed = i + 9070
                row = gen.circuit(family, seed, bool(i%2))
                while row["prompt"] in seen:
                    seed += 8
                    row = gen.circuit(family, seed, bool(i%2))
                seen.add(row["prompt"])
                rows.append(row)
        save(DATA/(key + ".json"), rows)
    save(HOME/"splits.json", {key: dict(families=v, rows=8*len(v), sha256=sha(DATA/(key+".json")))
                              for key, v in splits.items()})


WEIGHT = "dd924a11b4c220f385b51ffa522daea7c9f3d850e31b162bb5661df483c6d3ee"
PROJECTION = "model.layers.27.mlp.down_proj"
ADAPTER = HOME / "adapter"
KEY = "base_model.model." + PROJECTION + ".lora_"


def qwen():
    from transformers import AutoModelForCausalLM, AutoTokenizer
    if sha(BASE/"model.safetensors") != WEIGHT:
        raise ValueError("Base mismatch")
    tokenizer = AutoTokenizer.from_pretrained(BASE, local_files_only=True, padding_side="left")
    model = AutoModelForCausalLM.from_pretrained(BASE, local_files_only=True, torch_dtype=torch.float32)
    model.requires_grad_(False).eval()
    return model, tokenizer


def prompt(row):
    return (row["prompt"] + f" Calculated value: {row['value']} {row['unit']}. "
            "Does it meet the limits? A = accept, B = refute. Answer:")


@torch.no_grad()
def cache(model, tokenizer, texts):
    """Cache the two inputs needed for exact final down_proj LoRA at the answer token."""
    x, h = [], []
    projection = model.get_submodule(PROJECTION)
    hook = projection.register_forward_pre_hook(lambda _, args: x.append(args[0][:, -1].clone()))
    norm = model.model.norm
    last = norm.register_forward_pre_hook(lambda _, args: h.append(args[0][:, -1].clone()))
    try:
        for i in range(0, len(texts), 4):
            batch = tokenizer(texts[i:i+4], return_tensors="pt", padding=True)
            model.model(**batch, use_cache=False)
    finally:
        hook.remove()
        last.remove()
    ids = [tokenizer.encode(s) for s in (" A", " B")]
    if list(map(len, ids)) != [1, 1]:
        raise ValueError(ids)
    return torch.cat(x), torch.cat(h), norm.weight, model.lm_head.weight[[i[0] for i in ids]]


def logits(x, h, scale, head, a, b):
    hidden = h + (x @ a.T) @ b.T
    norm = hidden / torch.sqrt((hidden**2).mean(1, keepdim=True) + 1e-6)
    return (norm * scale) @ head.T


def tier3():
    from safetensors.torch import save_file
    model, tokenizer = qwen()
    train, valid = [load(DATA/(s+".json")) for s in ("train", "valid")]
    rows = train + valid
    dev = gpu()
    features = [t.to(dev) for t in cache(model, tokenizer, list(map(prompt, rows)))]
    y = torch.tensor([[float(row["fault"])] for row in rows], device=dev)
    a = (torch.randn(8, 8960)*.01).to(dev).requires_grad_()
    b = torch.zeros(1536, 8, device=dev, requires_grad=True)
    curve, best = [], float("inf")
    ADAPTER.mkdir(exist_ok=True)
    save(ADAPTER/"adapter_config.json", dict(peft_type="LORA", base_model_name_or_path=MODEL,
         revision=REV, r=8, lora_alpha=8, lora_dropout=0.0, target_modules=[PROJECTION],
         bias="none", inference_mode=True, task_type="CAUSAL_LM"))
    for i in range(101):
        scores = logits(*features, a, b)
        prob = torch.sigmoid(scores[:, 1:] - scores[:, :1])
        losses = -torch.log(y*prob + (1-y)*(1-prob) + 1e-7)
        loss = losses[:len(train)].mean()
        if not i % 5:
            value = float(losses[len(train):].mean().detach().cpu())
            curve.append([i, float(loss.detach().cpu()), value])
            print(curve[-1])
            if value < best:
                best, epoch = value, i
                save_file({KEY+"A.weight": a.detach().cpu(), KEY+"B.weight": b.detach().cpu()},
                          ADAPTER/"adapter_model.safetensors")
                save(HOME/"logits.json", scores.detach().cpu().tolist())
        if i < 100:
            step(loss, [a, b], .015)
    if sha(BASE/"model.safetensors") != WEIGHT:
        raise RuntimeError("Base changed")
    save(HOME/"tier3.json", dict(curve=curve, selected_step=epoch, finite_gradients=True,
         base_sha256=WEIGHT, revision=REV, tokenizer_sha256=sha(BASE/"tokenizer.json"),
         adapter_sha256=sha(ADAPTER/"adapter_model.safetensors"), parameters=a.numel()+b.numel()))


def compare(rows, base, adapter):
    """Use item 634's scoring rule only. No grant, routing or release decision."""
    gate = pinned(GATE, "ai_model_qualify")
    plan = dict(controls=["base"], route=False, retrieval=None, metric="correct")
    cases, families, results = {}, {}, {}
    for row, x, y in zip(rows, base, adapter, strict=True):
        key = row["verifier_sha256"]
        cases[key] = dict(split="sealed", unknown=False)
        families[key] = row["family"]
        results[key] = {}
        for arm, choice in (("base", x), ("candidate", y)):
            # Closed binary choice with no routing actions, citations or generated claims.
            results[key][arm] = dict(text=["A", "B"][choice], correct=bool(choice)==row["fault"],
                citation=False, abstained=False, connected=0, unsupported=0, drc=0, steps=1,
                verifier=row["source_kind"]=="synthetic_verified", retrieval=None)
    output = dict(plan=gate._hash(plan), cases=results, boards={})
    try:
        verdict = gate._score(plan, cases, families, [], output)
    except ValueError as error:
        if str(error) != "Regression in correct":
            raise
        verdict = dict(reason=str(error))
    counts = {}
    for family in sorted(set(families.values())):
        group = [v for k, v in results.items() if families[k] == family]
        counts[family] = {arm: sum(x[arm]["correct"] for x in group) for arm in ("base", "candidate")}
        counts[family]["losses"] = sum(x["base"]["correct"] and not x["candidate"]["correct"] for x in group)
    return dict(item634_score=verdict, families=counts, retired=True)


def replay3():
    from safetensors.torch import load_file
    model, tokenizer = qwen()
    rows = load(DATA/"train.json") + load(DATA/"valid.json")
    texts = list(map(prompt, rows))
    weights = load_file(ADAPTER/"adapter_model.safetensors")
    a, b = [weights[KEY+i+".weight"] for i in "AB"]
    scores = logits(*cache(model, tokenizer, texts), a, b)
    reference = torch.tensor(load(HOME/"logits.json"))
    torch.testing.assert_close(scores, reference, rtol=0, atol=.0001)
    if not torch.equal(scores.argmax(1), reference.argmax(1)):
        raise RuntimeError("CPU replay changed answer")
    save(HOME/"vectors3.json", dict(inputs=texts[:4], outputs=scores[:4].argmax(1).tolist()))
    sealed = load(DATA/"sealed_holdout.json")
    features = cache(model, tokenizer, list(map(prompt, sealed)))
    base = logits(*features, a, torch.zeros_like(b)).argmax(1).tolist()
    candidate = logits(*features, a, b).argmax(1).tolist()
    save(HOME/"replay.json", dict(cpu_max_abs=float((scores-reference).abs().max()),
         agreement=len(rows), comparison=compare(sealed, base, candidate)))


def onnx_replay(files, inputs):
    import onnxruntime as ort
    model = ort.InferenceSession(files["guidance.onnx"], providers=["CPUExecutionProvider"])
    scores = model.run(None, {"features": np.asarray(inputs, dtype=np.float32)})[0]
    return np.rint(scores*100000).astype(int).tolist()


@torch.no_grad()
def peft_replay(files, inputs):
    import tempfile
    from peft import PeftModel
    model, tokenizer = qwen()
    if sha(BASE/"tokenizer.json") != load(HOME/"tier3.json")["tokenizer_sha256"]:
        raise ValueError("Tokenizer changed")
    with tempfile.TemporaryDirectory(dir=HOME) as tmp:
        for name in ("adapter_config.json", "adapter_model.safetensors"):
            (Path(tmp)/name).write_bytes(files[name])
        tuned = PeftModel.from_pretrained(model, tmp, local_files_only=True).eval()
        batch = tokenizer(inputs, return_tensors="pt", padding=True)
        hidden = tuned.base_model.model.model(**batch, use_cache=False).last_hidden_state[:, -1]
        ids = [tokenizer.encode(s)[0] for s in (" A", " B")]
        return torch.round((hidden @ model.lm_head.weight[ids].T)*1000).int().tolist()


def package(tier):
    import ai_model_pack as pack
    directory = HOME / "model-packs"
    directory.mkdir(exist_ok=True)
    public = HOME / f"public{tier}"
    public.mkdir(exist_ok=True)
    vectors = load(HOME/f"vectors{tier}.json")
    if tier == 2:
        name = "hyperroute-tier2-guidance"
        base_id = "hyperroute-grid-features-v1"
        schema = dict(features=FEATURES, outputs=["reachable", "no_detour", "short"],
                      scope="shared", output_multiplier=100000, masks="none")
        base = pack.digest(pack.encode(schema))
        files = {"features.json": pack.encode(schema), "guidance.onnx": T2.read_bytes()}
        sources = ["Original square grid BFS generator v1, seed 31, 1024 training maps"]
        report = "Synthetic 12x12 grids, 256 held out. No board, DRC or routing qualification."
        vectors["outputs"] = np.rint(np.asarray(vectors["outputs"], np.float32)*100000).astype(int).tolist()
        worker = onnx_replay
        runtimes = ["onnxruntime-cpu", "onnxruntime-directml"]
    else:
        name = "hyperroute-tier3-advisor-dml-lora"
        base_id, base = MODEL, WEIGHT
        files = {n: (ADAPTER/n).read_bytes() for n in pack.PAYLOAD[3]}
        sources = [MODEL+"@"+REV, "tokenizer.json sha256 "+sha(BASE/"tokenizer.json"),
                   "Item 633 original synthetic cases @"+GEN, "training sha256 "+sha(DATA/"train.json")]
        report = ("Synthetic A/B limit checks only. Replay A/B logits times 1000 rounded. "
                  "No open-ended or board qualification. " + str(load(HOME/"replay.json")["comparison"]["item634_score"]["reason"]))
        vectors["outputs"] = torch.round(torch.tensor(load(HOME/"logits.json")[:4])*1000).int().tolist()
        worker = peft_replay
        runtimes = ["transformers-peft-cpu"]
    files["NOTICE.txt"] = ("\n".join([name, *sources, report, "Local experiment only. No release approval."])+"\n").encode()
    files["LICENSE.txt"] = (BASE/"LICENSE").read_bytes()
    for filename, data in files.items():
        (public/filename).write_bytes(data)
    meta = dict(pack_id=name, pack_version="1.0.0", tier=tier, base_model_id=base_id,
                base_model_sha256=base, runtime_targets=runtimes, license="Apache-2.0",
                notice_files=pack.NOTICES, source_provenance=sources, verify_vectors=vectors,
                evaluation_summary=dict(release_approved=False, report=report),
                public_sha256={n: pack.digest(data) for n, data in files.items()})
    save(HOME/f"metadata{tier}.json", meta)
    raw = pack.create(meta, public)
    key = pack.digest(raw)
    path = directory / (name+"-v1.tar.gz")
    path.write_bytes(raw)
    pack.verify(path.read_bytes(), key, base)
    store = pack.Store(HOME/f"store{tier}", base)
    store.stage(raw, key)
    if store.layers() is not None:
        raise RuntimeError("Use an empty qualification store")
    try:
        store.stage(raw[:-1]+bytes([raw[-1]^1]), key)
    except ValueError:
        pass
    else:
        raise RuntimeError("Tampered pack accepted")
    store.switch(key, worker)
    if store.layers()[0].read_bytes() != raw:
        raise RuntimeError("Incorrect activation")
    store.switch(None, worker)
    if store.layers() is not None:
        raise RuntimeError("Incorrect rollback")
    return dict(name=path.name, sha256=key, bytes=len(raw), base_sha256=base,
                replay=True, tamper_rejected=True, rolled_back=True)


def packs():
    data = dict(tier2=load(HOME/"tier2.json"), tier3=load(HOME/"tier3.json"),
                splits=load(HOME/"splits.json"), replay=load(HOME/"replay.json"),
                release_approved=False, device="AMD Radeon RX 9070 XT", directml_device=0,
                environment="PC in use, training and qualification only, no timing claim",
                versions={k: importlib.metadata.version(k) for k in ("torch", "torch-directml", "onnx",
                          "onnxruntime-directml", "numpy", "peft", "transformers", "safetensors")},
                packs=[package(2), package(3)])
    save(HOME/"results.json", data)


if __name__ == "__main__":
    stages = {f.__name__: f for f in (dataset, tier2, tier3, replay3, packs)}
    stages[sys.argv[1]]()
