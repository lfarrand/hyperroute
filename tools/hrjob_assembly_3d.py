# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Compile a studio pipeline into gated release jobs. Render in a private snapshot."""
from __future__ import annotations

import hashlib
import io
from pathlib import Path
import tempfile
import zipfile

NATIVE = {"sheets", "assembly_pdf", "assembly_html"}
FORMATS = {"gerber": "gerber", "nc-drill": "drill", "ipc-2581": "ipc2581", "odb++": "odbpp",
           "bom": "bom", "cpl": "cpl", "drawings": "sheets",
           "assembly-pdf": "assembly_pdf", "assembly-html": "assembly_html"}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def expand(file, raw, decode, local):
    """The policy supplies pins and mandatory jobs. A pipeline cannot relax either."""
    recipe = decode(raw)
    if (not isinstance(recipe, dict) or recipe.keys() != {"schema_version", "outputs"}
            or type(recipe["schema_version"]) is not int or recipe["schema_version"] != 1
            or not isinstance(recipe["outputs"], list) or not recipe["outputs"]):
        raise ValueError("Invalid or empty .hrjob")
    policy = file.with_name("kr_release.json")
    config = policy.read_bytes()
    spec = decode(config)
    if (not isinstance(spec, dict) or spec.keys() != {"schema_version", "release_id", "inputs", "profile"}
            or not isinstance(spec["inputs"], dict)):
        raise ValueError("Invalid kr_release.json")
    spec["project"] = local(file.stem, True)
    jobs = spec["jobs"] = []

    def add(key, kind, needs, output=None, **kwargs):
        jobs.append(dict(id=key, kind=kind, needs=needs, output=output or key, **kwargs))

    add("resources", "resources", [])
    for gate in ("audit", "erc", "drc"):
        add(gate, gate, ["resources"])
    variants, plots, ids = set(), {}, set()
    for row in recipe["outputs"]:
        if (not isinstance(row, dict) or row.keys() != {"id", "format", "layers", "variants"}
                or row["layers"] != [] or not isinstance(row["variants"], list) or not row["variants"]):
            raise ValueError("Expected an output with variant bindings and all layers")
        name = local(row["id"], True)
        if not isinstance(row["format"], str) or row["format"] not in FORMATS:
            raise ValueError("Unknown .hrjob output format")
        kind = FORMATS[row["format"]]
        if name.lower() in ids:
            raise ValueError("Duplicate output ID")
        ids.add(name.lower())
        bound = set()
        for variant in row["variants"]:
            if variant == "base" or variant in bound:
                raise ValueError("Reserved or duplicate variant")
            bound.add(variant)
            tag = local(variant, True) if variant != "" else "base"
            variants.add(tag)
            if kind not in {"gerber", "drill"}:
                suffix = "variant-" + variant if variant else "base"
                add(name + "-" + suffix, kind, ["audit", "erc", "drc"], name + "/" + suffix, variant=tag)
        if kind in {"gerber", "drill"}:
            plots[kind] = name
            add(name, kind, ["audit", "erc", "drc"])
    if plots:
        add("verify", "verify", sorted(plots.values()))
    add("archive_zip", "archive_zip", [job["id"] for job in jobs], "release.zip")
    spec["variants"] = sorted(variants)
    pins = spec["inputs"]
    for path, data in ((file, raw), (policy, config)):
        if path.name in pins:
            raise ValueError("The runner pins the pipeline and policy")
        pins[path.name] = sha(data)
    if any(job["kind"] == "sheets" for job in jobs):
        template = file.with_name("kr_drawing.json")
        pins.setdefault(template.name, sha(template.read_bytes()))
    return spec


def verify_parts(board, spec, parts, assembly):
    """A replacement audit and matching CSVs must not override a pinned DNP decision."""
    variants = ["" if name == "base" else name for name in spec["variants"]]
    if parts != assembly.compare_variants(board, board.with_suffix(".kicad_sch"), variants):
        raise ValueError("Assembly differs from the saved PCB or schematic")
    for rows in parts.values():
        assembly._validate(rows)
    # A free-text DNP property can conflict with the actual KiCad fit flags.
    # Do not guess whether a variant overrides an informal instruction.
    for fp in assembly._root(board, "kicad_pcb").find_all("footprint"):
        for prop in fp.find_all("property"):
            if prop.atom(1).lower() == "dnp" and prop.atom(2).strip().lower() in {"yes", "true", "1"}:
                raise ValueError("Use KiCad DNP flags instead of a DNP property")


def render(command, renderer, board, directory, decode):
    """Run once for all native jobs. The helper has no output cache."""
    command(board.parent, renderer, board, board.with_suffix(".hrjob"), directory)
    manifest = decode((directory / "jobset-manifest.json").read_bytes())
    if manifest["board_sha256"] != sha(board.read_bytes()):
        raise ValueError("Stale native render")
    return {entry["path"]: entry["sha256"] for entry in manifest["files"]}


def collect(job, directory, hashes):
    path = directory / job["output"]
    files = {}
    for item in sorted(path.iterdir()):
        data = item.read_bytes()
        if sha(data) != hashes[item.relative_to(directory).as_posix()]:
            raise ValueError("Changed native render")
        files[item.name] = data
    return files


def check(job, files, spec, decode):
    kind = job["kind"]
    if kind == "sheets":
        record = decode(files["drawing.json"])
        variant = "" if job["variant"] == "base" else job["variant"]
        pages = {key.split("/")[0] + ".svg" for key in record["items"]}
        if (record["releasable"] is not True or record["variant"] != variant or not pages
                or record["board_sha256"] != spec["inputs"][spec["project"] + ".kicad_pcb"]
                or files.keys() != pages | {"drawing.json", "drawings.pdf"}
                or not files["drawings.pdf"].startswith(b"%PDF-")):
            raise ValueError("Stale or incomplete drawings")
    else:
        pdf = kind == "assembly_pdf"
        name = "assembly.pdf" if pdf else "assembly.html"
        data = files[name]
        markers = (b"%PDF-1.4", b"/EmbeddedFiles", b"scene.json", b"startxref", b"%%EOF\n") if pdf else (
            b"<!doctype html>", b"const scene=", b"<canvas", b"onpointermove", b"</script>")
        if (files.keys() != {name} or not all(token in data for token in markers)
                or any(token in data.lower() for token in (b"http:", b"https:", b"src=", b"/uri", b"fetch("))):
            raise ValueError("Invalid offline assembly")


def check_destination(folder, destination):
    path = Path(destination).absolute()
    if path.exists() or path.is_symlink() or folder in path.resolve().parents or path.resolve() == folder:
        raise ValueError("Use a new review directory outside the release")


def review(folder, archive, digest, destination, decode):
    """Give item 789 only the verified members. Never overlay an earlier review."""
    destination = Path(destination)
    check_destination(folder, destination)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        stage = Path(tmp) / "files"
        stage.mkdir()
        with zipfile.ZipFile(io.BytesIO((folder / archive).read_bytes())) as z:
            manifest = z.read("jobset-manifest.json")
            if sha(manifest) != digest:
                raise ValueError("Review manifest changed")
            (stage / "jobset-manifest.json").write_bytes(manifest)
            for job in decode(manifest)["jobs"]:
                for name, expected in job["files"].items():
                    data = z.read(name)
                    if sha(data) != expected:
                        raise ValueError("Review member changed")
                    path = stage / name  # The approved manifest contains validated local paths.
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(data)
        stage.rename(destination)
