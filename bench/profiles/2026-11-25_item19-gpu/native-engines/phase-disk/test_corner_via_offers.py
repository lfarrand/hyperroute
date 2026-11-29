# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory
import unittest
from corner_via_offers import prepare


class CornerViaOffers(unittest.TestCase):
    def test_clipped_windows_and_lazy_prices_match_on_each_layer_count(self):
        src = Path(__file__).resolve().parents[5] / "src"
        with TemporaryDirectory() as tmp:
            base = Path(tmp)
            driver = base/"compare.cpp"
            driver.write_text(r'''#include "heuristic.hpp"
#include <bit>
#include <iostream>
using namespace kr::detail;
int main() {
    constexpr int nx = 37, ny = 31, plane = nx * ny;
    for (int layers : {1, 2, 3, 4, 5}) {
        CoarseHeuristic h;
        h.init(layers, nx, ny, 2);
        for (int trial = 0; trial < 8; ++trial) {
            auto decode = [](int n, int& l, int& x, int& y) {
                l = n / plane; x = n % nx; y = (n / nx) % ny;
            };
            auto price = [&](int l, int x, int y, bool via) {
                const unsigned k = 13*l + 17*x + 23*y + trial + 5*via;
                std::cout << l << ',' << x << ',' << y << ',' << via << '\n';
                return k % 9 ? 1.0f + float(k % 7) * 0.25f : kHeurInf;
            };
            auto track = [&](int l, int x, int y, int, int, int, int) { return price(l,x,y,false); };
            auto via = [&](int l, int x, int y, int, int, int, int) { return price(l,x,y,true); };
            long long expansions = 0;
            const int goal_layer = layers > 1 ? 1 : 0;
            bool ok = h.build({goal_layer*plane+3*nx+3}, {(layers-1)*plane+22*nx+30},
                              2, 1, 33, 27, trial%3==0 ? 1u : 0u, trial!=0,
                              trial%2 ? 1.0f : 0.0f, 7.0f, decode, track, via, expansions);
            std::cout << ok << ' ' << expansions << ' ' << h.exhausted() << '\n';
            for (int l=0; l<layers; ++l)
                for (int y=1; y<=27; ++y)
                    for (int x=2; x<=33; ++x)
                        std::cout << std::bit_cast<unsigned>(h.lookup(l,x,y)) << '\n';
        }
    }
}''')
            results = []
            for arm in ("control", "release", "audit"):
                tree = base/arm
                (tree/"src").mkdir(parents=True)
                for name in ("heuristic.hpp", "astar_heap.hpp"):
                    shutil.copy2(src/name, tree/"src"/name)
                if arm != "control":
                    prepare(tree, audit=arm=="audit")
                binary = tree/"compare"
                subprocess.run(["c++", "-std=c++20", "-O2", "-ffp-contract=off", "-I", tree/"src",
                                driver, "-o", binary], check=True)
                run = subprocess.run([binary], check=True, capture_output=True)
                results.append(run.stdout)
                if arm == "audit":
                    self.assertTrue(any(int(line.split()[-1]) for line in run.stderr.splitlines()))
            self.assertEqual(results[0], results[1])
            self.assertEqual(results[0], results[2])
