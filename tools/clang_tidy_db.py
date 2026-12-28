# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build a clang-tidy compilation database with exact entries for headers and test helpers.

CMake writes compile_commands.json only for compiled translation units. When clang-tidy checks a
header or a standalone source file that is not in compile_commands.json, its fallback interpolator
can pick an unrelated target in the same directory (for example, tests/scene_cli_fixture.cpp, which
does not link kr_core and has no project include paths). This tool reads CMake's compilation
database and writes an output database with an exact compile command for every requested file.
"""
import argparse
import json
from pathlib import Path
import re
import shlex
import sys

HEADER_SUFFIXES = {".h", ".hh", ".hpp", ".hxx"}
SIMD_FLAGS = ("-mavx", "/arch:AVX")
GUI_INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"].*(?:imgui|GLFW/)', re.M)
DROP_WITH_VALUE = {"-o", "-MF", "-MT", "-MQ", "-x"}
DROP_SOLO = {"-MD", "-MMD"}


def entry_args(entry):
    """Return the argv list for a compile_commands.json entry."""
    if "arguments" in entry:
        return list(entry["arguments"])
    return shlex.split(entry["command"])


def include_dirs(args, directory):
    """Return resolved include directories referenced by -I or -isystem flags."""
    cwd = Path(directory)
    dirs = set()
    i = 0
    while i < len(args):
        arg = args[i]
        raw = None
        if arg in ("-I", "-isystem", "/I"):
            if i + 1 < len(args):
                raw = args[i + 1]
                i += 1
        elif arg.startswith("-I") and len(arg) > 2:
            raw = arg[2:]
        elif arg.startswith("-isystem") and len(arg) > 8:
            raw = arg[8:]
        elif arg.startswith("/I") and len(arg) > 2:
            raw = arg[2:]
        if raw is not None:
            path = Path(raw)
            if not path.is_absolute():
                path = cwd / path
            dirs.add(path.resolve())
        i += 1
    return dirs


def relative_posix(path, root):
    """Return path relative to root in POSIX form, or None if outside root."""
    try:
        return path.resolve().relative_to(root).as_posix()
    except ValueError:
        return None


def is_simd_tu(args):
    return any(arg.startswith(SIMD_FLAGS) for arg in args)


def is_gui_header(rel, path):
    if Path(rel).name.startswith("gui_"):
        return True
    text = path.read_text(encoding="utf-8", errors="replace")
    return GUI_INCLUDE_RE.search(text) is not None


def select_templates(entries, root):
    """Find exact, sibling, core, GUI and test template entries in compile_commands.json."""
    exact = {}
    gui_sources = {}
    by_dir_stem = {}
    by_src_stem = {}
    core_template = None
    gui_template = None
    tests_template = None
    tests_fallback = None

    inc_dir = (root / "include").resolve()
    src_dir = (root / "src").resolve()
    imgui_dir = (root / "third_party" / "imgui").resolve()

    for entry in entries:
        src = Path(entry["file"])
        if not src.is_absolute():
            src = Path(entry["directory"]) / src
        rel = relative_posix(src, root)
        if rel is None:
            continue
        exact.setdefault(rel, []).append(entry)
        args = entry_args(entry)
        incs = include_dirs(args, entry["directory"])
        has_project_incs = inc_dir in incs and src_dir in incs
        has_imgui = imgui_dir in incs

        parent = Path(rel).parent.as_posix()
        stem = Path(rel).stem
        by_dir_stem.setdefault((parent, stem), entry)
        if rel.startswith("src/") and has_project_incs and not has_imgui and not is_simd_tu(args):
            by_src_stem.setdefault(stem, entry)
            if core_template is None:
                core_template = entry
        if rel.startswith("src/") and has_project_incs and has_imgui:
            if gui_template is None:
                gui_template = entry
            # The app and its headless tests compile the same sources. Use one command
            # with the actual ImGui include paths for each source and its sibling header.
            gui_sources.setdefault(rel, entry)
        if rel.startswith("tests/") and has_project_incs:
            if any(arg.startswith("-DKR_SOURCE_DIR=") for arg in args) and tests_template is None:
                tests_template = entry
            elif tests_fallback is None:
                tests_fallback = entry

    for rel, entry in gui_sources.items():
        exact[rel] = [entry]
        path = Path(rel)
        by_dir_stem[(path.parent.as_posix(), path.stem)] = entry

    return {
        "exact": exact,
        "by_dir_stem": by_dir_stem,
        "by_src_stem": by_src_stem,
        "core": core_template,
        "gui": gui_template,
        "tests": tests_template or tests_fallback,
    }


def clone_entry(template, target, extra_includes=()):
    """Clone a template compile command for target, adjusting source, header mode and includes."""
    directory = template["directory"]
    orig_file = Path(template["file"])
    if not orig_file.is_absolute():
        orig_file = Path(directory) / orig_file
    orig_resolved = orig_file.resolve()

    args = entry_args(template)
    cleaned = []
    i = 0
    while i < len(args):
        arg = args[i]
        if arg in DROP_WITH_VALUE:
            i += 2
            continue
        if arg in DROP_SOLO or (arg.startswith("-o") and len(arg) > 2):
            i += 1
            continue
        if arg == "-c":
            i += 2 if i + 1 < len(args) and not args[i + 1].startswith("-") else 1
            continue
        if i > 0 and not arg.startswith("-"):
            candidate = Path(arg)
            if not candidate.is_absolute():
                candidate = Path(directory) / candidate
            try:
                is_orig = candidate.resolve() == orig_resolved
            except OSError:
                is_orig = False
            if is_orig:
                i += 1
                continue
        cleaned.append(arg)
        i += 1

    existing_incs = include_dirs(cleaned, directory)
    for inc in extra_includes:
        resolved = Path(inc).resolve()
        if resolved not in existing_incs:
            cleaned.append("-I" + str(resolved))
            existing_incs.add(resolved)

    if target.suffix.lower() in HEADER_SUFFIXES:
        cleaned.extend(["-x", "c++-header"])
    cleaned.extend(["-c", str(target)])
    return {"directory": directory, "arguments": cleaned, "file": str(target)}


def build_database(entries, root, files):
    """Produce compilation database entries covering every file in `files`."""
    root = Path(root).resolve()
    templates = select_templates(entries, root)
    output = []
    seen = set()

    for item in files:
        raw = Path(item)
        target = raw.resolve() if raw.is_absolute() else (root / raw).resolve()
        if not target.is_file():
            raise FileNotFoundError(f"Source file not found: {item}")
        rel = relative_posix(target, root)
        if rel is None:
            raise ValueError(f"File is outside repository root {root}: {item}")
        if rel in seen:
            continue
        seen.add(rel)

        if rel in templates["exact"]:
            output.extend(templates["exact"][rel])
            continue

        is_hdr = target.suffix.lower() in HEADER_SUFFIXES
        parent = Path(rel).parent.as_posix()
        stem = Path(rel).stem
        extra_incs = []

        if is_hdr and (parent, stem) in templates["by_dir_stem"]:
            template = templates["by_dir_stem"][(parent, stem)]
        elif rel.startswith("tests/"):
            template = templates["tests"]
            if template is None:
                raise ValueError("compile_commands.json has no kr_tests entry for " + rel)
            extra_incs.append(root / "tests")
        elif rel.startswith("src/") and is_gui_header(rel, target):
            template = templates["gui"]
            if template is None:
                raise ValueError(
                    f"compile_commands.json has no GUI target entry for {rel} (configure with -DKR_BUILD_GUI=ON)"
                )
        elif rel.startswith("include/") and stem in templates["by_src_stem"]:
            template = templates["by_src_stem"][stem]
        else:
            template = templates["core"]
            if template is None:
                raise ValueError("compile_commands.json has no kr_core entry for " + rel)

        output.append(clone_entry(template, target, extra_incs))

    return output


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=".", help="Repository root directory")
    parser.add_argument("--db", required=True, help="Input CMake compile_commands.json")
    parser.add_argument("--out", required=True, help="Output compile_commands.json for clang-tidy")
    parser.add_argument("files", nargs="*", help="C++ source and header files to include")
    args = parser.parse_args(argv)

    try:
        raw_entries = json.loads(Path(args.db).read_text(encoding="utf-8"))
        if not isinstance(raw_entries, list):
            raise ValueError("compile_commands.json must contain a JSON array")
        result = build_database(raw_entries, args.root, args.files)
    except (OSError, ValueError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
