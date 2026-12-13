# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply the clipped 4x4 via rejection mask to an item 19 release source copy."""
from pathlib import Path
import sys


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'unexpected via scan source near {old[:60]!r}')
    return text.replace(old,new)


def prepare(source):
    path = source/'src/router_search.cpp'
    original = path.read_text()
    start = original.index('    auto eval_via =')
    end = original.index('    long long hexp = 0;', start)
    body = original[start:end]
    first = body.index('        float best = detail::kHeurInf;')
    predicate = body.index('                if (cx.corr_on', first)
    tail = body.index('\n            }\n        }\n        return best;', predicate)
    inner = '\n'.join(line[4:] for line in body[predicate:tail].splitlines())
    for condition in (
        'cx.corr_on && cx.corr[crow + div_cf_.div(static_cast<uint32_t>(x))] != cx.corr_gen',
        'no_via_[c] || cx.sites[c].own',
        'vocc < 0 || (hard_ && vocc > 0)',
    ):
        inner = replace_once(inner, f'if ({condition}) continue;',
                             f'if ({condition}) {{\n                dead |= bit;\n                continue;\n            }}')
    scan = '''        float best = detail::kHeurInf;
        const unsigned width = unsigned(fx1 - fx0 + 1), height = unsigned(fy1 - fy0 + 1);
        const unsigned row = ((1u << width) - 1) << (fx0 & 3);
        const unsigned clip = row * 0x1111u & (((1u << (4 * height)) - 1) << (4 * (fy0 & 3)));
        auto& dead = rejected_lanes[std::size_t(Y - (ry0 >> 2)) * columns + (X - (rx0 >> 2))];
        unsigned remaining = clip & ~dead;
        while (remaining) {
            const unsigned lane = std::countr_zero(remaining);
            const unsigned bit = 1u << lane;
            remaining &= remaining - 1;
            const int x = (X << 2) + int(lane & 3), y = (Y << 2) + int(lane >> 2);
            const std::size_t crow = cx.corr_on ? std::size_t(div_cf_.div(uint32_t(y))) * cnx_ : 0;
            const std::size_t srow = std::size_t(y) * nx_;
'''
    declarations = '''    // Destination layers share one mask during this build. Only layer-independent
    // rejections enter it. A via_check rejection is saved after its normal memo write.
    static_assert(kHeurShift == 2);
    const std::size_t columns = std::size_t((rx1 >> 2) - (rx0 >> 2) + 1);
    std::vector<uint16_t> rejected_lanes(columns * std::size_t((ry1 >> 2) - (ry0 >> 2) + 1));
'''
    body = body[:first]+scan+inner+body[tail:].replace('\n            }\n        }','\n        }',1)
    path.write_text('#include <bit>\n'+original[:start]+declarations+body+original[end:])


if __name__ == '__main__':
    prepare(Path(sys.argv[1]))
