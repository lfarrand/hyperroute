"""Check the saved item 94 defaults before the item 127 offline audit."""
import gzip
import hashlib
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
BENCH = HERE.parents[1]
DEFAULTS = HERE.parent / "2026-12-19_item94-escape-lanes"
OLD = HERE.parent / "2026-12-16_open-connection-ledger"


def keyed(rows):
    result = {row["board"]: row for row in rows}
    if len(result) != len(rows):
        raise ValueError("Duplicate board")
    return result


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def boards(root):
    results = keyed(load(DEFAULTS / "results.json"))
    seen = set()
    for suite, series, number, size in [("demos", "pc", "0034", 8), ("krt", "krt-boards", "0027", 21)]:
        record, = (BENCH / "history" / series).glob(number + "_*.json")
        history = keyed(load(record)["routers"]["hyperroute"])
        previous = keyed(load(OLD / f"bench_{suite}.json"))
        with gzip.open(DEFAULTS / f"{suite}.json.gz", "rt", encoding="utf-8") as stream:
            evidence = keyed(json.load(stream))
        if len(history) != size or history.keys() != evidence.keys() or seen.intersection(history):
            raise ValueError(f"{suite} board list differs")
        seen.update(history)
        for name, row in history.items():
            folder = root / suite
            result = results[name]
            body = (folder / f"{name}.dsn").read_bytes().split(b"\n", 1)[1]
            session = (folder / f"{name}.ses").read_bytes()
            if digest(body) != result["dsn_body_sha256"] or digest(session) != result["ses_sha256"]:
                raise ValueError(f"{name} DSN body or session differs")
            if any(row[k] != result[k] for k in ("connections", "routed", "expansions", "vias")):
                raise ValueError(f"{name} history differs")
            report = load(folder / f"{name}.route.json")
            if report["unrouted_details"] != evidence[name]["router"]["unrouted_details"]:
                raise ValueError(f"{name} pad evidence differs")
            if suite == "krt" and previous[name]["manifest"]["rule_floors"] != evidence[name]["manifest"]["rule_floors"]:
                raise ValueError(f"{name} custom rule floors differ from item 41")
            same = all(previous[name][k] == result[k] for k in ("dsn_body_sha256", "ses_sha256"))
            yield folder, result, evidence[name], previous[name] if same else None
    if seen != results.keys():
        raise ValueError("Incomplete default results")
