#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Package and verify standalone deterministic HyperRoute GUI release zips.

Creates one standalone GUI archive per platform outside the nine fixed-layout
router/plugin/PCM archives checked by tools/check_reproducible.py:

  hyperroute-gui-<tag>-linux-x86_64.zip
  hyperroute-gui-<tag>-macos-arm64.zip
  hyperroute-gui-<tag>-windows-x86_64.zip

Each archive bundles the desktop GUI binary (or macOS hyperroute-gui.app),
sibling hyperroute CLI and hyperroute-ai-worker binaries, offline setup/
resources, LICENSE, NOTICE, and README.md. On macOS, non-system dynamic
libraries (such as Homebrew libglfw) are copied into Contents/Frameworks/ and
rewritten to @executable_path/../Frameworks/ so the app runs cleanly on any
Apple Silicon Mac without Homebrew installed.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_release_zip  # noqa: E402
import check_version  # noqa: E402
import package_ai_runtime as ai  # noqa: E402
import package_release  # noqa: E402

ROOT = check_version.ROOT
MAC_BIN = "hyperroute-gui.app/Contents/MacOS/"
MAC_RES = "hyperroute-gui.app/Contents/Resources/"
SETUP_LINK = "../Resources/setup"
SUPPORTED_PLATFORMS = ("linux-x86_64", "macos-arm64", "windows-x86_64")
MACOS_SYSTEM_PREFIXES = (
    "/System/Library/",
    "/usr/lib/",
    "@executable_path/",
    "@loader_path/",
    "@rpath/",
)


def gui_exe_name(platform: str) -> str:
    if platform not in SUPPORTED_PLATFORMS:
        raise ValueError(f"unsupported platform: {platform!r}")
    return "hyperroute-gui.exe" if platform == "windows-x86_64" else "hyperroute-gui"


def worker_exe_name(platform: str) -> str:
    if platform not in SUPPORTED_PLATFORMS:
        raise ValueError(f"unsupported platform: {platform!r}")
    return "hyperroute-ai-worker.exe" if platform == "windows-x86_64" else "hyperroute-ai-worker"


def is_macos_system_dylib(dep_path: str) -> bool:
    return any(dep_path.startswith(prefix) for prefix in MACOS_SYSTEM_PREFIXES)


def parse_otool_deps(otool_output: str, self_path: str = "") -> list[str]:
    """Return ordered unique non-system dylib paths reported by `otool -L`."""
    deps: list[str] = []
    seen: set[str] = set()
    self_base = os.path.basename(self_path) if self_path else ""
    lines = otool_output.splitlines()
    for line in lines[1:]:
        stripped = line.strip()
        if not stripped:
            continue
        dep = stripped.split(" (", 1)[0].strip()
        if not dep or is_macos_system_dylib(dep):
            continue
        if self_base and os.path.basename(dep) == self_base and dep.endswith(".dylib"):
            continue
        if dep not in seen:
            seen.add(dep)
            deps.append(dep)
    return deps


