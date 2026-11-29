# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from forecast_tile_evidence import ROOT, study


class ForecastTile(unittest.TestCase):
    def test_all_proposals_and_retirements(self):
        with ZipFile(ROOT/'m4-forecast-tile.zip') as archive:
            rows = study(archive.read)
            self.assertEqual(as_csv(rows), archive.read('forecast-tile-runs.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'forecast-tile-runs.csv').read_text())
            self.assertEqual(len(rows), 24)
            self.assertEqual(sum(r['clean_fault'] for r in rows), 7)
            for r in rows:
                self.assertEqual(r['additional'], r['hit']*r['demand_additional'])
                self.assertEqual(r['used_packet_bytes'], r['hit']*r['packed_bytes'])

    def test_changed_prediction(self):
        with ZipFile(ROOT/'m4-forecast-tile.zip') as archive:
            def corrupt(name):
                data = archive.read(name)
                if name=='live/checks/video-0-metal.log':
                    lines = data.splitlines(keepends=True)
                    for i,line in enumerate(lines):
                        if line.startswith(b'hr_forecast '):
                            tag,window,node,time = line.split()
                            lines[i] = b' '.join((tag,window,str(int(node)+1).encode(),time))+b'\n'
                            break
                    return b''.join(lines)
                return data
            with self.assertRaisesRegex(ValueError, 'entry-only score'):
                study(corrupt)
