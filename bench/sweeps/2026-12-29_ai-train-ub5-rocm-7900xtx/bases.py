"""Download only pinned base assets, verify Hub object IDs and keep a SHA-256 inventory."""
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path.home() / "hr-ai-training/ub5"
MODELS = ["Qwen2.5-1.5B-Instruct", "Qwen3-4B-Instruct-2507"]


def sha(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def inventory(model):
    folder = ROOT / "models" / model
    return {f.name: sha(f) for f in sorted(folder.iterdir())}


def fetch(model):
    repo = "Qwen/" + model
    revision, = [r["revision"] for r in json.loads((ROOT / "sources.json").read_text())
                 if r["name"] == repo and r["redistributable_weights"] is True]
    folder = ROOT / "models" / model
    folder.mkdir(parents=True, exist_ok=True)
    curl = ["curl", "-fsSL", "--retry", "5"]
    data = json.loads(subprocess.check_output(curl + [
        f"https://huggingface.co/api/models/{repo}/revision/{revision}?blobs=true"]))
    assert data["sha"] == revision and data["cardData"]["license"] == "apache-2.0"
    for obj in data["siblings"]:
        name = obj["rfilename"]
        if "/" in name or not (name.endswith((".safetensors", ".json", ".txt")) or name == "LICENSE"):
            continue
        path = folder / name
        if not path.exists() or path.stat().st_size != obj["size"]:
            print(model, name, flush=True)
            subprocess.run(curl + ["-C", "-", "-o", str(path),
                                   f"https://huggingface.co/{repo}/resolve/{revision}/{name}"], check=True)
        assert path.stat().st_size == obj["size"]
        if "lfs" in obj:
            assert sha(path) == obj["lfs"]["sha256"]
        else:
            blob = f"blob {obj['size']}\0".encode() + path.read_bytes()
            assert hashlib.sha1(blob).hexdigest() == obj["blobId"]
    manifest = dict(revision=revision, files=inventory(model))
    (folder.parent / (model + ".lock")).write_text(json.dumps(manifest, sort_keys=True))


if __name__ == "__main__":
    for model in MODELS:
        fetch(model)
