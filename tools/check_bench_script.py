#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Check a generated bench script without running it. Use the matching source tree."""
import ast
import json
import math
from pathlib import Path
import sys


def template():
    source = Path(__file__).resolve().parents[1] / "src" / "ai_bringup_test_gen.cpp"
    body = source.read_text(encoding="utf-8").split('R"PY(', 1)[1].split(')PY";', 1)[0]
    before, after = body.split(')PY" + encoded + R"PY(')
    return before, after


def verify(text):
    """Accept only the fixed control flow with one variable hexadecimal data field."""
    tree = ast.parse(text)
    program, = (node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name == "program")
    statements = [ast.unparse(node) for node in program.body]
    enable = statements.index("psu.write('OUTP ON')")
    for command in ("psu.write('OUTP OFF')", "psu.write(f'CURR {start}')",
                    "psu.write(f'VOLT:PROT {ovp}')", "healthy(psu)"):
        if command not in statements[:enable]:
            raise ValueError("Missing guard before output enable")
    # Reject alternate branches, extra enables, missing readbacks and changes to cleanup.
    before, after = template()
    if not text.startswith(before) or not text.endswith(after):
        raise ValueError("Unexpected bench code")
    data = text[len(before):-len(after)]
    if not data or any(c not in "0123456789ABCDEF" for c in data):
        raise ValueError("Invalid bench data")
    plan = json.loads(bytes.fromhex(data))
    if not plan["rails"] or not plan["rails"][0]["input"] or not plan["steps"]:
        raise ValueError("Missing input or probe")
    seen = set()
    for rail in plan["rails"]:
        if (not rail["net"] or not rail["sense"] or rail["net"] in seen or
                (rail["after"] and rail["after"] not in seen) or
                not 0 < rail["start"] <= rail["limit"] < math.inf or
                not 0 < rail["ripple"] < rail["lo"] <= rail["v"] <= rail["hi"] < rail["ovp"] < math.inf or
                not 0 < rail["ohms"] < math.inf):
            raise ValueError("Invalid rail or limit")
        seen.add(rail["net"])
    return plan


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Run check_bench_script.py with one script file.")
    verify(Path(sys.argv[1]).read_text(encoding="utf-8"))