def bundle_macos_dylibs(app_dir: Path, runner=subprocess.run) -> list[str]:
    """Copy non-system dylibs into Contents/Frameworks/ and rewrite install names."""
    app = Path(app_dir)
    macos_dir = app / "Contents" / "MacOS"
    frameworks_dir = app / "Contents" / "Frameworks"
    if not macos_dir.is_dir():
        raise ValueError(f"macOS app missing Contents/MacOS: {app}")

    queue: list[Path] = []
    for name in ("hyperroute-gui", "hyperroute", "hyperroute-ai-worker"):
        cand = macos_dir / name
        if cand.is_file():
            queue.append(cand)
    if not queue:
        raise ValueError(f"no executables found in {macos_dir}")

    bundled: dict[str, Path] = {}
    scanned: set[Path] = set()

    while queue:
        binary = queue.pop(0)
        if binary in scanned:
            continue
        scanned.add(binary)
        res = runner(["otool", "-L", str(binary)], capture_output=True, text=True, check=False)
        if res.returncode != 0:
            raise ValueError(f"otool -L failed for {binary}: {res.stderr.strip()}")
        deps = parse_otool_deps(res.stdout, str(binary))
        for dep in deps:
            dep_name = os.path.basename(dep)
            target = frameworks_dir / dep_name
            if dep_name not in bundled:
                src = Path(dep).resolve()
                if not src.is_file():
                    raise ValueError(f"missing referenced dylib {dep} for {binary}")
                frameworks_dir.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, target)
                os.chmod(target, 0o755)
                id_res = runner(
                    ["install_name_tool", "-id", f"@executable_path/../Frameworks/{dep_name}", str(target)],
                    capture_output=True, text=True, check=False,
                )
                if id_res.returncode != 0:
                    raise ValueError(f"install_name_tool -id failed for {target}: {id_res.stderr.strip()}")
                bundled[dep_name] = target
                queue.append(target)
            chg_res = runner(
                ["install_name_tool", "-change", dep, f"@executable_path/../Frameworks/{dep_name}", str(binary)],
                capture_output=True, text=True, check=False,
            )
            if chg_res.returncode != 0:
                raise ValueError(f"install_name_tool -change failed for {binary}: {chg_res.stderr.strip()}")

    if bundled:
        sign_res = runner(
            ["codesign", "--force", "--deep", "--sign", "-", str(app)],
            capture_output=True, text=True, check=False,
        )
        if sign_res.returncode != 0:
            raise ValueError(f"ad-hoc codesign failed for {app}: {sign_res.stderr.strip()}")

    for binary in sorted(scanned):
        chk = runner(["otool", "-L", str(binary)], capture_output=True, text=True, check=False)
        if chk.returncode != 0:
            raise ValueError(f"post-bundle otool -L failed for {binary}: {chk.stderr.strip()}")
        leftover = parse_otool_deps(chk.stdout, str(binary))
        if leftover:
            raise ValueError(f"non-system dylibs still referenced by {binary}: {leftover}")

    return sorted(bundled.keys())


def _walk_directory(src_dir: Path, arc_prefix: str, exec_checker) -> list[tuple[str, str, bool]]:
    items: list[tuple[str, str, bool]] = []
    for root_str, dirs, files in os.walk(src_dir):
        dirs.sort()
        files.sort()
        rel_root = Path(root_str).relative_to(src_dir)
        for fname in files:
            full = Path(root_str) / fname
            rel_posix = (rel_root / fname).as_posix() if str(rel_root) != "." else fname
            arc = f"{arc_prefix}/{rel_posix}" if arc_prefix else rel_posix
            items.append((arc, str(full), bool(exec_checker(arc, full))))
    return items


def _find_setup_dir(build_dir: Path, macos_app: Path | None = None) -> Path:
    candidates: list[Path] = []
    if macos_app is not None:
        candidates.append(macos_app / "Contents" / "MacOS" / "setup")
    candidates.append(build_dir / "setup")
    for cand in candidates:
        if (cand / "starter.kicad_pcb").is_file():
            return cand
    raise ValueError(f"missing setup/starter.kicad_pcb in {[str(c) for c in candidates]}")


def _is_gui_exec(arcname: str, src_path: Path) -> bool:
    base = arcname.rsplit("/", 1)[-1]
    if base in (
        "hyperroute", "hyperroute.exe",
        "hyperroute-gui", "hyperroute-gui.exe",
        "hyperroute-ai-worker", "hyperroute-ai-worker.exe",
    ):
        return True
    if base.endswith(".dylib") or base.endswith(".so"):
        return True
    try:
        return bool(os.stat(src_path).st_mode & 0o111) and "/Contents/MacOS/" in f"/{arcname}"
    except OSError:
        return False


def stage_macos_app(app_dir: Path, build_dir: Path, *, bundle_dylibs: bool = False,
                    runner=subprocess.run) -> list[str]:
    """Copy sibling router, AI worker, and setup/ into hyperroute-gui.app/Contents/MacOS."""
    app = Path(app_dir)
    macos_dir = app / "Contents" / "MacOS"
    if not (macos_dir / "hyperroute-gui").is_file():
        raise ValueError(f"missing macOS GUI binary: {macos_dir / 'hyperroute-gui'}")

    for name in ("hyperroute", "hyperroute-ai-worker"):
        src = Path(build_dir) / name
        if not src.is_file():
            raise ValueError(f"missing sibling binary for macOS app: {src}")
        dst = macos_dir / name
        if not dst.is_file() or dst.resolve() != src.resolve():
            shutil.copy2(src, dst)
            os.chmod(dst, 0o755)

    setup_src = _find_setup_dir(Path(build_dir), app)
    setup_dst = macos_dir / "setup"
    if setup_src.resolve() != setup_dst.resolve():
        if setup_dst.exists():
            shutil.rmtree(setup_dst)
        shutil.copytree(setup_src, setup_dst)

    if bundle_dylibs:
        return bundle_macos_dylibs(app, runner=runner)
    return []


