# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import unittest

from video_passes import table


class VideoPasses(unittest.TestCase):
    def test_published_rows_reproduce_from_the_checked_routes(self):
        text = table()
        self.assertEqual(text + "\n", Path(__file__).with_name("video-passes.md").read_text())
        self.assertEqual(text.count("| negotiate "), 15)
        self.assertEqual(text.count("| second chance "), 1)
