"""Check the retired experiment without generating new predictions or reopening the panel."""
from collections import Counter
from pathlib import Path
import ai_model_qualify as gate
from intake import HOME, MODELS, PART, REPO, SRC, SPLITS, authorize, read, sha, verify_table


def audit():
    review = authorize()
    gate.ROOT = REPO
    reserved, benchmark = gate._exclusions()
    excluded = reserved | benchmark
    for key,row in review.items():
        assert row["sha256"] == sha(SRC/key/row["path"])
        assert row["evidence_sha256"] == sha(SRC/key/row["evidence"])
        assert excluded.isdisjoint((row["sha256"],row["geometry"]))
    assert len({r["geometry"] for r in review.values()}) == len(PART)
    opening = read(HOME/"opening.json")
    assert opening["part"] == PART and opening["audit"] == sha(HOME/"audit.json")
    assert opening["selection"] == sha(HOME/"selection.json")
    assert all(sha(Path(__file__).parent/p) == h for p,h in opening["code"].items())
    assert all(sha(HOME/(p+".json")) == h for p,h in opening["development"].items())
    prompts, graphs = set(), set()
    for part, families in SPLITS.items():
        rows = read(HOME/"examples"/(part+".json"))
        if part == "train":
            assert len(rows) == 180
            for i in range(0,len(rows),5):
                assert sum(r["kind"] == "synthetic" for r in rows[i:i+5]) == 1
        counts = Counter()
        for row in rows:
            assert row["prompt"] not in prompts
            prompts.add(row["prompt"])
            if row["kind"] == "synthetic":
                assert part == "train" and row["native"] and row["license"] == "Apache-2.0"
                continue
            family = row["family"]
            assert family in families and row["source_sha256"] == review[family]["sha256"]
            verify_table(row)
            counts[family] += 1
        assert counts == {k:(48 if part == "train" else 12) for k in families}
        records = read(HOME/"graphs"/(part+".json"))
        assert Counter(r["family"] for r in records) == {k:32 for k in families}
        for r in records:
            assert PART[r["family"]] == r["part"] == part
            assert r["parent"] == review[r["family"]]["sha256"]
            assert r["sha256"] not in graphs and r["sha256"] not in excluded
            graphs.add(r["sha256"])
            assert set(r["geometry"]) == {"bounds","pairs"}
            assert len(r["geometry"]["pairs"]) == len(r["conflicts"])
    assert len(prompts) == 264 and len(graphs) == 320
    for name in MODELS:
        local = gate.Gate(HOME/"gates"/name)
        events = local.history()
        assert local.read() is None and len(events) == 2
        assert events[0]["action"] == "opened" and events[1] == read(HOME/name/"gate.json")
        assert events[1]["action"] in ("rejected","qualified")
        assert events[0]["plan"]["candidate"] == read(HOME/"selection.json")[name]["sha256"]
    print("Inputs, exclusions, split boundaries, citations, adapter choices and inactive journals verified")


if __name__ == "__main__":
    audit()
