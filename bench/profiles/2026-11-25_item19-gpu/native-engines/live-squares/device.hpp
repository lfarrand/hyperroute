// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>

namespace live_squares {
using Word = std::uint32_t;
struct Input {
    Word active, terminals;
    Word cell[16], occupancy[16], history[16];
};
static_assert(sizeof(Input) == 200);
constexpr unsigned capacity = 256;
struct Device {
    void* handle{};
    Input* inputs{};
    Word* outputs{};
};
}

#if defined(_WIN32) && defined(HR_SQUARE_DEVICE)
#define HR_SQ_API __declspec(dllexport)
#elif defined(_WIN32)
#define HR_SQ_API __declspec(dllimport)
#else
#define HR_SQ_API
#endif
extern "C" {
HR_SQ_API bool square_open(live_squares::Device*);
HR_SQ_API void square_close(live_squares::Device*);
HR_SQ_API bool square_submit(live_squares::Device*, unsigned n, unsigned net, unsigned hard, float pressure);
// 0 pending, 1 completed with CPU-visible output, -1 device failure.
HR_SQ_API int square_poll(live_squares::Device*);
// Device intervals in milliseconds. Metal uses shared memory and reports its command buffer interval.
HR_SQ_API bool square_times(live_squares::Device*, float durations[3]);
HR_SQ_API bool square_wait(live_squares::Device*);
}
