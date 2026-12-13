// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#ifdef __METAL_VERSION__
#include <metal_stdlib>
#else
#include <vector>
#endif

namespace rekey_fields {
struct Box { int x0, y0, x1, y1; };
struct Sample { float distance; unsigned tag; };
struct Params {
    Box window, squares, coarse_sources, fine_sources;
    unsigned count, shift, coarse_gen, fine_gen;
    unsigned coarse_exhausted, fine_exhausted, fine_active;
    float coarse_stop, fine_stop, round_slack, abs_slack;
};
struct Query {
    unsigned node;
    int x, y;
    float g, octile;
    unsigned goal_gen;
    Sample corners[4], fine;
};
struct Reply { float h, priority; };
#ifndef __METAL_VERSION__
static_assert(sizeof(Params) == 108 && sizeof(Query) == 64 && sizeof(Reply) == 8);
std::vector<Reply> evaluate(const Params&, const std::vector<Query>&);
#endif
}
