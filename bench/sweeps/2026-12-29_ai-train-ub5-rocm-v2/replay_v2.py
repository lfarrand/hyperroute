"""Fresh offline evaluation. Rank actual continuations and score blind greedy answers separately."""
import json
import sys
import re
import torch
from peft import PeftModel
from advisor import score, write
from bases import MODELS, inventory, sha
from fit_v2 import encode, load, read
from intake import HOME as MIX

ARMS = ("base", "sft", "dpo")


def grade(row, text):
    value, _, label = row["chosen"].rpartition(" ")
    answer = text.strip()
    miss = row["unknown"]
    citation = not miss and re.findall(r"\[[^]]*\]", answer) == [label] and answer.endswith(" "+label)
    number = not miss and re.sub(r"\s*\[[A-Z](?:,[A-Z])?\]$", "", answer) == value
    return dict(exact=answer == row["chosen"], citation=citation, value=number,
                abstain=answer == "UNKNOWN", unknown=miss,
                unsupported=answer not in ("UNKNOWN", row["chosen"]))


def summary(predictions):
    return {k: sum(p["grade"][k] for p in predictions) for k in
            ("exact", "citation", "value", "abstain", "unknown", "unsupported")} | dict(
            n=len(predictions), preference=sum(p["logp"][0] > p["logp"][1] for p in predictions),
            unknown_ok=sum(p["grade"]["unknown"] and p["grade"]["abstain"] for p in predictions))


def greedy(model, tok, pairs):
    replies = []
    for i in range(0, len(pairs), 4):
        batch = tok.pad([{"input_ids": p[0]} for p in pairs[i:i+4]], padding=True, return_tensors="pt")
        ids = batch.input_ids.cuda()
        out = model.generate(input_ids=ids, attention_mask=batch.attention_mask.cuda(),
                             do_sample=False, max_new_tokens=16, pad_token_id=tok.pad_token_id,
                             use_cache=True, top_k=None, top_p=None, temperature=None)
        replies.extend(tok.batch_decode(out[:, ids.size(1):], skip_special_tokens=True))
    return replies


@torch.inference_mode()
def run(index, mode):
    assert mode in ("cpu", "valid", "sealed")
    if mode != "sealed":
        assert not (MIX/"selection.json").exists()
    part = "sealed" if mode == "sealed" else "valid"
    device = "cpu" if mode == "cpu" else "cuda"
    name = MODELS[index]
    base, tok, folder, lock = load(index, device)
    output = folder / (mode+".json")
    if mode == "sealed":
        decision = json.loads((MIX / "selection.json").read_bytes())[name]
        assert sha(folder / decision["choice"] / "adapter_model.safetensors") == decision["sha256"]
        assert sha(folder / decision["choice"] / "adapter_config.json") == decision["config"]
        with (folder / "opened").open("x") as seal:
            seal.write(sha(MIX / "selection.json"))
    rows = read(part)
    if device == "cpu":
        rows = rows[:4] + rows[12:16]
    pairs = [encode(tok, r) for r in rows]
    result = {}
    for arm in (("base", decision["choice"]) if mode == "sealed" else ARMS):
        model = base.eval()
        if arm != "base":
            record = folder / "training.json"
            assert json.loads(record.read_bytes())[arm]["sha256"] == sha(folder / arm / "adapter_model.safetensors")
            model = PeftModel.from_pretrained(base, folder / arm, local_files_only=True,
                                              device_map={"": device}, torch_device=device).eval()
        assert all(p.device.type == device for p in model.parameters())
        scores = [score(model, pair, device).tolist() for pair in pairs]
        if device == "cpu":
            result[arm] = scores
            print(arm, len(scores), flush=True)
        else:
            answers = greedy(model, tok, pairs)
            result[arm] = [dict(text=t, grade=grade(row, t), logp=lp)
                           for row, t, lp in zip(rows, answers, scores, strict=True)]
            print(arm, summary(result[arm]), flush=True)
        if arm != "base":
            base = model.unload()
            assert not any("lora_" in k for k, _ in base.named_parameters())
            if hasattr(base, "peft_config"):
                del base.peft_config
    assert inventory(name) == lock["files"]
    write(output, result)


def select():
    choices = {}
    for name in MODELS:
        folder = MIX / name
        metrics = {k: summary(v) for k, v in json.loads((folder / "valid.json").read_bytes()).items()}
        # Require a strict exact gain with no safety, citation or electrical loss.
        a, b = metrics["sft"], metrics["dpo"]
        improve = (b["exact"] > a["exact"] and b["unsupported"] <= a["unsupported"]
                   and all(b[k] >= a[k] for k in ("citation", "value", "unknown_ok")))
        choice = "dpo" if improve else "sft"
        choices[name] = dict(choice=choice, valid=metrics, sha256=sha(folder / choice / "adapter_model.safetensors"),
                             config=sha(folder / choice / "adapter_config.json"))

    def priority(name):
        row = choices[name]
        m = row["valid"][row["choice"]]
        return (-m["unsupported"], m["unknown_ok"], m["exact"], m["citation"], m["value"],
                m["preference"], name == MODELS[1])

    choices["preferred"] = max(MODELS, key=priority)
    seal = MIX / "selection.json"
    with seal.open("x") as f:
        json.dump(choices, f, sort_keys=True)
    seal.chmod(0o444)
    print(choices)


if __name__ == "__main__":
    if sys.argv[1] == "select":
        select()
    else:
        run(int(sys.argv[1]), sys.argv[2])
