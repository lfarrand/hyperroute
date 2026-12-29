"""Record Lee's one-time local authorization against reviewed bytes. No upstream grants implied."""

import json

from bases import REVISIONS, verify_bases
from intake import HOME, PART, SPLITS, read, sha

if __name__ == "__main__":
    assert not (HOME / "opening.json").exists()
    assert [len(SPLITS[p]) for p in ("train", "valid", "sealed")] == [26, 6, 8]
    verify_bases()
    auth = {
        "owner": "Lee Farrand <lee@leefarrand.com>",
        "date": "2026-12-29",
        "approved_utc": "2026-12-29T17:50:00Z",
        "provenance": "Explicit authorization relayed in the ub-5 v4 implementation request",
        "scope": "Local experimental v4 training on train only. No redistribution, share or live activation. "
        "Evaluation only on validation and sealed. No external models, firmware or library files.",
        "partitions": PART,
        "training_approved": True,
        "release_approved": False,
        "models": REVISIONS,
        "synthetic_max_percent": 15,
        "audit_sha256": sha(HOME / "audit.json"),
        "screen_sha256": sha(HOME / "screen.json"),
        "manifests": {f.name: sha(f) for f in (HOME / "manifests").glob("*.json")},
        "source_terms": read(HOME / "audit.json"),
    }
    with (HOME / "authorization.json").open("x") as f:
        json.dump(auth, f, sort_keys=True, indent=2)
