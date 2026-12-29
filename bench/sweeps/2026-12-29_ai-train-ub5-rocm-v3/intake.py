"""Pinned Round 2 intake. No prompts, outcome labels or inference during screening."""

import json
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from bases import MODELS, REVISIONS, ROOT, sha

HOME = ROOT
SRC = HOME / "sources"
REPO = Path(__file__).resolve().parents[3]
PINS = {
    "train": """9aa976c289820253000bae025cf8e88dceaa9ef1 16c3e2fb4a028b9525484d5ff66e5f32a3fec9ad
dfdf81a12ed3a483fe5ddf723f1c6dfbae9436b3 5d9c6693123a68a71894b2b1acdaa12868313307
b080ee933433a347a70a187185cf5bac6cab7423 244045cae8e9f00db82695ba72c1f2bd14855f76
28c0d373279e8f39a8755ebc16b77757f787f8c9 7932cb1acdad7f706d55f05e5d71010db31d6646
cbcece0018b1c86109eba6a193d4ebe7c6f52e0a 1c787f6b8bb91cfc65c87a11866b2d13cb3f11a0
abfbcdadc1af2e11104028f391b94d634748a3f2 de0b5922c372481bb146cbd1d0a9f3b7e97c124a
ea69666fa06f66a0691e50eebff9356cc2a08e32 5e181748d4a3a20ef88889025bc3085ef7652e36
fb6f89dc168761988e760ff747835060ed9c4fc7 18fc8509f1d39d90e03c8ba5171ad3fe2d79c279
4b71526c811eeb8301a01fa5e46e48c1943d0da9 a5da295ab9cdf77b1722d2244231fc5e60a1fc20
9a0c21770e967b68a4ab5e6a5ae65d44953b1125 5e51c0f28ae9aa3106cba077602d2e8df75e9215
c9d668747cf6cb6dd6fb204b8ea2e61044dfdfcc c994f27b51086e5d0f1101507162d55bdb2cc00b""",
    "valid": """62c61373314aa8868e0dece16168d2609cbe5602 b05cf09906c4bbb11d92d8b18b25df11f1327d8f
aaea83479fd6d5a84c3b7ba7949092fed5298f8d dbc2c6033f98b8297a6a8a4374471db937e0404e""",
    "sealed": """f85b773d3926a88981b9f5d7f4774da87205f4d1 fa7d920b12e2d583bde3b135f1471377d15f1b4b
3dd28dbe4b71d82ec803c49cec8aa8b425756f4b 516a69de74d0e167ecbf3c3fb6360e562255ea64
a9add2332c45e6b08aac4c5f9187f12ab66ab294 f8039cdb47e5a8b519c09cd2419a08294491fed3""",
}


def read(path):
    return json.loads(path.read_bytes())


def save(path, data):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_text(json.dumps(data, sort_keys=True, indent=2, allow_nan=False) + "\n")


def manifest():
    rows = {}
    for src, expected in [
        ("neon", "93c24b443489f1e47b63d753dff3dd36a1b7f09a5dc050e749638a242b1cde5b"),
        ("codex", "43f87eb48f5269e84fe05c3214829e08dd6d14151b63d7fe21e295096c9b751a"),
    ]:
        file = ROOT / "manifests" / (src + ".json")
        assert sha(file) == expected
        rows.update({r["revision"]: r for r in read(file)})
    result = {}
    for part, pins in PINS.items():
        for pin in pins.split():
            row = rows[pin]
            assert row["redistributable_weights"] and row["tier"] == "A" and not row["training_approved"]
            owner = row["name"].split("/")[0].lower()
            key = row["id"] if owner == "antmicro" else owner
            assert key not in result
            result[key] = dict(row, owner=owner, part=part)
    return result


def git(k, *args):
    return subprocess.check_output(["git", "-C", HOME / "trees" / k, *args])


def fetch(key, row, path):
    assert path and ".." not in Path(path).parts and not Path(path).is_absolute()
    rev = row["revision"]
    oid = git(key, "rev-parse", f"{rev}:{path}").strip()
    data = git(key, "cat-file", "blob", oid)
    assert subprocess.check_output(["git", "hash-object", "--stdin"], input=data).strip() == oid
    target = SRC / key / path
    target.parent.mkdir(exist_ok=True, parents=True)
    if not target.exists():
        target.write_bytes(data)
        target.chmod(0o444)
    assert target.resolve() == target and target.read_bytes() == data
    return target


