# SPDX-License-Identifier: AGPL-3.0-or-later
"""Board and grant screening. Never score or select a model here."""
import sys
from concurrent.futures import ProcessPoolExecutor

from stage import M, R, S, ROOT, PRIOR, CANDIDATES, check, read, save, sha, manifest

sys.path.insert(0, str(ROOT/"tools"))
import heldout_corpus as corpus

def exclusions():
    blocked = set()
    for suite in ("heldout", "heldout2"):
        doc = read(ROOT/"bench/corpus"/suite/"manifest.json")
        for group in [doc, *doc["reference_suites_checked"]]:
            for board in group["boards"]:
                blocked.update(board.get(f) for f in ("sha256", "geometry_hash", "project_sha256"))
    for key in ("feather", "hackrf", "olimex", "motor", "tinytapeout"):
        row = read(R/"v2/facts"/(key+".json"))
        blocked.update([row["pcb"], row["geometry"]])
    for key in read(PRIOR/"owner.json")["split"]["sealed"]:
        row = read(PRIOR/"facts"/(key+".json"))
        blocked.update([row["pcb"], row["geometry"]])
    for key in ("feast", "ng-rc", "glasgow", "nxp-esc"):
        blocked.update(read(R/"sources/review.json")[key]["files"].values())
    return blocked - {None}


def inspect(key):
    from evidence import parts
    entry = read(M/"trees"/key/"meta.json")
    row = manifest()[key]
    check(entry["revision"] == row["revision"] and entry["license"] == row["license"]
          and entry["url"] == row["url"].split("/tree/")[0]
          and row["evidence_url"].endswith("/"+entry["notice"]), "Source identity")
    check(sha((S/key/entry["notice"]).read_bytes()) == entry["files"][entry["notice"]], "License changed")
    license_text = " ".join((S/key/entry["notice"]).read_text().split())
    token = {"CC-BY-4.0": "Attribution 4.0 International", "BSD-3-Clause": "BSD 3-Clause License",
             "MIT OR Apache-2.0": "Permission is hereby granted", "Apache-2.0": "Apache License Version 2.0", "MIT": "Permission is hereby granted",
             "CERN-OHL-P-2.0": "CERN Open Hardware Licence Version 2 - Permissive"}
    expected = token[entry["license"].split(" AND ")[0]]
    check(expected in license_text, key)
    blocked = exclusions()
    records = []
    for p in entry["boards"]:
        path = S/key/p
        check(sha(path.read_bytes()) == entry["files"][p], "File changed")
        record = dict(path=p, sha256=entry["files"][p])
        try:
            fp = corpus.fingerprint_file(path)
            record.update(geometry=fp["geometry_hash"], pads=fp["pad_count"],
                          exact=not blocked.isdisjoint([fp["sha256"], fp["geometry_hash"]]))
            if key == "r2-quad-power-profiler":
                record["drop"] = "Item 409 refused KiCad 20261031 (maximum 20260206)"
            elif record["exact"] or not record["pads"]:
                record["drop"] = "reserved digest or empty board"
            else:
                record["eligible"] = len(list(parts(path)))
                if not record["eligible"]:
                    record["drop"] = "no eligible two-terminal part with named pad"
        except (ValueError, IndexError, UnicodeError) as e:
            record["drop"] = "parser "+type(e).__name__
        records.append(record)
    print(key, [(r.get("eligible"), r.get("drop"), r.get("exact")) for r in records], flush=True)
    return records


if __name__ == "__main__":
    with ProcessPoolExecutor(7) as pool:
        results = dict(zip(CANDIDATES, pool.map(inspect, CANDIDATES), strict=True))
    save(M/"screen.json", results)
    inventory = {}
    for key, records in results.items():
        options = [r for r in records if "drop" not in r]
        if not options:
            continue
        best = max(options, key=lambda r: r["eligible"])
        entry = read(M/"trees"/key/"meta.json")
        entry.pop("boards")
        entry["pcb"] = best["path"]
        entry["files"] = {p: h for p, h in entry["files"].items()
                          if p == entry["pcb"] or not p.endswith(".kicad_pcb")}
        inventory[key] = entry
    owners = {r["url"].split("/")[3].lower() for r in inventory.values()}
    check(len(owners) == len(inventory) == 40, "Owner conflict or unexpected exclusion")
    save(M/"inventory.json", inventory)
