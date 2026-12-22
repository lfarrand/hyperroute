# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
from struct import pack
from tempfile import TemporaryDirectory
import unittest

from check_fused_fields import check_field, sha


class TestFusedWords(unittest.TestCase):
    def test_partial_square_free_site_collision_and_rejected_changes(self):
        with TemporaryDirectory() as tmp:
            dense = Path(tmp)/'board.0.i32'
            words = dense.with_suffix('.u32')
            # Two rows, a 4x2 tile plus a 1x2 tile. Owners 1 and 33 share a bit.
            dense.write_bytes(pack('<10i', 1, 33, -2, 5, -2, -2, -2, -2, -2, -1))
            digest = sha(dense)
            words.write_bytes(pack('<2I', 34, 0xffffffff))
            result = check_field(dense, digest, 5, 2)
            self.assertEqual((result['cells'],result['squares']), (10,2))
            with self.assertRaisesRegex(ValueError, 'dense field differs'):
                check_field(dense,digest,4,2)
            words.write_bytes(pack('<2I', 34, 1))
            with self.assertRaisesRegex(ValueError, 'square word differs'):
                check_field(dense,digest,5,2)
            dense.write_bytes(pack('<10i', *([-2]*10)))
            with self.assertRaisesRegex(ValueError, 'dense field differs'):
                check_field(dense,digest,5,2)
            words.write_bytes(pack('<2I', 0, 0))
            self.assertEqual(check_field(dense,sha(dense),5,2)['words_sha256'],sha(words))
