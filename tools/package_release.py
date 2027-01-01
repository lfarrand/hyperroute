#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build deterministic release zip archives (plan item 316).

This tool creates the two release archives for one platform:

  hyperroute-<tag>-<platform>.zip
  hyperroute-kicad-plugin-<tag>-<platform>.zip

Every archive entry uses a fixed UTC timestamp from SOURCE_DATE_EPOCH (or the
HEAD commit time), sorted POSIX paths, fixed Unix file permissions, no extra
fields, and a fixed deflate compression level. Two runs with identical inputs
produce bit-identical zip archives regardless of directory or wall-clock time.

Usage:
  python3 tools/package_release.py --binary PATH --tag TAG --platform NAME --out-dir DIR
"""
from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
import time
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_release_zip  # noqa: E402
import package_ai_runtime as ai  # noqa: E402
import check_version  # noqa: E402
from release_prompt_bundle import cli_files  # noqa: E402

ROOT = check_version.ROOT
# ZIP DOS timestamps cannot represent dates before 1980-01-01 00:00:00 UTC or after 2107-12-31.
ZIP_MIN_EPOCH = 315532800
ZIP_MAX_EPOCH = 4354819198
ZIP_COMPRESS_LEVEL = 9
FILE_MODE_REGULAR = 0o100644
FILE_MODE_EXECUTABLE = 0o100755


def parse_epoch(value: str | int) -> int:
    """Parse a non-negative integer Unix timestamp in seconds."""
    if isinstance(value, bool):
        raise ValueError("epoch must be an integer, not a boolean")
    try:
        epoch = int(str(value).strip(), 10)
    except ValueError as exc:
        raise ValueError(f"invalid SOURCE_DATE_EPOCH value {value!r}") from exc
    if epoch < 0:
        raise ValueError(f"SOURCE_DATE_EPOCH must be non-negative, got {epoch}")
    return epoch


def resolve_source_date_epoch(explicit: str | int | None = None, root: str = ROOT, env=None) -> int:
    """Resolve the archive timestamp from CLI argument, SOURCE_DATE_EPOCH, or Git HEAD."""
    if explicit is not None:
        return parse_epoch(explicit)
    source_env = os.environ if env is None else env
    env_val = source_env.get("SOURCE_DATE_EPOCH")
    if env_val is not None and str(env_val).strip() != "":
        return parse_epoch(env_val)
    try:
        done = subprocess.run(
            ["git", "-C", root, "log", "-1", "--format=%ct"],
            capture_output=True,
            text=True,
            check=False,
        )
    except OSError as exc:
        raise ValueError(f"cannot read commit timestamp from Git: {exc}") from exc
    if done.returncode != 0 or not done.stdout.strip():
        raise ValueError("SOURCE_DATE_EPOCH is not set and Git commit timestamp is not available")
    return parse_epoch(done.stdout.strip())


def zip_date_time(epoch: int) -> tuple[int, int, int, int, int, int]:
    """Convert a Unix epoch to a deterministic UTC ZIP date_time tuple."""
    clamped = min(max(epoch, ZIP_MIN_EPOCH), ZIP_MAX_EPOCH)
    # DOS timestamps store seconds in 2-second steps. Round down to an even second.
    clamped -= clamped % 2
    tm = time.gmtime(clamped)
    return (tm.tm_year, tm.tm_mon, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec)


def _is_executable_member(arcname: str) -> bool:
    base = arcname.rsplit("/", 1)[-1]
    return base in ("hyperroute", "hyperroute.exe", ai.WORKER, ai.WORKER + ".exe",
                    *ai.sdk.TOOLS, *(name + ".exe" for name in ai.sdk.TOOLS))


def write_deterministic_zip(output_path: str, entries: list[tuple[str, str | bytes]], epoch: int) -> str:
    """Write a deterministic zip archive from sorted (arcname, source path or payload) pairs.

    Returns the lowercase SHA-256 hex digest of the written archive.
    """
    date_time = zip_date_time(epoch)
    ordered = sorted(entries, key=lambda pair: pair[0])
    seen: set[str] = set()
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    with zipfile.ZipFile(output_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for arcname, src_path in ordered:
            if "\\" in arcname or arcname.startswith("/") or arcname.endswith("/"):
                raise ValueError(f"invalid archive path {arcname!r}")
            if arcname in seen:
                raise ValueError(f"duplicate archive path {arcname!r}")
            seen.add(arcname)
            if isinstance(src_path, bytes):
                data = src_path
            else:
                with open(src_path, "rb") as f:
                    data = f.read()
            info = zipfile.ZipInfo(filename=arcname, date_time=date_time)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3
            info.create_version = 20
            info.extract_version = 20
            info.flag_bits = 0
            info.internal_attr = 0
            mode = FILE_MODE_EXECUTABLE if _is_executable_member(arcname) else FILE_MODE_REGULAR
            info.external_attr = mode << 16
            info.extra = b""
            info.comment = b""
            zf.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=ZIP_COMPRESS_LEVEL)
    return sha256_file(output_path)


def sha256_file(path: str) -> str:
    """Return the lowercase SHA-256 hex digest of a file."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()


