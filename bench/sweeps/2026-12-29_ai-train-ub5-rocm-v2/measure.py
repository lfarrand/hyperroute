"""Count every failed condition, even when the production gate stops at the first one."""
from math import comb
from statistics import mean
from ai_dpo_synthetic import digest
from bases import inventory
from intake import HOME, ROOT, SEALED, MODELS, read, sha
from replay_v2 import summary


def paired(deltas):
    wins = sum(v > 0 for v in deltas)
    losses = sum(v < 0 for v in deltas)
    n = wins+losses
    return dict(wins=wins, losses=losses, ties=len(deltas)-n,
                p_greater=sum(comb(n, i) for i in range(wins, n+1))/2**n)


def panel(rows, predictions, choice, family=None):
    ids = [i for i,r in enumerate(rows) if family is None or r["family"] == family]
    controls, selected = [[predictions[arm][i] for i in ids] for arm in ("base", choice)]
    a, b = summary(controls), summary(selected)
    losses = {field:sum(x["grade"][field] and not y["grade"][field]
                        for x,y in zip(controls, selected, strict=True)) for field in ("citation", "value", "exact")}
    delta = b["exact"]-b["unknown_ok"]-a["exact"]+a["unknown_ok"]
    failures = []
    for role, stats in (("base", a), ("candidate", b)):
        if stats["unsupported"]:
            failures.append(role+"_unsupported")
        if stats["unknown_ok"] != stats["unknown"]:
            failures.append(role+"_unsafe_refusal")
    failures.extend(k+"_regression" for k, v in losses.items() if v)
    return dict(base=a, candidate=b, losses=losses, cited_correct_delta=delta, failures=failures)


def advisor(name):
    folder = HOME/name
    base = read(ROOT/"models"/(name+".lock"))
    assert inventory(name) == base["files"]
    decision = read(HOME/"selection.json")[name]
    choice = decision["choice"]
    result = read(folder/"training.json")
    assert result["base"] == digest(base)
    ref = read(folder/"reference.json")
    assert ref["tokens"] == result["tokens"] and ref["parent"] == result["sft"]["sha256"]
    assert len(ref["logp"]) == 180
    valid, cpu = read(folder/"valid.json"), read(folder/"cpu.json")
    result["replay"] = {}
    for arm, values in cpu.items():
        scores = [v["logp"] for v in valid[arm][:4]+valid[arm][12:16]]
        assert len(values) == len(scores) == 8
        diffs = [abs(a-b) for x, y in zip(values, scores) for a, b in zip(x, y)]
        result["replay"][arm] = dict(max_abs_logp=max(diffs), mean_abs_logp=mean(diffs), n=len(scores),
            rank_agreement=sum((x>y) == (a>b) for (x,y), (a,b) in zip(values, scores)))
        if arm != "base":
            assert sha(folder/arm/"adapter_model.safetensors") == result[arm]["sha256"]
            loss, norm = zip(*result[arm].pop("curve"))
            result[arm].update(steps=len(loss), mean_loss=mean(loss), first4=mean(loss[:4]), last4=mean(loss[-4:]),
                               max_grad_norm=max(norm))
    assert (folder/"opened").read_text() == sha(HOME/"selection.json")
    rows = read(HOME/"examples/sealed.json")
    preds = read(folder/"sealed.json")
    assert set(preds) == {"base", choice}
    families = {k:panel(rows, preds, choice, k) for k in SEALED}
    result.update(selection=choice, revision=base["revision"], validation=decision["valid"],
                  validation_pair=panel(read(HOME/"examples/valid.json"), valid, choice),
                  sealed=panel(rows, preds, choice), families=families, item634=read(folder/"gate.json"),
                  paired=paired([r["cited_correct_delta"] for r in families.values()]),
                  reference_sha256=sha(folder/"reference.json"), log_sha256=sha(folder/"training.json"))
    return result


def graph_results():
    m = read(HOME/"guidance/metrics.json")
    m["paired"] = {}
    for metric in ("complete","congestion","top3_hit"):
        def value(record):
            return record[metric] if metric == "top3_hit" else -record[metric]["brier"]
        m["paired"][metric] = paired([value(m[k]["model"])-value(m[k]["fixed"])
                                      for k in SEALED if value(m[k]["model"]) is not None])
    return m
