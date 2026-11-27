# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the border sent to Metal against the original labels and independent CPU continuations."""
from hashlib import sha256
import json
import struct
from zipfile import ZipFile

from direct_refill_evidence import ledger
from forward_residuals_evidence import ROOT, words
from rank_refill_evidence import study as replay


def decode(packet):
    """Read each column's packed differences as one little-endian integer."""
    wire = words(packet)
    cells, labels = wire[:2]
    tables = ((cells, 3), (labels, 9))
    cursor = 2 + 2*sum(stride*((rows+31)//32) for rows,stride in tables)
    if cursor > len(wire):
        raise ValueError('short border directory')
    desc = 2
    result = [cells,labels]
    for rows,stride in tables:
        for first in range(0,rows,32):
            count = min(32,rows-first)
            chunk = [0]*(count*stride)
            for field in range(stride):
                base,ref = wire[desc:desc+2]
                desc += 2
                width = ref & 63
                if width>32 or ref>>6!=cursor:
                    raise ValueError('invalid border column descriptor')
                end = cursor+(width*count+31)//32
                if end>len(wire):
                    raise ValueError('short border column')
                values = int.from_bytes(packet[4*cursor:4*end],'little')
                mask = (1<<width)-1
                for lane in range(count):
                    chunk[lane*stride+field] = base+(values&mask)
                    values >>= width
                if values:
                    raise ValueError('nonzero border padding')
                cursor = end
            result.extend(chunk)
    if cursor!=len(wire):
        raise ValueError('extra border data')
    return struct.pack(f'<{len(result)}I',*result)


def study(read):
    log = read('live/checks/video-0-metal.log').decode()
    pins = dict(s.split(maxsplit=1)[::-1] for s in read('download-pins.txt').decode().splitlines())
    budget = json.loads((ROOT/'studypc-current-label-link.json').read_bytes())
    result = []
    with ZipFile(ROOT/'m4-rank-refills.zip') as original, ZipFile(ROOT/'m4-field-arena.zip') as arena:
        def checked(name,data):
            if pins[name]!=sha256(data).hexdigest():
                raise ValueError(f'capture differs: {name}')
            return data

        def current(name):
            if name.startswith('oracle/'):
                return original.read(name)
            name = name.removeprefix('live/')
            if name.startswith('tiles-'):
                return checked(name,original.read('live/'+name))
            return read(name)

        for b,columns,entry,fields in zip(replay(current),ledger(log,'hr_border_columns'),
                                         ledger(log,'hr_entry_gather'),ledger(log,'hr_field_arena'),strict=True):
            w = b['ordinal']
            if [columns[0],entry[0],fields[0]]!=[w]*3:
                raise ValueError('window differs')
            stem = f'tiles-{w}-0'
            packet = checked(stem+'.columns',read(stem+'.columns'))
            border = current('live/'+stem+'.fringe')
            checked(stem+'.border-audit',border)
            dense = current('live/'+stem+'.bin')
            checked(stem+'.audit',dense)
            core = checked(stem+'.wire',arena.read(stem+'.wire'))
            if decode(packet)!=border or len(packet)!=columns[1] or len(core)!=fields[5]:
                raise ValueError('decoded border or measured input size differs')
            if (min(*columns[2:],*entry[1:],*fields[6:])<0 or abs(sum(columns[2:])-fields[7])>1
                    or abs(sum(fields[6:9])-b['setup_ns'])>2 or fields[9]!=b['wait_ns']):
                raise ValueError('inconsistent clocks')
            parents = len(current('live/'+stem+'.parents'))
            total = len(core)+parents+len(packet)+b['packed_bytes']
            useful = b['initial_result_bytes']+b['added_result_bytes']
            row = dict(phase=b['phase'],window=w,first=b['initial'],committed=b['committed'],stop=b['final_stop'],
                       cells=words(border)[0],labels=words(border)[1],dense_border_bytes=len(border),
                       border_wire_bytes=len(packet),parent_bytes=parents,core_wire_bytes=len(core),
                       refill_wire_bytes=b['packed_bytes'],total_input_bytes=total,useful_result_bytes=useful,
                       select_ns=entry[1],core_gather_ns=entry[2],parent_gather_ns=b['parent_gather_ns'],
                       border_gather_ns=b['fringe_gather_ns'],init_ns=fields[6],core_encode_ns=columns[2],
                       border_encode_ns=columns[3],first_setup_ns=fields[8],first_wait_ns=b['wait_ns'],
                       checkpoint_ns=b['checkpoint_ns'],refill_gather_ns=b['gather_pack_ns'],
                       refill_setup_ns=b['refill_setup_ns'],refill_wait_ns=b['refill_wait_ns'],read_ns=b['read_ns'])
            for trial in budget['trials']:
                row[f"margin_ns_r{trial['round']}"] = (b['committed']*trial[b['phase']]['allowance_ns_per_pop']
                    -(total+useful)/budget['one_way_GB_s_before_protocol'])
            result.append(row)
    return result
