# SPDX-License-Identifier: AGPL-3.0-or-later
"""Pin clean upstream parents. No adapter or optimizer input."""
from stage import M, R, PRIOR, check, sha
import train_m5max_mlx as host

BASES = ("Qwen2.5-1.5B-Instruct", "Qwen3-4B")
REVISIONS = ("989aa7980e4cf806f80c7fef2b1adb7bc71aa306", "1cfa9a7208912126459214e8b04321603b3df60c")
EXPECTED = dict(zip(BASES, (
    "545b8d3f2ddffc124153bcad5d69c3743e23b92fdaac76dd8ba46f2f1e7398b4",
    "0e7510656c2b148a034a9c5bb51469260a5481e795e629fb0c98147c52d21203")))
CONFIG, guard, safe_device = host.CONFIG, host.guard, host.safe_device
encode, digest, environment = host.encode, host.digest, host.environment
PINS = dict(ai_dpo_synthetic=host.PINS["ai_dpo_synthetic"])


def path(name):
    return (R, PRIOR)[BASES.index(name)]/"models"/name


def base_info(name):
    folder = path(name)
    hashes = {}
    for p in folder.iterdir():
        if p.name == ".cache":
            continue
        check(p.is_file() and not p.is_symlink(), "Base entry")
        hashes[p.name] = digest(p)
    checksum = sha(encode(hashes))
    check(checksum == EXPECTED[name] and "Apache License" in (folder/"LICENSE").read_text(), "Parent")
    return dict(id="Qwen/"+name, revision=REVISIONS[BASES.index(name)], sha256=checksum,
                files=hashes, license="Apache-2.0")


def upstream(name):
    """Online audit only. Compare each local file with the pinned upstream Git or LFS object."""
    import hashlib
    from huggingface_hub import HfApi
    base = base_info(name)
    info = HfApi(token=False).model_info(base["id"], revision=base["revision"], files_metadata=True)
    check(info.sha == base["revision"], "Revision")
    for entry in info.siblings:
        key = entry.rfilename
        if key not in base["files"]:
            check(key in (".gitattributes", "README.md"), "Missing parent file")
            continue
        if entry.lfs:
            check(entry.lfs.sha256 == base["files"][key], "LFS mismatch")
        else:
            raw = (path(name)/key).read_bytes()
            check(hashlib.sha1(f"blob {len(raw)}\0".encode()+raw).hexdigest() == entry.blob_id, "Git mismatch")
    check(set(base["files"]) <= {f.rfilename for f in info.siblings}, "Extra parent file")
    print(name, base["revision"], base["sha256"])
