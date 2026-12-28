// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/gpu_device.hpp"
#include <optional>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace kr {
struct PexResult;

enum class SpiceBackend { Cpu, Vulkan, Cudss };
enum class SpiceRefusal { None, Small, NotBuilt, NoDevice, NoFloat64, Memory, Solver, Accuracy };

struct SpiceDrive {
    std::string node;
    std::vector<double> amperes;  // Current into the node at dt, 2dt, ... from zero initial state.
};

struct SpiceLoad {
    std::string node;
    // Return shunt current and its derivative at (volts, seconds). Must be pure for CPU replay.
    struct Stamp {
        double current, derivative;
    };
    std::function<Stamp(double, double)> evaluate;
};

struct SpiceTransient {
    double step_s = 0;
    std::vector<SpiceDrive> drives;
    std::vector<std::string> probes;
    std::vector<SpiceLoad> loads;
    SpiceBackend backend = SpiceBackend::Cpu;
    std::uint32_t min_nodes = 5000;
    // Optional constraints from a prior capability probe. Never override a live refusal.
    std::optional<gpu::Capabilities> device_limits;
    bool chord = false;
    std::uint32_t pcg_iterations = 64;  // Zero selects direct factorization.
    // Optional, case-sensitive substring of the Vulkan physical device name.
    std::string vulkan_device;
};

struct SpiceWaveforms {
    SpiceBackend used = SpiceBackend::Cpu;
    SpiceRefusal refusal = SpiceRefusal::None;
    std::string diagnostic, device;
    std::vector<std::vector<double>> volts;  // Probe order, excludes t=0.
    double rms_v = 0, peak_v = 0;            // Worst probe against CPU replay.
    double max_charge_error_c = 0;
    std::uint64_t direct_solves = 0, pcg_solves = 0, polish_steps = 0;
    std::uint64_t vulkan_factorizations = 0;
};

// Class D only. Backward Euler for grounded positive RLC networks without mutual inductance.
// Fail on unsupported models, a singular reference or non-convergence. Never return a partial trace.
SpiceWaveforms simulate_pex_transient(const PexResult&, const SpiceTransient&);
}  // namespace kr
