"""Pad probes and fresh channel pretraining. Lock two byte-identical exports before the test run."""

import sys

import graph
import guidance as old
import numpy as np
import onnx
import onnxruntime as ort
import torch
from device import init
from intake import HOME, PART, SPLITS, authorize, read, save, sha
from torch import nn
from torch.nn import functional as F

OUT = HOME / "guidance"
FILE = "hyperroute_tier2_routability_v3.onnx"
COLUMNS = graph.COLUMNS.copy()
COLUMNS[19] = "layers/8"
COLUMNS += ["span_mm/50", "crossing_fraction", "near_endpoints", "min_clearance_mm", "pad_density"]


def spatial(row, count):
    import re

    path = HOME / "routes" / row["family"] / str(row["seed"]) / "board.dsn"
    assert sha(path) == row["sha256"]
    text = path.read_text().split("(network")[0]
    pads = (
        np.array(
            [
                (int(x), int(y), int(d) / 2)
                for d, x, y in re.findall(r"component S(\d+)_\d \(place P\d+ (\d+) (\d+)", text)
            ]
        )
        / 1000
    )
    g = row["geometry"]
    pairs = np.array(g["pairs"]) - g["bounds"][:2]

    def side(p, q, t):
        return (q[0] - p[0]) * (t[1] - p[1]) - (q[1] - p[1]) * (t[0] - p[0])

    def crosses(a, b, c, d):
        return side(a, b, c) * side(a, b, d) < 0 and side(c, d, a) * side(c, d, b) < 0

    extra = np.zeros((old.N, 5), "f")
    left, top, right, bottom = g["bounds"]
    for j, (a, b) in enumerate(pairs):
        distance = np.linalg.norm(pads[:, :2, None] - np.stack([a, b], axis=1), axis=1)
        clearance = np.where(distance < 0.001, np.inf, distance - pads[:, 2:3])
        extra[j + 1] = [
            np.linalg.norm(a - b) / 50,
            sum(crosses(a, b, c, d) for c, d in pairs) / count,
            np.sum(distance < 2) / 32,
            min(1, clearance.min()),
            len(pads) / ((right - left) * (bottom - top)),
        ]
    extra[0] = extra[1 : count + 1].mean(0)
    extra[0, 3] = extra[1 : count + 1, 3].min()
    return np.round(extra * 512) / 512


def data(part):
    if part == "sealed":
        assert (HOME / "opening.json").is_file()
    audit = authorize()
    rows = read(HOME / "graphs" / (part + ".json"))
    assert {r["family"] for r in rows} == set(SPLITS[part])
    assert all(
        PART[r["family"]] == r["part"] == part and r["parent"] == audit[r["family"]]["sha256"] for r in rows
    )
    (x, adj, y), fixed = graph.data(rows)
    for i, row in enumerate(rows):
        # graph.features uses the original four-layer indicator. Replace it before fitting.
        x[i, : 1 + len(row["geometry"]["pairs"]), 19] = row["layers"] / 8
    # Resolve the numbered input board by SHA, never by a route outcome.
    seeds = {sha(p): int(p.parent.name) for k in SPLITS[part] for p in (HOME / "routes" / k).glob("*/board.dsn")}
    geo = [spatial(dict(r, seed=seeds[r["sha256"]]), len(r["geometry"]["pairs"])) for r in rows]
    x = torch.cat([x, torch.tensor(np.stack(geo))], dim=-1)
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
    (out,) = session.run(None, {"nodes": x.numpy(), "adjacency": adj.numpy()})
    assert np.array_equal(cpu, out) and np.isfinite(out).all()
    assert all(
        np.array_equal(old.rank(a, len(r["conflicts"])), old.rank(b, len(r["conflicts"])))
        for a, b, r in zip(cpu, out, rows, strict=True)
    )
    return out, {"max_abs": float(np.max(np.abs(cpu - out))), "top3_agreement": 1.0, "n": len(rows)}


