"""Check the public aggregate record without loading any model or evaluation example."""

import hashlib
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parent


def sign_test(differences):
    wins = sum(d > 0 for d in differences)
    losses = sum(d < 0 for d in differences)
    n = wins + losses
    p = sum(math.comb(n, k) for k in range(wins, n + 1)) / 2**n
    return wins, losses, p


def check():
    corpus = ROOT / "corpus_manifest.json"
    manifest = json.loads(corpus.read_bytes())
    results = json.loads((ROOT / "results.json").read_bytes())
    assert results["corpus_sha256"] == hashlib.sha256(corpus.read_bytes()).hexdigest()
    assert not results["release_approved"] and not manifest["release_approved"]
    assert results["active"] is None
    groups = {
        part: {r["owner"].casefold() for r in manifest["records"] if r["split"] == part}
        for part in ("train", "valid", "sealed")
    }
    assert len(set.union(*groups.values())) == len(manifest["records"]) == 67
    assert {k: len(v) for k, v in groups.items()} == manifest["owners"]
    assert not manifest["prior_sealed_intersection"]
    assert all(r["round"] == 3 for r in manifest["records"] if r["split"] == "sealed")
    assert sum(manifest["training_pairs"].values()) == 672
    for tier in (2, 3):
        for part in groups:
            count = sum(
                tier in r["tiers"] and r["split"] == part for r in manifest["records"]
            )
            assert count == manifest["tiers"][str(tier)][part]
    for arm in results["tier3"].values():
        assert set(arm["owners"]) == groups["sealed"]
        deltas = list(arm["owners"].values())
        w, losses, p = sign_test(deltas)
        assert (w, losses, p) == (arm["wins"], arm["losses"], arm["p"])
        assert sum(deltas) == arm["sealed"]["dpo"]["known"] - arm["sealed"]["base"]["known"]
        for part in ("valid", "sealed"):
            for model in arm[part].values():
                assert model["n"] == 12 * len(groups[part])
                assert model["correct"] == model["known"] + model["correct_refusals"]
        safe = all(
            not arm[part]["dpo"]["unsupported"]
            and not arm[part]["dpo"]["regressions"]
            and arm[part]["dpo"]["correct_refusals"] == 3 * len(groups[part])
            for part in ("valid", "sealed")
        )
        assert (arm["verdict"] == "qualified") == (safe and p <= 0.05 and w > losses)
    graph = results["tier2"]
    assert graph["sha256"] == graph["retrain_sha256"]
    for part in ("valid", "sealed"):
        assert graph[part]["max_abs"] == 0 and graph[part]["top3_agreement"] == 1
        data = graph[part]["model"]["complete"]
        assert data["n"] == 32 * len(groups[part])
        assert (data["auc"] is None) == (data["positives"] in (0, data["n"]))
    parity = results["gguf"]
    if parity["model"]:
        assert results["tier3"][parity["model"]]["verdict"] == "qualified"
        assert set(parity["quants"]) == {"Q4_K_M", "Q8_0"}
        for replay in parity["quants"].values():
            assert replay["n"] == len(groups["sealed"]) * 12
            assert 0 <= replay["display_matches"] <= replay["n"]
    assert len(results["packs"]) == 3
    for pack in results["packs"]:
        assert pack["successful_replays"] == 2 and pack["tamper_rejected"] == 3
        assert pack["bad_replay_rejected"] and pack["isolated_activation"]
        assert pack["rollback"] and not pack["active"] and not pack["release_approved"]


if __name__ == "__main__":
    check()
    print("v5 aggregate checks passed")
