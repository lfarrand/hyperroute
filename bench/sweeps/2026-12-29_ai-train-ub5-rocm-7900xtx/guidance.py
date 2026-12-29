"""Item 627 geometry only. First-pass conflicts and final opens are labels."""
import json
import numpy as np
import torch
from torch import nn
import torch.nn.functional as F
import onnx
import onnxruntime as ort

from bases import ROOT, sha
from device import init, SEED

OUT = ROOT / "guidance"
FILE = "hyperroute_tier2_routability_v1.onnx"
SCHEMA = ["board", "net", "pin", "part", "tile", "n/14", "height/20000", "gap/height",
          "450*n/gap", "y0/height", "y1/height", "dy/height", "crossings/n",
          "detour/height", "side", "blocked"]
N = 85


def geometry(g):
    assert set(g) == {"pins", "height", "gap"}
    pins, h, (lo, hi) = g["pins"], g["height"], g["gap"]
    x, adj = np.zeros((N, len(SCHEMA)), "f"), np.zeros((N, N), "f")
    n = len(pins)
    demand = 450*n/(hi-lo)
    x[0, 0] = 1
    x[0, 5:9] = [n/14, h/20000, (hi-lo)/h, demand]
    x[0, 9:11] = [lo/h, hi/h]

    def edge(a, b):
        adj[a, b] = adj[b, a] = 1

    for j in range(14):
        y = (j+.5)/14
        x[71+j, [4, 9, 15]] = [1, y, int(not lo <= y*h <= hi)]
        if j:
            edge(70+j, 71+j)
    heuristic = [np.clip(1.3 - demand*.65, 0, 1)]
    for i, (a, b) in enumerate(pins):
        crossings = sum((a-c)*(b-d) < 0 for c, d in pins)/n
        detour = max(0, lo-min(a, b), max(a, b)-hi)/h
        x[i+1, 1] = 1
        x[i+1, 5:9] = x[0, 5:9]
        x[i+1, 9:14] = [a/h, b/h, abs(a-b)/h, crossings, detour]
        edge(0, i+1)
        edge(i+1, 71+int((a+b)*7/h))
        for side, y in enumerate((a, b)):
            p = 15 + i*2 + side
            x[p, [2, 9, 14]] = [1, y/h, side]
            x[p+28, [3, 9, 14]] = [1, y/h, side]
            edge(p, p+28)
            edge(i+1, p)
        heuristic.append(np.clip(crossings + detour*.5 + demand*.15, 0, 1))
    adj /= np.maximum(1, adj.sum(1, keepdims=True))
    return np.round(x*512)/512, np.round(adj*512)/512, np.array(heuristic)


def data(rows):
    x, adj, fixed = zip(*(geometry(r["geometry"]) for r in rows))
    y = np.full((len(rows), 15), -1, "f")
    for i, row in enumerate(rows):
        counts = row["conflicts"]
        y[i, 0] = row["routed"] == len(counts)
        y[i, 1:1+len(counts)] = np.array(counts) >= 40
    return [torch.tensor(np.stack(a)) for a in (x, adj, y)], fixed


class Scorer(nn.Module):
    def __init__(self):
        super().__init__()
        self.embed = nn.Linear(len(SCHEMA), 64)
        self.rounds = nn.ModuleList(nn.Linear(128, 64) for _ in range(3))
        self.head = nn.Sequential(nn.Linear(64, 32), nn.ReLU(), nn.Linear(32, 1))

    def snap(self, x):
        return x if self.training else torch.round(x*128)/128

    def forward(self, nodes, adjacency):
        z = self.snap(self.embed(nodes).relu())
        for layer in self.rounds:
            message = self.snap(adjacency @ z)
            z = self.snap(layer(torch.cat([z, message], -1)).relu())
        h = self.snap(self.head[:2](z[:, :15]))
        return self.snap(self.head[2](h).squeeze(-1))


def rank(p, n):
    return np.argsort(-p[1:n+1], kind="stable")[:3]


