# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from zipfile import ZipFile

from queue_prefix_evidence import check_run, paired_budget

ROOT = Path(__file__).resolve().parent


class QueuePrefix(unittest.TestCase):
    def test_all_entries_and_live_commits(self):
        with ZipFile(ROOT/"m4-queue-prefix.zip") as archive:
            summary = json.loads(archive.read("summary.json"))
            samples = check_run(archive.read, archive.read("live/checks/video-0-metal.log").decode())
            self.assertEqual(samples, summary["samples"])
            self.assertEqual(paired_budget(samples), summary["transfer_budget"])

    @unittest.skipUnless(shutil.which("c++"), "requires C++20")
    def test_read_only_radix_prefix_against_destructive_pop(self):
        # Include equal keys, misses below the radix pivot and occupied high buckets.
        with tempfile.TemporaryDirectory() as tmp, ZipFile(ROOT/"m4-queue-prefix.zip") as archive:
            path = Path(tmp)
            (path/"astar_heap.hpp").write_bytes(archive.read("live/source/src/astar_heap.hpp"))
            (path/"check.cpp").write_text(r'''#include "astar_heap.hpp"
#include <cassert>
#include <random>
using kr::detail::RadixHeap;
void check(const RadixHeap& heap) {
    for (const unsigned limit : {0u, 1u, 7u, 255u, 256u, 1024u, 10000u}) {
        auto copy = heap;
        std::size_t examined = 0;
        const auto keys = heap.first_keys(limit, examined);
        assert(keys.size() == std::min<std::size_t>(limit, heap.size()));
        assert(examined >= keys.size() && examined <= heap.size());
        for (auto key : keys) assert(key == copy.pop());
    }
}
int main() {
    RadixHeap heap;
    check(heap);
    heap.push(1ull << 63);
    heap.pop();
    for (unsigned i = 0; i < 2048; ++i) {
        heap.push(1ull << 63);
        heap.push(i % 13);
        heap.push(~uint64_t(0) - i);
    }
    check(heap);
    std::mt19937_64 rng(19);
    for (unsigned i = 0; i < 4096; ++i) {
        if (i % 3) heap.pop();
        heap.push(rng());
        if (i % 257 == 0) check(heap);
    }
    heap.clear();
    check(heap);
}
''')
            subprocess.run(["c++", "-std=c++20", "-O2", str(path/"check.cpp"), "-o", str(path/"check")], check=True)
            subprocess.run([str(path/"check")], check=True)

    def test_reference_label_writes_and_tile_capacity(self):
        from prefix_writes import collect
        actual = collect(ROOT)
        self.assertEqual(actual,json.loads((ROOT/"m4-prefix-writes.json").read_bytes()))
        over = [r for r in actual if r["prefixes"][-1]["xy_tiles"]>81]
        self.assertEqual([(r["ordinal"],r["part"]) for r in over],[(19950,1)])
        for row in actual:
            for counts in row["prefixes"]:
                self.assertEqual(81-counts["supplied_without_writes"]+counts["missing_tiles"],counts["xy_tiles"])
                self.assertLessEqual(counts["xy_tiles"],counts["layer_tiles"])
                self.assertLessEqual(counts["layer_tiles"],counts["writable_labels"])
