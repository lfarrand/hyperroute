# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""KiCad action plugin: route the open board with HyperRoute in one click."""
try:
    from .action import HyperRouteAction

    HyperRouteAction().register()
except Exception as e:  # never break the PCB editor's plugin loading
    import sys

    print("hyperroute: plugin not loaded: %s" % e, file=sys.stderr)
