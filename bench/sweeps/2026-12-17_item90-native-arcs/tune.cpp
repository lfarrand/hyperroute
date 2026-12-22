// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Emit the synthetic board for the independent KiCad check.
#include <fstream>
#include <iostream>

#include "kr/diff_pair_tuner.hpp"

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const auto pcb = kr::read_kicad_pcb_file(argv[1]);
    kr::DiffPairIntent intent;
    intent.name = "DP";
    intent.net_p = "DP_P";
    intent.net_n = "DP_N";
    intent.preferred_width_um = 300;
    intent.preferred_gap_um = 200;
    kr::DiffPairTuneOptions options;
    options.skew_limit_um = 1;
    options.lead_margin_um = 550;
    options.max_amplitude_um = 1200;
    options.evaluate_controls = false;
    const auto result = kr::tune_diff_pair_skew(pcb, intent, nullptr, options);
    std::cout << kr::format_diff_pair_tune_report_json(result);
    if (!result.ok || result.edits.remove_top_level_indices.size() != 2) return 1;
    std::ofstream out(argv[2], std::ios::binary);
    out << result.tuned_pcb_text;
    out.close();
    return out ? 0 : 1;
}
