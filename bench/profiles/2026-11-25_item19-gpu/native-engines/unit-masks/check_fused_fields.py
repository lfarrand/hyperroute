# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check fused GPU results against pinned dense owner fields and every scalar square word."""
from array import array
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_field(dense, dense_hash, nx, ny):
    sx, sy = (nx+3)//4, (ny+3)//4
    compact = dense.with_suffix('.u32')
    if dense.stat().st_size != nx*ny*4 or sha(dense) != dense_hash:
        raise ValueError('dense field differs: '+dense.name)
    cells = array('i'); cells.frombytes(dense.read_bytes())
    expected = array('I',[0])*(sx*sy)
    if expected.itemsize != 4 or cells.itemsize != 4:
        raise ValueError('expected 32-bit ints')
    for y in range(ny):
        row = (y//4)*sx
        for x, owner in enumerate(cells[y*nx:(y+1)*nx]):
            if owner == -1:
                expected[row+x//4] = 0xffffffff
            elif owner >= 0:
                expected[row+x//4] |= 1 << (owner % 32)
            elif owner != -2:
                raise ValueError('unexpected owner')
    if compact.read_bytes() != expected.tobytes():
        raise ValueError('GPU square word differs: '+dense.name)
    return dict(field=dense.name,cells=len(cells),squares=len(expected),
                       dense_sha256=dense_hash,words_sha256=sha(compact))


def check(executable, inputs, boards, out):
    if sys.byteorder != 'little':
        raise ValueError('capture requires little-endian integers')
    out.mkdir(exist_ok=False)
    summary = []
    for board in boards:
        name = board['board']
        dsn = inputs/(name+'.dsn')
        if sha(dsn) != board['dsn_sha256']:
            raise ValueError('input changed: '+name)
        env = dict(os.environ, HR_GPU_ENGINE='metal', HR_FUSED_CAPTURE=str(out/name))
        proc = subprocess.run([executable,'--input',dsn,'--output',out/'unused.ses','--threads','1',
                               *board['rules']],env=env,capture_output=True,check=True,text=True)
        (out/(name+'.log')).write_text(proc.stderr)
        if re.findall(r'^fused_fields (\d+)$',proc.stderr,re.M) != [str(len(board['fields']))]:
            raise ValueError('field count differs for '+name)
        nx, ny = board['nx'], board['ny']
        fields = []
        for f in board['fields']:
            dense = out/f['file']
            fields.append(check_field(dense, f['sha256'], nx, ny))
        summary.append(dict(board=name,dsn_sha256=board['dsn_sha256'],rules=board['rules'],
                            nx=nx,ny=ny,fields=fields))
    (out/'checked.json').write_text(json.dumps(dict(executable=sha(executable),boards=summary),indent=2)+'\n')


if __name__ == '__main__':
    exe, inputs, boards, out = map(Path,sys.argv[1:])
    check(exe.resolve(), inputs, json.loads(boards.read_bytes()), out.resolve())
