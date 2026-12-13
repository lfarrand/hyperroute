// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Ray { float origin[4], delta[4]; };
struct Box { float lo[4], hi[4]; };
struct Node { Box box; int32_t meta[4]; };
static_assert(sizeof(Ray) == 32 && sizeof(Box) == 32 && sizeof(Node) == 48);

struct GpuResult {
    std::vector<uint32_t> masks;
    double setup_ms, query_ms;
    std::string device;
};

GpuResult gpu_run(bool rt, const std::vector<Box>& boxes, const std::vector<Node>& nodes,
                  const std::vector<Ray>& rays, const std::string& shader_path);
