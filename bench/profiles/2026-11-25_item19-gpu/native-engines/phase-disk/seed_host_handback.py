# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build a private copy of the portable diagnostic and exercise host returns on captured packets."""
import argparse
import csv
from heapq import heappop, heappush
from hashlib import sha256
from io import StringIO
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from direct_refill_evidence import words
from patch_frontier_evidence import decode_rows
from seed_complete_exit import study as complete_cases
from seed_edge_evidence import by_window, check_snapshot
from seed_rollback import HEADER, archived, key

ROOT = Path(__file__).resolve().parent
SOURCE = 'm5-seed-edge-demand.zip'
SOURCE_SHA = '5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602'


def require(ok, message):
    if not ok:
        raise ValueError(message)


def packed(w):
    return struct.pack(f'<{len(w)}I', *w)


def build(private, archive):
    src = private/'src'
    src.mkdir()
    for name in archive.namelist():
        if name.startswith('live/source/') and not name.endswith('/'):
            dest = src/name.removeprefix('live/source/')
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(archive.read(name))
    with (ROOT/'seed_host_handback.patch').open() as patch:
        subprocess.run(['patch', '-s', '-p1'], stdin=patch, cwd=src, check=True, stdout=sys.stderr)
    # Compile the actual search_window entry as well as the packet harness. The latter
    # links the same portable command implementation as the resulting diagnostic.
    shutil.copyfile(ROOT/'seed_host_handback_test.cpp', src/'src/seed_host_handback_test.cpp')
    with (src/'CMakeLists.txt').open('a') as f:
        f.write('\nadd_executable(seed_host_handback_test src/seed_host_handback_test.cpp)\n'
                'target_link_libraries(seed_host_handback_test PRIVATE kr_core)\n'
                'target_compile_options(seed_host_handback_test PRIVATE -fno-access-control)\n')
    output = private/'build'
    for args in (['-S', src, '-B', output, '-DCMAKE_BUILD_TYPE=Release', '-DKR_BUILD_TESTS=OFF',
                  '-DHR_OWNER_FIELD=ON', '-DHR_OWNER_AUDIT=OFF'],
                 ['--build', output, '--target', 'hyperroute', 'seed_host_handback_test', '-j', '4']):
        with (private/'build.log').open('a') as log:
            result = subprocess.run(['cmake', *args], stdout=log, stderr=subprocess.STDOUT)
        if result.returncode:
            raise RuntimeError((private/'build.log').read_text()[-4000:])
    return output/'seed_host_handback_test'


