"""Recheck local provenance, group boundaries, batch composition and non-activation."""
from pathlib import Path
import json

import ai_model_qualify as gate
from bases import sha, MODELS
from boards import PART as BOARDS
from corpus import read, components, normalize, PART
from scope import MIX, SRC, authorize


def audit():
    inventory = authorize()
    gate.ROOT = Path(__file__).resolve().parents[3]
    reserved, _ = gate._exclusions()
    files = {digest: SRC / key / path for key, row in inventory.items() for path, digest in row["files"].items()}
    assert reserved.isdisjoint(files)
    real = json.loads((MIX / "routes/real.json").read_bytes())
    for r in real:
        family = r["family"]
        assert BOARDS[family] == r["part"] == ("test" if PART[family] == "sealed" else PART[family])
        assert r["parent"] in inventory[family]["files"].values() and r["sha256"] not in reserved
    records = {key: components(file) for key, file in files.items() if file.suffix in (".sp", ".kicad_sch")}
    owner, prompts = {}, set()
    for part in ("train", "valid", "sealed"):
        for row in read(part):
            assert row["prompt"] not in prompts
            prompts.add(row["prompt"])
            if row["kind"] == "synthetic":
                assert part == "train" and row["native"] and row["license"] == "Apache-2.0"
                continue
            assert row["kind"] == "human_design" and PART[row["family"]] == part
            key = row["source_sha256"]
            assert owner.setdefault(key, part) == part and key in inventory[row["family"]]["files"].values()
            expected = "UNKNOWN"
            for label, (ref, raw) in row["evidence"].items():
                assert records[key][ref] == raw
                if ref == row["ref"]:
                    expected = f"{normalize(ref, raw)} [{label}]"
            assert expected == row["chosen"] and expected != row["rejected"]
    batches = read("train")
    assert len(batches) == 160
    for start in range(0, len(batches), 5):
        assert sum(r["kind"] == "synthetic" for r in batches[start:start+5]) == 1
    for name in MODELS:
        local = gate.Gate(MIX / "gates" / name)
        assert local.read() is None
        events = local.history()
        assert [e["action"] for e in events] == ["opened", "rejected"]
        choice = json.loads((MIX / "selection.json").read_bytes())[name]["choice"]
        assert events[0]["plan"]["candidate"] == sha(MIX / name / choice / "adapter_model.safetensors")
    print("Source evidence, splits, all batches and two inactive gate journals verified")


if __name__ == "__main__":
    audit()
