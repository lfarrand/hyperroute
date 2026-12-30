"""Audit source scope, pins and board geometry outside the worktree."""
from pathlib import Path
import json
import subprocess
import sys
from bases import ROOT, MODELS, sha

HOME = ROOT / "v2"
SRC = HOME / "sources"
REPO = Path(__file__).resolve().parents[3]
TRAIN = ("usb-pd", "poe", "jetson")
VALID = ("urti", "nxp-hub")
SEALED = ("olimex", "hackrf", "motor", "feather", "tinytapeout")
SPLITS = {"train": TRAIN, "valid": VALID, "sealed": SEALED}
PART = {k: p for p, keys in SPLITS.items() for k in keys}
EXCLUDE = {"glasgow", "ddr", "ddr-module", "thor", "adi-fzz", "ng-rc", "feast", "nxp-esc"}


def read(path):
    return json.loads(path.read_bytes())


def save(path, data):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_text(json.dumps(data, sort_keys=True, indent=2, allow_nan=False)+"\n")


def manifest():
    assert sha(ROOT/"sources.json") == "fadf9a21019ddd45f2c7ead0617c87f0d073e3679ce8385218025482c151e1e9"
    rows = read(ROOT / "sources.json")[:18]
    assert set(PART).isdisjoint(EXCLUDE) and {r["id"] for r in rows} == set(PART) | EXCLUDE
    return {r["id"]: r for r in rows}


def git(k, *args):
    return subprocess.check_output(["git", "-C", HOME / "trees" / k, *args])


def collect():
    for key, row in manifest().items():
        if key not in PART:
            continue
        assert row["redistributable_weights"] is True and row["tier"] == "A" and not row["training_approved"]
        rev = row["revision"]
        repo = row["url"].split("/tree/")[0]+".git"
        tree = HOME / "trees" / key
        tree.mkdir(parents=True, exist_ok=True)
        if not (tree / "HEAD").exists():
            git(key, "init", "--bare", "-q")
            git(key, "remote", "add", "origin", repo)
            git(key, "config", "remote.origin.promisor", "true")
            git(key, "config", "remote.origin.partialclonefilter", "blob:none")
        git(key, "fetch", "--filter=blob:none", "--depth=1", "--no-tags", "-q", "origin", rev)
        assert git(key, "rev-parse", "FETCH_HEAD").decode().strip() == rev
        paths = git(key, "ls-tree", "-r", "--name-only", "-z", rev).decode().split("\0")
        scope = (row["scope"]+"/") if row["scope"] else ""
        boards = [p for p in paths if p.startswith(scope) and "/" not in p[len(scope):] and p.endswith(".kicad_pcb")]
        notices = [p for p in paths if p.lower().startswith((scope.lower()+"license", scope.lower()+"notice"))]
        print(key, boards, notices, flush=True)
        assert len(boards) == 1
        save(tree / "paths.json", dict(board=boards[0], notices=notices))


if __name__ == "__main__" and sys.argv[1] == "trees":
    collect()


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


def audit():
    import heldout_corpus as hc
    families, fingerprints = {}, {}
    blocked = set()
    for collection in ("heldout", "heldout2"):
        refs = read(REPO / "bench/corpus" / collection / "manifest.json")
        for rec in refs["boards"]:
            blocked.update((rec["sha256"], rec["project_sha256"], rec["geometry_hash"]))
        if collection == "heldout":
            for suite in refs["reference_suites_checked"]:
                for rec in suite["boards"]:
                    blocked.update((rec["sha256"], rec["geometry_hash"]))
    for key in PART:
        row = manifest()[key]
        paths = read(HOME / "trees" / key / "paths.json")
        evidence = row["evidence_url"].split(row["revision"]+"/")[1]
        grant = fetch(key, row, evidence)
        terms = grant.read_text().lower()
        assert ("apache" in terms if row["license"] == "Apache-2.0" else
                "cern" in terms and "permissive" in terms)
        board = fetch(key, row, paths["board"])
        fp = hc.fingerprint_file(board)
        assert fp["geometry_hash"] not in blocked and fp["sha256"] not in blocked
        for prior in fingerprints.values():
            assert hc.compare_fingerprints(fp, prior)[0] == "distinct"
        fingerprints[key] = fp
        families[key] = dict(path=paths["board"], sha256=fp["sha256"], geometry=fp["geometry_hash"],
                             evidence=evidence, evidence_sha256=sha(grant), license=row["license"],
                             revision=row["revision"], part=PART[key])
        print(key, "pinned, distinct", flush=True)
    save(HOME / "audit.json", families)


def authorize(enroll=False):
    import local_certification as cert
    owner = read(HOME / "authorization.json")
    assert owner["owner"] == "Lee Farrand <lee@leefarrand.com>" and set(owner["exclusions"]) == EXCLUDE
    assert owner["models"] == {m: read(ROOT/"models"/(m+".lock"))["revision"] for m in MODELS}
    assert owner["training_approved"] is True and owner["release_approved"] is False
    assert owner["approved_utc"] == "2026-12-29T15:27:48Z"
    assert owner["audit_sha256"] == sha(HOME / "audit.json") and owner["partitions"] == PART
    rows = read(HOME / "audit.json")
    assert set(rows) == set(PART)
    projects = {k: SRC/k for k in rows} | {n: ROOT/"models"/n for n in MODELS}
    projects["item633"] = ROOT / "circuits"
    for key, project in projects.items():
        ledger = cert.Ledger(cert.cm.CircuitMemory(HOME / "item625", project, allow_write=["v2-local"]))
        rights = json.dumps([key, sha(HOME/"authorization.json"), "no release"])
        training = key not in PART or PART[key] == "train"
        if enroll and not ledger.audit():
            ledger.grant(key, rights, training=training, capture=True, use=True, evaluation=True)
        grant = ledger.audit()[-1]["grant"]
        assert cert.permits(grant, "capture", "use", "evaluation")
        assert grant["training"] == training and grant["rights"] == cert.digest(rights)
        assert grant["family"] == cert.family_id(key) and not grant["recipients"]
    return rows


if __name__ == "__main__" and sys.argv[1] == "audit":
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
        assert value
        expected = f"{value} [{label}]"
    else:
        (l1, a, _), (l2, b, _) = (table[p] for p in query)
        expected = ("SAME" if a == b else "DIFFERENT") + f" [{l1},{l2}]"
    assert row["chosen"] == expected and row["unknown"] == (expected == "UNKNOWN")
    assert row["rejected"] != expected
