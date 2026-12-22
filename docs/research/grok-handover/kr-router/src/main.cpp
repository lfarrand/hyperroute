#include "kr/router.hpp"
#include "kr/device_selector.hpp"
#include <iostream>
#include <string>

static void print_usage() {
    std::cout << R"(
kicad-router — high-performance heterogeneous KiCad autorouter

Usage:
  kicad-router --input <board.kicad_pcb|board.dsn> --output <routed.kicad_pcb|routed.ses>
               [--backend auto|cpu|hip|metal|cuda|vulkan|sycl]
               [--verbose]
               [--list-devices]

Examples:
  kicad-router --input demo.kicad_pcb --output demo_routed.kicad_pcb
  kicad-router --input demo.dsn --output demo.ses --backend hip --verbose
  kicad-router --list-devices

Notes:
  - Creates a temporary working copy; original board is never modified.
  - Device selection prefers RDNA Wave32 (HIP) for pathfinding on AMD GPUs.
  - CPU path uses AVX2 when available.
  - Current binary is a high-quality skeleton; full Delta-Stepping kernels
    and complete DRC/curved support are progressive.
)";
}

int main(int argc, char** argv) {
    kr::RouterOptions opts;
    bool list_devices = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--input" && i + 1 < argc) {
            opts.input = argv[++i];
        } else if (arg == "--output" && i + 1 < argc) {
            opts.output = argv[++i];
        } else if (arg == "--backend" && i + 1 < argc) {
            opts.backend = argv[++i];
        } else if (arg == "--verbose" || arg == "-v") {
            opts.verbose = true;
        } else if (arg == "--list-devices") {
            list_devices = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        }
    }

    if (list_devices) {
        auto devices = kr::DeviceSelector::enumerate();
        std::cout << "Detected devices:\n";
        for (const auto& d : devices) {
            std::cout << "  - " << d.name
                      << " (score " << d.estimated_score
                      << ", wave " << d.wavefront_size << ")\n";
        }
        return 0;
    }

    if (opts.input.empty() || opts.output.empty()) {
        print_usage();
        return 1;
    }

    // Map backend string to force if requested
    if (opts.backend == "cpu") {
        kr::DeviceSelector::force_backend(kr::DeviceType::CPU);
    } else if (opts.backend == "hip") {
        kr::DeviceSelector::force_backend(kr::DeviceType::GPU_HIP);
    } else if (opts.backend == "metal") {
        kr::DeviceSelector::force_backend(kr::DeviceType::GPU_METAL);
    }

    kr::Router router(opts);
    auto result = router.run();

    if (result.success) {
        std::cout << "Success: " << result.message
                  << " (" << result.elapsed_seconds << " s)\n";
        return 0;
    } else {
        std::cerr << "Error: " << result.message << "\n";
        return 1;
    }
}
