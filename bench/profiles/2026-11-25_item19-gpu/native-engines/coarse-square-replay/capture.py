# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture ordered demand and each square's input before its original cost is consumed."""
from pathlib import Path
import argparse


def instrument(source):
    path = source / "src/router_search.cpp"
    text = path.read_text()
    start = text.index("    auto eval_sq =")
    stop = text.index("    auto eval_via =", start)
    square = text[start:stop].replace("auto eval_sq =", "auto scalar_square =", 1)
    if "SquareCapture" in text:
        raise ValueError("already instrumented")
    before = """
    static_assert(kHeurShift == 2);
    static thread_local unsigned build_index = 0;
    const unsigned build = ++build_index;
    const bool selected = build == 161 || build == 530 || build == 540 || build == 560 ||
                          build == 1121 || build == 1164;
    std::ofstream capture;
    if (selected) {
        if (!single || p.has_neck) throw std::runtime_error("selected coarse build changed class");
        const char* dir = std::getenv("HR_SQUARE_CAPTURE");
        if (!dir || !*dir) throw std::runtime_error("missing HR_SQUARE_CAPTURE output directory");
        const auto out = std::filesystem::path(dir) / ("build-" + std::to_string(build) + ".bin");
        if (std::filesystem::exists(out)) throw std::runtime_error("capture file already exists");
        capture.exceptions(std::ios::badbit | std::ios::failbit);
        capture.open(out, std::ios::binary);
        const std::array<uint32_t, 11> header = {0x51535248u, 1u, build, u_net, uint32_t(hard_),
            std::bit_cast<uint32_t>(pres_), uint32_t(rx0), uint32_t(ry0), uint32_t(rx1), uint32_t(ry1), uint32_t(nl_)};
        capture.write(reinterpret_cast<const char*>(header.data()), sizeof(header));
    }
"""
    after = """
    auto eval_sq = [&](int l, int X, int Y, int fx0, int fy0, int fx1, int fy1) -> float {
        const float expected = scalar_square(l, X, Y, fx0, fy0, fx1, fy1);
        if (selected) {
            // Bits 0..15 select cells inside the window/corridor and outside the forbid mask.
            // Terminals override static track ownership only, just as in scalar_square.
            std::array<uint32_t, 54> data{};
            data[0] = uint32_t(l);
            data[1] = uint32_t(X);
            data[2] = uint32_t(Y);
            data[5] = std::bit_cast<uint32_t>(expected);
            for (int y = fy0; y <= fy1; ++y) {
                for (int x = fx0; x <= fx1; ++x) {
                    const unsigned lane = 4u * (unsigned(y) & 3u) + (unsigned(x) & 3u);
                    const auto n = idx(l, x, y);
                    const bool in_corridor = !cx.corr_on || cx.corr[
                        static_cast<std::size_t>(div_cf_.div(uint32_t(y))) * cnx_ + div_cf_.div(uint32_t(x))] == cx.corr_gen;
                    if (in_corridor && (!cx.forbid_on || cx.forbid[n] != cx.forbid_gen)) data[3] |= 1u << lane;
                    if (cx.nodes[n].flags & kFlagTerm) data[4] |= 1u << lane;
                    data[6 + lane] = static_cell_[n];
                    data[22 + lane] = (margin_map() ? count_m_ : count_)[n];
                    data[38 + lane] = std::bit_cast<uint32_t>(hist_[n]);
                }
            }
            capture.write(reinterpret_cast<const char*>(data.data()), sizeof(data));
        }
        return expected;
    };

"""
    text = text[:start] + before + square + after + text[stop:]
    mark = "kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);"
    if text.count(mark) != 1:
        raise ValueError("unexpected coarse build call")
    text = text.replace(mark, mark + "\n    if (selected) capture.close();")
    path.write_text("#include <array>\n#include <bit>\n#include <cstdlib>\n#include <filesystem>\n#include <fstream>\n#include <stdexcept>\n" + text)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    instrument(parser.parse_args().source)
