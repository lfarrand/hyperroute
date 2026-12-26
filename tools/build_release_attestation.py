#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Write or verify the release manifest, CycloneDX SBOMs and in-toto statements."""
import argparse
import json
from pathlib import Path
import re
import zipfile

import build_pcm_package as pcm
import check_release_zip as release
import package_release

SIGNED = {"windows-x86_64": "signed", "macos-arm64": "signed and notarized"}


def compiler(build):
    # Read the compiler ID and version from the build that made the router.
    config, = (build / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake")
    text = config.read_text(encoding="utf-8")
    fields = []
    for field in ("ID", "VERSION"):
        match = re.search(r'set\(CMAKE_CXX_COMPILER_' + field + r' "([^"]+)"\)', text)
        if not match:
            raise ValueError(f"Missing CMake compiler {field}")
        fields.append(match[1])
    return " ".join(fields)


def hashes(sha):
    return [{"alg": "SHA-256", "content": sha}]


def sbom(path, sha, platform, toolchain):
    with zipfile.ZipFile(path) as archive:
        files = [{"type": "file", "name": name, "hashes": hashes(pcm.digest(archive.read(name)))}
                 for name in sorted(archive.namelist()) if not name.endswith("/")]
    return {
        "bomFormat": "CycloneDX", "specVersion": "1.5", "version": 1,
        "metadata": {"component": {
            "type": "application", "name": "hyperroute", "version": pcm.VERSION,
            "hashes": hashes(sha), "licenses": [{"license": {"id": pcm.LICENSE}}],
            "properties": [{"name": "hyperroute:archive", "value": path.name},
                           {"name": "hyperroute:platform", "value": platform},
                           {"name": "hyperroute:compiler", "value": toolchain},
                           {"name": "hyperroute:Catch2", "value": "Tests only. Excluded from the archive."}],
        }},
        "components": files,
    }


def statement(path, sha, manifest):
    workflow = pcm.PROJECT + "/blob/" + manifest["commit"] + "/.github/workflows/release.yml"
    return {
        "_type": "https://in-toto.io/Statement/v1",
        "subject": [{"name": path.name, "digest": {"sha256": sha}}],
        "predicateType": "https://slsa.dev/provenance/v1",
        "predicate": {
            "buildDefinition": {
                "buildType": workflow,
                "externalParameters": {"platform": manifest["platform"], "version": pcm.VERSION},
                "internalParameters": {"compiler": manifest["compiler"], "signature": manifest["signature"]},
                "resolvedDependencies": [{"uri": "git+" + pcm.PROJECT + ".git",
                                          "digest": {"gitCommit": manifest["commit"]}}],
            },
            "runDetails": {"builder": {"id": "https://github.com/actions/runner"}},
        },
    }


def record(path, data, verify):
    content = pcm.encode(data)
    if verify:
        if path.read_bytes() != content:
            raise ValueError(f"Release record mismatch: {path.name}")
    else:
        path.write_bytes(content)


def process(folder, platform, commit, toolchain, signature, verify=False):
    if not re.fullmatch("[0-9a-f]{40}", commit) or not toolchain.strip():
        raise ValueError("Supply a full Git commit ID and the compiler.")
    if signature not in ("unsigned", SIGNED.get(platform, "unsigned")):
        raise ValueError(f"Invalid signature status for {platform}")
    manifest = {"commit": commit, "compiler": toolchain, "platform": platform,
                "signature": signature, "sha256": {}}
    suffix = f"v{pcm.VERSION}-{platform}.zip"
    cli = folder / ("hyperroute-" + suffix)
    plugin = folder / ("hyperroute-kicad-plugin-" + suffix)
    package = pcm.package_path(folder, platform)
    pcm.check(package, platform)
    exe = release.exe_name(platform)
    with zipfile.ZipFile(cli) as archive:
        router = archive.read(exe)
    for path, prefixes in ((plugin, ("hyperroute/bin/", "hyperroute_ipc/bin/")), (package, ("plugins/bin/",))):
        with zipfile.ZipFile(path) as archive:
            if any(archive.read(prefix + exe) != router for prefix in prefixes):
                raise ValueError(f"Router mismatch: {path.name}")
    for path in (cli, plugin, package):
        sha = pcm.digest(path.read_bytes())
        manifest["sha256"][path.name] = sha
        record(path.with_suffix(".sbom.json"), sbom(path, sha, platform, toolchain), verify)
        record(path.with_suffix(".provenance.json"), statement(path, sha, manifest), verify)
    record(folder / f"{platform}.manifest.json", manifest, verify)
    return f"{platform} router: {signature}"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=Path("dist"))
    parser.add_argument("--commit", required=True)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--platform", choices=pcm.PLATFORMS)
    action.add_argument("--verify", action="store_true")
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--signature", default="unsigned")
    parser.add_argument("--signed-binary", type=Path, help="Replace the verified router in all three archives.")
    args = parser.parse_args(argv)
    if args.signed_binary:
        if args.signature != SIGNED.get(args.platform):
            parser.error("Supply the correct signature status for this platform.")
    elif args.signature != "unsigned":
        parser.error("A signature status requires --signed-binary")
    if args.verify:
        for platform in pcm.PLATFORMS:
            manifest = json.loads((args.out / f"{platform}.manifest.json").read_bytes())
            print(process(args.out, platform, args.commit, manifest["compiler"], manifest["signature"], True))
    elif args.signed_binary:
        # A signature changes the router bytes. Keep the compiler from the verified build.
        manifest = json.loads((args.out / f"{args.platform}.manifest.json").read_bytes())
        toolchain = manifest["compiler"]
        process(args.out, args.platform, args.commit, toolchain, "unsigned", verify=True)
        epoch = package_release.resolve_source_date_epoch()
        package_release.package_release(args.signed_binary, "v" + pcm.VERSION, args.platform, args.out, epoch)
        pcm.build(args.out, args.platform, args.signed_binary, epoch)
        print(process(args.out, args.platform, args.commit, toolchain, args.signature))
    else:
        print(process(args.out, args.platform, args.commit, compiler(args.build), "unsigned"))


if __name__ == "__main__":
    main()
