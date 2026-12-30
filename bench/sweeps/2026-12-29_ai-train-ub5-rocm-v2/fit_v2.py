"""Run the audited BF16 trainer with fresh data, grants, base weights and output paths."""
import sys
import fit
from intake import HOME, PART, authorize, verify_table, read as json_read


def read(part):
    assert part in ("train", "valid", "sealed")
    if part == "sealed":
        assert (HOME/"opening.json").exists()
    rows = json_read(HOME/"examples"/(part+".json"))
    assert all((part == "train" if r["kind"] == "synthetic" else PART[r["family"]] == part)
               for r in rows)
    assert len({r["prompt"] for r in rows}) == len(rows)
    for row in rows:
        if row["kind"] == "human_design":
            verify_table(row)
    return rows


fit.authorize = authorize
fit.MIX = HOME
fit.read = read
load, encode = fit.load, fit.encode

if __name__ == "__main__":
    fit.fit(int(sys.argv[1]))
