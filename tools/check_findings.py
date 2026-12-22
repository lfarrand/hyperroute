# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check finding, violation and refusal codes against the table in docs/USER_GUIDE.md."""
import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
GUIDE = "docs/USER_GUIDE.md"

# These describe inputs, methods or objects outside the finding reports.
# Check new *_kind_name functions by default, including those in new files.
CLASSIFIERS = {
    "bottleneck_primitive_kind_name", "escape_region_kind_name", "fab_hole_class_name",
    "infer_confidence_kind_name",
    "infer_part_kind_name", "length_match_member_kind_name", "meander_candidate_kind_name",
    "plan_stage_kind_name", "placer_keepout_kind_name", "region_kind_name",
    "rule_source_kind_name", "via_kind_name",
}
FUNCTION = re.compile(
    r"\b(\w+_(?:kind_name|kind_to_string|reason_name|code_name|class_name)|refusal_code)\s*"
    r"\([^();{}]*\)\s*(?:noexcept\s*)?\{")
# Keep quoted text intact when removing comments. Ignore raw strings (e.g. CLI help).
LITERAL = re.compile(r'R"(\w*)\(.*?\)\1"|"(?:\\.|[^"\\])*"|//[^\n]*|/\*.*?\*/', re.S)
RETURN = re.compile(r'\breturn\s+"([^"]+)"\s*;')
# A code field, variable or constant. The value can be a conditional expression.
ASSIGNMENT = re.compile(
    r"\b(?:(?:\w+_)?code|rule_id|board_error|k\w*Code\w*)\s*=(?!=)\s*([^;]+);")
VALUE = re.compile(r'(?:^|[?:])\s*"([^"]+)"')
FINDING = re.compile(r"\b\w+(?:Finding|Violation)\s+(\w+)\s*;")
# A record or a call that starts with the code.
RECORD = re.compile(
    r"\b(?:(?:findings|violations|issues|faults|unmet\w*)\s*\.\s*push_back\s*\(\s*\{"
    r'|add_(?:diag|violation)\s*\()\s*"([^"]+)"')
# Ignore the names in #include lines.
DOTTED = re.compile(r'"([a-z][a-z0-9-]*)\.(?!hpp")([a-z][a-z0-9_-]*)"')
TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|[{}]')


def read_source(path):
    """Read a source file without its comments and raw strings."""
    return LITERAL.sub(lambda m: m[0] if m[0].startswith('"') else " ", path.read_text(encoding="utf-8"))


def source_codes(path):
    """Read the literal names in report functions and direct diagnostic writes."""
    text = read_source(path)
    codes = set()
    for match in FUNCTION.finditer(text):
        if match[1] in CLASSIFIERS:
            continue
        depth = 1
        for token in TOKEN.finditer(text, match.end()):
            if token[0] == "{":
                depth += 1
            elif token[0] == "}":
                depth -= 1
                if not depth:
                    break
        if depth:
            raise ValueError(f"{path}: no closing brace for {match[1]}")
        body = text[match.end():token.start()]
        names = RETURN.findall(body)
        if not names or re.search(r"\breturn\b", RETURN.sub("", body)):
            raise ValueError(f"{path}: expected literal code returns in {match[1]}")
        codes.update(names)

    # These checks write codes directly instead of calling a name function.
    values = ASSIGNMENT.findall(text)
    for name in set(FINDING.findall(text)):
        values += re.findall(rf"\b{name}\.kind\s*=(?!=)\s*([^;]+);", text)
    for value in values:
        codes.update(VALUE.findall(value))
    codes.update(RECORD.findall(text))
    # Some audit writers put a literal rule ID directly in the JSON string.
    codes.update(re.findall(r'\\"rule_id\\"\s*:\s*\\"([^"\\]+)\\"', text))
    if path.name == "cli.cpp":
        # fail takes the code first. InputReport::fail takes it after the report and stream.
        codes.update(re.findall(r'\bfail\s*\(\s*"([^"]+)"', text))
        codes.update(re.findall(r'\bstatus\s*\.\s*fail\s*\(\s*\w+\s*,\s*\w+\s*,\s*"([^"]+)"', text))
    return codes


def tree_codes(root):
    """Map each code to the files that contain it."""
    files = {}
    paths = [path for folder in ("src", "include") for path in sorted((root / folder).rglob("*"))
             if path.suffix in {".cpp", ".hpp"} and path.is_file()]
    for path in paths:
        for code in source_codes(path):
            files.setdefault(code, set()).add(path.relative_to(root).as_posix())
    # A literal with the prefix of a known family is a code, whatever expression writes it.
    families = {code.split(".")[0] for code in files if "." in code}
    for path in paths:
        for family, name in DOTTED.findall(read_source(path)):
            if family in families:
                files.setdefault(f"{family}.{name}", set()).add(path.relative_to(root).as_posix())
    return files


def guide_codes(text):
    lines = text.splitlines()
    start = next((i for i, line in enumerate(lines) if re.match(r"\|\s*Code\s*\|", line)), None)
    if start is None:
        raise ValueError(f"{GUIDE}: missing '| Code |' table")
    if start + 1 >= len(lines) or not re.fullmatch(r"\|(?:\s*:?-+:?\s*\|){4}", lines[start + 1]):
        raise ValueError(f"{GUIDE}: expected a four-column table separator")
    codes = set()
    for number, line in enumerate(lines[start + 2:], start + 3):
        if not line.startswith("|"):
            break
        cells = [cell.strip() for cell in line[1:].removesuffix("|").split("|")]
        if len(cells) != 4 or not all(cells) or not re.fullmatch(r"`[^`]+`", cells[0]):
            raise ValueError(f"{GUIDE}:{number}: expected a code and three non-empty fields")
        code = cells[0][1:-1]
        if code in codes:
            raise ValueError(f"{GUIDE}:{number}: duplicate code {code}")
        codes.add(code)
    return codes


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT, help="repository root")
    root = parser.parse_args(argv).root
    try:
        files = tree_codes(root)
        if not files:
            raise ValueError("no finding codes found in src or include")
        rows = guide_codes((root / GUIDE).read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        print("FAIL:", error)
        return 1
    names = set(files)
    for code in sorted(names - rows):
        print(f"FAIL: {', '.join(sorted(files[code]))}: {code} is missing from {GUIDE}")
    for code in sorted(rows - names):
        print(f"FAIL: {code} is in {GUIDE} but has no source in src or include")
    if names != rows:
        return 1
    print(f"{len(names)} codes, all in the source and {GUIDE}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
