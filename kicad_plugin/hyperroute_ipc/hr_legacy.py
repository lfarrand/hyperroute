# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Optional KiCad 10 adapter for the editor and the native DSN reference check."""
import sys


def api():
    """Load the editor API only for a legacy operation."""
    import pcbnew
    return pcbnew


if __name__ == "__main__":
    # With no arguments the reference check only probes the interpreter.
    kicad = api()
    if len(sys.argv) == 3:
        if not kicad.ExportSpecctraDSN(kicad.LoadBoard(sys.argv[1]), sys.argv[2]):
            raise SystemExit("ExportSpecctraDSN failed")
    elif len(sys.argv) != 1:
        raise SystemExit("Usage: hr_legacy.py [BOARD DSN]")
