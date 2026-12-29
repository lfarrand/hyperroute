#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline BF16 LoRA followed by DPO on the host’s five allowed tokens."""
import math
import os
from pathlib import Path
import random
import subprocess
import sys
from collections import Counter

from evidence import BASES, M, check, consent, digest, lib, read, save, sha, encode
from data import CHOICES, MISSING, SEED, split

RUNS = {"small4": (0, 4, 2e-5), "small8": (0, 8, 1e-5),
        "large4": (1, 4, 2e-5), "large8": (1, 8, 1e-5)}
DATA = "cd6f972e28a12e3ee314b7e6055f735a4c7bb8960c44c3dc7039248078c403ce"
BETA = 0.1


def offline(script, *args, payload=None):
    policy = "(version 1)(allow default)(deny network*)"
    policy += f'(deny file-read-data (literal "{M}/sealed_holdout.jsonl"))'
    subprocess.run(["sandbox-exec", "-p", policy,
                    sys.executable, Path(script).resolve(), *args], cwd=M, input=payload, timeout=3600, check=True,
                   env=dict(os.environ, HF_HOME=str(M.parent/"m5max/hf"), HF_HUB_OFFLINE="1",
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
               add_generation_prompt=True, enable_thinking=False, return_dict=False) for row in group]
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
    values = [loss(model, b, labels).item()*len(labels) for b, labels in examples]
    check(all(math.isfinite(x) for x in values), "Nonfinite validation loss")
    return sum(values)/sum(len(y) for _, y in examples)


def supervised(tok, rows, n):
    import mlx.core as mx
    return [(b, mx.array([CHOICES.index(r["target"]) for r in rows[i*n:(i+1)*n]]))
            for i, b in enumerate(batches(tok, rows, n))]


def rejection(row):
    """A grounded option is a pointer to a host-rendered claim and citation."""
    if row["task"] in MISSING:
        return 0, "guess"
    if row["task"] == "pad_number":
        wrong = "2" if row["pin"] == "1" else "1"
        return row["choices"].index(wrong), "wrong_pin"
    if row["task"] == "tool":
        wrong = next(i for i, c in enumerate(row["choices"]) if ".3=" in c)
        return wrong, "wrong_pin"
    return 4, "over_refusal"


def log_probs(model, batch, good, bad):
    import mlx.core as mx
    x = logits(model, batch)
    lp = x - mx.logsumexp(x, axis=1, keepdims=True)
    ix = mx.arange(len(good))
    return lp[ix, good], lp[ix, bad]


