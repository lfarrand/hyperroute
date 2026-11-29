# SPDX-License-Identifier: AGPL-3.0-or-later
"""Isolate parent recoding and residual packing on the same captured inputs without routing."""
import csv
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from corner_page_batch import replace
from current_label_evidence import staged_input
from forward_residuals_evidence import ROOT, verify

DRIVER = """
#include "forward_vectors.hpp"
#include <iostream>
int main() {
    forward_vectors::Encoder encoder;
    uint32_t n;
    while (std::cin.read(reinterpret_cast<char*>(&n),4)) {
        forward_vectors::Words input(n);
        if (!std::cin.read(reinterpret_cast<char*>(input.data()),4*n)) return 2;
        auto wire=encoder.pack(input);
        uint32_t length=wire.size()*4;
        std::cout.write(reinterpret_cast<const char*>(&length),4);
        std::cout.write(reinterpret_cast<const char*>(wire.data()),length);
    }
    return std::cin.eof() && std::cout ? 0 : 3;
}
"""


def study(header):
    with (ROOT/'forward-vectors-runs.csv').open() as f:
        baseline = list(csv.DictReader(f))
    stream = bytearray()
    dense = []
    with ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as halo, ZipFile(ROOT/'m4-current-labels.zip') as labels:
        samples = json.loads(labels.read('summary.json'))['samples']
        for r, b in zip(samples, baseline, strict=True):
            ordinal, part = int(b['window']), int(b['part'])
            if (r['ordinal'],r['part']) != (ordinal,part):
                raise ValueError('control order')
            original, _ = staged_input(halo.read(f'tiles-{ordinal}-{part}.bin'))
            if sha256(original).hexdigest() != r['staged_sha256']:
                raise ValueError('captured label pin')
            stream.extend(struct.pack('<I', len(original)//4))
            stream.extend(original)
            dense.append(original)
    rows = []
    with TemporaryDirectory() as temp:
        root = Path(temp)
        (root/'driver.cpp').write_text(DRIVER)
        variants = {
            'parent only': replace(header,'= define_residual(field, payload);','= define(field, payload);'),
            'residual only': replace(header, 'f==1 ? int(t) : -1', '-1'),
        }
        for variant, text in variants.items():
            (root/'forward_vectors.hpp').write_text(text)
            subprocess.run(['c++','-std=c++17','-O2','driver.cpp','-o','driver'],cwd=root,check=True)
            output = subprocess.run([root/'driver'], input=stream, stdout=subprocess.PIPE, check=True).stdout
            at = 0
            for b, original in zip(baseline, dense, strict=True):
                length, = struct.unpack_from('<I',output,at)
                wire = output[at+4:at+4+length]
                at += 4+length
                part = int(b['part'])
                if part == 0:
                    prior = {}
                index, stats = verify(wire, original, prior, relative_parents=(variant=='parent only'))
                if part == 0:
                    prior = index
                rows.append(dict(variant=variant,phase=b['phase'],window=int(b['window']),part=part,
                                 holdout=int(b['holdout']),vector_bytes=int(b['input_bytes']),input_bytes=len(wire),
                                 parent_definition_bytes=stats['parent_definition_bytes'],
                                 g_definition_bytes=stats['g_definition_bytes'],wire_sha256=sha256(wire).hexdigest()))
            if at != len(output):
                raise ValueError('unused ablation output')
    return rows