def collect(key):
    row = manifest()[key]
    rev = row["revision"]
    tree = HOME / "trees" / key
    tree.mkdir(parents=True, exist_ok=True)
    if not (tree / "HEAD").exists():
        git(key, "init", "--bare", "-q")
        git(key, "remote", "add", "origin", "https://github.com/" + row["name"] + ".git")
        git(key, "config", "remote.origin.promisor", "true")
        git(key, "config", "remote.origin.partialclonefilter", "blob:none")
    git(key, "fetch", "--filter=blob:none", "--depth=1", "--no-tags", "-q", "origin", rev)
    assert git(key, "rev-parse", "FETCH_HEAD").decode().strip() == rev
    paths = git(key, "ls-tree", "-r", "--name-only", "-z", rev).decode().split("\0")
    boards = [p for p in paths if p.endswith(".kicad_pcb")]
    notices = [p for p in paths if Path(p).name.lower().startswith(("license", "notice", "copying", "cern-ohl"))]
    save(tree / "paths.json", {"boards": boards, "notices": notices})
    evidence = row["evidence_url"].split(rev + "/")[1]
    fetch(key, row, evidence)
    print(key, boards[:10], notices[:10], flush=True)


if __name__ == "__main__" and sys.argv[1] == "trees":
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(collect, manifest()))


def candidates(key, row):
    paths = read(HOME / "trees" / key / "paths.json")
    scope = row["scope"] or ""
    if scope.startswith("Design connectivity"):
        boards = [scope.split("only. ")[1].split(" | ")[0]]
    elif key == "mjbots":
        boards = ["hw/c1/moteus_c1.kicad_pcb", "hw/x1/moteus_x1.kicad_pcb"]
    elif key == "ajkumar-1907":
        boards = ["dual-active-bridge/dual-active-bridge.kicad_pcb"]
    elif key == "eevengers":
        boards = [p for p in paths["boards"] if p.startswith("Hardware/Thunderscope_Rev")]
    else:
        boards = [p for p in paths["boards"] if str(Path(p).parent) == (scope or ".")]
    assert boards and set(boards) <= set(paths["boards"])
    evidence = row["evidence_url"].split(row["revision"] + "/")[1]
    notices = {p for p in paths["notices"] if any(Path(p).parent in Path(b).parents for b in boards)}
    assert evidence in notices and not any("Yeti" in b for b in boards)
    grants = {p: fetch(key, row, p) for p in sorted(notices)}
    text = grants[evidence].read_text().lower()
    if row["license"] == "Apache-2.0":
        assert "apache license" in text and "version 2.0" in text
    elif row["license"] == "MIT":
        assert "permission is hereby granted" in text
    else:
        assert row["license"].startswith("CERN-OHL-P-2.0") and "cern" in text
        assert "permissive" in text or "cern-ohl-p" in text
    if key == "gallicchio":
        grants["gen/rpi_minimal/LICENSE.txt"] = fetch(key, row, "gen/rpi_minimal/LICENSE.txt")
        assert "permission is hereby granted" in grants["LICENSE"].read_text().lower()
    if key == "eevengers":
        assert "CERN Open Hardware Licence Version 2 - Permissive" in grants["Hardware/LICENSE"].read_text()
        row["license"] = "CERN-OHL-P-2.0"
    return [
        {
            "path": b,
            "evidence": evidence,
            "evidence_sha256": sha(grants[evidence]),
            "notices": {p: sha(f) for p, f in grants.items()},
            "owner": row["owner"],
            "revision": row["revision"],
            "license": row["license"],
            "part": row["part"],
            "sha256": sha(fetch(key, row, b)),
        }
        for b in boards
    ]


def exclusions():
    blocked, suites = {}, {}
    for collection in ("heldout", "heldout2"):
        refs = read(REPO / "bench/corpus" / collection / "manifest.json")
        for suite in refs["reference_suites_checked"] + [{"suite": collection, "boards": refs["boards"]}]:
            name = suite["suite"]
            suites[name] = len(suite["boards"])
            for rec in suite["boards"]:
                for field in ("sha256", "project_sha256", "geometry_hash"):
                    if rec.get(field):
                        blocked[rec[field]] = name + "/" + rec["board"]
    prior = ROOT.parent / "ub5"
    for key, r in read(prior / "v2/audit.json").items():
        blocked[r["sha256"]] = blocked[r["geometry"]] = "prior/" + key
    for key, r in read(prior / "sources/review.json").items():
        for d in r["files"].values():
            blocked[d] = "prior/" + key
    import heldout_corpus as hc

    for pcb in (prior / "sources/glasgow").rglob("*.kicad_pcb"):
        assert sha(pcb) in blocked
        blocked[hc.fingerprint_file(pcb)["geometry_hash"]] = "prior/glasgow"
    return blocked, suites