def train(trial):
    assert trial in ("a", "b") and not (HOME / "opening.json").exists()
    init()
    output = OUT / trial
    output.mkdir(exist_ok=True, parents=True)
    train_rows, train_data, _ = data("train")
    valid_rows, valid_data, data_fixed = data("valid")
    x, adj, y = [t.cuda() for t in train_data]
    vx, va, vy = [t.cuda() for t in valid_data]
    model = scorer().cuda()
    opt = torch.optim.AdamW(model.parameters(), lr=0.003)
    channels = read(HOME / "graphs/synthetic.json")
    assert len(channels) / (len(channels) + len(train_rows)) <= 0.15
    (sx, sa, sy), _ = graph.data(channels)
    sx = F.pad(sx, (0, 5))
    sx[:, :, 19] = 0.25
    sx, sa, sy = sx.cuda(), sa.cuda(), sy.cuda()
    for _ in range(6):
        opt.zero_grad()
        pred = model(sx, sa)
        F.binary_cross_entropy_with_logits(pred[sy >= 0], sy[sy >= 0]).backward()
        opt.step()
    counts = torch.tensor([r["conflicts"] + [-1] * (14 - len(r["conflicts"])) for r in train_rows], device="cuda")
    owners = [read(HOME / "audit.json")[r["family"]]["owner"] for r in train_rows]
    groups = [
        torch.tensor([i for i, v in enumerate(owners) if v == key], device="cuda") for key in sorted(set(owners))
    ]
    assert len(groups) == 16 and all(len(g) == 32 for g in groups)
    best = float("inf")
    for epoch in range(60):
        model.train()
        batches = torch.stack([g[torch.randperm(len(g), device="cuda")] for g in groups], dim=1)
        for ids in batches.reshape(-1, 32):
            opt.zero_grad()
            logits, target = model(x[ids], adj[ids]), y[ids]
            loss = F.binary_cross_entropy_with_logits(logits, target.clamp_min(0), reduction="none")
            objective = loss[:, 0].mean() + loss[:, 1:][target[:, 1:] >= 0].mean()
            c = counts[ids]
            harder = (c[:, :, None] > c[:, None, :]) & (c[:, None, :] >= 0)
            diff = logits[:, 1:, None] - logits[:, None, 1:]
            ranking = (F.softplus(-diff) * harder).sum() / harder.sum().clamp_min(1)
            objective = objective + 0.25 * ranking
            objective.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 2.0, error_if_nonfinite=True)
            opt.step()
        with torch.no_grad():
            err = (model.eval()(vx, va).sigmoid() - vy) ** 2
            score = (err[:, 0].mean() + err[:, 1:][vy[:, 1:] >= 0].mean()).item()
            if score < best:
                chosen, best = epoch + 1, score
                torch.save(model.state_dict(), output / "best.pt")
    model.cpu().load_state_dict(torch.load(output / "best.pt", map_location="cpu", weights_only=True))
    tx, ta, _ = valid_data
    path = output / FILE
    with torch.no_grad():
        for p in model.parameters():
            p.copy_(torch.round(p * 512) / 512)
        torch.save(model.state_dict(), output / "snapped.pt")
        torch.onnx.export(
            model.eval(),
            (tx[:1], ta[:1]),
            path,
            input_names=["nodes", "adjacency"],
            output_names=["logits"],
            opset_version=17,
            dynamo=False,
            dynamic_axes={k: {0: "batch"} for k in ("nodes", "adjacency", "logits")},
        )
    out, replay = compare(path, model, valid_rows, valid_data)
    result = {
        "sha256": sha(path),
        "epoch": chosen,
        "validation_brier_before_snap": best,
        "train": len(train_rows),
        "synthetic": len(channels),
        "valid": replay,
        "peak_bytes": torch.cuda.max_memory_allocated(),
    }
    result["validation"] = summarize(valid_rows, valid_data, out, data_fixed)
    save(output / "fit.json", result)
    save(
        output / "vectors.json",
        {
            "columns": COLUMNS,
            "nodes": tx[:1].tolist(),
            "adjacency": ta[:1].tolist(),
            "logits": out[:1].tolist(),
            "valid_nets": len(valid_rows[0]["conflicts"]),
        },
    )
    print(result)


def summarize(rows, inputs, out, fixed):
    result = {}
    probs = 1 / (1 + np.exp(-out.astype(float)))
    for key in ("all", *sorted({r["family"] for r in rows})):
        ids = [i for i, r in enumerate(rows) if key == "all" or r["family"] == key]
        result[key] = {}
        for name, p in (("model", probs), ("fixed", fixed)):
            metrics = old.metrics([rows[i] for i in ids], inputs[-1].numpy()[ids], [p[i] for i in ids])
            if not metrics["rankable"]:
                metrics.update(top3_hit=None, top3_overlap=None)
            # Within each owner, rank disjoint consecutive groups of eight challenges.
            hits = []
            for j in range(0, len(ids), 8):
                group = ids[j : j + 8]
                y = inputs[-1][group, 0].numpy()
                if y.min() != y.max():
                    top = np.argsort([-p[i][0] for i in group], kind="stable")[:3]
                    hits.append(float(y[top].mean()))
            metrics.update(completion_precision3=float(np.mean(hits)) if hits else None, groups=len(hits))
            result[key][name] = metrics
    return result


def evaluate():
    with (HOME / "guidance" / "opened").open("x") as f:
        f.write(sha(HOME / "opening.json"))
    trial = OUT / "a"
    result = read(trial / "fit.json")
    assert sha(trial / FILE) == read(HOME / "opening.json")["onnx"] == result["sha256"]
    rows, inputs, fixed = data("sealed")
    model = scorer()
    model.load_state_dict(torch.load(trial / "snapped.pt", weights_only=True))
    out, result["sealed"] = compare(trial / FILE, model, rows, inputs)
    result.update(summarize(rows, inputs, out, fixed))
    result["retrain_sha256"] = sha(OUT / "b" / FILE)
    assert result["retrain_sha256"] == result["sha256"]
    save(OUT / "metrics.json", result)


if __name__ == "__main__":
    if sys.argv[1] == "sealed":
        evaluate()
    else:
        train(sys.argv[1])
