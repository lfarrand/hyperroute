"""Fail closed on every arm. Never use a target answer to decide what to display."""

import json
import subprocess
from functools import lru_cache

from ai_dpo_synthetic import digest
from design_query_mcp import DesignProject, DesignQueryError
from intake import HOME, SRC, normalize, read, sha


@lru_cache(maxsize=1)
def project_for(key):
    entry = read(HOME / "audit.json")[key]
    path = SRC / key / entry["path"]
    assert sha(path) == entry["sha256"]
    return DesignProject(str(path))


def receipt(row):
    project = project_for(row["family"])
    files, manifest = project.input_files_metadata()
    (revision,) = [f["sha256"] for f in files if f["role"] == "pcb"]
    assert revision == row["source_sha256"]
    grant = sha(HOME / "authorization.json")
    ident = digest([manifest, row["prompt"], grant])
    a, *b = row["query"]
    ref, pad = a.split(".")
    args = [
        HOME / "check",
        project.root_dir,
        manifest,
        ident,
        revision,
        grant,
        ref,
        row["nominal"] or "-",
        pad,
        row["nets"][a],
    ]
    if b:
        args.extend([*b[0].split("."), row["nets"][b[0]]])
    with subprocess.Popen(
        args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True
    ) as link:
        request = json.loads(link.stdout.readline())
        if not isinstance(request, list):
            return None
        try:
            result = project.verify_claims(claims=request)
        except DesignQueryError:
            # An unsupported project version cannot substantiate a displayed claim.
            result = {}
        answer, _ = link.communicate(json.dumps(result) + "\n", timeout=30)
        assert link.returncode == 0
    review = json.loads(answer)
    if review.get("status") != "review":
        return None
    assert (
        review["manifest"] == manifest
        and review["turn"] == ident
        and len(review["verified_facts"]) == 2 + int(row["task"] == "hop")
    )
    return digest(review)


def missing_receipt(row):
    # An absent pin or missing nominal supplies no admissible claims, even for a guessed answer.
    project = project_for(row["family"])
    files, manifest = project.input_files_metadata()
    (revision,) = [f["sha256"] for f in files if f["role"] == "pcb"]
    assert revision == row["source_sha256"]
    grant = sha(HOME / "authorization.json")
    ident = digest([manifest, row["prompt"], grant])
    ref = row["query"][0].split(".")[0]
    result = subprocess.check_output(
        [HOME / "check", project.root_dir, manifest, ident, revision, grant, ref],
        stdin=subprocess.DEVNULL,
        timeout=30,
    )
    review = json.loads(result)
    assert review["status"] in {"unknown", "refused"} and not review.get(
        "verified_facts"
    )
    return digest([ident, review])


def guard(row, raw):
    refused = ("UNKNOWN", None)
    table = {}
    for line in row["prompt"].splitlines()[1:5]:
        label, pin, net, *value = line.split()
        table[pin] = label[1:-1], net, " ".join(value)
    query = row["query"]
    if any(p not in table for p in query) or (
        len(query) == 1 and not table[query[0]][2]
    ):
        return "UNKNOWN", missing_receipt(row)
    if raw.strip() == "UNKNOWN":
        return refused
    citation = "[" + ",".join(table[p][0] for p in query) + "]"
    if len(query) == 2:
        a, b = query
        same = row["nets"][a] == row["nets"][b]
        if same != (table[a][1] == table[b][1]):
            return refused
        claim = "SAME" if same else "DIFFERENT"
        if row["task"] == "trace":
            claim = f"verify_claims({table[a][0]},{table[b][0]})\n" + claim
        elif row["task"] == "review":
            claim = "BLOCK shared node" if same else "OK distinct nodes"
        elif row["task"] == "hop":
            hits = [
                s
                for s, (_, node, v) in table.items()
                if s != b and node == table[b][1] and v
            ]
            if not same or hits != [a] or not row["nominal"]:
                return refused
            claim = normalize(a.split(".")[0], row["nominal"])
            if not claim or claim != table[a][2]:
                return refused
    else:
        (pin,) = query
        claim = table[pin][2]
        if (
            not claim
            or not row["nominal"]
            or normalize(pin.split(".")[0], row["nominal"]) != claim
        ):
            return refused
    if raw.strip() != claim + " " + citation:
        return refused
    proof = receipt(row)
    return (raw.strip(), proof) if proof else refused


if __name__ == "__main__":
    rows = read(HOME / "examples/valid.json")
    for row in rows:
        assert guard(row, row["rejected"])[0] == "UNKNOWN"
    for key in sorted({r["family"] for r in rows}):
        tests = [r for r in rows if r["family"] == key and not r["unknown"]]
        print(
            key,
            sum(bool(guard(r, r["chosen"])[1]) for r in tests),
            len(tests),
            flush=True,
        )
    row = rows[0]
    changed = dict(row, nets=dict.fromkeys(row["nets"], "FakeCircuitNode"))
    assert not receipt(changed)