def collect_gui_entries(build_dir: str | Path, platform: str, root: str | Path = ROOT,
                        macos_app: str | Path | None = None) -> list[tuple[str, str, bool]]:
    """Collect deterministic (arcname, src_path, is_exec) entries for one platform GUI zip."""
    bdir = Path(build_dir)
    rdir = Path(root)
    if platform not in SUPPORTED_PLATFORMS:
        raise ValueError(f"unsupported platform: {platform!r}")

    entries: list[tuple[str, str, bool]] = []
    for doc in ("LICENSE", "NOTICE", "README.md"):
        doc_path = rdir / doc
        if not doc_path.is_file():
            raise ValueError(f"missing repository document: {doc_path}")
        entries.append((doc, str(doc_path), False))

    if platform == "macos-arm64":
        app = Path(macos_app) if macos_app else (bdir / "hyperroute-gui.app")
        if not (app / "Contents" / "Info.plist").is_file():
            raise ValueError(f"missing macOS app bundle Info.plist: {app}")
        entries.extend(_walk_directory(app, "hyperroute-gui.app", _is_gui_exec))
        seen = {arc for arc, _, _ in entries}
        for name in ("hyperroute", "hyperroute-ai-worker"):
            arc = f"hyperroute-gui.app/Contents/MacOS/{name}"
            if arc not in seen:
                src = bdir / name
                if not src.is_file():
                    raise ValueError(f"missing sibling binary: {src}")
                entries.append((arc, str(src), True))
                seen.add(arc)
        if (app/"Contents/MacOS/setup").is_symlink():
            entries.append((MAC_BIN + "setup", SETUP_LINK.encode(), False))
        elif MAC_BIN + "setup/starter.kicad_pcb" not in seen:
            setup_dir = _find_setup_dir(bdir, app)
            for item in _walk_directory(setup_dir, "hyperroute-gui.app/Contents/MacOS/setup", lambda *_: False):
                if item[0] not in seen:
                    entries.append(item)
                    seen.add(item[0])
        return entries

    gui_bin = bdir / gui_exe_name(platform)
    router_bin = bdir / check_release_zip.exe_name(platform)
    worker_bin = bdir / worker_exe_name(platform)
    for label, path in (("GUI binary", gui_bin), ("router binary", router_bin), ("AI worker binary", worker_bin)):
        if not path.is_file():
            raise ValueError(f"missing {label}: {path}")
        entries.append((path.name, str(path), True))

    setup_dir = _find_setup_dir(bdir)
    entries.extend(_walk_directory(setup_dir, "setup", lambda *_: False))
    return entries


def seal_runtime(app, runtime, runner):
    """Keep the original signatures of the verified worker, tools and libraries."""
    binaries, resources = app/"Contents/MacOS", app/"Contents/Resources"
    # codesign treats every file in MacOS as code. ZIP cannot store the
    # extended attributes it uses for Python scripts and other data files.
    setup = binaries/"setup"
    setup.rename(resources/"setup")
    setup.symlink_to(SETUP_LINK, target_is_directory=True)
    for name, data in runtime.items():
        folder = resources if name.endswith((".json", ".txt")) else binaries
        path = folder/name
        path.write_bytes(data)
        path.chmod(0o755 if package_release._is_executable_member(name) else 0o644)
    runner(["codesign", "--force", "--sign", "-", str(app)], check=True)


def write_deterministic_gui_zip(output_path: str | Path, entries: list[tuple[str, str | bytes, bool]], epoch: int) -> str:
    """Write a deterministic zip preserving executable modes for binaries and dylibs."""
    date_time = package_release.zip_date_time(epoch)
    ordered = sorted(entries, key=lambda item: item[0])
    seen: set[str] = set()
    out = Path(output_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for arcname, src_path, is_exec in ordered:
            if "\\" in arcname or arcname.startswith("/") or arcname.endswith("/"):
                raise ValueError(f"invalid archive path {arcname!r}")
            if arcname in seen:
                raise ValueError(f"duplicate archive path {arcname!r}")
            seen.add(arcname)
            data = src_path if isinstance(src_path, bytes) else Path(src_path).read_bytes()
            info = zipfile.ZipInfo(filename=arcname, date_time=date_time)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3
            info.create_version = 20
            info.extract_version = 20
            info.flag_bits = 0
            info.internal_attr = 0
            mode = package_release.FILE_MODE_EXECUTABLE if is_exec else package_release.FILE_MODE_REGULAR
            if arcname == MAC_BIN + "setup":
                mode = stat.S_IFLNK | 0o777
            info.external_attr = mode << 16
            info.extra = b""
            info.comment = b""
            zf.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=package_release.ZIP_COMPRESS_LEVEL)
    return package_release.sha256_file(str(out))


