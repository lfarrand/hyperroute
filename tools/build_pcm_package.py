#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build a KiCad IPC package or check it and its separate download metadata offline."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import stat
import tempfile
import zipfile

import check_release_zip as release
import check_version
import package_ai_runtime as ai
import package_release
from release_prompt_bundle import prompt_files

ROOT = Path(check_version.ROOT)
VERSION = check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
PROJECT = "https://github.com/lfarrand/hyperroute"
IDENTIFIER = "com.github.lfarrand.hyperroute"
LICENSE = "AGPL-3.0-or-later"
PLATFORMS = ("windows-x86_64", "linux-x86_64", "macos-arm64")
# Unmodified KiCad schema from https://go.kicad.org/pcm/schemas/v1 (21 December 2026).
SCHEMA = json.loads(Path(__file__).with_name("pcm-v1.schema.json").read_bytes())


def encode(data):
    return (json.dumps(data, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def validate(value, rule=SCHEMA, path="metadata"):
    """Check the v1 keywords that apply to this package. Accept only local definitions."""
    if "$ref" in rule:
        rule = SCHEMA["definitions"][rule["$ref"].split("/")[-1]]
    types = {"object": dict, "array": list, "string": str, "integer": int}
    if type(value) is not types[rule["type"]] or ("enum" in rule and value not in rule["enum"]):
        raise ValueError(f"{path}: invalid type or value")
    if isinstance(value, dict):
        for key in rule.get("required", []):
            if key not in value:
                raise ValueError(f"{path}: missing {key}")
        for key, child in value.items():
            field = rule.get("properties", {}).get(key)
            for pattern, spec in rule.get("patternProperties", {}).items():
                if re.fullmatch(pattern, key):
                    field = spec
            if field:
                validate(child, field, f"{path}.{key}")
            elif rule.get("additionalProperties") is False:
                raise ValueError(f"{path}: invalid key {key}")
    elif isinstance(value, list):
        duplicate = rule.get("uniqueItems") and len({encode(v) for v in value}) != len(value)
        if len(value) < rule.get("minItems", 0) or duplicate:
            raise ValueError(f"{path}: invalid array")
        for child in value:
            validate(child, rule["items"], path + "[]")
    elif isinstance(value, str):
        if len(value) > rule.get("maxLength", len(value)) or not re.search(rule.get("pattern", ""), value):
            raise ValueError(f"{path}: invalid string")
    elif value < rule.get("minimum", value):
        raise ValueError(f"{path}: below minimum")


def metadata(platform, size):
    # PCM v1 has no AGPL entry. Its open-source category covers other OSI licenses.
    return {"$schema": SCHEMA["$id"], "name": "HyperRoute", "type": "plugin",
            "identifier": IDENTIFIER,
            "description": "Route a board from the KiCad PCB Editor.",
            "description_full": f"HyperRoute IPC plugin and router for {platform}. The license is {LICENSE}.",
            "author": {"name": "Lee Farrand", "contact": {"web": PROJECT}},
            "license": "open-source", "license_spdx": LICENSE, "resources": {"Source": PROJECT},
            "versions": [{"version": VERSION, "status": "testing", "runtime": "ipc",
                          "platforms": [platform.split("-")[0]], "install_size": size,
                          "kicad_version": "10.0", "kicad_version_max": "10.0"}]}


def download(path, platform, size):
    # Only the separate metadata file can contain the download fields.
    data = metadata(platform, size)
    data["versions"][0].update(download_size=path.stat().st_size, download_sha256=digest(path.read_bytes()),
                               download_url=f"{PROJECT}/releases/download/v{VERSION}/{path.name}")
    return data


def payload():
    ipc = ROOT / release.IPC_DIR
    files = {name: ipc / name for name in release.ipc_sources()}
    files.update({name: ROOT / "tools" / name for name in release.IPC_SHARED})
    files.update({name: ROOT / name for name in ("LICENSE", "NOTICE")})
    sources = {"plugins/" + name: source for name, source in files.items()}
    sources["resources/icon.png"] = ROOT / "assets/brand/icons/pcm-64.png"
    sources.update({"plugins/bin/" + name: ROOT / name for name in prompt_files()})
    return sources


def package_path(folder, platform):
    return folder / f"hyperroute-kicad-pcm-v{VERSION}-{platform}.zip"


def check(path, platform):
    if path != package_path(path.parent, platform):
        raise ValueError(f"Incorrect PCM name: {path.name}")
    binary = "plugins/bin/" + release.exe_name(platform)
    with zipfile.ZipFile(path) as archive:
        sources = payload()
        runtime = ai.release_members(archive, platform, "plugins/bin/")
        installed = ["plugins/bin/" + name for name in runtime]
        if sorted(archive.namelist()) != sorted([*sources, *installed, binary, "metadata.json"]):
            raise ValueError(f"Incorrect PCM layout. Expected {binary} and all IPC files.")
        for info in archive.infolist():
            if not stat.S_ISREG(info.external_attr >> 16):
                raise ValueError(f"Expected a regular file: {info.filename}")
        mode = archive.getinfo(binary).external_attr >> 16
        if not archive.read(binary) or not (mode & stat.S_IXUSR):
            raise ValueError(f"Empty or non-executable router: {binary}")
        for member, source in sources.items():
            if archive.read(member) != source.read_bytes():
                raise ValueError(f"Incorrect PCM file: {member}")
        plugin = json.loads(archive.read("plugins/plugin.json"))
        if plugin["identifier"] != IDENTIFIER or plugin["runtime"]["type"] != "python":
            raise ValueError("Incorrect IPC identifier or runtime")
        size = sum(info.file_size for info in archive.infolist() if info.filename != "metadata.json")
        inside = json.loads(archive.read("metadata.json"))
        validate(inside)
        if inside != metadata(platform, size):
            raise ValueError("Incorrect PCM metadata or install_size")
    outside = json.loads(path.with_suffix(".metadata.json").read_bytes())
    validate(outside)
    if outside != download(path, platform, size):
        raise ValueError("Incorrect download metadata, size or SHA-256")


def build(folder, platform, binary, epoch=None, *, runtime=None):
    path = package_path(folder, platform)
    files = payload()
    files["plugins/bin/" + release.exe_name(platform)] = binary
    size = sum(source.stat().st_size for source in files.values())
    if runtime:
        files.update({"plugins/bin/" + name: data for name, data in runtime.items()})
        size += sum(map(len, runtime.values()))
    with tempfile.TemporaryDirectory() as tmp:
        info = Path(tmp) / "metadata.json"
        info.write_bytes(encode(metadata(platform, size)))
        files["metadata.json"] = info
        package_release.write_deterministic_zip(path, list(files.items()),
                                                package_release.resolve_source_date_epoch(epoch))
    path.with_suffix(".metadata.json").write_bytes(encode(download(path, platform, size)))
    check(path, platform)
    return path


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=PLATFORMS)
    parser.add_argument("--out", type=Path, default=Path("dist"))
    parser.add_argument("--source-date-epoch", help="UTC time in seconds for the ZIP files")
    parser.add_argument("--ai-runtime", help="verified runtime-only ZIP")
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--binary", type=Path)
    action.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    if args.check:
        check(package_path(args.out, args.platform), args.platform)
    else:
        build(args.out, args.platform, args.binary, args.source_date_epoch,
              runtime=ai.release_files(args.ai_runtime, args.platform))


if __name__ == "__main__":
    main()