def scalar_queue(packet, rows):
    """Replay the full captured key multiset, including duplicates and trailing stale keys."""
    b = words(packet)
    heap = [b[j+1] << 32 | b[j] for j in range(30, 30+2*b[26], 2)]
    floor = b[29] << 32 | b[28]
    require(heap == sorted(heap), 'seed keys out of order')
    tiles_at = 30+2*b[26]+72+8*b[5]+3*b[25]+(2*b[20]+1)**2
    count = b[15]//8
    tiles = {t: i for i, t in enumerate(b[tiles_at:tiles_at+count])}
    nx, ny = b[3:5]
    changed = {}

    def expanded(n):
        if n in changed:
            return changed[n]
        layer, pt = divmod(n, nx*ny)
        y, x = divmod(pt, nx)
        t = tiles[(y//8)*((nx+7)//8)+x//8]
        slot = (layer*count+t)*64+(y%8)*8+x%8
        return bool(b[tiles_at+count+count*384+9*slot+3] & 0x1000)

    for row in rows:
        while heap:
            k = heappop(heap)
            require(not b[27] or k < floor, 'uncaptured minimum')
            n = k & 0xffffffff
            if not expanded(n):
                break
        else:
            raise ValueError('scalar queue exhausted too early')
        require(k == key(row), 'scalar queue diverged')
        changed[n] = True
        for j in range(7, len(row), 6):
            dst, priority = row[j:j+2]
            changed[dst] = bool(row[j+5] & 0x1000)
            heappush(heap, priority << 32 | dst)
    return sorted(heap), expanded


def run(private):
    require(sha256((ROOT/SOURCE).read_bytes()).hexdigest() == SOURCE_SHA, 'source pin mismatch')
    exits = {r['window']: r for r in complete_cases()}
    with ZipFile(ROOT/SOURCE) as seed, ZipFile(ROOT/'m5-fused-bound-rekey.zip') as forced:
        exe = build(private, seed)
        all_edges = by_window(seed.read('scalar/checks/video.log').decode(), 'hr_scalar_edge')
        for w in (7971, 16982, 20316, 21004, 4956, 19950):
            folder = private/str(w)
            folder.mkdir()
            is_rekey = w == 19950
            cut = w in (4956, 19950)
            z, arm = (forced, 'fused') if is_rekey else (seed, 'full')
            stem = f'{arm}/tiles-{w}-0'
            packet = z.read(stem+'.bin')
            b = words(packet)
            (folder/'entry.bin').write_bytes(packet)
            original = z.read(stem+'.device')
            proposal = words(original)
            expected = decode_rows(proposal[2:])
            original_probes = z.read(f'{arm}/probes-{w}-0.bin')
            if cut:
                entry, ref, cert, journal = archived(not is_rekey)
                n, _, _, boundary = HEADER.unpack_from(cert)
                trusted_rows, trusted_probes = journal.rows, journal.probes
                start = entry.start
            else:
                n = exits[w]['device_rows']
                boundary = 0
                raw = seed.read(f'scalar/patch-{w}-0.oracle')
                trusted_rows = decode_rows(words(raw))[:n]
                trusted_probes = probe_rows(seed.read(f'scalar/patch-{w}-0.probes'))[:n]
                start = 1
            if is_rekey:
                (folder/'original.device').write_bytes(original)
                (folder/'original.probes').write_bytes(original_probes)
                all_calls = []
                masks = bytes(4*proposal[0])
                stage_cut = ref.rekey_before
            else:
                bounds = words(seed.read(f'{arm}/wire-{w}-0.bin'))[-16:]
                require(bounds[8:11] == (b[15]//8, 4, 0), 'unexpected stage-zero bounds')
                # The stage-zero encoder drops the tile directory from the bounds header.
                tiles_at = 30+2*b[26]+72+8*b[5]+3*b[25]+(2*b[20]+1)**2
                tiles = b[tiles_at:tiles_at+b[15]//8]
                (folder/'bounds.bin').write_bytes(packed((*bounds, *(t<<8 for t in tiles))))
                masks = seed.read(f'{arm}/requests-{w}.bin')
                all_calls = all_edges[w]
                stage_cut = 0
            (folder/'geometry.bin').write_bytes(packed(tuple(v for call in all_calls for v in call)))
            proc = subprocess.run([exe, 'rekey' if is_rekey else 'seed', str(start), str(stage_cut)],
                                  cwd=folder, capture_output=True, text=True)
            require(proc.returncode == 0, f'window {w}: {proc.stderr}')
            empty, used, checked, replayed, offers, probes, fresh, border, heap, next_key, via_valid = map(int, proc.stdout.split())
            require((folder/'proposal.bin').read_bytes() == original and
                    (folder/'probes.bin').read_bytes() == original_probes and
                    (folder/'masks.bin').read_bytes() == masks, 'command rows, probes or masks differ')
            if not is_rekey:
                require((folder/f'wire-{w}-0.bin').read_bytes() == seed.read(f'{arm}/wire-{w}-0.bin'),
                        'regenerated command bytes differ')
            require(used == n and next_key == boundary and tuple(expected[:n]) == tuple(trusted_rows),
                    'completed row count or boundary differs')
            ordered = b''.join(struct.pack('<Q', key(r)) for r in trusted_rows)
            require((folder/'keys.bin').read_bytes() == ordered, 'host ordered keys differ')
            require(fresh == sum(r[4] for r in trusted_rows), 'fresh via charges differ')
            retired_edges = [r for r in all_calls if r[0] < start+n]
            checks_needed = len(retired_edges) + (2 if w == 4956 else 0)
            require(checked == checks_needed and replayed == len(retired_edges), 'cache replay count differs')
            expected_border = any(r[0]%b[3] in (b[8], b[10]) or
                                  r[0]//b[3]%b[4] in (b[9], b[11]) for r in trusted_rows)
            require(border == expected_border, 'border bit differs')
            require(bool(empty) == (w == 20316), 'exit disposition differs')
            host = (folder/'host.bin').read_bytes()
            if empty:
                require(host == packet and (heap, offers, probes) == (0,0,0), 'empty handback wrote private state')
            else:
                check_snapshot(packet, trusted_rows, host)
                probe_ids = tuple(v for row in trusted_probes for v in row)
                require(offers == sum(r[2] for r in trusted_rows) and probes == len(probe_ids)
                        and (folder/'retired-probes.bin').read_bytes() == packed(probe_ids),
                        'partial host writes differ')
            frontier, expanded = scalar_queue(packet, trusted_rows)
            stale_tail = ''
            if empty:
                require(not b[27] and all(expanded(k & 0xffffffff) for k in frontier), 'queue still live')
                stale_tail = len(frontier)
                frontier = []
            else:
                require(via_valid == trusted_rows[-1][3], 'partial via validity differs')
            frontier_bytes = struct.pack(f'<{len(frontier)}Q', *frontier)
            require(heap == len(frontier) and (folder/'heap.bin').read_bytes() == frontier_bytes,
                    'host remaining queue multiset differs')
            scalar = exits.get(w, {})
            yield dict(window=w, command='archived coarse' if is_rekey else 'regenerated first seed',
                       host='empty exit' if empty else 'rekey' if is_rekey else 'denial' if cut else 'tile fallback',
                       first=start, proposed=proposal[0], retired=n, discarded=proposal[0]-n,
                       checked=checked, retired_terminal=sum(row[3] for row in retired_edges),
                       retired_near=sum(1-row[3] for row in retired_edges), via_checks=fresh,
                       host_offer_writes=offers, host_probe_replays=probes, border=border,
                       known_heap_entries=heap, known_heap_truncated=b[27], known_heap_sha256=sha256(frontier_bytes).hexdigest(),
                       stale_keys_after_last_pop=stale_tail, next_old_key=next_key or '',
                       scalar_exit=scalar.get('exit',''), scalar_exit_pops=scalar.get('pops',''),
                       scalar_path_nodes=scalar.get('path_nodes',''), scalar_path_sha256=scalar.get('path_sha256',''),
                       retired_keys_sha256=sha256(ordered).hexdigest(), host_tile_sha256=sha256(host).hexdigest())


def csv_text(rows):
    output = StringIO()
    writer = csv.DictWriter(output, fieldnames=rows[0], lineterminator='\n')
    writer.writeheader()
    writer.writerows(rows)
    return output.getvalue()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--private', type=Path, help='retain private source, build and packet results in a new directory')
    args = parser.parse_args()
    if args.private:
        args.private.mkdir(parents=True)
        result = list(run(args.private.resolve()))
    else:
        with TemporaryDirectory(prefix='seed_host_handback_') as tmp:
            result = list(run(Path(tmp)))
    print(csv_text(result), end='')
