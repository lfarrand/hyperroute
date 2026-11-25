# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch

import check_stickhub_refill as checker


class FailedRefill(unittest.TestCase):
    def test_failed_fill_stops_before_connectivity(self):
        groups = Path(__file__).with_name("stickhub-gnd-groups.txt").read_text(encoding="ascii")
        kicad = MagicMock()
        with patch.dict("sys.modules", pcbnew=kicad):
            board = kicad.LoadBoard.return_value
            zone = kicad.ZONE.return_value
            zone.GetNetname.return_value = "GND"
            board.Zones.return_value = [zone]
            kicad.ZONE_FILLER.return_value.Fill.return_value = False
            with self.assertRaisesRegex(RuntimeError, "refill"):
                checker.check("StickHub.kicad_pcb", groups)
            board.BuildConnectivity.assert_not_called()


if __name__ == "__main__":
    unittest.main()
