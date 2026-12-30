#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Stage or verify prompt-enabled release archives without changing the checkout.

Steward patch specification (the three manifest edits below are executable):
* Extend package_release.cli_entries and check_release_zip.expected("cli")
  with exactly cli_files(). Keep the ordinary plugin ZIP unchanged.
* Extend build_pcm_package.payload before computing either size or digest.
  The CLI resolves tools relative to the executable, including in plugins/bin.
* In .github/workflows/release.yml include this module, the helper sources,
  examples/tutorial and docs/TUTORIAL.md in paths. After packaging, run both
  checkers on the augmented outputs before checksums/signing and run the live
  extraction suite on Linux with KiCad, ngspice, bubblewrap and strace.

Until integrated, run this file with --binary PATH --out DIR or --check --out DIR.
Only temporary copies receive the exact manifest edits. Never loosen a validator
to accept arbitrary extras. The prompt tests themselves are not shipped.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT / "tools") not in sys.path:
    sys.path.insert(0, str(ROOT / "tools"))
HELPERS = (
    "kicad_noswig", "kicad_roundtrip", "session_copper", "visual_report",
    "prompt_ai_translator", "prompt_board_build", "prompt_rf_blocks",
    "prompt_schematic", "prompt_spec", "prompt_studio_ui", "prompt_to_pcb",
)


def prompt_files():
    return [f"tools/{name}.py" for name in HELPERS] + [
        "kicad_plugin/hyperroute_ipc/prompt_studio.py",
        "kicad_plugin/hyperroute_ipc/ai_copilot.py",
        "kicad_plugin/hyperroute_ipc/hr_legacy.py",
    ]


def tutorial_files(root):
    examples = ["examples/tutorial/02_two_layer_bus/two_layer_bus.kicad_dru"]
    for project in ("01_simple_board", "02_two_layer_bus", "03_array_escape"):
        for ext in ("dsn", "kicad_pro", "kicad_pcb"):
            examples.append(f"examples/tutorial/{project}/{project[3:]}.{ext}")
    for name in examples:
        if not (Path(root) / name).is_file():
            raise ValueError(f"Missing tutorial input: {name}")
    return ["docs/TUTORIAL.md", *examples]


def cli_files(root):
    return prompt_files() + tutorial_files(root)



# Exact anchors make upstream drift a staging error. Keep the new expressions
# usable by the steward directly in the corresponding functions.
EDITS = {
    "package_release.py": (
        '        ("README.md", os.path.join(root, "README.md")),',
        '        *((name, os.path.join(root, name)) for name in cli_files(root)),'),
    "check_release_zip.py": (
        '        return sorted([exe, "README.md", "LICENSE", "NOTICE"])',
        '        return sorted([exe, "README.md", "LICENSE", "NOTICE", *cli_files(ROOT)])'),
    "build_pcm_package.py": (
        '    return sources',
        '    sources.update({"plugins/bin/" + name: ROOT / name for name in prompt_files()})\n'
        '    return sources'),
}


def prepare(folder):
    """Materialize only build inputs. Run the real scripts in this scratch tree."""
    for name in ("LICENSE", "NOTICE", "README.md", "CMakeLists.txt",
                 "assets/brand/icons/pcm-64.png", *tutorial_files(ROOT)):
        dest = folder / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, dest)
    for name in ("tools", "kicad_plugin"):
        shutil.copytree(ROOT / name, folder / name, dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
    for script, (old, new) in EDITS.items():
        path = folder / "tools" / script
        source = path.read_text(encoding="utf-8")
        if "from release_prompt_bundle import " in source:
            continue
        if source.count(old) != 1:
            raise ValueError(f"Review the manifest patch for {script}")
        if script == "package_release.py":
            new = old + "\n" + new
        helper = "prompt_files" if script == "build_pcm_package.py" else "cli_files"
        source = source.replace("\ndef ", f"\nfrom release_prompt_bundle import {helper}\n\ndef ", 1)
        path.write_text(source.replace(old, new), encoding="utf-8", newline="\n")


def verify_helpers(path, prefix=""):
    """Also require byte identity, including the CLI examples and tutorial."""
    with zipfile.ZipFile(path) as archive:
        for name in prompt_files() if prefix else cli_files(ROOT):
            if archive.read(prefix + name) != (ROOT / name).read_bytes():
                raise ValueError(f"Incorrect release file: {prefix}{name}")


def stage(out, platform, binary=None, epoch=None, run=False):
    import build_pcm_package as pcm
    import package_release as release

    if platform not in pcm.PLATFORMS:
        raise ValueError("Unsupported PCM platform")
    out = out.resolve()
    tag = "v" + pcm.VERSION
    cli = out / f"hyperroute-{tag}-{platform}.zip"
    plugin = out / f"hyperroute-kicad-plugin-{tag}-{platform}.zip"
    package = pcm.package_path(out, platform)
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        prepare(folder)

        def invoke(script, *args):
            subprocess.run([sys.executable, "-E", "-s", "tools/" + script, *args],
                           cwd=folder, check=True)

        if binary is not None:
            common = ["--binary", binary.resolve(), "--source-date-epoch",
                      str(release.resolve_source_date_epoch(epoch))]
            invoke("package_release.py", "--tag", tag, "--platform", platform, "--out-dir", out, *common)
            invoke("build_pcm_package.py", platform, "--out", out, *common)
        invoke("check_release_zip.py", cli, plugin, *(["--run"] if run else []))
        invoke("build_pcm_package.py", platform, "--out", out, "--check")
    verify_helpers(cli)
    verify_helpers(package, "plugins/bin/")
    return cli, package


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--platform", default="linux-x86_64")
    parser.add_argument("--source-date-epoch")
    parser.add_argument("--run", action="store_true", help="execute trusted native release binaries")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--binary", type=Path)
    mode.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    stage(args.out, args.platform, args.binary, args.source_date_epoch, args.run)


if __name__ == "__main__":
    main()
