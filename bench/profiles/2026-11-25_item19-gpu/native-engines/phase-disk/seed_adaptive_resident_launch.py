# SPDX-License-Identifier: AGPL-3.0-or-later
"""Time one native process through exit, including runtime initialization and cleanup."""
import json
from pathlib import Path
import subprocess
import sys
from time import perf_counter_ns


def main(binary, inputs, output, *args):
    cmd = [str(Path(binary).resolve()), inputs, output, *args]
    start = perf_counter_ns()
    result = subprocess.run(cmd, check=False)
    wall = perf_counter_ns() - start
    if (Path(output)/'clocks.json').is_file() and result.returncode in (0, 2):
        with (Path(output)/'process.json').open('x') as f:
            json.dump(dict(command=cmd, returncode=result.returncode, process_ns=wall), f, indent=2)
            f.write('\n')
    return result.returncode


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:]))
