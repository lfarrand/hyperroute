# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument an isolated router to measure when predicted CPU units are ready at demand."""
from pathlib import Path
import sys


def change(path, before, after):
    text = path.read_text()
    if text.count(before) != 1:
        raise ValueError(f"source mismatch in {path}: {before}")
    path.write_text(text.replace(before, after))


def main():
    src = Path(sys.argv[1]) / "src"
    hdr, cpp = src / "router_internal.hpp", src / "router_speculate.cpp"
    change(hdr, "    struct SpecTask {", """    // Only the routing thread writes these observations. The crew's task state
    // is sampled under its existing mutex, before the consumer waits.
    struct DemandObservation {
        SpecKey key;
        std::chrono::steady_clock::time_point issued;
        long long lead_us = -1, accepted_work = 0;
        int at_demand = -1, accepted_calls = 0;
    };
    std::vector<DemandObservation> demand_observations_;
    struct SpecTask {
        std::size_t observation_index = 0;""")
    change(cpp, "#include <condition_variable>", "#include <condition_variable>\n#include <iostream>")
    change(cpp, "                t->key = k;", """                t->key = k;
                t->observation_index = demand_observations_.size();
                demand_observations_.push_back({k, std::chrono::steady_clock::now()});""")
    change(cpp, "    return spec_pending_.front();", """    const auto& next = spec_pending_.front();
    auto& sample = demand_observations_[next->observation_index];
    sample.lead_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - sample.issued).count();
    sample.at_demand = next->done ? 2 : next->active ? 1 : 0;
    return next;""")
    change(cpp, "    ++phase_open_.spec_used;", """    ++phase_open_.spec_used;
    auto& sample = demand_observations_[task->observation_index];
    sample.accepted_calls = static_cast<int>(log.next);
    for (std::size_t i = 0; i < log.next; ++i) sample.accepted_work += log.calls[i].work();""")
    change(cpp, "void GridRouter::spec_report(RouteResult& res) const {", """void GridRouter::spec_report(RouteResult& res) const {
    for (const auto& r : demand_observations_)
        std::cerr << "predicted-unit " << r.key.kind << ' ' << r.key.net << ' ' << r.key.pass << ' '
                  << r.key.arg << ' ' << r.lead_us << ' ' << r.at_demand << ' ' << r.accepted_calls
                  << ' ' << r.accepted_work << '\\n';""")


if __name__ == "__main__":
    main()