def cli_entries(binary_path: str, platform: str, root: str = ROOT) -> list[tuple[str, str]]:
    """Return (arcname, source_path) pairs for the command-line release zip."""
    exe = check_release_zip.exe_name(platform)
    return [
        (exe, binary_path),
        ("LICENSE", os.path.join(root, "LICENSE")),
        ("NOTICE", os.path.join(root, "NOTICE")),
        ("README.md", os.path.join(root, "README.md")),
        *((name, os.path.join(root, name)) for name in cli_files(root)),
    ]


def plugin_entries(binary_path: str, platform: str, root: str = ROOT) -> list[tuple[str, str]]:
    """Return (arcname, source_path) pairs for the KiCad plugin release zip."""
    exe = check_release_zip.exe_name(platform)
    entries: list[tuple[str, str]] = [
        ("LICENSE", os.path.join(root, "LICENSE")),
        ("NOTICE", os.path.join(root, "NOTICE")),
        ("hyperroute/bin/" + exe, binary_path),
        ("hyperroute/drc_physical_compare.py", os.path.join(root, "tools", "drc_physical_compare.py")),
        ("hyperroute/kicad_roundtrip.py", os.path.join(root, "tools", "kicad_roundtrip.py")),
    ]
    plugin_dir = os.path.join(root, check_release_zip.PLUGIN_DIR)
    for name in check_release_zip.plugin_sources(root):
        entries.append(("hyperroute/" + name, os.path.join(plugin_dir, name)))
    ipc_files = check_release_zip.ipc_sources(root)
    if ipc_files:
        ipc_dir = os.path.join(root, check_release_zip.IPC_DIR)
        for name in ipc_files:
            entries.append(("hyperroute_ipc/" + name, os.path.join(ipc_dir, name)))
        for name in check_release_zip.IPC_SHARED:
            entries.append(("hyperroute_ipc/" + name, os.path.join(root, "tools", name)))
        entries.append(("hyperroute_ipc/bin/" + exe, binary_path))
    return entries


def package_release(binary_path: str, tag: str, platform: str, out_dir: str,
                    epoch: int, root: str = ROOT, *, runtime=None) -> dict[str, dict[str, object]]:
    """Build both deterministic release zips and return their paths, hashes, and sizes."""
    if not os.path.isfile(binary_path):
        raise ValueError(f"binary does not exist: {binary_path}")
    with open(os.path.join(root, "CMakeLists.txt"), encoding="utf-8") as f:
        version = check_version.cmake_version(f.read())
    if version is None:
        raise ValueError("no project(... VERSION x.y.z) in CMakeLists.txt")
    tag_err = check_version.tag_problem(tag, version)
    if tag_err:
        raise ValueError(tag_err)

    os.makedirs(out_dir, exist_ok=True)
    cli_name = f"hyperroute-{tag}-{platform}.zip"
    plugin_name = f"hyperroute-kicad-plugin-{tag}-{platform}.zip"
    cli_path = os.path.join(out_dir, cli_name)
    plugin_path = os.path.join(out_dir, plugin_name)

    cli = cli_entries(binary_path, platform, root)
    plugin = plugin_entries(binary_path, platform, root)
    if runtime:
        cli.extend(runtime.items())
        plugin.extend(("hyperroute_ipc/bin/" + name, data) for name, data in runtime.items())
    cli_hash = write_deterministic_zip(cli_path, cli, epoch)
    plugin_hash = write_deterministic_zip(plugin_path, plugin, epoch)
    return {
        "cli": {"path": cli_path, "name": cli_name, "sha256": cli_hash, "bytes": os.path.getsize(cli_path)},
        "plugin": {"path": plugin_path, "name": plugin_name, "sha256": plugin_hash, "bytes": os.path.getsize(plugin_path)},
    }


def main(argv: list[str], root: str = ROOT) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ai-runtime", help="verified runtime-only ZIP")
    ap.add_argument("--binary", required=True, help="path to the built hyperroute binary")
    ap.add_argument("--tag", required=True, help="release tag matching v<version> in CMakeLists.txt")
    ap.add_argument("--platform", required=True, help="platform label such as linux-x86_64 or macos-arm64")
    ap.add_argument("--out-dir", required=True, help="output directory for the release zip archives")
    ap.add_argument("--source-date-epoch", help="Unix timestamp in seconds (defaults to SOURCE_DATE_EPOCH or Git HEAD)")
    ap.add_argument("--root", default=root, help="repository root directory")
    try:
        args = ap.parse_args(argv)
    except SystemExit as exc:
        return 64 if exc.code else 0
    try:
        epoch = resolve_source_date_epoch(args.source_date_epoch, root=args.root)
        result = package_release(args.binary, args.tag, args.platform, args.out_dir, epoch, root=args.root,
                                 runtime=ai.release_files(args.ai_runtime, args.platform))
    except (OSError, ValueError) as exc:
        print(f"FAIL: {exc}")
        return 1
    for kind in ("cli", "plugin"):
        item = result[kind]
        print(f"ok: {item['name']} sha256={item['sha256']} bytes={item['bytes']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
