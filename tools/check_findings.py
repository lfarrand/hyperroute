# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check finding, violation and refusal codes against the table in docs/USER_GUIDE.md.

Each code must have the same group and troubleshooting page in the program and the guide."""
import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
GUIDE = "docs/USER_GUIDE.md"
# The table of groups is not a source of codes. If it were, a code that no check writes could stay in it.
GROUPS = "src/finding_groups.cpp"

# These describe inputs, methods or objects outside the finding reports.
# Check new *_kind_name functions by default, including those in new files.
CLASSIFIERS = {
    "bare_board_obstacle_class_name", "board_object_kind_name",
    "bottleneck_primitive_kind_name", "escape_region_kind_name", "fab_hole_class_name",
    "infer_confidence_kind_name",
    "infer_part_kind_name", "length_match_member_kind_name", "meander_candidate_kind_name",
    "passive_kind_name", "plan_stage_kind_name", "placer_keepout_kind_name", "region_kind_name",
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
# Ignore the names in #include lines and export file names.
DOTTED = re.compile(r'"([a-z][a-z0-9-]*)\.(?!hpp"|dsn"|brd"|html"|pdf"|ecxml")([a-z][a-z0-9_-]*)"')
GROUP_ROW = re.compile(r'\{"([^"]+)",\s*G::(\w+)(?:,\s*"([^"]*)")?\}')
SYMPTOMS = {
    "open-connection": "Open connection",
    "blocked-pad-entry": "Blocked pad entry",
    "no-route": "No route",
    "more-drc-errors": "More DRC errors",
    "rule-not-supported": "Rule not supported",
    "zone-conflict": "Zone conflict",
    "changed-nets-after-import": "Changed nets after import",
}
CODE_LINK = re.compile(r"\[`([^`]+)`\]\(troubleshooting/([a-z-]+)\.md\)")
GROUP_TITLES = {"The circuit cannot work": "CannotWork", "The circuit can be unreliable": "Unreliable",
                "Quality or cost": "QualityOrCost"}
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
    # Ignore matches that start inside a quoted string literal (e.g. " exit_code=").
    values = []
    for match in ASSIGNMENT.finditer(text):
        line_start = text.rfind("\n", 0, match.start()) + 1
        if len(re.findall(r'(?<!\\)"', text[line_start:match.start()])) % 2 == 1:
            continue
        values.append(match[1])
    for name in set(FINDING.findall(text)):
        values += re.findall(rf"\b{name}\.kind\s*=(?!=)\s*([^;]+);", text)
    for value in values:
        codes.update(VALUE.findall(value))
    codes.update(RECORD.findall(text))
    # Some audit writers put a literal rule ID directly in the JSON string.
    codes.update(re.findall(r'\\"rule_id\\"\s*:\s*\\"([^"\\]+)\\"', text))
    if path.name == "cli.cpp":
        # The CLI lambdas take the code first. InputReport::fail takes it after the report and stream.
        codes.update(re.findall(r'\b(?:fail|report_failure)\s*\(\s*"([^"]+)"', text))
        codes.update(re.findall(r'\bstatus\s*\.\s*fail\s*\(\s*\w+\s*,\s*\w+\s*,\s*"([^"]+)"', text))
    return codes


def tree_codes(root):
    """Map each code to the files that contain it."""
    files = {}
    paths = [path for folder in ("src", "include") for path in sorted((root / folder).rglob("*"))
             if path.suffix in {".cpp", ".hpp"} and path.is_file() and path != root / GROUPS]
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


def guide_pages(text):
    lines = text.splitlines()
    start = next((i for i, line in enumerate(lines) if re.match(r"\|\s*Code\s*\|", line)), None)
    if start is None:
        raise ValueError(f"{GUIDE}: missing '| Code |' table")
    if start + 1 >= len(lines) or not re.fullmatch(r"\|(?:\s*:?-+:?\s*\|){4}", lines[start + 1]):
        raise ValueError(f"{GUIDE}: expected a four-column table separator")
    pages = {}
    for number, line in enumerate(lines[start + 2:], start + 3):
        if not line.startswith("|"):
            break
        cells = [cell.strip() for cell in line[1:].removesuffix("|").split("|")]
        if len(cells) != 4 or not all(cells):
            raise ValueError(f"{GUIDE}:{number}: expected a code and three non-empty fields")
        link = CODE_LINK.fullmatch(cells[0])
        if not link or link[2] not in SYMPTOMS:
            raise ValueError(f"{GUIDE}:{number}: expected a troubleshooting link for {cells[0]}")
        code = link[1]
        if code in pages:
            raise ValueError(f"{GUIDE}:{number}: duplicate code {code}")
        pages[code] = link[2]
    return pages


def guide_codes(text):
    return set(guide_pages(text))


def check_pages(root, guide):
    """Check all seven pages, including those with no code yet."""
    for slug, title in SYMPTOMS.items():
        path = root / "docs" / "troubleshooting" / f"{slug}.md"
        if f"[{title}](troubleshooting/{slug}.md)" not in guide:
            raise ValueError(f"{GUIDE}: missing troubleshooting link to {slug}.md for '{title}'")
        sections = path.read_text(encoding="utf-8").split("\n## ")
        if sections[0].strip() != f"# {title}" or len(sections) != 4:
            raise ValueError(f"{path}: expected '{title}' and three sections")
        for section, heading in zip(sections[1:], ("Evidence", "Probable causes", "Safe next step")):
            name, _, body = section.partition("\n")
            if name != heading or not body.strip():
                raise ValueError(f"{path}: expected advice under '{heading}'")


def unique(rows, where):
    """Make a map from (code, group) rows. A code with two rows is an error."""
    groups = {}
    for code, group in rows:
        if code in groups:
            raise ValueError(f"{where}: {code} has two groups")
        groups[code] = group
    return groups


def source_groups(root, pages):
    rows = GROUP_ROW.findall(read_source(root / GROUPS))
    groups = unique(((code, group) for code, group, _ in rows), GROUPS)
    for code, _, page in rows:
        if page not in SYMPTOMS or (code in pages and page != pages[code]):
            raise ValueError(f"{GROUPS}: {code} has troubleshooting page '{page}', expected '{pages.get(code)}' in {GUIDE}")
    return groups


def guide_groups(text):
    """Read the three group tables. One row gives one reason for one or more codes."""
    rows, group, table = [], None, False
    for number, line in enumerate(text.splitlines(), 1):
        if line.startswith("#"):
            group, table = GROUP_TITLES.get(line.lstrip("#").strip()), False
        elif group and line.startswith("| Codes of this group |"):
            table = True
        elif group and table and line.startswith("|") and not re.fullmatch(r"[|:\- ]+", line):
            cells = [cell.strip() for cell in line[1:].removesuffix("|").split("|")]
            codes = re.findall(r"`([^`]+)`", cells[0])
            if len(cells) != 2 or not cells[1] or ", ".join(f"`{code}`" for code in codes) != cells[0]:
                raise ValueError(f"{GUIDE}:{number}: expected codes and one reason")
            rows += [(code, group) for code in codes]
    return unique(rows, GUIDE)


def group_errors(files, source, guide):
    """Compare the codes of the source with their groups in the program and in the guide."""
    errors = [f"{', '.join(sorted(files[code]))}: {code} has no group in {GROUPS}" for code in sorted(set(files) - set(source))]
    errors += [f"{code} is in {GROUPS} but has no source in src or include" for code in sorted(set(source) - set(files))]
    errors += [f"{code} has the group {source.get(code)} in {GROUPS} and {guide.get(code)} in {GUIDE}"
               for code in sorted(set(source) | set(guide)) if source.get(code) != guide.get(code)]
    return errors


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT, help="repository root")
    root = parser.parse_args(argv).root
    try:
        files = tree_codes(root)
        if not files:
            raise ValueError("no finding codes found in src or include")
        guide = (root / GUIDE).read_text(encoding="utf-8")
        pages = guide_pages(guide)
        rows = set(pages)
        check_pages(root, guide)
        errors = group_errors(files, source_groups(root, pages), guide_groups(guide))
    except (OSError, ValueError) as error:
        print("FAIL:", error)
        return 1
    names = set(files)
    for code in sorted(names - rows):
        print(f"FAIL: {', '.join(sorted(files[code]))}: {code} is missing from {GUIDE}")
    for code in sorted(rows - names):
        print(f"FAIL: {code} is in {GUIDE} but has no source in src or include")
    for error in errors:
        print("FAIL:", error)
    if names != rows or errors:
        return 1
    print(f"{len(names)} codes, all in the source and {GUIDE}, each with a group and a troubleshooting page")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
