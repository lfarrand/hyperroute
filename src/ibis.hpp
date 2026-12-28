// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::ibis {

using Card = std::vector<std::string>;
using Table = std::vector<std::pair<double, double>>;

struct Current {
    double amps{}, slope{};
};

struct Buffer {
    std::string port, component, pin, model, corner;
    double resistance{}, inductance{}, capacitance{}, die_cap{}, supply{};
    double delay{}, rise{}, fall{}, width{}, period{};
    Table ground, power, up, down;
    std::size_t die{};

    Current evaluate(double voltage, double time, bool check_range) const;
};

std::vector<Buffer> read(std::string_view bytes, const std::vector<Card>& bindings,
                         const std::set<std::string>& ports);
std::string metadata(std::string_view bytes, const std::vector<Buffer>& buffers);

}  // namespace kr::ibis
