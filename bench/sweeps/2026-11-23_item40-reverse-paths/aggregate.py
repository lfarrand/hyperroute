"""Publish a historical population result only after both complete board handoffs pass audit."""
import argparse
import csv
from collections import Counter
from pathlib import Path

from audit import audit
from judge import BOARDS, save


def aggregate(root):
    ledger = Path(__file__).with_name("historical-cases.tsv")
    with ledger.open(encoding="utf-8", newline="") as f:
        population = {(row["board"], row["net"], row["pad"]) for row in csv.DictReader(
            f, delimiter="\t", quoting=csv.QUOTE_NONE)}
    boards = []
    totals = Counter()
    seen = set()
    for name, count in BOARDS.items():
        if not (root / name).is_dir():
            raise ValueError(f"missing complete board handoff: {name}")
        board = audit(name, root / name)
        identities = {(name, row["net"], row["pad"]) for row in board["cases"]}
        if len(identities) != count or len(board["cases"]) != count:
            raise ValueError(f"incomplete board population: {name}")
        seen.update(identities)
        for row in board["cases"]:
            if row["judgment"] not in ("clean", "refused"):
                raise ValueError("uncounted native verdict")
            totals[row["judgment"]] += 1
        boards.append(board)
    if seen != population or len(seen) != 35:
        raise ValueError("native verdicts do not cover the 35 historical identities")
    return dict(scope="All 35 diagnostic-matched reconstructions; original vertices unavailable",
                count=len(seen), clean=totals["clean"], refused=totals["refused"], boards=boards)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="contains both extracted handoffs in directories named for the boards")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.output.exists():
        parser.error("choose a new output file")
    save(args.output, aggregate(args.root))
