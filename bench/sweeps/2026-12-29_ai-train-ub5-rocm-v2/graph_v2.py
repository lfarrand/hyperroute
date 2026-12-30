"""Real pad probes only. Lock two byte-identical exports before the test run."""
import sys
import numpy as np
import torch
import onnx
import onnxruntime as ort
from torch import nn
from torch.nn import functional as F

import guidance as old
import graph
from device import init
from intake import HOME, SPLITS, PART, authorize, read, save, sha

OUT = HOME/"guidance"
FILE = "hyperroute_tier2_routability_v2.onnx"
COLUMNS = graph.COLUMNS.copy()
COLUMNS[19] = "layers/8"


def data(part):
    if part == "sealed":
        assert (HOME/"opening.json").is_file()
    audit = authorize()
    rows = read(HOME/"graphs"/(part+".json"))
    assert {r["family"] for r in rows} == set(SPLITS[part])
    assert all(PART[r["family"]] == r["part"] == part and r["parent"] == audit[r["family"]]["sha256"]
               for r in rows)
    (x, adj, y), fixed = graph.data(rows)
    for i, row in enumerate(rows):
        # graph.features uses the original four-layer indicator. Replace it before fitting.
        x[i, :1+len(row["geometry"]["pairs"]), 19] = row["layers"]/8
    return rows, (x, adj, y), fixed


def scorer():
    model = old.Scorer()
    model.embed = nn.Linear(len(COLUMNS), 64)
    return model


def compare(path, model, rows, inputs):
    x, adj, _ = inputs
    with torch.no_grad():
        cpu = model.eval()(x, adj).numpy()
    onnx.checker.check_model(str(path))
    session = ort.InferenceSession(str(path), providers=["CPUExecutionProvider"])
    out, = session.run(None, {"nodes": x.numpy(), "adjacency": adj.numpy()})
    assert np.array_equal(cpu, out) and np.isfinite(out).all()
    assert all(np.array_equal(old.rank(a, len(r["conflicts"])), old.rank(b, len(r["conflicts"])))
               for a, b, r in zip(cpu, out, rows, strict=True))
    return out, dict(max_abs=float(np.max(np.abs(cpu-out))), top3_agreement=1., n=len(rows))


def train(trial):
    assert trial in ("a", "b") and not (HOME/"opening.json").exists()
    init()
    output = OUT/trial
    output.mkdir(exist_ok=True, parents=True)
    train_rows, train_data, _ = data("train")
    valid_rows, valid_data, _ = data("valid")
    x, adj, y = [t.cuda() for t in train_data]
    vx, va, vy = [t.cuda() for t in valid_data]
    model = scorer().cuda()
    opt = torch.optim.AdamW(model.parameters(), lr=.003)
    best = float("inf")
    for epoch in range(60):
        model.train()
        for ids in torch.randperm(len(x), device="cuda").split(32):
            opt.zero_grad()
            logits, target = model(x[ids], adj[ids]), y[ids]
            loss = F.binary_cross_entropy_with_logits(logits, target.clamp_min(0), reduction="none")
            objective = loss[:, 0].mean() + loss[:, 1:][target[:, 1:] >= 0].mean()
            objective.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 2., error_if_nonfinite=True)
            opt.step()
        with torch.no_grad():
            err = (model.eval()(vx, va).sigmoid()-vy)**2
            score = err[vy >= 0].mean().item()
            if score < best:
                chosen, best = epoch+1, score
                torch.save(model.state_dict(), output/"best.pt")
    model.cpu().load_state_dict(torch.load(output/"best.pt", map_location="cpu", weights_only=True))
    tx, ta, _ = valid_data
    path = output/FILE
    with torch.no_grad():
        for p in model.parameters():
            p.copy_(torch.round(p*512)/512)
        torch.save(model.state_dict(), output/"snapped.pt")
        torch.onnx.export(model.eval(), (tx[:1], ta[:1]), path, input_names=["nodes", "adjacency"],
                          output_names=["logits"], opset_version=17, dynamo=False,
                          dynamic_axes={k: {0: "batch"} for k in ("nodes", "adjacency", "logits")})
    out, replay = compare(path, model, valid_rows, valid_data)
    result = dict(sha256=sha(path), epoch=chosen, validation_brier_before_snap=best,
                  train=len(train_rows), valid=replay, peak_bytes=torch.cuda.max_memory_allocated())
    save(output/"fit.json", result)
    save(output/"vectors.json", dict(columns=COLUMNS, nodes=tx[:1].tolist(), adjacency=ta[:1].tolist(),
                                    logits=out[:1].tolist(), valid_nets=len(valid_rows[0]["conflicts"])))
    print(result)


def evaluate():
    trial = OUT/"a"
    result = read(trial/"fit.json")
    assert sha(trial/FILE) == read(HOME/"opening.json")["onnx"] == result["sha256"]
    rows, inputs, fixed = data("sealed")
    model = scorer()
    model.load_state_dict(torch.load(trial/"snapped.pt", weights_only=True))
    out, result["sealed"] = compare(trial/FILE, model, rows, inputs)
    probs = 1/(1+np.exp(-out.astype(float)))
    for key in ("all", *SPLITS["sealed"]):
        ids = [i for i, r in enumerate(rows) if key == "all" or r["family"] == key]
        result[key] = {}
        for name, p in (("model", probs), ("fixed", fixed)):
            metrics = old.metrics([rows[i] for i in ids], inputs[-1].numpy()[ids], [p[i] for i in ids])
            if not metrics["rankable"]:
                metrics.update(top3_hit=None, top3_overlap=None)
            result[key][name] = metrics
    result["retrain_sha256"] = sha(OUT/"b"/FILE)
    assert result["retrain_sha256"] == result["sha256"]
    save(OUT/"metrics.json", result)


if __name__ == "__main__":
    if sys.argv[1] == "sealed":
        evaluate()
    else:
        train(sys.argv[1])
