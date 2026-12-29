// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/backdrill.hpp"
#include "kr/kicad_pcb.hpp"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
namespace fs = std::filesystem;

int dimension(std::string_view value) {
    int number = 0;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::invalid_argument("Expected integer micrometres: " + std::string(value));
    return number;
}

void write_new(const fs::path& path, const std::string& content) {
    if (fs::exists(fs::symlink_status(path))) throw std::runtime_error("Output exists: " + path.string());
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    out << content;
    out.close();
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view mode = argc > 1 ? argv[1] : "";
        if (mode == "--suppress-unused-pads" && argc >= 4) {
            kr::PadRetention keep;
            for (int i = 4; i < argc; i += 2) {
                const std::string_view opt = argv[i];
                if (i + 1 == argc) throw std::invalid_argument("Missing retention value");
                if (opt == "--keep-layer") keep.layers.insert(argv[i + 1]);
                else if (opt == "--anchor") keep.anchors.insert(argv[i + 1]);
                else throw std::invalid_argument("Unknown retention option: " + std::string(opt));
            }
            write_new(argv[3], kr::suppress_unused_pads(kr::read_kicad_pcb_file(argv[2]), keep));
        } else if ((mode == "--plan" || mode == "--verify") && argc == 9) {
            const kr::BackdrillProcess process(dimension(argv[4]), dimension(argv[5]), dimension(argv[6]),
                                               dimension(argv[7]), dimension(argv[8]));
            const auto plan = kr::plan_backdrills(kr::read_kicad_pcb_file(argv[2]), process);
            const fs::path dir(argv[3]);
            if (mode == "--plan") {
                if (!fs::create_directory(dir)) throw std::runtime_error("Select a new output directory");
                for (const auto& [name, data] : plan.files) write_new(dir / name, data);
                write_new(dir / "schedule.csv", plan.schedule);
            } else {
                std::map<std::string, std::string> files;
                for (const auto& entry : fs::directory_iterator(dir)) {
                    const auto name = entry.path().filename().string();
                    if (!entry.is_regular_file()) throw std::runtime_error("Unexpected entry: " + name);
                    std::ifstream in(entry.path(), std::ios::binary);
                    if (!in) throw std::runtime_error("Cannot read " + name);
                    std::string bytes{std::istreambuf_iterator<char>(in), {}};
                    if (name == "schedule.csv") {
                        if (bytes != plan.schedule) throw std::runtime_error("Schedule does not match board and process");
                    } else files.emplace(name, std::move(bytes));
                }
                kr::verify_backdrills(plan, files);
                std::cout << "Verified " << files.size() << " drill files\n";
            }
        } else {
            std::cerr << "kr_backdrill --suppress-unused-pads BOARD OUTPUT [--keep-layer LAYER] [--anchor UUID]\n"
                         "kr_backdrill --plan|--verify BOARD DIRECTORY MAX_STUB OVERSIZE REGISTRATION DEPTH_TOL POINT_HEIGHT\n"
                         "Use integer micrometres for all process dimensions.\n";
            return 2;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
