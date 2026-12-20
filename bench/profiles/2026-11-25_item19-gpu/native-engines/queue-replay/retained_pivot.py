# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare a private radix heap header for the retained-pivot experiment."""
import argparse
import hashlib
from pathlib import Path


def prepare(original, candidate, observe):
    if hashlib.sha256(original).hexdigest() != "e47ba48348ea1ddac4d148ee039b5e49739e1de5be4bf87fe6069ed694e90cdb":
        raise ValueError("unexpected base heap header")
    source = original.decode()

    def insert_before(anchor, code):
        nonlocal source
        if source.count(anchor) != 1:
            raise ValueError(f"ambiguous insertion at {anchor!r}")
        source = source.replace(anchor, code + anchor)

    if candidate:
        insert_before("#ifdef KR_NATIVE_GPU_FAST_REFILL\n        if", """        if (from.size() == 2) {
            const uint64_t a = from[0], b = from[1];
            from.clear();
            // Both keys share the source bucket's high prefix. Higher buckets keep their
            // indices with either pivot. A later offer below the survivor goes to low_.
            last_ = a < b ? b : a;
            buckets_[0].push_back(last_);
            return a < b ? a : b;
        }
""")
    if observe:
        insert_before("class RadixHeap {\npublic:\n    void clear", """struct RefillCounts {
    uint64_t single = 0, pairs = 0, equal_pairs = 0, large = 0;
    uint64_t low_pushes = 0, zero_pops = 0, large_entries = 0;
};
""")
        insert_before("    bool empty() const { return size_ == 0; }", "    RefillCounts counts;\n")
        insert_before("            low_.push(k);", "            ++counts.low_pushes;\n")
        insert_before("            const uint64_t k = buckets_[0].back();", "            ++counts.zero_pops;\n")
        insert_before("        if (from.size() == 1)", """        if (from.size() == 1) ++counts.single;
        else if (from.size() == 2) {
            ++counts.pairs;
            counts.equal_pairs += from[0] == from[1];
        } else {
            ++counts.large;
            counts.large_entries += from.size();
        }
""")
    return source


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("original", type=Path)
    cli.add_argument("destination", type=Path)
    cli.add_argument("--candidate", action="store_true")
    cli.add_argument("--observe", action="store_true")
    args = cli.parse_args()
    header = prepare(args.original.read_bytes(), args.candidate, args.observe)
    with args.destination.open("xb") as out:
        out.write(header.encode())
