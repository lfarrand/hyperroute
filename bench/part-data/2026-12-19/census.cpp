// SPDX-License-Identifier: AGPL-3.0-or-later
// Count native cache keys. Do not print identifiers or contact a provider.
#include "kr/place_route_loop.hpp"

#include <filesystem>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: census CACHE BOARD...\n";
        return 2;
    }
    kr::PartDataCache cache;
    std::string error;
    if (!cache.load_from_file(argv[1], &error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << "board,footprints,keys,missing_mpn,sheet,neither,matched,thermal_refs\n";
    for (int i = 2; i < argc; ++i) {
        const auto pcb = kr::read_kicad_pcb_file(argv[i]);
        const auto keys = kr::extract_board_part_queries(pcb);
        int missing = 0, sheets = 0, neither = 0, matched = 0;
        for (const auto& key : keys) {
            const bool sheet = key.datasheet_url.starts_with("https://") ||
                               key.datasheet_url.starts_with("http://");
            missing += key.mpn.empty();
            sheets += sheet;
            neither += key.mpn.empty() && !sheet;
            const auto* record = cache.peek(key);
            matched += record && !record->not_found;
        }
        kr::PlaceRouteLoopOptions options;
        options.part_data_cache = &cache;
        std::string source;
        const auto specs = kr::placement_part_thermal_specs(pcb, options, nullptr, source);
        std::size_t thermal_refs = 0;
        for (const auto& spec : specs) {
            if (spec.temp_limit_c || spec.theta_ja_c_per_w || spec.power_w > 0) ++thermal_refs;
        }
        std::cout << std::filesystem::path(argv[i]).stem().string() << ',' << pcb.footprints.size()
                  << ',' << keys.size() << ',' << missing << ',' << sheets << ',' << neither
                  << ',' << matched << ',' << thermal_refs << '\n';
    }
}
