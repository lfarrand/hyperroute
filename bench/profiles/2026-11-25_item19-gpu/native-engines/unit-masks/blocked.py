# SPDX-License-Identifier: AGPL-3.0-or-later
"""Test a conservative certificate for impassable squares using the saved scalar requests."""
import json
from pathlib import Path
import struct
import sys
from zipfile import ZipFile


def blocked(row, hard):
    active, terminals = row[3:5]
    # A terminal overrides the static prohibition. Occupancy disqualifies only
    # hard-routing cells. Ownership restrictions are intentionally unnecessary.
    possible = active
    for i in range(16):
        bit = 1 << i
        if (row[6+i] & 0x10000000 and not terminals & bit) or (hard and row[22+i]):
            possible &= ~bit
    return possible == 0


def summarize(archive):
    result = []
    with ZipFile(archive) as z:
        for name in sorted(n for n in z.namelist() if n.startswith('captures/build-') and n.endswith('.bin')):
            raw = z.read(name)
            magic, version, build, _, hard, *_ = struct.unpack_from('<11I', raw)
            if (magic, version) != (0x51535248, 1) or hard not in (0, 1):
                raise ValueError(f'unexpected capture header in {name}')
            count = infinite = certified = 0
            for row in struct.iter_unpack('<54I', raw[44:]):
                no_path = row[5] == 0x7f800000
                answer = blocked(row, hard)
                if answer and not no_path:
                    raise ValueError(f'false impassable square in build {build}, row {count}')
                count += 1
                infinite += no_path
                certified += answer
            result.append(dict(build=build, requests=count, scalar_infinite=infinite, certified=certified))
    return sorted(result, key=lambda b: b['build'])


if __name__ == '__main__':
    print(json.dumps(summarize(Path(sys.argv[1])), indent=2))
