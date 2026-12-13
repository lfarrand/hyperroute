# SPDX-License-Identifier: AGPL-3.0-or-later
"""Group eight consecutive radix keys if they share a nonzero destination bucket."""
import argparse
from pathlib import Path
from retained_pivot import prepare


def batched(original, observe=False):
    source = prepare(original, candidate=False, observe=observe)
    anchor = "        for (uint64_t k : from) {\n"
    begin = source.index(anchor)
    end = source.index("#ifdef KR_NATIVE_GPU_FAST_REFILL\n        non_empty_ |= filled;", begin)
    scalar = source[begin:end]
    assert scalar.count("continue;") == 1 and scalar.endswith("        }\n")
    # Use the same scalar redistribution for a mixed group and the final tail.
    scalar = scalar.replace(anchor, "        auto file_key = [&](uint64_t k) {\n", 1)
    scalar = scalar.replace("                    continue;", "                    return;")
    scalar = scalar[:-len("        }\n")] + "        };\n"
    batch = """        std::size_t pos = 0;
        if (from.size() >= 32) {
            for (; pos + 8 <= from.size(); pos += 8) {
                const uint64_t* first = from.data() + pos;
                uint64_t any = 0, common = UINT64_MAX;
                for (unsigned lane = 0; lane < 8; ++lane) {
                    const uint64_t delta = first[lane] ^ m;
                    any |= delta;
                    common &= delta;
                }
                // When every XOR has the group's highest set bit, each key has
                // the same nonzero destination and none can be the popped minimum.
                const unsigned dest = std::bit_width(any);
                if (dest && (common >> (dest - 1))) {
                    auto& out = buckets_[dest];
                    out.insert(out.end(), first, first + 8);
#ifdef KR_NATIVE_GPU_FAST_REFILL
                    filled |= uint64_t{1} << (dest - 1);
#else
                    non_empty_ |= uint64_t{1} << (dest - 1);
#endif
                } else {
                    for (unsigned lane = 0; lane < 8; ++lane) file_key(first[lane]);
                }
            }
        }
        for (; pos < from.size(); ++pos) file_key(from[pos]);
"""
    if observe:
        source = source.replace("    RefillCounts counts;", "    uint64_t blocks = 0, bulk = 0;\n    RefillCounts counts;")
        begin = source.index(anchor)
        end = source.index("#ifdef KR_NATIVE_GPU_FAST_REFILL\n        non_empty_ |= filled;", begin)
        batch = batch.replace("                const uint64_t* first", "                ++blocks;\n                const uint64_t* first")
        batch = batch.replace("                    auto& out", "                    ++bulk;\n                    auto& out")
    return source[:begin] + scalar + batch + source[end:]


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("base", type=Path)
    cli.add_argument("out", type=Path)
    cli.add_argument("--observe", action="store_true")
    args = cli.parse_args()
    header = batched(args.base.read_bytes(), args.observe)
    with args.out.open("xb") as out:
        out.write(header.encode())