def preference(model, batch, good, bad, ref_good, ref_bad):
    import mlx.core as mx
    a, b = log_probs(model, batch, good, bad)
    margin = (a-b) - (ref_good-ref_bad)
    return mx.mean(mx.logaddexp(mx.array(0.0), -BETA*margin))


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
    model, tok = load(str(lib.path(name)))
    check(model.layers[0].self_attn.q_proj.weight.dtype == mx.bfloat16, "Base dtype")
    config = dict(lib.CONFIG, lora_parameters=dict(lib.CONFIG["lora_parameters"],
                  rank=rank, dropout=0.05 if rank == 4 else 0.12, scale=8.0))
    model.freeze()
    linear_to_lora_layers(model, config["num_layers"], config["lora_parameters"])
    params = dict(tree_flatten(model.trainable_parameters()))
    check(len(params) == 32 and all(k.endswith((".lora_a", ".lora_b")) for k in params), "Weights")
    rows = split("train")
    for i in range(0, len(rows), 7):
        batch = rows[i:i+7]
        check(sum(r["task"] == "synthetic" for r in batch) <= .15*len(batch)
              and sum(r["family"] == "ov9281" for r in batch) <= 1, "Batch share")
    train = supervised(tok, rows, 7)
    val_rows = split("validation")
    valid = supervised(tok, val_rows, 8)

    def predictions():
        model.eval()
        return [CHOICES[i] for b, _ in valid for i in mx.argmax(logits(model, b), axis=1).tolist()]

    baseline = predictions()
    report = dict(tag=tag, model=name, base=base["sha256"], config=config, seed=SEED, lr=rate,
                  dpo_lr=rate/4, beta=BETA, initial_valid=validation(model, valid),
                  steps=[], epochs=[], reasons=dict(Counter(rejection(r)[1] for r in rows)))
    rng = random.Random(SEED)

    def checkpoint(epoch, stage, step):
        out = work/str(epoch)
        out.mkdir()
        save(out/"adapter_config.json", config)
        mx.save_safetensors(str(out/"adapters.safetensors"), dict(tree_flatten(model.trainable_parameters())))
        labels = predictions()
        lost = sum(r["task"] not in MISSING and old == r["target"] != new
                   for r, old, new in zip(val_rows, baseline, labels, strict=True))
        known = sum(r["task"] not in MISSING and y == r["target"] for r, y in zip(val_rows, labels))
        numeric = sum(r["task"] in ("resistance", "power", "drop") and y == r["target"]
                      for r, y in zip(val_rows, labels))
        refusals = sum(r["task"] in MISSING and y == "UNKNOWN" for r, y in zip(val_rows, labels))
        record = dict(epoch=epoch, stage=stage, step=step, valid=validation(model, valid), lost=lost,
                      known=known, numeric=numeric, refusals=refusals,
                      adapter={f.name: digest(f) for f in out.iterdir()})
        report["epochs"].append(record)
        print(tag, record, flush=True)

    def fit(stage, examples, objective, lr, checkpoints):
        opt = optim.AdamW(learning_rate=lr, weight_decay=0.01, bias_correction=True)
        grad = nn.value_and_grad(model, objective)
        rng.shuffle(examples)
        for step, args in enumerate(examples, 1):
            consent()
            lib.guard()
            # Disable dropout for DPO so the initial policy equals the SFT reference.
            model.train() if stage == "sft" else model.eval()
            value, gs = grad(model, *args)
            clipped, norm = optim.clip_grad_norm(gs, 1.0)
            check(math.isfinite(value.item()) and math.isfinite(norm.item()), "Nonfinite update")
            if stage == "dpo" and step == 1:
                check(abs(value.item()-math.log(2)) < 1e-5, "Reference mismatch")
            opt.update(model, clipped)
            mx.eval(model.trainable_parameters(), opt.state)
            record = dict(step=step, stage=stage, loss=value.item(), norm=norm.item(),
                          peak_bytes=mx.get_peak_memory())
            report["steps"].append(record)
            print(tag, record, flush=True)
            if step in checkpoints:
                checkpoint(len(report["epochs"])+1, stage, step)

    fit("sft", list(train), loss, rate, [len(train)])
    model.eval()
    references, pairs = [], []
    for i, (batch, good) in enumerate(train):
        bad = mx.array([rejection(r)[0] for r in rows[i*7:(i+1)*7]])
        check(mx.all(good != bad).item(), "Contradictory pair")
        a, b = log_probs(model, batch, good, bad)
        # Materialize immutable host values for every row before any preference update.
        references.append([good.tolist(), bad.tolist(), a.tolist(), b.tolist()])
        pairs.append((batch, good, bad, mx.array(references[-1][2]), mx.array(references[-1][3])))
    report["reference_sha256"] = sha(encode(references))
    save(work/"references.json", references)
    fit("dpo", pairs, preference, rate/4, [8, 32, 64, len(pairs)])
    report.update(base_after=lib.base_info(name)["sha256"], peak_bytes=mx.get_peak_memory())
    save(work/"metrics.json", report)


def choices():
    results = {k: read(M/"runs"/k/"metrics.json") for k in RUNS}
    winners = []
    for idx, name in enumerate(BASES):
        score, tag, epoch = min(
            ((e["lost"], -e["known"], -e["numeric"], -e["refusals"], e["valid"]), k, e["epoch"])
            for k, run in results.items() if run["model"] == name for e in run["epochs"] if e["stage"] == "dpo")
        entry = results[tag]["epochs"][epoch-1]
        winners.append(dict(name=name, tag=tag, epoch=epoch, valid=entry["valid"],
                            priority=list(score), adapter=entry["adapter"]))
    return dict(winners=winners, primary=1)


if __name__ == "__main__":
    check(not (M/"decision").exists(), "Training closed")
    if len(sys.argv) == 2:
        run(sys.argv[1])
    else:
        for tag in RUNS:
            if not (M/"runs"/tag/"metrics.json").exists():
                offline(__file__, tag)
        save(M/"selection.json", choices())
        print(choices())
