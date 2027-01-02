// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "api.hpp"
#include <cstdint>
#include <memory>
#include <string>

// The caller serializes queries. One device, pipeline and static scene per index.
class PersistentRayIndex {
public:
    static constexpr uint32_t capacity = 2048;
    PersistentRayIndex(const std::vector<Box>& boxes, const std::string& shader);
    ~PersistentRayIndex();
    void query(const Ray* rays, uint32_t count, uint32_t* possible);
    std::string device_name() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct PersistentRayDeviceInfo {
    bool available = false;
    std::string device_name;
    std::string api_version;
    std::string reason;
};

PersistentRayDeviceInfo probe_persistent_rt_device();

namespace kr::grid_router {
struct PersistentRaySummary {
    std::uint64_t rt_reports = 0;
    std::uint64_t async_reports = 0;
    std::uint64_t builds = 0;
    std::uint64_t batches = 0;
    std::uint64_t probes = 0;
    std::uint64_t free_edges = 0;
    std::uint64_t queued = 0;
    std::uint64_t dropped = 0;
    std::uint64_t late = 0;
    std::uint64_t conflicts = 0;
    std::uint64_t failed = 0;
    std::string device_name;
};

void reset_persistent_rt_summary();
PersistentRaySummary persistent_rt_summary();
} // namespace kr::grid_router
