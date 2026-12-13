# SPDX-License-Identifier: AGPL-3.0-or-later
"""Recover completed whole-route trials and verify their persisted evidence."""
import json


def recover(directory, manifest, hash_key, session_hash, resume):
    directory.mkdir(exist_ok=resume)
    expected = {}
    completed = set()
    log = directory / "runs.jsonl"
    if not log.exists():
        return expected, completed
    # A newline commits a row. A killed writer can leave just a prefix of its last row.
    raw = log.read_bytes()
    committed = raw[:raw.rfind(b"\n") + 1]
    for line in committed.splitlines():
        row = json.loads(line)
        board, round_number, mode = key = (row["board"], row["round"], row["mode"])
        stem = directory / f"{board}-{round_number}-{mode}"
        report = json.loads(stem.with_suffix(".json").read_text())
        metrics = {k: report[k] for k in ("connections", "connections_routed", "searches", "expansions")}
        metrics[hash_key] = session_hash(stem.with_suffix(".ses"))
        if (any(row[k] != v for k, v in metrics.items())
                or row["dsn_sha256"] != manifest[board]["dsn_sha256"]
                or metrics != expected.setdefault(board, metrics)
                or key in completed):
            raise ValueError(f"Inconsistent completed trial {key}")
        completed.add(key)
    if len(committed) != len(raw):
        with log.open("r+b") as handle:
            handle.truncate(len(committed))
    return expected, completed
