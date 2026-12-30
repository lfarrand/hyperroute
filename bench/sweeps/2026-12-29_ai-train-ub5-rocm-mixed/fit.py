"""Offline rank-eight BF16 LoRA. Accumulate one example at a time on the shared GPU."""
import json
import math
import os
import sys

import torch
from torch.nn import functional as F
from peft import get_peft_model, LoraConfig
from transformers import AutoModelForCausalLM, AutoTokenizer

from advisor import score, write, BETA
from ai_dpo_synthetic import digest, dpo
from bases import MODELS, inventory, sha
from corpus import read
from device import init, SEED
from scope import MIX, ROOT, authorize

RATES = {"sft": .00012, "dpo": .000008}


def encode(tok, row):
    prompt = tok.apply_chat_template([dict(role="user", content=row["prompt"])],
                                     tokenize=True, add_generation_prompt=True)
    answers = [tok.encode(row[key], add_special_tokens=False) + [tok.eos_token_id]
               for key in ("chosen", "rejected")]
    assert max(map(len, answers))+len(prompt) <= 512 and answers[0] != answers[1]
    return prompt, answers


def load(index, device):
    authorize()
    assert os.environ["HF_HUB_OFFLINE"] == "1"
    if device == "cuda":
        init()
        torch.cuda.set_per_process_memory_fraction(.41)
    name = MODELS[index]
    path = ROOT / "models" / name
    lock = json.loads(path.with_suffix(path.suffix+".lock").read_bytes())
    assert inventory(name) == lock["files"]
    tok = AutoTokenizer.from_pretrained(path, local_files_only=True, padding_side="left")
    model = AutoModelForCausalLM.from_pretrained(path, dtype=torch.bfloat16, local_files_only=True,
                                               attn_implementation="eager", device_map={"": device})
    assert all(p.device.type == device for p in model.parameters())
    folder = MIX / name
    folder.mkdir(exist_ok=True)
    return model, tok, folder, lock


def fit(index, human_only=False):
    assert not (MIX / "selection.json").exists()
    base, tok, folder, lock = load(index, "cuda")
    name = MODELS[index]
    cfg = LoraConfig(r=8, lora_alpha=16, target_modules=["q_proj", "v_proj"],
                     lora_dropout=0., task_type="CAUSAL_LM")
    model = get_peft_model(base, cfg)
    trainable = [p for p in model.parameters() if p.requires_grad]
    assert all(("lora_" in k) == p.requires_grad for k, p in model.named_parameters())
    rows = read("train")
    pairs, width = [], 4 if human_only else 5
    for i in range(0, len(rows), 5):
        batch = [r for r in rows[i:i+5] if not human_only or r["kind"] == "human_design"]
        assert len(batch) == width and sum(r["kind"] == "synthetic" for r in batch)*5 <= width
        pairs.extend(encode(tok, row) for row in batch)
    record = dict(trainable=sum(p.numel() for p in trainable), seed=SEED, base=digest(lock), beta=BETA,
                  batch=width, tokens=digest(pairs), rates=RATES)
    for stage in (["human"] if human_only else RATES):
        if stage == "dpo":
            model.eval()
            with torch.no_grad():
                refs = [score(model, pair, "cuda").tolist() for pair in pairs]
            frozen = dict(parent=sha(folder / "sft/adapter_model.safetensors"), tokens=digest(pairs), logp=refs)
            write(folder / "reference.json", frozen)
            model.gradient_checkpointing_enable(gradient_checkpointing_kwargs={"use_reentrant": False})
        model.train()
        opt = torch.optim.AdamW(trainable, lr=RATES.get(stage, RATES["sft"]), foreach=False)
        curve = []
        for i in range(0, len(pairs), width):
            opt.zero_grad(set_to_none=True)
            total = 0.
            for j in range(i, i+width):
                lp = score(model, pairs[j], "cuda", stage != "dpo")
                if stage == "dpo":
                    a, b = refs[j]
                    loss = -F.logsigmoid(BETA*((lp[0]-lp[1])-(a-b)))
                    margin, expected = dpo(*lp.detach().tolist(), a, b, BETA)
                    assert math.isclose(loss.item(), expected, abs_tol=1e-5)
                    if i == 0:
                        assert abs(margin) < 1e-4
                else:
                    loss = -lp[0]/len(pairs[j][1][0])
                assert loss.isfinite()
                total += loss.item()/width
                (loss/width).backward()
            norm = torch.nn.utils.clip_grad_norm_(trainable, 1., error_if_nonfinite=True)
            assert norm > 0
            opt.step()
            curve.append([total, norm.item()])
            print(stage, len(curve), curve[-1], torch.cuda.max_memory_allocated(), flush=True)
        model.peft_config["default"].base_model_name_or_path = "Qwen/"+name
        model.save_pretrained(folder / stage, safe_serialization=True, save_embedding_layers=False)
        record[stage] = dict(curve=curve, peak_bytes=torch.cuda.max_memory_allocated(),
                             sha256=sha(folder / stage / "adapter_model.safetensors"))
        write(folder / ("human-fit.json" if human_only else "training.json"), record)
    assert inventory(name) == lock["files"]
    print("Base verified", digest(lock))


if __name__ == "__main__":
    fit(int(sys.argv[1]), "--human" in sys.argv)
