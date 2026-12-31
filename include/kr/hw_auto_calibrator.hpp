// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gpu_capability.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::hw {

using gpu::ResultClass;
enum class Tier { Small, Medium, Large };
inline constexpr std::array tiers{Tier::Small, Tier::Medium, Tier::Large};
inline constexpr std::array classes{ResultClass::Exact, ResultClass::Filter, ResultClass::Advice,
                                    ResultClass::Analysis};

struct Device {
    std::string api, name, driver, id;
    auto operator<=>(const Device&) const = default;
};
struct HostFingerprint {
    std::string os, arch, cpu, simd, version_digest;
    std::vector<Device> devices;
    std::string sha256() const;
};
// Include any devices supplied by platform modules (e.g. Metal or NPU).
HostFingerprint probe_host(std::string_view build = {}, std::vector<Device> additional = {});

// Miniature workloads use an n x n grid, n = 8, 16, 32. Each output is
// row-major. A: squared EDT, B: dense pair mask, C: winning site per
// placement, D: divider voltages. Only D uses the binary64 vector.
struct Output {
    std::vector<int> cells;
    std::vector<double> values;
};
Output reference(ResultClass, Tier);
using Runner = std::function<Output(Tier)>;
struct Backend {
    std::string name;
    ResultClass kind;
    Runner run;
};
// Compile hw_auto_calibrator.cpp with hipcc for native HIP candidates,
// or as Objective-C++ with Metal on macOS for Metal device discovery.
std::vector<Backend> native_backends(const HostFingerprint&);

struct Selection {
    std::string backend = "cpu";
    std::string parity_sha256;
    std::uint64_t median_ns = 0;
};
struct Trial {
    std::string backend;
    ResultClass kind;
    bool admitted = false;
    std::string reason;
};
struct Profile {
    std::string fingerprint, version_digest;
    bool timed_out = false;
    std::array<std::array<Selection, 3>, 4> selected{};
    std::vector<Trial> trials;
    const Selection& choice(ResultClass, Tier) const;
};

// Nanoseconds since a monotonic epoch. Runner and clock closures must own
// their resources: a stalled driver call can outlive the 10 s watchdog.
// Names are unique per class, ASCII letters/digits or ._:-, 1..128 bytes.
// Invalid registration (including reserved "cpu") throws invalid_argument.
using Clock = std::function<std::uint64_t()>;
Profile calibrate(const HostFingerprint&, std::vector<Backend>, Clock clock = {});
std::string profile_json(const Profile&);
std::string report_json(const Profile&); // --report
bool save_profile(const std::filesystem::path&, const Profile&);
enum class CacheState { Missing, Stale, Hit, Forced };
struct Cache {
    CacheState state = CacheState::Missing;
    std::optional<Profile> profile;
};
Cache load_profile(const std::filesystem::path&, const HostFingerprint&);

struct Calibration {
    Profile profile;
    CacheState cache;
    bool persisted;
};
// First run or --calibrate-hw (force). A cache hit rechecks the selected
// runners before use. No route, board or router settings enter this API.
Calibration first_run(const std::filesystem::path&, bool force = false);
// Replay the miniature with the selected backend. CPU narrow phase,
// tie-break and fallback remain authoritative. D never contributes copper.
std::string canonical_output_sha256(const Profile&, const std::vector<Backend>&, Tier);

} // namespace kr::hw
