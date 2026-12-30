#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare four regularized local LoRA runs. Select epoch and arm on validation only."""
import math
import os
from pathlib import Path
import random
import subprocess
import sys
import time

from evidence import BASES, M, R, check, consent, digest, lib, read, save
from data import CHOICES, SEED, split

RUNS = {"small4": (0, 4, 2e-5), "small8": (0, 8, 1e-5),
        "large4": (1, 4, 2e-5), "large8": (1, 8, 1e-5)}
DATA = "fd765ae2afbd92b29ef3a5436a87660ea39ef8b4741728f431836cc53ffee6b1"
EPOCHS = 3


def offline(script, *args):
    subprocess.run(["sandbox-exec", "-p", "(version 1)(allow default)(deny network*)",
                    sys.executable, Path(script).resolve(), *args], cwd=M, timeout=3600, check=True,
                   env=dict(os.environ, HF_HOME=str(R/"hf"), HF_HUB_OFFLINE="1",
                            HF_HUB_DISABLE_TELEMETRY="1", TRANSFORMERS_OFFLINE="1",
                            TOKENIZERS_PARALLELISM="false"))


def batches(tok, rows, size):
    import mlx.core as mx
    tokens = [tok.encode(k, add_special_tokens=False) for k in CHOICES]
    check(all(len(t) == 1 for t in tokens) and len({t[0] for t in tokens}) == len(CHOICES), "Mask")
    result = []
    for i in range(0, len(rows), size):
        group = rows[i:i+size]
        ids = [tok.apply_chat_template([dict(role="user", content=row["prompt"])],
               add_generation_prompt=True, return_dict=False) for row in group]
        width = max(map(len, ids))
        check(width <= 512, "Context too long")
        x = mx.array([line+[0]*(width-len(line)) for line in ids])
        last = mx.array([len(line)-1 for line in ids])
        result.append((x, last, mx.array([t[0] for t in tokens])))
    return result


def logits(model, batch):
    import mlx.core as mx
    x, last, mask = batch
    # Right padding follows the last prompt token and is hidden by causality.
    output = model(x)[mx.arange(x.shape[0]), last, :]
    return output[:, mask].astype(mx.float32)


def loss(model, batch, target):
    import mlx.nn as nn
    return nn.losses.cross_entropy(logits(model, batch), target, reduction="mean")


def validation(model, examples):
    model.eval()
    values = [loss(model, b, labels).item() for b, labels in examples]
    check(all(math.isfinite(x) for x in values), "Nonfinite validation loss")
    return sum(values)/len(values)


def supervised(tok, rows, n):
    import mlx.core as mx
    check(len(rows) % n == 0, "Uneven batches")
    return [(b, mx.array([CHOICES.index(r["target"]) for r in rows[i*n:(i+1)*n]]))
            for i, b in enumerate(batches(tok, rows, n))]


def run(tag):
    import mlx.core as mx
    import mlx.optimizers as optim
    import mlx.nn as nn
    from mlx.utils import tree_flatten
    from mlx_lm import load
    from mlx_lm.tuner.utils import linear_to_lora_layers
    lib.safe_device()
    lib.guard()
    consent()
    check(digest(M/"dataset.json") == DATA, "Changed dataset")
    arm, rank, rate = RUNS[tag]
    name = BASES[arm]
    work = M/"runs"/tag
    work.mkdir(parents=True, exist_ok=False)
    base = lib.base_info(name)
    mx.random.seed(SEED)
    model, tok = load(str(R/"models"/name))
    check(model.layers[0].self_attn.q_proj.weight.dtype == mx.bfloat16, "Base dtype")
    config = dict(lib.CONFIG, lora_parameters=dict(lib.CONFIG["lora_parameters"],
                  rank=rank, dropout=0.05, scale=8.0))
    model.freeze()
    linear_to_lora_layers(model, config["num_layers"], config["lora_parameters"])
    params = dict(tree_flatten(model.trainable_parameters()))
    check(len(params) == 32 and all(k.endswith((".lora_a", ".lora_b")) for k in params), "Weights")
    rows = split("train")
    check(all(sum(r["task"] == "synthetic" for r in rows[i:i+7]) == 1
              for i in range(0, len(rows), 7)), "Synthetic share")
    train = supervised(tok, rows, 7)
    valid = supervised(tok, split("validation"), 8)
    opt = optim.AdamW(learning_rate=rate, weight_decay=0.01, bias_correction=True)
    grad = nn.value_and_grad(model, loss)
    report = dict(tag=tag, model=name, base=base["sha256"], config=config, seed=SEED, lr=rate,
                  initial_train=validation(model, train), initial_valid=validation(model, valid),
                  steps=[], epochs=[])
    rng = random.Random(SEED)
    for epoch in range(1, EPOCHS+1):
        rng.shuffle(train)
        for batch, labels in train:
            consent()
            lib.guard()
            model.train()
            start = time.monotonic()
            value, gs = grad(model, batch, labels)
            clipped, norm = optim.clip_grad_norm(gs, 1.0)
            check(math.isfinite(value.item()) and math.isfinite(norm.item()), "Nonfinite update")
            opt.update(model, clipped)
            mx.eval(model.trainable_parameters(), opt.state)
            throughput = (sum(batch[1].tolist())+len(labels))/(time.monotonic()-start)
            record = dict(step=len(report["steps"])+1, epoch=epoch, loss=value.item(), norm=norm.item(),
                          valid=validation(model, valid), peak_bytes=mx.get_peak_memory(), tokens_s=throughput)
            report["steps"].append(record)
            if record["step"] % 8 == 0:
                print(tag, record, flush=True)
        out = work/str(epoch)
        out.mkdir()
        save(out/"adapter_config.json", config)
        mx.save_safetensors(str(out/"adapters.safetensors"), dict(tree_flatten(model.trainable_parameters())))
        report["epochs"].append(dict(epoch=epoch, train=validation(model, train), valid=record["valid"],
                                     adapter={f.name: digest(f) for f in out.iterdir()}))
    report.update(base_after=lib.base_info(name)["sha256"], peak_bytes=mx.get_peak_memory())
    save(work/"metrics.json", report)


def choices():
    results = {k: read(M/"runs"/k/"metrics.json") for k in RUNS}
    winners = []
    for idx, name in enumerate(BASES):
        v, tag, epoch = min((e["valid"], k, e["epoch"]) for k, run in results.items()
                            if run["model"] == name for e in run["epochs"])
        entry = results[tag]["epochs"][epoch-1]
        winners.append(dict(name=name, tag=tag, epoch=epoch, valid=v, adapter=entry["adapter"]))
    return dict(winners=winners, primary=min(range(2), key=lambda i: winners[i]["valid"]))


if __name__ == "__main__":
    if len(sys.argv) == 2:
        run(sys.argv[1])
    else:
        for tag in RUNS:
            if not (M/"runs"/tag/"metrics.json").exists():
                offline(__file__, tag)
        save(M/"selection.json", choices())
        print(choices())
