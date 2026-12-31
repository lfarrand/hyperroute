# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compile the probe and a timing-only copy of the placement loop outside the checkout."""
from pathlib import Path
import subprocess
import sys

b = Path(sys.argv[1]).resolve()
s = Path(__file__).resolve().parent
source = Path("src/place_route_loop.cpp").read_text()


def insert(anchor, addition, after=False):
    global source
    assert source.count(anchor) == 1
    source = source.replace(anchor, anchor + addition if after else addition + anchor)


insert("        auto selected = place_board_gpu", """
        double scoring = 0;
        auto start = BenchClock::now();
""")
insert("                trial = run_loop(pcb, options, &candidate);", """
                auto begin_score = BenchClock::now();
""")
insert("                trial = run_loop(pcb, options, &candidate);", """
                scoring += bench_elapsed(begin_score);
""", True)
insert("        if (!selected.board) {", "        bench_report(bench_elapsed(start) - scoring);\n")
insert("                tpr = place_board_with_thermals", "                auto start = BenchClock::now();\n")
insert("round_placer_opt, working_copper_model, working_thermal_opt);",
       "\n                bench_report(bench_elapsed(start));", True)
(b / "timed.cpp").write_text("""
#include <chrono>
#include <cstdio>
using BenchClock = std::chrono::steady_clock;
static double bench_elapsed(BenchClock::time_point start) {
    return std::chrono::duration<double>(BenchClock::now() - start).count();
}
static void bench_report(double seconds) {
    std::fprintf(stderr, "placement_s=%.17g\\n", seconds);
}
""" + source)
(b / "driver.cpp").write_text("""
#include "kr/cli.hpp"
#include <iostream>
#include <pthread/qos.h>
#include <sys/resource.h>
int main(int argc, char** argv) {
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) ||
        qos_class_self() != QOS_CLASS_USER_INTERACTIVE) return 1;
    int ret = kr::run_cli({argv + 1, argv + argc}, std::cout, std::cerr);
    rusage u{};
    if (getrusage(RUSAGE_SELF, &u)) return 1;
    std::cerr << "rss=" << u.ru_maxrss << std::endl;
    return ret;
}
""")
flags = ["c++", "-std=c++20", "-O3", "-DNDEBUG", "-ffp-contract=off", "-DKR_METAL_PLACER",
         "-Iinclude", "-Isrc", "-I" + str(b / "generated")]
libs = [b / "libkr_core.a", b / "libkr_worker_io.a", "-framework", "Metal", "-framework", "Foundation"]
subprocess.run(flags + ["-fobjc-arc", s / "probe.mm", *libs, "-o", b / "probe"], check=True)
subprocess.run(flags + [b / "timed.cpp", b / "driver.cpp", *libs, "-o", b / "hr-place"], check=True)
