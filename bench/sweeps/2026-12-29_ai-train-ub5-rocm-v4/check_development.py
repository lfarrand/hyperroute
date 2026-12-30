"""Development-only smoke checks. Never reads held-out prompts or outcomes."""

import re
from pathlib import Path

import ai_model_qualify as gate
from ai_dpo_synthetic import digest
from evidence import guard
from fit import read
from intake import HOME, OLD, authorize, normalize
from intake import read as load
from network import COLUMNS, data
from qualify import identity


def main():
    assert not (HOME / "opening.json").exists()
    review = authorize()
    assert normalize("C1", "100 nF, 50V") is None
    assert normalize("C1", "100nF") == "100 nF"
    assert normalize("R1", "4k7") == "4.7 kohm"
    assert normalize("C2", "10H") is None
    train = read("train")
    valid = read("valid")
    assert len(train) == 728 and len(valid) == 72
    assert len({x["prompt"] for x in train + valid}) == 800
    synthetic = [x for x in train if x["kind"] == "synthetic"]
    assert len(synthetic) == 104
    parameters = {digest([x["family"], x["parameters"]]) for x in synthetic}
    assert len(parameters) == len(synthetic)
    assert parameters.isdisjoint(
        digest([x["family"], x["parameters"]])
        for x in load(OLD / "examples/train.json")
        if "parameters" in x
    )
    for i, row in enumerate(synthetic):
        assert (
            digest((HOME / "circuits" / str(i) / "case.cir").read_text())
            == row["deck_sha256"]
        )
    for row in valid:
        shown, receipt = guard(row, row["chosen"])
        assert shown == row["chosen"] and receipt
        assert guard(row, row["rejected"])[0] == "UNKNOWN"
        # No policy path may accept injected prose, a reversed citation, or an arbitrary command.
        assert guard(row, row["chosen"] + " extra")[0] == "UNKNOWN"
        if len(row["query"]) == 2 and not row["unknown"]:
            swapped = re.sub(r"\[([A-D]),([A-D])\]", r"[\2,\1]", row["chosen"])
            assert swapped != row["chosen"] and guard(row, swapped)[0] == "UNKNOWN"
        if row["task"] == "trace":
            assert (
                guard(row, row["chosen"].replace("verify_claims", "unapproved"))[0]
                == "UNKNOWN"
            )
    gate.ROOT = Path(__file__).resolve().parents[3]
    reserved, development = gate._exclusions()
    assigned = {}
    for key, row in review.items():
        keys = gate._keys(identity(key, row["sha256"]), reserved)
        assert keys.isdisjoint(development)
        for identifier in keys:
            assert assigned.setdefault(identifier, key) == key
    print("Verified owner identities and development examples", flush=True)
    probes = {r["sha256"] for r in load(HOME / "graphs/synthetic.json")}
    for part in ("train", "valid"):
        rows, (x, adj, y), fixed = data(part)
        assert x.size(-1) == len(COLUMNS) == 30 and x.size(1) == 85
        assert x.isfinite().all() and adj.isfinite().all()
        assert y.size(1) == 15 and len(fixed) == len(rows)
        for row in rows:
            assert row["sha256"] not in probes
            probes.add(row["sha256"])
    assert len(probes) == 1124
    print("Checked development tensors and geometry identities", flush=True)


if __name__ == "__main__":
    main()
