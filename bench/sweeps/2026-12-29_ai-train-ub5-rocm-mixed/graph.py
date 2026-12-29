"""Mixed real pad subsets and generated channels, with a common message passing head."""
import json
import numpy as np
import onnx
import onnxruntime as ort
import torch
from torch import nn
import torch.nn.functional as F

import guidance as old
from device import init
from scope import ROOT, MIX, authorize, sha
from boards import PART

OUT = MIX / "guidance"
EXTRA = ["x0/W", "x1/W", "span_x/W", "four_layer", "box_density"]
COLUMNS = old.SCHEMA + EXTRA


def features(g):
    if "pins" in g:
        x, adj, fixed = old.geometry(g)
        extra = np.zeros((old.N, 5), "f")
        extra[1:1+len(g["pins"]), :3] = [.1, .9, .8]
    else:
        assert set(g) == {"pairs", "bounds"}
        left, top, right, bottom = g["bounds"]
        w, h = right-left, bottom-top
        pairs = [sorted(((x-left)/w, (y-top)/h) for x, y in pair) for pair in g["pairs"]]
        assert all(0 <= u <= 1 for pair in pairs for point in pair for u in point)
        projected = [(a[1]*h*1000, b[1]*h*1000) for a, b in pairs]
        x, adj, fixed = old.geometry(dict(height=h*1000, gap=[0, h*1000], pins=projected))
        extra = np.zeros((old.N, 5), "f")
        extra[0, 3] = 1
        for i, ((a, b), (c, d)) in enumerate(pairs):
            overlap = sum(not (c < e or a > j or max(b,d) < min(f,k) or min(b,d) > max(f,k))
                          for (e,f), (j,k) in pairs)
            extra[i+1] = [a, c, c-a, 1, overlap/len(pairs)]
    return np.concatenate((x, np.round(extra*512)/512), axis=1), adj, fixed


def data(rows):
    x, adj, fixed = zip(*(features(r["geometry"]) for r in rows))
    targets = np.full((len(rows), 15), -1, "f")
    for i, r in enumerate(rows):
        counts = r["conflicts"]
        targets[i, 0] = len(counts) == r["routed"]
        targets[i, 1:1+len(counts)] = np.array(counts) > 0
    return [torch.tensor(np.stack(a)) for a in (x, adj, targets)], fixed


def run():
    authorize()
    init()
    OUT.mkdir(exist_ok=True)
    paths = [ROOT / "routes/dataset.json", MIX / "routes/real.json"]
    assert sha(paths[0]) == "f601ff20f9be9b055cbad78e35328417d17f575b6f778991f9637420acecc868"
    synth, real = [json.loads(p.read_bytes()) for p in paths]
    assert len(synth) == 1225 and len(real) == 144
    assert all(PART[r["family"]] == r["part"] for r in real)
    assert len({r["parent"] for r in real}) == 3
    assert len({r["sha256"] for r in real+synth}) == len(real+synth)
    train, valid, test = [[r for r in synth+real if r["part"] == part]
                          for part in ("train", "valid", "test")]
    x, adj, y = [t.cuda() for t in data(train)[0]]
    vx, va, vy = [t.cuda() for t in data(valid)[0]]
    model = old.Scorer()
    model.embed = nn.Linear(len(COLUMNS), 64)
    model.cuda()
    optimizer = torch.optim.AdamW(model.parameters(), lr=.003)
    best = float("inf")
    for epoch in range(60):
        model.train()
        for ids in torch.randperm(len(x), device="cuda").split(64):
            optimizer.zero_grad()
            logits, target = model(x[ids], adj[ids]), y[ids]
            loss = F.binary_cross_entropy_with_logits(logits, target.clamp_min(0), reduction="none")
            objective = loss[:, 0].mean() + loss[:, 1:][target[:, 1:] >= 0].mean()
            objective.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 2., error_if_nonfinite=True)
            optimizer.step()
        with torch.no_grad():
            err = (model.eval()(vx, va).sigmoid()-vy)**2
            score = err[vy >= 0].mean().item()
            if score < best:
                chosen, best = epoch+1, score
                torch.save(model.state_dict(), OUT / "best.pt")
    model.cpu().load_state_dict(torch.load(OUT / "best.pt", map_location="cpu", weights_only=True))
    with torch.no_grad():
        for p in model.parameters():
            p.copy_(torch.round(p*512)/512)
        (tx, ta, ty), fixed = data(test)
        cpu = model(tx, ta).numpy()
        path = OUT / old.FILE
        torch.onnx.export(model, (tx[:1], ta[:1]), path, input_names=["nodes", "adjacency"],
                          output_names=["logits"], opset_version=17, dynamo=False,
                          dynamic_axes={k: {0: "batch"} for k in ("nodes", "adjacency", "logits")})
    onnx.checker.check_model(str(path))
    session = ort.InferenceSession(str(path), providers=["CPUExecutionProvider"])
    out, = session.run(None, {"nodes": tx.numpy(), "adjacency": ta.numpy()})
    assert np.array_equal(cpu, out)
    assert all(np.array_equal(old.rank(a, len(r["conflicts"])), old.rank(b, len(r["conflicts"])))
               for a, b, r in zip(cpu, out, test))
    probs = 1/(1+np.exp(-cpu.astype(float)))
    result = dict(sha256=sha(path), data_sha256=list(map(sha, paths)), epoch=chosen, valid_brier=best,
                  layouts=list(map(len, (train, valid, test))), peak_bytes=torch.cuda.max_memory_allocated(),
                  max_abs=float(np.max(np.abs(cpu-out))), rank_agreement=1., source_split=PART,
                  target="at least one first-pass conflict incidence")
    for group, ids in [("all", range(len(test))), ("generated", range(335)), ("nxp", range(335, len(test)))]:
        result[group] = {k: old.metrics([test[i] for i in ids], ty.numpy()[list(ids)], [p[i] for i in ids])
                         for k, p in [("model", probs), ("fixed", fixed)]}
    print(result)
    (OUT / "metrics.json").write_text(json.dumps(result, allow_nan=False))
    (OUT / "vectors.json").write_text(json.dumps(dict(columns=COLUMNS, nodes=tx[:1].tolist(),
        adjacency=ta[:1].tolist(), logits=cpu[:1].tolist(), valid_nets=len(test[0]["conflicts"]))))


if __name__ == "__main__":
    run()
