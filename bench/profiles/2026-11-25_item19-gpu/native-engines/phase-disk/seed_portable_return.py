# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the patched portable diagnostic and replay captured commands without routing."""
import argparse
import csv
import hashlib
from pathlib import Path
import subprocess
import sys
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from patch_frontier_evidence import decode_rows, words
import seed_combined_wire as wire
from seed_request_packing import decode as decode_fixed

ROOT = Path(__file__).resolve().parent
SOURCE = 'seed_request_packing.zip'
CAPTURE = 'm5-seed-edge-demand.zip'
PINS = {SOURCE: '23416977001942c085b1c313184665b778b05b620f7039bef99e855fa6919388',
        CAPTURE: '5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602'}


def run(*args, cwd):
    subprocess.run(args, cwd=cwd, stdout=sys.stderr, check=True)


def replay(stage):
    for name, expected in PINS.items():
        if hashlib.sha256((ROOT/name).read_bytes()).hexdigest() != expected:
            raise ValueError(f'unexpected archive {name}')
    stage.mkdir(parents=True, exist_ok=True)
    if any(stage.iterdir()):
        raise ValueError('pass an empty build directory')
    with ZipFile(ROOT/SOURCE) as base:
        base.extractall(stage, (n for n in base.namelist() if n.startswith('source/')))
    with (ROOT/'seed_portable_return.patch').open('rb') as patch:
        subprocess.run(['patch', '-p1'], cwd=stage/'source', stdin=patch, stdout=sys.stderr, check=True)
    run('cmake', '-S', 'source', '-B', 'build', '-DCMAKE_BUILD_TYPE=Release', '-DKR_BUILD_TESTS=OFF', cwd=stage)
    run('cmake', '--build', 'build', '--target', 'hyperroute', '--parallel', '4', cwd=stage)
    fixture = stage/'fixture'
    run('clang++', '-std=c++20', '-O1', '-g', '-ffp-contract=off', '-fsanitize=address,undefined',
        '-fno-sanitize-recover=all', '-Isource/src', ROOT/'seed_portable_return_fixture.cpp', '-o', fixture,
        cwd=stage)
    run(fixture, cwd=stage)
    result = []
    with ZipFile(ROOT/CAPTURE) as archive, ZipFile(ROOT/SOURCE) as fixed:
        cases = list(csv.DictReader(archive.read('entries.csv').decode().splitlines()))
        for c in cases:
            arm, win = c['arm'], int(c['window'])
            stem = f'{win}-0'
            initial = archive.read(f'{arm}/wire-{stem}.bin')
            (stage/'input').write_bytes(initial)
            layout = wire.fields.Layout.parse(words(initial))
            _, bounds = layout.split_payload()
            run(fixture, 'input', str(len(initial)//4-len(bounds)), cwd=stage)
            proposal = archive.read(f'{arm}/tiles-{stem}.device')
            probes = archive.read(f'{arm}/probes-{stem}.bin')
            masks = archive.read(f'{arm}/requests-{win}.bin')
            audit = archive.read(f'{arm}/audit-{stem}.bin')
            grid = layout.prefix[4:34]
            packet = (stage/'packet').read_bytes()
            if (packet != wire.encode_return(proposal, probes, masks, grid)
                    or (proposal, probes, masks) != wire.decode_return(packet, grid)):
                raise ValueError(f'{arm} {win}: packed bytes differ from wire model')
            for name, expected in [('rows', proposal), ('probes', probes), ('masks', masks), ('audit', audit)]:
                if (stage/name).read_bytes() != expected:
                    raise ValueError(f'{arm} {win}: compiled {name} differs')
            rows = decode_rows(words(proposal)[2:])
            hits = probe_rows(probes)
            retired = int(c['committed'])
            if (rows[:retired] != decode_rows(words(archive.read(f'scalar/patch-{stem}.oracle')))[:retired]
                    or hits[:retired] != probe_rows(archive.read(f'scalar/patch-{stem}.probes'))[:retired]):
                raise ValueError(f'{arm} {win}: scalar retirement differs')
            if arm == 'full':
                old = fixed.read(f'return-{stem}.bin')
                if decode_fixed(old) != (words(proposal)[1], rows, hits, bytes(words(masks))):
                    raise ValueError(f'{win}: item 25 adapter differs')
            result.append(dict(arm=arm, window=win, proposed=len(rows), retired=retired, stop=words(proposal)[1],
                               offers=sum(r[2] for r in rows), rejected_offers=sum(r[2] for r in rows[retired:]),
                               packet_bytes=len(packet), audit_bytes=len(audit),
                               packet_sha256=hashlib.sha256(packet).hexdigest(),
                               audit_sha256=hashlib.sha256(audit).hexdigest()))
    if len(result) != 48:
        raise ValueError('incomplete capture')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_dir', type=Path, help='empty private cache directory')
    print(as_csv(replay(parser.parse_args().build_dir.resolve())), end='')