def metrics(rows, y, probs):
    def binary(labels, pred):
        pos, neg = pred[labels == 1], pred[labels == 0]
        delta = pos[:, None] - neg
        return dict(n=len(labels), positives=len(pos), brier=float(np.mean((labels-pred)**2)),
                    auc=float(np.mean((delta > 0) + .5*(delta == 0))) if delta.size else None)
    pairs, hit, overlap = [], [], []
    for r, labels, p in zip(rows, y, probs):
        c = np.array(r["conflicts"])
        pairs.extend(zip(labels[1:len(c)+1], p[1:len(c)+1]))
        if c.max() > c.min():
            top = rank(p, len(c))
            hit.append(c[top].max() == c.max())
            overlap.append(len(set(top) & set(np.argsort(-c, kind="stable")[:3]))/3)
    return dict(complete=binary(y[:, 0], np.array([p[0] for p in probs])),
                congestion=binary(*np.array(pairs).T), top3_hit=float(np.mean(hit)),
                top3_overlap=float(np.mean(overlap)), rankable=len(hit))


def run():
    init()
    OUT.mkdir(exist_ok=True)
    file = ROOT / "routes/dataset.json"
    rows = json.loads(file.read_text())
    assert len({r["sha256"] for r in rows}) == len(rows)
    train, valid, test = [[r for r in rows if r["part"] == part] for part in ("train", "valid", "test")]
    sizes = [set(len(r["conflicts"]) for r in split) for split in (train, valid, test)]
    assert sum(map(len, sizes)) == len(set.union(*sizes))
    x, adj, y = [t.cuda() for t in data(train)[0]]
    vx, va, vy = [t.cuda() for t in data(valid)[0]]
    model = Scorer().cuda()
    opt = torch.optim.AdamW(model.parameters(), lr=.003)
    best = float("inf")
    for epoch in range(60):
        model.train()
        for ids in torch.randperm(len(x), device="cuda").split(64):
            opt.zero_grad()
            logits = model(x[ids], adj[ids])
            target = y[ids]
            loss = F.binary_cross_entropy_with_logits(logits, target.clamp_min(0), reduction="none")
            objective = loss[:, 0].mean() + loss[:, 1:][target[:, 1:] >= 0].mean()
            objective.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 2., error_if_nonfinite=True)
            opt.step()
        with torch.no_grad():
            pred = model.eval()(vx, va).sigmoid()
            score = ((pred-vy)**2)[vy >= 0].mean().item()
            if score < best:
                best = score
                chosen = epoch+1
                torch.save(model.state_dict(), OUT / "best.pt")
    model.cpu().load_state_dict(torch.load(OUT / "best.pt", map_location="cpu", weights_only=True))
    model.eval()
    with torch.no_grad():
        for p in model.parameters():
            p.copy_(torch.round(p*512)/512)
        (tx, ta, ty), fixed = data(test)
        cpu = model(tx, ta).numpy()
        path = OUT / FILE
        torch.onnx.export(model, (tx[:1], ta[:1]), path, input_names=["nodes", "adjacency"],
                          output_names=["logits"], opset_version=17, dynamo=False,
                          dynamic_axes={k: {0: "batch"} for k in ("nodes", "adjacency", "logits")})
    onnx.checker.check_model(str(path))
    session = ort.InferenceSession(str(path), providers=["CPUExecutionProvider"])
    out, = session.run(None, {"nodes": tx.numpy(), "adjacency": ta.numpy()})
    same = [np.array_equal(rank(a, len(r["conflicts"])), rank(b, len(r["conflicts"])))
            for r, a, b in zip(test, cpu, out)]
    assert np.array_equal(cpu, out) and all(same)
    probs = 1/(1+np.exp(-cpu.astype(float)))
    result = dict(sha256=sha(path), data_sha256=sha(file), epoch=chosen, valid_brier=best,
                  layouts=list(map(len, (train, valid, test))), peak_bytes=torch.cuda.max_memory_allocated(),
                  max_abs=float(np.max(np.abs(cpu-out))), rank_agreement=float(np.mean(same)),
                  model=metrics(test, ty.numpy(), probs), fixed=metrics(test, ty.numpy(), fixed))
    for n in sorted(sizes[-1]):
        ids = [i for i, r in enumerate(test) if len(r["conflicts"]) == n]
        result[str(n)] = {k: metrics([test[i] for i in ids], ty.numpy()[ids], [p[i] for i in ids])
                          for k, p in [("model", probs), ("fixed", fixed)]}
    print(result)
    (OUT / "metrics.json").write_text(json.dumps(result, allow_nan=False))
    (OUT / "vectors.json").write_text(json.dumps(dict(columns=SCHEMA, nodes=tx[:1].tolist(),
        adjacency=ta[:1].tolist(), logits=cpu[:1].tolist(), valid_nets=len(test[0]["conflicts"]))))


if __name__ == "__main__":
    run()
