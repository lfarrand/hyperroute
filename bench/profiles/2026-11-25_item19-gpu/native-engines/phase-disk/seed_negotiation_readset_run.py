# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build and run the Mac exact A* read-set capture from the pinned scalar archive."""
import json
from pathlib import Path
import subprocess
import sys
from zipfile import ZipFile

from seed_adaptive_crossing_run import BASE, PIN, CACHE, ROOT, digest, idle, require, route, save
from seed_negotiation_snapshot_patch import patch


def apply_readset_hooks(src):
    h = 'seed_negotiation_readset_capture.hpp'
    (src / 'src' / h).write_bytes((ROOT / h).read_bytes())
    f = src / 'src/router_search.cpp'
    s = f.read_text()

    def replace_once(old, new):
        nonlocal s
        require(s.count(old) == 1, f'expected once: {old!r}')
        s = s.replace(old, new)

    replace_once('#include "router_internal.hpp"',
                 '#include "router_internal.hpp"\n#include "seed_negotiation_readset_capture.hpp"')
    replace_once(
        '    snapshot_log() << "W " << ordinal << \' \' << map_epoch_ << \' \' << net << \' \' << snapshot_batch_\n'
        '                   << \' \' << snapshot_solo_ << \' \' << std::max(0, rx0-reach) << \' \' << std::max(0, ry0-reach)\n'
        '                   << \' \' << std::min(nx_-1, rx1+reach) << \' \' << std::min(ny_-1, ry1+reach) << \'\\n\';',
        '    snapshot_log() << "W " << ordinal << \' \' << map_epoch_ << \' \' << net << \' \' << snapshot_batch_\n'
        '                   << \' \' << snapshot_solo_ << \' \' << std::max(0, rx0-reach) << \' \' << std::max(0, ry0-reach)\n'
        '                   << \' \' << std::min(nx_-1, rx1+reach) << \' \' << std::min(ny_-1, ry1+reach) << \'\\n\';\n'
        '    NegotiationReadsetGuard readset(snapshot_batch_ > 0, ordinal, nl_, nx_, ny_, cx.corr_on, pres_ > 0.0f, margin_map());'
    )
    replace_once(
        '        int occ = disk_s.size() > 1 ? occ_kept(node_l(s), x, y, s, neck_s ? 1 : 0, disk_s) : occupancy(node_l(s), x, y, disk_s);',
        '        readset.mark_disk(node_l(s), x, y, disk_s);\n'
        '        int occ = disk_s.size() > 1 ? occ_kept(node_l(s), x, y, s, neck_s ? 1 : 0, disk_s) : occupancy(node_l(s), x, y, disk_s);'
    )
    replace_once(
        '                    const int occ = static_cast<int>(cnt_arr[nb]);',
        '                    readset.mark_cell(l, xx, yy);\n'
        '                    const int occ = static_cast<int>(cnt_arr[nb]);'
    )
    replace_once(
        '                    int occ = one ? static_cast<int>(cnt[nb]) : occ_kept(l, xx, yy, nb, narrow_nb ? 1 : 0, disk);',
        '                    if (one) readset.mark_cell(l, xx, yy); else readset.mark_disk(l, xx, yy, disk);\n'
        '                    int occ = one ? static_cast<int>(cnt[nb]) : occ_kept(l, xx, yy, nb, narrow_nb ? 1 : 0, disk);'
    )
    replace_once(
        '                int occ = via_check(cx, net, x, y);',
        '                int occ = via_check(cx, net, x, y);\n'
        '                if (occ >= 0) readset.mark_via(x, y, via_classes_[p.via_class]);'
    )
    replace_once(
        '                                tocc = static_cast<int>(cnt[nb]);',
        '                                readset.mark_cell(l2, x, y);\n'
        '                                tocc = static_cast<int>(cnt[nb]);'
    )
    replace_once(
        '                                tocc = one ? static_cast<int>(cnt[nb])\n'
        '                                           : occ_kept(l2, x, y, nb, narrow_nb ? 1 : 0, narrow_nb ? p.neck_disk : p.track_disk);',
        '                                if (one) readset.mark_cell(l2, x, y); else readset.mark_disk(l2, x, y, narrow_nb ? p.neck_disk : p.track_disk);\n'
        '                                tocc = one ? static_cast<int>(cnt[nb])\n'
        '                                           : occ_kept(l2, x, y, nb, narrow_nb ? 1 : 0, narrow_nb ? p.neck_disk : p.track_disk);'
    )
    f.write_text(s)


def build(q):
    q.mkdir(exist_ok=False)
    require(digest(ROOT / BASE) == PIN, 'Mac scalar source pin')
    with ZipFile(ROOT / BASE) as z:
        pins = json.loads(z.read('scalar/settings.json'))['pins']
        for name, sha in pins.items():
            if name.startswith('scalar/source/'):
                dest = q / name.removeprefix('scalar/')
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(z.read(name))
                require(digest(dest) == sha, name)
    src = q / 'source'
    patch(src)
    apply_readset_hooks(src)
    configure = ['cmake', '-S', str(src), '-B', str(q / 'build'), '-DCMAKE_BUILD_TYPE=Release',
                 '-DKR_BUILD_TESTS=OFF', '-DHR_OWNER_FIELD=ON', '-DKR_NATIVE_GPU=OFF', '-DHR_OWNER_METAL=OFF']
    for cmd, log in [(configure, 'configure.log'), (['cmake', '--build', str(q / 'build'), '--target', 'hyperroute', '-j', '8'], 'build.log')]:
        with (q / log).open('x') as out:
            subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, check=True)
    save(q / 'build.json', dict(base=PIN, command=configure, binary=digest(q / 'build/hyperroute'),
         compiler=subprocess.check_output(['c++', '--version'], text=True), modified={
             p.name: digest(p) for p in (src / 'src/router_negotiate.cpp',
                                         src / 'src/seed_negotiation_readset_capture.hpp',
                                         src / 'src/router_search.cpp',
                                         src / 'src/router_internal.hpp')}))


if __name__ == '__main__':
    op, dest = sys.argv[1:]
    q = Path(dest).resolve()
    if op == 'build':
        build(q)
    elif op == 'route':
        route(q)
    elif op == 'import':
        idle(q, 'before-import.json')
        python = '/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3'
        subprocess.run([python, '-B', ROOT / 'seed_coupled_route_import.py', q, CACHE], check=True)
    else:
        raise ValueError(op)
