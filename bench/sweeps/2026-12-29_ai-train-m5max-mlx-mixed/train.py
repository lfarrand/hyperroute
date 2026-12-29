#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Fresh offline BF16 runs. This worker reads only train and valid."""
import math
import os
from pathlib import Path
import random
import subprocess
import sys
import time

from mixed import (M, R, BASES, SEED, check, consent, digest, encode, lib, lines, read, save, sha)

# Each comparison branches from the same validation-selected SFT weights.
TRIALS = {"control": (0, 8, 5e-5, 3), "sft8": (1, 8, 5e-5, 3),
          "sft16": (1, 16, 2e-5, 3), "continued": (1, None, 1e-5, 1), "dpo": (1, None, 1e-5, 1)}
SPLITS = {"train": "ee43a8dfd7c317ae7b6078814e52a86bd6128590ff17ab581d551fdba0252b68",
          "valid": "f2d071e795dec205bbb09ba05aa4e420c99fed69513aee4a2b26dd1fe66dda75",
          "sealed_holdout": "d9381adf8f325ec3c8f180385f57328f9a64d3e0a6583b3b34f49a295858bbe8"}


def offline(program, *args):
    env = dict(os.environ, HF_HOME=str(R / "hf"), HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1",
               HF_HUB_DISABLE_TELEMETRY="1", TOKENIZERS_PARALLELISM="false")
    subprocess.run(["sandbox-exec", "-p", "(version 1)(allow default)(deny network*)",
                    sys.executable, Path(program).resolve(), *args], env=env, cwd=M,
                   timeout=3600, check=True)


def split(part):
    path = M / (part+".jsonl")
    check(digest(path) == SPLITS[part], "Partition changed")
    return lines(path)


def tokens(tok, row, key="chosen"):
    dialog = [dict(role="user", content=row["prompt"])]
    prefix = tok.apply_chat_template(dialog, add_generation_prompt=True, return_dict=False)
    dialog.append(dict(role="assistant", content=row[key]))
    text = tok.apply_chat_template(dialog, return_dict=False)
    check(text[:len(prefix)] == prefix and len(prefix) < len(text) <= 512, "Bad completion mask")
    return text, len(prefix)


def folder(tag):
    return M / "runs" / tag


def trial(tag):
    result = read(folder(tag) / "metrics.json")
    path = folder(tag) / "adapter"
    check(result["adapter"] == {f.name: digest(f) for f in path.iterdir()}, "Adapter changed")
    return result


def best(arms):
    return min(arms, key=lambda k: (trial(k)["valid"], k))


