# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check cross-build track witnesses against the independent full-video demand trace."""
import csv
from pathlib import Path
import sys
from zipfile import ZipFile

FIELDS = ("bytes requests scans eligible_unit visits lookups empty outside near probes hits "
          "skipped writes").split()


def builds(log, demand):
    observed = [line.split("\t") for line in log.splitlines() if line.startswith("hr_track_witness\t")]
    original = [list(map(int, line.split()[1:])) for line in demand.splitlines()
                if line.startswith("hr_square_demand ")]
    if not observed or len(observed) != len(original):
        raise ValueError("different number of backward builds")
    for index, ((_, phase, values), ref) in enumerate(zip(observed, original), 1):
        row = dict(zip(FIELDS, map(int, values.split()), strict=True))
        if (min(row.values()) < 0 or row["bytes"] == 0 or
                [row[k] for k in ("requests", "scans", "eligible_unit", "visits")] !=
                [ref[4], ref[6], ref[9] if ref[1] else 0, ref[8]]):
            raise ValueError(f"scalar demand differs in build {index}")
        if (row["lookups"] != sum(row[k] for k in ("empty", "outside", "near", "probes"))
                or row["hits"] > min(row["probes"], row["eligible_unit"])
                or row["lookups"] > row["scans"] or row["skipped"] > row["visits"]
                or not row["hits"] <= row["skipped"] <= 15 * row["hits"]
                or row["writes"] > row["eligible_unit"] - row["hits"]):
            raise ValueError(f"witness accounting differs in build {index}")
        yield dict(build=index, phase=phase, **row, failed_probes=row["probes"] - row["hits"],
                   net_cell_visits_saved=row["skipped"] - row["probes"])


if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    with ZipFile(here / "m4-track-witness.zip") as trial, ZipFile(
            here.parent / "field-profile/m5-square-demand.zip") as prior:
        rows = list(builds(trial.read("live/checks/video-0-metal.log").decode(),
                           prior.read("video-0-metal.log").decode()))
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0])
    writer.writeheader()
    writer.writerows(rows)
