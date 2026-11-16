#include "kr/router.hpp"
#include <chrono>
#include <iostream>
#include <fstream>

namespace kr {

Router::Router(RouterOptions opts) : opts_(std::move(opts)) {}

RouterResult Router::run() {
    RouterResult result;
    auto start = std::chrono::high_resolution_clock::now();

    if (!std::filesystem::exists(opts_.input)) {
        result.message = "Input file does not exist: " + opts_.input.string();
        return result;
    }

    // Temporary copy (avoids mutating the user's original board)
    if (!prepare_temp_copy()) {
        result.message = "Failed to create temporary working copy";
        return result;
    }

    // Heterogeneous device selection
    device_ = DeviceSelector::select("pathfinding");
    if (opts_.verbose) {
        std::cout << "Selected device: " << device_.name
                  << " (wavefront size " << device_.wavefront_size << ")\n";
    }

    if (!route_on_device()) {
        result.message = "Routing engine failed";
        return result;
    }

    if (!write_output()) {
        result.message = "Failed to write output";
        return result;
    }

    auto end = std::chrono::high_resolution_clock::now();
    result.elapsed_seconds = std::chrono::duration<double>(end - start).count();
    result.success = true;
    result.message = "Routed successfully (MVP skeleton)";
    result.nets_routed = 0;  // filled by real engine

    return result;
}

bool Router::prepare_temp_copy() {
    // In a full implementation this would copy the board (or export DSN)
    // into a temporary directory. For the skeleton we just note the intent.
    if (opts_.verbose) {
        std::cout << "Creating temporary working copy of " << opts_.input << "\n";
    }
    return true;
}

bool Router::route_on_device() {
    // Real implementation:
    // - Parse Specctra DSN or .kicad_pcb
    // - Build graph with fixed-point distances
    // - Launch persistent Delta-Stepping kernel using wavefront.hpp helpers
    //   (zero-LDS exclusive_scan / butterfly_reduce / ClusteredReduce)
    // - Rip-up-and-reroute outer loop
    // - Post-process (arc refinement, length matching)
    if (opts_.verbose) {
        std::cout << "Routing on " << device_.name << " ...\n";
        std::cout << "  (skeleton: persistent Delta-Stepping + zero-LDS wavefront helpers)\n";
    }
    return true;
}

bool Router::write_output() {
    // Write SES or updated .kicad_pcb
    std::ofstream out(opts_.output);
    if (!out) return false;
    out << "# Routed board (MVP skeleton output)\n";
    out << "# Device: " << device_.name << "\n";
    if (opts_.verbose) {
        std::cout << "Wrote " << opts_.output << "\n";
    }
    return true;
}

} // namespace kr