def verify_gui_zip(zip_path: str | Path, platform: str, *, run_binaries: bool = False,
                   runner=subprocess.run) -> dict[str, object]:
    """Validate archive structure and optionally extract and run --version on unpacked binaries."""
    if platform not in SUPPORTED_PLATFORMS:
        raise ValueError(f"unsupported platform: {platform!r}")
    zpath = Path(zip_path)
    if not zpath.is_file():
        raise ValueError(f"GUI zip does not exist: {zpath}")

    with zipfile.ZipFile(zpath, "r") as zf:
        names = set(zf.namelist())
        sealed = platform == "macos-arm64" and MAC_BIN + "setup" in names
        if sealed:
            link = zf.getinfo(MAC_BIN + "setup")
            if not stat.S_ISLNK(link.external_attr >> 16) or zf.read(link) != SETUP_LINK.encode():
                raise ValueError("invalid macOS setup link")
            ai.release_members(zf, platform, MAC_BIN, resources=MAC_RES, required=True)
        else:
            ai.release_members(zf, platform, MAC_BIN if platform == "macos-arm64" else "")
        if platform == "macos-arm64":
            required = {
                "LICENSE",
                "NOTICE",
                "README.md",
                "hyperroute-gui.app/Contents/Info.plist",
                "hyperroute-gui.app/Contents/Resources/HyperRoute.icns",
                "hyperroute-gui.app/Contents/MacOS/hyperroute-gui",
                "hyperroute-gui.app/Contents/MacOS/hyperroute",
                "hyperroute-gui.app/Contents/MacOS/hyperroute-ai-worker",
                (MAC_RES if sealed else MAC_BIN) + "setup/starter.kicad_pcb",
            }
            gui_rel = "hyperroute-gui.app/Contents/MacOS/hyperroute-gui"
            router_rel = "hyperroute-gui.app/Contents/MacOS/hyperroute"
        else:
            gui_rel = gui_exe_name(platform)
            router_rel = check_release_zip.exe_name(platform)
            required = {
                "LICENSE",
                "NOTICE",
                "README.md",
                gui_rel,
                router_rel,
                worker_exe_name(platform),
                "setup/starter.kicad_pcb",
            }

        missing = sorted(required - names)
        if missing:
            raise ValueError(f"GUI zip missing required entries: {missing}")

        for exec_rel in (gui_rel, router_rel):
            info = zf.getinfo(exec_rel)
            if not ((info.external_attr >> 16) & 0o111):
                raise ValueError(f"archive member is not marked executable: {exec_rel}")

        outputs: dict[str, str] = {}
        if run_binaries:
            with tempfile.TemporaryDirectory() as tmp:
                tdir = Path(tmp)
                for info in zf.infolist():
                    dst = tdir / info.filename
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    if sealed and info.filename == MAC_BIN + "setup":
                        dst.symlink_to(SETUP_LINK, target_is_directory=True)
                        continue
                    dst.write_bytes(zf.read(info.filename))
                    mode = info.external_attr >> 16
                    if os.name != "nt" and (mode & 0o111):
                        os.chmod(dst, stat.S_IMODE(mode))
                if sealed:
                    runner(["codesign", "--verify", "--deep", "--strict", str(tdir/"hyperroute-gui.app")], check=True)
                for label, rel in (("gui", gui_rel), ("router", router_rel)):
                    exe = tdir / rel
                    res = runner([str(exe), "--version"], capture_output=True, text=True, check=False, timeout=30)
                    if res.returncode != 0 or not res.stdout.strip():
                        raise ValueError(f"extracted {label} --version failed (rc={res.returncode}): {res.stderr.strip()}")
                    outputs[label] = res.stdout.strip().splitlines()[0]

    return {
        "path": str(zpath),
        "files": len(names),
        "sha256": package_release.sha256_file(str(zpath)),
        "versions": outputs,
    }


