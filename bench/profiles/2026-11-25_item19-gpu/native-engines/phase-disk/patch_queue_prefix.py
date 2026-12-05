# SPDX-License-Identifier: AGPL-3.0-or-later
"""Supply more initial keys to the five device prefixes that ended at an excluded key."""
import argparse
import json
from pathlib import Path
from zipfile import ZipFile

from instrument import change


def cases():
    with ZipFile(Path(__file__).with_name("m4-long-patch-prefix.zip")) as archive:
        return [r for r in json.loads(archive.read("summary.json"))["samples"] if r["stop"] == 2]


def prepare(tree):
    src = tree / "src"
    header = src / "astar_heap.hpp"
    change(header, "#include <bit>", "#include <algorithm>\n#include <bit>")
    change(header, "    std::size_t size() const { return v_.size(); }",
           """    std::size_t size() const { return v_.size(); }
    const std::vector<uint64_t>& entries() const { return v_; }""")
    change(header, "    std::size_t size() const { return size_; }", """    std::size_t size() const { return size_; }

    // Every key in the below-pivot heap precedes bucket zero. Each subsequent
    // nonempty radix bucket is a higher, disjoint key interval.
    std::vector<uint64_t> first_keys(std::size_t limit, std::size_t& examined) const {
        std::vector<uint64_t> prefix;
        prefix.reserve(std::min(limit, size_));
        examined = 0;
        auto append = [&](const std::vector<uint64_t>& bucket) {
            const auto offset = prefix.size();
            const auto count = std::min(limit - offset, bucket.size());
            if (count == 0) return;
            examined += bucket.size();
            prefix.resize(offset + count);
            std::partial_sort_copy(bucket.begin(), bucket.end(), prefix.begin() + offset, prefix.end());
        };
        append(low_.entries());
        append(buckets_[0]);
        for (auto bits = non_empty_; bits && prefix.size() < limit; bits &= bits - 1)
            append(buckets_[1 + std::countr_zero(bits)]);
        return prefix;
    }""")
    search = src / "router_search.cpp"
    selected = cases()
    if len(selected) != 5:
        raise ValueError("original queue-bound cases differ")
    guard = " || ".join(f"(ordinal == {r['ordinal']} && part == {r['part']})" for r in selected)
    change(search, "const bool extended = part >= 0;", "const bool extended = " + guard + ";")
    change(search, """            auto copy=open;
            std::vector<uint64_t> keys{top};
            while (keys.size()<256 && !copy.empty()) keys.push_back(copy.pop());
            const bool truncated=!copy.empty();
            const auto floor=truncated ? copy.pop() : uint64_t{0};""",
           """            std::size_t examined = 0;
            // The accepted top has already been popped. Read up to 1,023 more
            // entries and one extra for the first excluded key.
            auto pending = open.first_keys(1024, examined);
            const bool truncated = pending.size() == 1024;
            const uint64_t floor = truncated ? pending.back() : uint64_t{0};
            if (truncated) pending.pop_back();
            std::vector<uint64_t> keys{top};
            keys.insert(keys.end(), pending.begin(), pending.end());
            std::fprintf(stderr, "hr_queue_prefix %u %d %zu %zu %zu\\n",
                         ordinal, part, open.size(), examined, keys.size());""")
    # Freeze tile placement at the original first 256 keys to isolate queue coverage.
    change(search, "            for (auto key:keys) {\n                const int node=",
           "            for (size_t i=0;i<std::min<size_t>(256,keys.size());++i) {\n                const auto key=keys[i];\n                const int node=")
    change(src/"patch_live.mm", "8*(256+1024*11)", "8*(1024+1024*11)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
