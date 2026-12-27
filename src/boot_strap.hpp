// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pin_voltage_limits.hpp"

namespace kr {

struct AssemblyVariantReport;
struct KiCadPcb;

struct StrapRange {
    std::int64_t low, high;
};

struct StrapPull {
    std::string ref;  // External resistor, or "supply" / "reference" for an internal pull.
    std::optional<StrapRange> ohm;
};

struct StrapOutput {
    bool high_z = false;
    std::optional<StrapRange> uv, ohm;
};

struct StrapDriver {
    PadRef pad;
    StrapOutput initial;
    std::string event;
    std::optional<StrapRange> change_us;
    StrapOutput after;
};

struct BootStrap {
    PadRef input, supply, reference;
    std::string variant, event, required, source;
    std::optional<StrapRange> sample_us, supply_uv, operating_uv, leakage_na;
    std::optional<std::int64_t> valid_from_us, vil_uv, vih_uv;
    std::vector<StrapPull> pulls, internal;
    std::vector<StrapDriver> drivers;
    bool internal_declared = false;
};

struct BootReport {
    bool passed = false;
    std::string json, html;
};

BootReport check_boot_strap(const KiCadPcb& pcb, const AssemblyVariantReport& assembly, const BootStrap& spec);

}  // namespace kr