def fit(tag):
    import mlx.core as mx
    import mlx.nn as nn
    import mlx.optimizers as optim
    from mlx.utils import tree_flatten, tree_map
    from mlx_lm import load
    from mlx_lm.tuner.utils import linear_to_lora_layers
    lib.safe_device()
    lib.guard()
    consent()
    model_id, rank, rate, epochs = TRIALS[tag]
    out = folder(tag)
    check(not out.exists(), "Never overwrite a completed trial")
    name = BASES[model_id]
    base = lib.base_info(name)
    parent = None
    if rank is None:
        parent = best(["sft8", "sft16"])
        rank = trial(parent)["rank"]
    mx.random.seed(SEED)
    model, tok = load(str(R / "models" / name))
    check(model.layers[0].self_attn.q_proj.weight.dtype == mx.bfloat16, "BF16 required")
    model.freeze()
    config = dict(lib.CONFIG, lora_parameters=dict(lib.CONFIG["lora_parameters"], rank=rank))
    linear_to_lora_layers(model, config["num_layers"], config["lora_parameters"])
    if parent:
        model.load_weights(str(folder(parent) / "adapter/adapters.safetensors"), strict=False)
    model.train()
    params = dict(tree_flatten(model.trainable_parameters()))
    check(len(params) == 32 and all(k.endswith((".lora_a", ".lora_b")) for k in params), "Trainable set")
    rows = split("train")
    valid = [tokens(tok, r) for r in split("valid")]
    examples = [tokens(tok, r) for r in rows]
    groups = [list(range(i, i+7)) for i in range(0, len(rows), 7)]
    check(all(len(g) == 7 and sum(rows[i]["task"] == "synthetic" for i in g) == 1
              for g in groups), "Mixed batch limit")
    metrics = dict(tag=tag, parent=parent, rank=rank, lr=rate, epochs=epochs, seed=SEED, batch=7,
                   initial_train=lib.mean_loss(model, examples), initial_valid=lib.mean_loss(model, valid),
                   base=base["sha256"], steps=[], validation=[], config=config)
    if parent:
        previous = trial(parent)
        check(math.isclose(previous["valid"], metrics["initial_valid"], abs_tol=1e-6), "Parent replay")
        metrics["parent_sha256"] = previous["adapter"]["adapters.safetensors"]
    dpo = tag == "dpo"
    pairs = []
    if dpo:
        for row, good in zip(rows, examples, strict=True):
            bad = tokens(tok, row, "rejected")
            check(good != bad and good[0][:good[1]] == bad[0][:bad[1]], "Preference mask")
            pairs.append((good, bad, lib.logp(model, good).item(), lib.logp(model, bad).item()))
        metrics.update(beta=0.1, reference=sha(encode(pairs)))
    grad = nn.value_and_grad(model, lib.preference if dpo else lib.loss)
    opt = optim.Adam(learning_rate=rate)
    rng = random.Random(SEED)
    for epoch in range(1, epochs+1):
        rng.shuffle(groups)
        for batch in groups:
            consent()
            lib.guard()
            start = time.monotonic()
            grads, losses, count = None, [], 0
            for i in batch:
                x = pairs[i] if dpo else examples[i]
                value, gs = grad(model, x)
                losses.append(value.item())
                if dpo:
                    lib.check_preference(model, x, value.item())
                grads = gs if grads is None else tree_map(lambda a, b: a+b, grads, gs)
                mx.eval(grads)
                count += sum(len(e[0])-1 for e in (x[:2] if dpo else [x]))
            avg = tree_map(lambda g: g/len(batch), grads)
            finite = mx.all(mx.stack([mx.all(mx.isfinite(g)) for _, g in tree_flatten(avg)]))
            check(finite.item() and all(math.isfinite(v) for v in losses), "Nonfinite step")
            opt.update(model, avg)
            mx.eval(model.trainable_parameters(), opt.state)
            throughput = count/(time.monotonic()-start)
            step = len(metrics["steps"])+1
            rec = dict(step=step, epoch=epoch, train=sum(losses)/7, tokens_s=throughput,
                       valid=lib.mean_loss(model, valid), peak_bytes=mx.get_peak_memory())
            metrics["steps"].append(rec)
            print(tag, rec, flush=True)
        metrics["validation"].append(rec["valid"])
    consent()
    metrics.update(valid=rec["valid"], train=lib.mean_loss(model, examples),
                   base_after=lib.base_info(name)["sha256"], peak_bytes=mx.get_peak_memory())
    if dpo:
        metrics["final_preference"] = sum(lib.preference(model, p).item() for p in pairs)/len(pairs)
    path = out / "adapter"
    path.mkdir(parents=True)
    save(path / "adapter_config.json", config)
    mx.save_safetensors(str(path / "adapters.safetensors"), dict(tree_flatten(model.trainable_parameters())))
    metrics["adapter"] = {f.name: digest(f) for f in path.iterdir()}
    save(out / "metrics.json", metrics)


if __name__ == "__main__":
    if len(sys.argv) == 2:
        fit(sys.argv[1])
    else:
        for key in TRIALS:
            if (folder(key) / "metrics.json").exists():
                trial(key)
            else:
                offline(__file__, key)
        print("Frozen choice", best(["sft8", "sft16", "continued", "dpo"]))
