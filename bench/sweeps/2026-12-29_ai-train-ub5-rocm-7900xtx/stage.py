"""Read repository tree metadata only. No circuit file is imported or authorized."""
import json
import subprocess
from bases import ROOT

rows = json.loads((ROOT / "sources.json").read_text())
assert len(rows) == 83 and all(r["training_approved"] is False for r in rows)
review = []
for row in rows[:5]:
    assert row["id"] in {"glasgow", "usb-pd", "feast", "ng-rc", "nxp-esc"}
    repo, rev = row["name"], row["revision"]
    cache = ROOT / "trees" / row["id"]
    subprocess.run(["git", "init", "--bare", "-q", str(cache)], check=True)
    git = ["git", "--git-dir", str(cache)]
    subprocess.run(git + ["fetch", "--filter=blob:none", "--depth=1", "--no-tags",
                          f"https://github.com/{repo}.git", rev], check=True)
    tree = subprocess.check_output(git + ["ls-tree", "-r", "-z", rev]).decode()
    files = {}
    for line in tree.strip("\0").split("\0"):
        meta, path = line.split("\t", 1)
        mode, kind, oid = meta.split()
        if row["scope"] and not path.startswith(row["scope"] + "/"):
            continue
        if mode != "100644":
            continue
        if row["id"] == "ng-rc":
            if path.split("/")[-1] not in {"rc-meas-ac.sp", "rc-meas-ac-control.sp"}:
                continue
        elif not path.endswith((".kicad_sch", ".kicad_pcb")):
            continue
        files[path] = oid
    assert files
    review.append(dict(source=row["id"], revision=rev, paths=files, training_approved=False))
    print(repo, len(files))
path = ROOT / "review-only.json"
data = json.dumps(review, indent=2, sort_keys=True)
if path.exists():
    assert path.read_text() == data
else:
    path.write_text(data)
    path.chmod(0o444)