def package_gui_release(build_dir: str | Path, tag: str, platform: str, out_dir: str | Path,
                        epoch: int, root: str | Path = ROOT, macos_app: str | Path | None = None,
                        *, bundle_dylibs: bool = False, verify: bool = False, runtime=None,
                        run_binaries: bool = False, runner=subprocess.run) -> dict[str, object]:
    """Stage (if macOS), build, and optionally verify the deterministic GUI release zip."""
    with open(Path(root) / "CMakeLists.txt", encoding="utf-8") as f:
        version = check_version.cmake_version(f.read())
    if version is None:
        raise ValueError("no project(... VERSION x.y.z) in CMakeLists.txt")
    tag_err = check_version.tag_problem(tag, version)
    if tag_err:
        raise ValueError(tag_err)

    bundled_dylibs: list[str] = []
    if platform == "macos-arm64":
        app = Path(macos_app) if macos_app else (Path(build_dir) / "hyperroute-gui.app")
        bundled_dylibs = stage_macos_app(app, Path(build_dir), bundle_dylibs=bundle_dylibs, runner=runner)

    zip_name = f"hyperroute-gui-{tag}-{platform}.zip"
    zip_path = Path(out_dir) / zip_name
    with tempfile.TemporaryDirectory() as tmp:
        if runtime and platform == "macos-arm64":
            macos_app = shutil.copytree(app, Path(tmp)/app.name)
            seal_runtime(macos_app, runtime, runner)
        entries = collect_gui_entries(build_dir, platform, root=root, macos_app=macos_app)
        if runtime and platform != "macos-arm64":
            entries = [entry for entry in entries if entry[0] != worker_exe_name(platform)]
            entries.extend((name, data, package_release._is_executable_member(name))
                           for name, data in runtime.items())
        digest = write_deterministic_gui_zip(zip_path, entries, epoch)

    verified = None
    if verify or run_binaries:
        verified = verify_gui_zip(zip_path, platform, run_binaries=run_binaries, runner=runner)

    return {
        "name": zip_name,
        "path": str(zip_path),
        "sha256": digest,
        "bytes": zip_path.stat().st_size,
        "files": len(entries),
        "bundled_dylibs": bundled_dylibs,
        "verified": verified,
    }


def main(argv: list[str], root: str = ROOT) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ai-runtime", help="verified runtime-only ZIP")
    ap.add_argument("--build-dir", required=True, help="CMake build directory containing hyperroute-gui and siblings")
    ap.add_argument("--tag", required=True, help="release tag matching v<version> in CMakeLists.txt")
    ap.add_argument("--platform", required=True, choices=SUPPORTED_PLATFORMS, help="target platform name")
    ap.add_argument("--out-dir", required=True, help="output directory for the GUI zip archive")
    ap.add_argument("--macos-app", help="path to staged hyperroute-gui.app on macOS")
    ap.add_argument("--bundle-macos-dylibs", action="store_true", help="bundle non-system dylibs into macOS .app")
    ap.add_argument("--verify", action="store_true", help="verify zip contents after writing")
    ap.add_argument("--run", action="store_true", help="extract zip and execute --version on unpacked binaries")
    ap.add_argument("--source-date-epoch", help="Unix timestamp in seconds (defaults to SOURCE_DATE_EPOCH or Git HEAD)")
    ap.add_argument("--root", default=root, help="repository root directory")
    try:
        args = ap.parse_args(argv)
    except SystemExit as exc:
        return 64 if exc.code else 0
    try:
        epoch = package_release.resolve_source_date_epoch(args.source_date_epoch, root=args.root)
        result = package_gui_release(
            args.build_dir,
            args.tag,
            args.platform,
            args.out_dir,
            epoch,
            root=args.root,
            runtime=ai.release_files(args.ai_runtime, args.platform),
            macos_app=args.macos_app,
            bundle_dylibs=args.bundle_macos_dylibs,
            verify=args.verify,
            run_binaries=args.run,
        )
    except (OSError, ValueError) as exc:
        print(f"FAIL: {exc}")
        return 1
    print(f"ok: {result['name']} sha256={result['sha256']} bytes={result['bytes']} files={result['files']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
