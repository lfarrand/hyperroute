# SPDX-License-Identifier: AGPL-3.0-or-later
"""Validate a separate local owner decision and record it once in the item 625 ledger."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

HOME = Path(os.environ["HR_AI_HOME"]).resolve()
ROOT = Path(__file__).resolve().parents[3]
SOURCES = HOME/"sources"
MIX = HOME/"mixed"
ITEM625 = "733d7e1e84f173bedfc74d3fd2c291aaf9109839"
REVIEW = "9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0"
MODELS = {"Qwen/Qwen2.5-1.5B-Instruct": "989aa7980e4cf806f80c7fef2b1adb7bc71aa306",
          "Qwen/Qwen3-4B-Instruct-2507": "cdbee75f17c01a7cc42f958dc650907174af0554"}


def check(condition, reason):
    if not condition:
        raise ValueError(reason)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inventory():
    path = SOURCES/"review.json"
    check(sha(path) == REVIEW, "Review inventory changed")
    files = json.loads(path.read_bytes())
    for key, row in files.items():
        for name, digest in row["files"].items():
            check(sha(SOURCES/key/name) == digest, "Changed source " + name)
    return files


def ledger(enroll):
    check(ROOT not in HOME.parents and HOME != ROOT, "External storage required")
    files = inventory()
    grant = json.loads((HOME/"owner-decision.json").read_bytes())
    check(grant["training_approved"] is True and grant["release_approved"] is False
          and grant["review_sha256"] == REVIEW and grant["models"] == MODELS
          and grant["owner"] and grant["approved_at"] and grant["synthetic_limit"] == .2
          and grant["human_only_holdout"] is True, "Missing scoped approval")
    modules = MIX/"625"
    modules.mkdir(parents=True, exist_ok=True)
    for name in ("local_certification", "circuit_memory", "local_circuit_llm"):
        (modules/(name+".py")).write_bytes(subprocess.check_output(
            ["git", "show", f"{ITEM625}:tools/{name}.py"], cwd=ROOT))
    sys.path[:0] = [str(modules), str(ROOT/"tools")]
    from circuit_memory import CircuitMemory, canonical_json
    from local_certification import Ledger, digest, family_id
    projects = {key: SOURCES/key for key in files}
    projects.update({"base-models": HOME/"base", "item633": HOME/"data"})
    for key, path in projects.items():
        rights = canonical_json(dict(scope=key, owner_record=digest(grant),
                                     review=REVIEW, release_approved=False)).decode()
        memory = CircuitMemory(MIX/"library", path, allow_write=["mixed-experiment"])
        book = Ledger(memory)
        if enroll:
            check(not book.audit(), "Never replace an existing or revoked grant")
            book.grant(key, rights, capture=True, training=True, evaluation=True, use=True)
        record = book.audit()[-1]["grant"]
        check(record and record["rights"] == digest(rights) and record["family"] == family_id(key)
              and all(record[k] is True for k in ("training", "capture", "evaluation", "use"))
              and not record["recipients"], "No current local grant")
    print("Verified", len(projects), "consent records and", sum(len(r["files"]) for r in files.values()), "files")


if __name__ == "__main__":
    ledger(sys.argv[1:] == ["enroll"])
