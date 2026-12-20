// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "api.hpp"
#include <memory>

// The caller serializes queries. One device, pipeline and static scene per index.
class PersistentRayIndex {
public:
    static constexpr uint32_t capacity = 2048;
    PersistentRayIndex(const std::vector<Box>& boxes, const std::string& shader);
    ~PersistentRayIndex();
    void query(const Ray* rays, uint32_t count, uint32_t* possible);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
