"""Offline BF16 LoRA, frozen SFT reference DPO and independent reloads."""
import json
import math
import os
import random
import sys

import torch
import torch.nn.functional as F
from peft import get_peft_model, LoraConfig, PeftModel
from transformers import AutoModelForCausalLM, AutoTokenizer

from ai_dpo_synthetic import digest, dpo
from bases import ROOT, MODELS, inventory, sha
from device import init, SEED

BETA = 0.1
RATES = {"sft": 0.0001, "dpo": 0.00001}


def write(path, obj):
    path.write_text(json.dumps(obj, sort_keys=True, allow_nan=False))


def read(part):
    path = ROOT / "circuits" / (part + ".jsonl")
    audit = json.loads((path.parent / "audit.json").read_text())
    assert sha(path) == audit["splits"][part]["sha256"]
    return list(map(json.loads, path.read_text().splitlines()))


def encode(tokenizer, row):
    query = row["prompt"] + " Reply accept or refute, then the calculated value in parentheses."
    prompt = tokenizer.apply_chat_template([dict(role="user", content=query)],
                                            tokenize=True, add_generation_prompt=True)
    answers = [tokenizer.encode(row[key], add_special_tokens=False) + [tokenizer.eos_token_id]
               for key in ("chosen", "rejected")]
    assert max(map(len, answers)) + len(prompt) <= 512 and answers[0] != answers[1]
    return prompt, answers


def score(model, pair, device, chosen_only=False):
    # Causal shift. No prompt or right-padding token contributes to the objective.
    prompt, answers = pair
    if chosen_only:
        answers = answers[:1]
    n = max(map(len, answers))
    ids = torch.tensor([prompt + a + [0]*(n-len(a)) for a in answers], device=device)
    targets = ids[:, -n:]
    logits = model(input_ids=ids[:, :-1], use_cache=False, logits_to_keep=n).logits.float()
    mask = torch.arange(n, device=device)[None, :] < torch.tensor(list(map(len, answers)), device=device)[:, None]
    lp = logits.log_softmax(-1).gather(-1, targets.unsqueeze(-1)).squeeze(-1)
    return (lp * mask).sum(1)


def fit(base, tok, folder, name):
    config = LoraConfig(r=8, lora_alpha=16, target_modules=["q_proj", "v_proj"],
                        lora_dropout=0., task_type="CAUSAL_LM")
    model = get_peft_model(base, config)
    trainable = [p for p in model.parameters() if p.requires_grad]
    assert all(("lora_" in k) == p.requires_grad for k, p in model.named_parameters())
    model.train()
    rows = read("train")
    random.Random(SEED).shuffle(rows)
    pairs = [encode(tok, r) for r in rows]
    log = dict(seed=SEED, trainable=sum(p.numel() for p in trainable), rates=RATES, beta=BETA)
    for stage, lr in RATES.items():
        if stage == "dpo":
            model.eval()
            with torch.no_grad():
                refs = [score(model, p, "cuda").tolist() for p in pairs]
            write(folder / "reference.json", dict(parent=sha(folder / "sft/adapter_model.safetensors"),
                                                  tokens=digest(pairs), logp=refs))
            model.train()
        optimizer = torch.optim.AdamW(trainable, lr=lr, foreach=False)
        curve = []
        for i, pair in enumerate(pairs):
            optimizer.zero_grad(set_to_none=True)
            lp = score(model, pair, "cuda", stage == "sft")
            if stage == "sft":
                loss = -lp[0] / len(pair[1][0])
            else:
                a, b = refs[i]
                loss = -F.logsigmoid(BETA * ((lp[0] - lp[1]) - (a - b)))
                margin, expected = dpo(*lp.detach().tolist(), a, b, BETA)
                assert math.isclose(loss.item(), expected, abs_tol=1e-5)
                if i == 0:
                    assert abs(margin) < 1e-4
            assert loss.isfinite()
            loss.backward()
            norm = torch.nn.utils.clip_grad_norm_(trainable, 1., error_if_nonfinite=True)
            assert norm > 0
            optimizer.step()
            curve.append([loss.item(), norm.item()])
            print(stage, i + 1, curve[-1], torch.cuda.max_memory_allocated(), flush=True)
        dest = folder / stage
        model.peft_config["default"].base_model_name_or_path = "Qwen/" + name
        model.save_pretrained(dest, safe_serialization=True, save_embedding_layers=False)
        log[stage] = dict(curve=curve, peak_bytes=torch.cuda.max_memory_allocated(),
                          adapter_sha256=sha(dest / "adapter_model.safetensors"))
        write(folder / "training.json", log)


@torch.inference_mode()
def replay(base, tok, folder, device, part):
    rows = read(part)
    if device == "cpu":
        assert part == "valid"
    pairs = [encode(tok, row) for row in rows]
    out = {}
    model = base.eval()
    for stage in ("base", "sft", "dpo"):
        if stage != "base":
            audit = json.loads((folder / "training.json").read_text())[stage]
            assert sha(folder / stage / "adapter_model.safetensors") == audit["adapter_sha256"]
            model = PeftModel.from_pretrained(base, folder / stage, local_files_only=True,
                                              device_map={"": device}, torch_device=device).eval()
            assert all(p.device.type == device for p in model.parameters())
        scores = [score(model, p, device).tolist() for p in pairs]
        out[stage] = scores
        print(stage, sum(a > b for a, b in scores), len(scores), flush=True)
        if stage != "base":
            base = model.unload()
            assert not any("lora_" in key for key, _ in base.named_parameters())
            if hasattr(base, "peft_config"):
                del base.peft_config
    write(folder / f"{part}-{device}.json", out)


def main(index, mode):
    assert os.environ["HF_HUB_OFFLINE"] == "1"
    name = MODELS[int(index)]
    device = "cpu" if mode == "cpu" else "cuda"
    if device == "cuda":
        init()
        torch.cuda.set_per_process_memory_fraction(0.41)
    folder = ROOT / "adapters" / name
    folder.mkdir(exist_ok=True, parents=True)
    lock = json.loads((ROOT / "models" / (name + ".lock")).read_text())
    assert inventory(name) == lock["files"]
    path = ROOT / "models" / name
    tok = AutoTokenizer.from_pretrained(path, local_files_only=True)
    base = AutoModelForCausalLM.from_pretrained(path, dtype=torch.bfloat16, local_files_only=True,
                                               attn_implementation="eager", device_map={"": device})
    assert next(base.parameters()).device.type == device
    if mode == "fit":
        fit(base, tok, folder, name)
    elif mode in ("cpu", "cuda"):
        replay(base, tok, folder, device, "valid")
    elif mode == "seal":
        selection = json.loads((ROOT / "selection.json").read_text())[name]
        assert selection["adapter"] == sha(folder / selection["choice"] / "adapter_model.safetensors")
        assert not (folder / "sealed_holdout-cuda.json").exists()
        replay(base, tok, folder, device, "sealed_holdout")
    else:
        raise ValueError(mode)
    assert inventory(name) == lock["files"]
    print("Base inventory verified", digest(lock), flush=True)


if __name__ == "__main__":
    main(*sys.argv[1:])
