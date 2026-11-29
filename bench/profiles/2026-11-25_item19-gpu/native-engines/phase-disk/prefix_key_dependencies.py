# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bound parallel work using only the keys available before each observed expansion."""
import json
from pathlib import Path
from zipfile import ZipFile

from heap_handback_evidence import snapshot
from patch_frontier_evidence import decode_rows, words


def dependency_bounds(initial, rows):
    # Give a key every advantage: it remains available forever after its first offer.
    # A duplicate can use the shallowest preceding producer, even if its label is stale.
    depth = dict.fromkeys(initial, 0)
    available = set(initial)
    next_batch = set()
    batches = []
    current = 0
    longest_chain = 0
    for row in rows:
        accepted = row[1] << 32 | row[0]
        if accepted not in depth:
            raise ValueError("accepted key has no preceding offer in the full heap trace")
        if accepted not in available:
            batches.append(current)
            current = 0
            available.update(next_batch)
            next_batch.clear()
        level = 1 + depth[accepted]
        longest_chain = max(longest_chain, level)
        current += 1
        for i in range(7, len(row), 6):
            offer = row[i + 1] << 32 | row[i]
            depth[offer] = min(level, depth.get(offer, level))
            next_batch.add(offer)
    if current:
        batches.append(current)
    return dict(expansions=len(rows), min_key_depth=longest_chain,
                min_contiguous_batches=len(batches), contiguous_batch_sizes=batches)


def collect(root):
    result = []
    with (ZipFile(root / "m4-heap-handback.zip") as heaps,
          ZipFile(root / "m4-patch-frontier.zip") as first,
          ZipFile(root / "m4-long-patch-prefix.zip") as continuation):
        for s in json.loads(heaps.read("summary.json"))["samples"]:
            stem = "{ordinal}-{part}".format(**s)
            name = f"patch-{stem}.oracle"
            rows = decode_rows(words(first.read("capture/" + name) + continuation.read(name)))
            if len(rows) != 1024:
                raise ValueError("incomplete CPU continuation")
            _, initial = snapshot(heaps.read(f"tiles-{stem}.entry-heap"))
            # The host already removed the first accepted key when it took the snapshot.
            initial.append(rows[0][1] << 32 | rows[0][0])
            row = {k:s[k] for k in ("ordinal", "part", "phase", "holdout")}
            result.append(dict(**row, device_prefix=dependency_bounds(initial, rows[:s["committed"]]),
                               cpu_continuation=dependency_bounds(initial, rows)))
    return result


if __name__ == "__main__":
    print(json.dumps(collect(Path(__file__).resolve().parent), indent=2))
