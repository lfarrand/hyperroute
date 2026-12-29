# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Keep both checkout import paths working. The IPC folder ships on its own."""
if __package__:
    from .hyperroute_ipc.open_connection_locator import *  # noqa: F403
else:
    from hyperroute_ipc.open_connection_locator import *  # noqa: F403
