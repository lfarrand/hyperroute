# SPDX-License-Identifier: AGPL-3.0-or-later
"""Package a completed capture with the observed source inventory and executable."""
import json
from pathlib import Path
import sys
from zipfile import ZIP_DEFLATED, ZipFile

from seed_adaptive_crossing_run import digest
from seed_adaptive_crossing_verify import ARCHIVE

STREAMS = ('accepted cells edges exit exit-flags exit-labels exit-queue exit-sites fields flags labels meta '
           'near offers post1 post2 pre1 pre2 probes raw sites vias').split()
FILES = ('before-route.json during-route.json before-import.json build.json build.log configure.log '
         'checks/video.log checks/video.json checks/video.ses started.json process.json import.json '
         'build/hyperroute build/compile_commands.json').split()


def pack(q,output):
    source=q/'source'
    pins={p.relative_to(source).as_posix():digest(p) for p in sorted(source.rglob('*')) if p.is_file()}
    with ZipFile(output,'x',ZIP_DEFLATED,compresslevel=6) as z:
        z.writestr('actual-source-pins.json',json.dumps(pins,indent=2)+'\n')
        for name in STREAMS+FILES:
            z.write(q/name,name)


if __name__=='__main__':
    pack(Path(sys.argv[1]),Path(sys.argv[2]) if len(sys.argv)>2 else ARCHIVE)
