# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Anti-drift verification: 100% of CLI options parsed by src/cli.cpp exist in src/gui_options.cpp,
and every CLI flag declared in src/gui_options.cpp is a real option parsed by src/cli.cpp."""
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import check_options as co  # noqa: E402

SPEC_FLAG = re.compile(r'SpecBuilder\(\s*"([^"]+)"\s*,\s*"(--?[a-z][a-z0-9-]*)"')
EXTRA_FLAG = re.compile(r'\.(?:alias|neg)\(\s*"(--?[a-z][a-z0-9-]*)"\s*\)')


def gui_catalog_entries(source_text):
    """Return (ids_list, flags_set) declared in src/gui_options.cpp."""
    ids = []
    flags = set()
    for m in SPEC_FLAG.finditer(source_text):
        ids.append(m.group(1))
        flags.add(m.group(2))
    for m in EXTRA_FLAG.finditer(source_text):
        flags.add(m.group(1))
    return ids, flags


class GuiOptionCatalogSync(unittest.TestCase):
    def test_gui_covers_all_cli_options_with_zero_drift(self):
        with open(os.path.join(ROOT, "src", "cli.cpp"), encoding="utf-8") as f:
            cli_src = f.read()
        with open(os.path.join(ROOT, "src", "gui_options.cpp"), encoding="utf-8") as f:
            gui_src = f.read()

        cli_flags = co.parsed_options(cli_src)
        ids, gui_flags = gui_catalog_entries(gui_src)

        self.assertGreaterEqual(len(cli_flags), 205)
        self.assertEqual(len(ids), len(set(ids)), "duplicate option id in src/gui_options.cpp")
        missing = sorted(cli_flags - gui_flags)
        extra = sorted(gui_flags - cli_flags)
        self.assertEqual(missing, [], f"CLI options missing from GUI catalog: {missing}")
        self.assertEqual(extra, [], f"GUI options not parsed by src/cli.cpp: {extra}")
        self.assertEqual(gui_flags, cli_flags)


if __name__ == "__main__":
    unittest.main()
