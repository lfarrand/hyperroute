"""Reproduce the exact upstream inventory. Only local grants can authorize intake."""
import json
import sys
from bases import ROOT, MODELS, sha

MIX = ROOT / "mixed"
SRC = ROOT / "sources"
REVIEW = "9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0"


def check():
    path = SRC / "review.json"
    assert sha(path) == REVIEW
    review = json.loads(path.read_bytes())
    assert sum(len(row["files"]) for row in review.values()) == 29
    for key, row in review.items():
        for rel, digest in row["files"].items():
            file = SRC / key / rel
            assert file.resolve() == file and sha(file) == digest
    return review


if __name__ == "__main__" and sys.argv[1] == "stage":
    import upstream
    upstream.SOURCES = SRC
    upstream.prepare = lambda: None
    upstream.research = lambda: json.loads((ROOT / "sources.json").read_bytes())
    upstream.stage()
    check()
    print(REVIEW)


def authorize(enroll=False):
    """Use Item 625's isolated grant store. Do not silently restore a revoked grant."""
    sys.path.insert(0, str(MIX / "ledger-tools"))
    import local_certification as cert
    review = check()
    evidence = MIX / "authorization.json"
    owner = json.loads(evidence.read_bytes())
    assert owner["training_approved"] is True and owner["release_approved"] is False
    assert owner["review_sha256"] == REVIEW and owner["tier3_max_synthetic_percent"] == 20
    assert owner["sealed_human_only"] is True
    projects = {key: (SRC / key, row["option"]) for key, row in review.items()}
    for name in MODELS:
        base = json.loads((ROOT / "models" / (name + ".lock")).read_bytes())
        assert owner["models"][name] == base["revision"]
        projects[name] = (ROOT / "models" / name, "Apache-2.0")
    projects["original-layouts"] = (ROOT / "routes", "original")
    projects["item633"] = (ROOT / "circuits", "Apache-2.0")
    for key, (project, grant) in projects.items():
        library = MIX / "item625"
        ledger = cert.Ledger(cert.cm.CircuitMemory(library, project, allow_write=["mixed-private"]))
        rights = json.dumps([key, grant, sha(evidence), REVIEW, "local-only"], separators=(",", ":"))
        train = key not in {"usb-pd", "nxp-esc"}
        if enroll and not ledger.audit():
            ledger.grant(key, rights, capture=True, evaluation=True, training=train, use=True)
        record = ledger.audit()[-1]["grant"]
        assert cert.permits(record, "capture", "evaluation", "use")
        assert record["training"] is train and record["rights"] == cert.digest(rights)
        assert not record["recipients"] and record["family"] == cert.family_id(key)
    return review


if __name__ == "__main__" and sys.argv[1] == "enroll":
    print("Verified grants for", sorted(authorize(True)))
