# SPDX-License-Identifier: AGPL-3.0-or-later
"""Retrieve available immutable artifacts for the pinned native run, recording per-file hashes."""
import argparse
import hashlib
from io import BytesIO
import json
from pathlib import Path
import subprocess
from zipfile import ZipFile

REPO = "lfarrand/hyperroute"
RUN = "45246251063"
WORKFLOW = "af2cb6cb45669fcd22b49aa8f6d4ac09cfea4504"
SIDES = ("main", "alias", "candidate", "integrated")


def api(endpoint):
    return subprocess.check_output(["gh", "api", f"repos/{REPO}/{endpoint}"])


def unpack(root, side, meta, blob):
    name = "pr100-conditional-land-" + side
    expected = meta["workflow_run"]
    if (meta["name"] != name or str(expected["id"]) != RUN or expected["head_sha"] != WORKFLOW
            or meta["expired"] or meta["digest"] != "sha256:" + hashlib.sha256(blob).hexdigest()):
        raise ValueError(f"{name}: original artifact ID, run, commit or SHA-256 mismatch")
    dest = root / name
    files = {}
    with ZipFile(BytesIO(blob)) as archive:
        for member in archive.infolist():
            if member.is_dir():
                continue
            path = (dest / member.filename).resolve()
            if not path.is_relative_to(dest.resolve()) or member.filename in files:
                raise ValueError(f"{name}: invalid or repeated member {member.filename}")
            data = archive.read(member)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            files[member.filename] = hashlib.sha256(data).hexdigest()
    receipt = dict(id=meta["id"], name=name, digest=meta["digest"], run=RUN, commit=WORKFLOW, files=files)
    (root / (name + ".json")).write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    args = parser.parse_args()
    args.artifacts.mkdir(parents=True, exist_ok=True)
    listed = json.loads(api(f"actions/runs/{RUN}/artifacts?per_page=100"))["artifacts"]
    failures = []
    for side in SIDES:
        name = "pr100-conditional-land-" + side
        try:
            match, = [a for a in listed if a["name"] == name]
            receipt = unpack(args.artifacts, side, match, api(f"actions/artifacts/{match['id']}/zip"))
            print(f"{name}: {receipt['id']} {receipt['digest']}", flush=True)
        except Exception as exc:
            why = str(exc) if any(a["name"] == name for a in listed) else "original artifact unavailable"
            failures.append(f"{name}: {why}")
    for reason in failures:
        print(reason, flush=True)
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
