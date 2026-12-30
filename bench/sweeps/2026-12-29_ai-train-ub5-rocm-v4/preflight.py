"""Check the complete development split against the PCB host. Never accepts a sealed input."""

from collections import Counter

from evidence import guard
from intake import HOME, SPLITS, authorize, read, save, sha, verify_table

if __name__ == "__main__":
    assert not (HOME / "opening.json").exists()
    authorize()
    result = {"bridge": sha(HOME / "check")}
    seen = set()
    for part in ("valid", "train"):
        rows = read(HOME / "examples" / (part + ".json"))
        assert not seen.intersection(r["prompt"] for r in rows)
        seen.update(r["prompt"] for r in rows)
        result[part] = {}
        for key in SPLITS[part]:
            counts = Counter()
            for r in rows:
                if r["family"] != key:
                    continue
                verify_table(r)
                checked, proof = guard(r, r["chosen"])
                assert guard(r, r["rejected"])[0] == "UNKNOWN"
                if r["unknown"]:
                    assert checked == "UNKNOWN" and proof
                    counts["refused"] += 1
                elif checked == r["chosen"]:
                    assert proof
                    counts["verified"] += 1
                else:
                    assert checked == "UNKNOWN"
                    counts["withheld"] += 1
            print(part, key, counts, flush=True)
            result[part][key] = counts
    save(HOME / "preflight.json", result)
