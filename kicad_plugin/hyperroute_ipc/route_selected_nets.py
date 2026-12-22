# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Entry point of the KiCad IPC plugin action "route_selected_nets" (see plugin.json)."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))

import hr_core  # noqa: E402

if __name__ == "__main__":
    sys.exit(hr_core.main("route_selected_nets"))
