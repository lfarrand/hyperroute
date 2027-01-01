#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Write or verify the release manifest, CycloneDX SBOMs and in-toto statements."""
import argparse
import json
import os
from pathlib import Path
import re
import zipfile

import build_pcm_package as pcm
import check_release_zip as release
import package_ai_runtime as ai
import package_release

SIGNED = {"windows-x86_64": "signed", "macos-arm64": "signed and notarized"}
GITHUB_ACTIONS_BUILDER_ID = "https://github.com/actions/runner"
LOCAL_BUILDER_ID = "urn:hyperroute:builder:local"
BUILDER_ID_RE = re.compile(
    r"^(?:https://[A-Za-z0-9](?:[A-Za-z0-9.-]*[A-Za-z0-9])?(?::[0-9]{1,5})?(?:/[^\s\\]*)?"
    r"|urn:[a-z0-9][a-z0-9-]{0,31}:[A-Za-z0-9._:@/-]+)$"
)


def default_builder_id(env=None):
    source = os.environ if env is None else env
    if source.get("GITHUB_ACTIONS") == "true":
        return GITHUB_ACTIONS_BUILDER_ID
    return LOCAL_BUILDER_ID


def validate_builder_id(builder_id):
    if not isinstance(builder_id, str) or not BUILDER_ID_RE.fullmatch(builder_id):
        raise ValueError("Supply a valid https:// or urn: builder ID.")
    return builder_id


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
    builder_id = manifest["builder_id"]
    recipe = ("/.github/workflows/release.yml" if builder_id == GITHUB_ACTIONS_BUILDER_ID
              else "/tools/build_release_attestation.py")
    build_type = pcm.PROJECT + "/blob/" + manifest["commit"] + recipe
    return {
        "_type": "https://in-toto.io/Statement/v1",
        "subject": [{"name": path.name, "digest": {"sha256": sha}}],
        "predicateType": "https://slsa.dev/provenance/v1",
        "predicate": {
            "buildDefinition": {
                "buildType": build_type,
                "externalParameters": {"platform": manifest["platform"], "version": pcm.VERSION},
                "internalParameters": {"compiler": manifest["compiler"], "signature": manifest["signature"]},
                "resolvedDependencies": [{"uri": "git+" + pcm.PROJECT + ".git",
                                          "digest": {"gitCommit": manifest["commit"]}}],
            },
            "runDetails": {"builder": {"id": builder_id}},
        },
    }


def record(path, data, verify):
    content = pcm.encode(data)
    if verify:
        if path.read_bytes() != content:
            raise ValueError(f"Release record mismatch: {path.name}")
    else:
        path.write_bytes(content)


def process(folder, platform, commit, toolchain, signature, verify=False, builder_id=None, require_runtime=False):
    if not re.fullmatch("[0-9a-f]{40}", commit) or not toolchain.strip():
        raise ValueError("Supply a full Git commit ID and the compiler.")
    if signature not in ("unsigned", SIGNED.get(platform, "unsigned")):
        raise ValueError(f"Invalid signature status for {platform}")
    resolved_builder = validate_builder_id(default_builder_id() if builder_id is None else builder_id)
    manifest = {"builder_id": resolved_builder, "commit": commit, "compiler": toolchain,
                "platform": platform, "signature": signature, "sha256": {}}
    suffix = f"v{pcm.VERSION}-{platform}.zip"
    cli = folder / ("hyperroute-" + suffix)
    plugin = folder / ("hyperroute-kicad-plugin-" + suffix)
    package = pcm.package_path(folder, platform)
    pcm.check(package, platform)
    exe = release.exe_name(platform)
    with zipfile.ZipFile(cli) as archive:
        router = archive.read(exe)
        runtime = ai.release_members(archive, platform, required=require_runtime)
    for path, prefixes in ((plugin, ("hyperroute/bin/", "hyperroute_ipc/bin/")), (package, ("plugins/bin/",))):
        with zipfile.ZipFile(path) as archive:
            if ai.release_members(archive, platform, prefixes[-1]) != runtime:
                raise ValueError(f"AI runtime mismatch: {path.name}")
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
    parser.add_argument("--require-ai-runtime", action="store_true")
    parser.add_argument("--out", type=Path, default=Path("dist"))
    parser.add_argument("--commit", required=True)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--platform", choices=pcm.PLATFORMS)
    action.add_argument("--verify", action="store_true")
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--signature", default="unsigned")
    parser.add_argument("--signed-binary", type=Path, help="Replace the verified router in all three archives.")
    parser.add_argument("--builder-id",
                        help="SLSA builder URI (defaults to GitHub Actions in CI or urn:hyperroute:builder:local locally).")
    args = parser.parse_args(argv)
    try:
        builder_id = validate_builder_id(default_builder_id() if args.builder_id is None else args.builder_id)
    except ValueError as error:
        parser.error(str(error))
    if args.signed_binary:
        if args.signature != SIGNED.get(args.platform):
            parser.error("Supply the correct signature status for this platform.")
    elif args.signature != "unsigned":
        parser.error("A signature status requires --signed-binary")
    if args.verify:
        for platform in pcm.PLATFORMS:
            manifest = json.loads((args.out / f"{platform}.manifest.json").read_bytes())
            print(process(args.out, platform, args.commit, manifest["compiler"], manifest["signature"],
                          True, builder_id=builder_id, require_runtime=args.require_ai_runtime))
    elif args.signed_binary:
        # A signature changes the router bytes. Keep the compiler from the verified build.
        manifest = json.loads((args.out / f"{args.platform}.manifest.json").read_bytes())
        toolchain = manifest["compiler"]
        process(args.out, args.platform, args.commit, toolchain, "unsigned", verify=True, builder_id=builder_id, require_runtime=args.require_ai_runtime)
        epoch = package_release.resolve_source_date_epoch()
        with zipfile.ZipFile(pcm.package_path(args.out, args.platform)) as archive:
            runtime = ai.release_members(archive, args.platform, "plugins/bin/")
        package_release.package_release(args.signed_binary, "v" + pcm.VERSION, args.platform, args.out, epoch,
                                        runtime=runtime)
        pcm.build(args.out, args.platform, args.signed_binary, epoch, runtime=runtime)
        print(process(args.out, args.platform, args.commit, toolchain, args.signature, builder_id=builder_id, require_runtime=args.require_ai_runtime))
    else:
        print(process(args.out, args.platform, args.commit, compiler(args.build), "unsigned",
                      builder_id=builder_id, require_runtime=args.require_ai_runtime))


if __name__ == "__main__":
    main()
