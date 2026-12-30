"""Lock validation choices, board split and evaluation code before releasing test inputs."""

import json
from pathlib import Path

from intake import HOME, MODELS, PART, authorize, read, sha
from network import FILE, OUT


def freeze():
    authorize()
    from bases import inventory
    from heldout_corpus import fingerprint_file
    from intake import SRC, exclusions

    blocked, _ = exclusions()
    for pcb in (HOME.parent / "ub5/sources").glob("*/*.kicad_pcb"):
        blocked[fingerprint_file(pcb)["geometry_hash"]] = "prior"
    for key, row in read(HOME / "audit.json").items():
        assert sha(SRC / key / row["path"]) == row["sha256"]
        assert {row["geometry"], row["sha256"]}.isdisjoint(blocked)
    for name in MODELS:
        assert inventory(name) == read(HOME / "models" / (name + ".lock"))["files"]
        assert (HOME / name / "cpu.json").exists()
    assert not (HOME / "gates").exists()
    seal = HOME / "opening.json"
    assert not any((HOME / f / "sealed.json").exists() for f in ("graphs", "examples", *MODELS))
    onnx = sha(OUT / "a" / FILE)
    for trial in ("a", "b"):
        assert onnx == sha(OUT / trial / FILE) == read(OUT / trial / "fit.json")["sha256"]
    selection = read(HOME / "selection.json")
    for name in MODELS:
        row = selection[name]
        assert sha(HOME / name / row["choice"] / "adapter_model.safetensors") == row["sha256"]
        assert sha(HOME / name / row["choice"] / "adapter_config.json") == row["config"]
    support = {p.name: sha(p) for p in (HOME / "support").glob("*.py")}
    snapshot = {
        "support": support,
        "bridge": sha(HOME / "check"),
        "synthetic": sha(HOME / "graphs/synthetic.json"),
        "part": PART,
        "selection": sha(HOME / "selection.json"),
        "onnx": onnx,
        "audit": sha(HOME / "audit.json"),
        "preferred": selection["preferred"],
        "development": {
            f"{p}/{split}": sha(HOME / p / (split + ".json"))
            for p in ("graphs", "examples")
            for split in ("train", "valid")
        },
        "code": {p.name: sha(p) for p in Path(__file__).parent.iterdir() if p.suffix in (".py", ".cpp", ".sh")},
    }
    with seal.open("x") as f:
        json.dump(snapshot, f, sort_keys=True)
    seal.chmod(0o444)
    print("Locked", sha(seal))


if __name__ == "__main__":
    freeze()