def audit():
    import heldout_corpus as hc
    from prepare import extract, layout

    blocked, suites = exclusions()
    signatures, accepted, rejected = {}, {}, []
    with ThreadPoolExecutor(6) as pool:
        jobs = {k: pool.submit(candidates, k, v) for k, v in manifest().items()}
        for key, job in jobs.items():
            for record in job.result():
                try:
                    fp = hc.fingerprint_file(SRC / key / record["path"])
                    assert fp["sha256"] == record["sha256"]
                    record["geometry"] = fp["geometry_hash"]
                    for field in ("sha256", "geometry"):
                        if record[field] in blocked:
                            raise ValueError(field + " overlap " + blocked[record[field]])
                    if key in {"mjbots", "drandyhaas", "ten-gbe", "sdi-csi", "polarfire"}:
                        raise ValueError("reserved benchmark project even if revision differs")
                    for prev, other in signatures.items():
                        if hc.compare_fingerprints(fp, other)[0] != "distinct":
                            raise ValueError("geometry overlap " + prev)
                    board, _pins, groups, pads, _values = extract(key, record)
                    if len(layout(board, groups, pads)[1]) < 5:
                        raise ValueError("fewer than five inter-part nets")
                    signatures[key] = fp
                    accepted[key] = record
                    print(key, "clear", flush=True)
                except (AssertionError, ValueError, KeyError, IndexError) as error:
                    reason = type(error).__name__ + " " + str(error)[:160]
                    rejected.append(dict(key=key, reason=reason, **record))
                    print(key, reason, flush=True)
    save(HOME / "screen.json", {"suites": suites, "rejected": rejected})
    save(HOME / "audit.json", accepted)


def partitions():
    if not (HOME / "audit.json").exists():
        return {}
    return {k: r["part"] for k, r in read(HOME / "audit.json").items()}


PART = partitions()
SPLITS = {p: [k for k, v in PART.items() if v == p] for p in PINS}


def authorize(enroll=False):
    import local_certification as cert

    owner = read(HOME / "authorization.json")
    assert owner["owner"] == "Lee Farrand <lee@leefarrand.com>" and owner["date"] == "2026-12-29"
    assert owner["models"] == REVISIONS == {m: read(ROOT / "models" / (m + ".lock"))["revision"] for m in MODELS}
    assert owner["training_approved"] is True and owner["release_approved"] is False
    assert owner["audit_sha256"] == sha(HOME / "audit.json") and owner["partitions"] == PART
    assert owner["screen_sha256"] == sha(HOME / "screen.json") and owner["synthetic_max_percent"] == 15
    rows = read(HOME / "audit.json")
    groups = [{rows[k]["owner"] for k in SPLITS[p]} for p in PINS]
    assert len(set.union(*groups)) == sum(map(len, groups))
    assert len(groups[0]) >= 15 and len(groups[1]) == 4 and len(groups[2]) >= 5
    projects = {k: SRC / k for k in rows} | {n: ROOT / "models" / n for n in MODELS}
    projects["item633"] = ROOT / "circuits"
    for key, project in projects.items():
        ledger = cert.Ledger(cert.cm.CircuitMemory(HOME / "item625", project, allow_write=["v3-local"]))
        rights = json.dumps([key, sha(HOME / "authorization.json"), "no release"])
        training = key not in PART or PART[key] == "train"
        if enroll and not ledger.audit():
            ledger.grant(
                rows[key]["owner"] if key in rows else key,
                rights,
                training=training,
                capture=True,
                use=True,
                evaluation=True,
            )
        grant = ledger.audit()[-1]["grant"]
        assert cert.permits(grant, "capture", "use", "evaluation")
        assert grant["training"] == training and grant["rights"] == cert.digest(rights)
        assert (
            grant["family"] == cert.family_id(rows[key]["owner"] if key in rows else key)
            and not grant["recipients"]
        )
    return rows


if __name__ == "__main__" and sys.argv[1] == "audit":
    assert not (HOME / "authorization.json").exists()
    audit()
if __name__ == "__main__" and sys.argv[1] == "enroll":
    print("Checked private grants", sorted(authorize(True)))


def verify_table(row):
    """Reconstruct the gold answer directly from visible evidence, including ordered labels."""
    table = {}
    for line in row["prompt"].splitlines()[1:5]:
        label, pin, node, *value = line.split()
        table[pin] = (label.strip("[]"), node, " ".join(value))
    assert len(table) == 4 and list(table) == row["rows"]
    query = row["query"]
    if any(p not in table for p in query):
        expected = "UNKNOWN"
    elif len(query) == 1:
        label, _, value = table[query[0]]
        if not value:
            expected = "UNKNOWN"
        else:
            expected = f"{value} [{label}]"
    else:
        (l1, a, _), (l2, b, _) = (table[p] for p in query)
        expected = ("SAME" if a == b else "DIFFERENT") + f" [{l1},{l2}]"
    assert row["chosen"] == expected and row["unknown"] == (expected == "UNKNOWN")
    assert row["rejected"] != expected
