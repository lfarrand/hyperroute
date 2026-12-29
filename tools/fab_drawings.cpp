// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_drawings.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
std::string read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream bytes;
    if (!(bytes << file.rdbuf()) || file.bad()) throw std::runtime_error("Cannot read " + path.string());
    return bytes.str();
}

void write(const std::filesystem::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << data;
    out.close();
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 4 && argc != 5) {
        std::cerr << "Usage: kr_fab_drawings BOARD kr_drawing.json NEW_DIRECTORY [approved/drawing.json]\n";
        return 1;
    }
    try {
        const auto result = kr::make_fab_drawings(read(argv[1]), read(argv[2]), argc == 5 ? read(argv[4]) : "");
        const std::filesystem::path dir(argv[3]);
        if (!std::filesystem::create_directory(dir)) throw std::runtime_error("Use a new output directory");
        for (const auto& [name, svg] : result.svg) write(dir / (name + ".svg"), svg);
        write(dir / "drawings.pdf", result.pdf);
        write(dir / "drawing.json", result.record);
        for (const auto& issue : result.issues) std::cerr << issue << '\n';
        return result.releasable() ? 0 : 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
