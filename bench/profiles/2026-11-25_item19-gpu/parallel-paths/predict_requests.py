# SPDX-License-Identifier: AGPL-3.0-or-later
"""Can a historical graph and a guessed goal mask predict a complete captured search request?"""
import argparse
from dataclasses import dataclass
import gzip
import hashlib
import json
from pathlib import Path

import numpy as np

from batched_screen import first_pass_groups, weighted_groups, sha
from predict_fields import capture_layout, proposals


@dataclass
class Request:
    layout: object
    prefix: bytes
    graph: np.ndarray
    outcome: bytes

    def encode(self, layout):
        if layout == self.layout:
            return self.prefix + self.graph.tobytes()
        if layout.shape != self.layout.shape:
            raise ValueError("geometry does not fit the guessed graph")
        graph = self.graph.copy()
        graph[:, 0] &= np.uint32(0xfffffeff)
        graph[list(layout.goals), 0] |= np.uint32(256)
        return self.prefix + graph.tobytes()


def read_request(path):
    layout = capture_layout(path)
    a = np.fromfile(path, dtype="<u4")
    weighted = a[0] == 0x46574432
    count = 9 + 72 + 8 * layout.layers
    start = count + 1 + int(a[count]) * (2 if weighted else 1)
    stride = 4 if weighted else 2
    end = start + layout.cells * stride
    if a.size != end + 4 + int(a[end+3]):
        raise ValueError(f"invalid captured result {path}")
    # The recording batch number is telemetry. Keep the net, source order,
    # seed costs, all graph words, directional prices and via constraints.
    prefix = a[:4].tobytes() + a[5:start].tobytes()
    return Request(layout, prefix, a[start:end].reshape((-1, stride)), a[end:].tobytes())


def digest(data):
    return hashlib.sha256(data).hexdigest()


def evaluate(suite, inputs, reference, sidecar=None):
    refs = json.loads(reference.read_text())["rows"]
    paths = [inputs / r["file"] for r in refs]
    order, groups = weighted_groups(paths, sidecar) if sidecar else first_pass_groups(paths)
    observed, latest, store = [], {}, {}
    cursor, rows = 0, []
    for group, (_, size) in enumerate(groups):
        guesses = {}
        for method, layout in proposals(observed):
            base = latest.get(layout.shape)
            if base is not None:
                payload = base.encode(layout)
                guesses.setdefault(digest(payload), (method, payload))
        pending = []
        for j in order[cursor:cursor+size]:
            path = paths[j]
            if sha(path) != refs[j]["sha256"]:
                raise ValueError(f"unexpected capture {path}")
            request = read_request(path)
            payload = request.encode(request.layout)
            key = digest(payload)
            hit = key in guesses
            previous = store.get(key)
            if hit and guesses[key][1] != payload:
                raise ValueError("speculative request hash collision")
            if previous and (previous[0] != payload or previous[1] != request.outcome):
                raise ValueError("cached request or production trace mismatch")
            rows.append(dict(suite=suite, group=group, file=path.name, capture=refs[j]["sha256"],
                             request_key=key, request_bytes=len(payload), guesses=list(guesses),
                             hit=hit, seen=previous is not None, outcome=digest(request.outcome)))
            pending.append((request, key, payload))
        for request, key, payload in pending:
            observed.append(request.layout)
            latest[request.layout.shape] = request
            store[key] = payload, request.outcome
        cursor += size
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("first_pass", "congested", "out"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    rows = evaluate("first_pass", args.first_pass, here / "apple-first-compact.json")
    rows += evaluate("congested", args.congested, here / "apple-weighted-compact.json",
                     here.parent / "forward-batches/weighted-batches.tsv")
    args.out.write_bytes(gzip.compress("".join(json.dumps(r)+"\n" for r in rows).encode(), mtime=0))


if __name__ == "__main__":
    main()
