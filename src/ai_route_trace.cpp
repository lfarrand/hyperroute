// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_route_trace.hpp"

#include <iomanip>
#include <limits>
#include <locale>

#include "kr/board_input.hpp"
#include "router_internal.hpp"

namespace kr::grid_router {

AiRouteTrace::AiRouteTrace() {
    for (auto* out : {&decisions_, &detail_}) {
        out->imbue(std::locale::classic());
        *out << std::boolalpha << std::setprecision(std::numeric_limits<double>::max_digits10);
    }
}

void GridRouter::trace_pass(const std::vector<int>& todo, bool partial) const {
    auto& trace = *ai_trace_;
    auto& out = trace.decisions_;
    if (!trace.pass_) {
        out << R"(,"grid":{"pitch_um":)" << g_ << R"(,"nx":)" << nx_ << R"(,"ny":)" << ny_
            << R"(,"layers":)" << nl_ << R"(,"nets":)" << plans_.size()
            << R"(},"max_expansions":)" << opt_.max_expansions << R"(,"pass_budget":)" << opt_.pass_expansions_budget
            << R"(,"passes":[)";
    } else {
        out << "]},";
    }
    trace.pass_ = pass_index_ + 1;
    trace.wave_ = 0;
    out << R"({"pass":)" << trace.pass_ << R"(,"partial":)" << partial << R"(,"pressure":)" << pres_
        << R"(,"via_cost":)" << via_cost_ << R"(,"corridor_factor":)" << cf_ << R"(,"order":[)";
    for (std::size_t i = 0; i < todo.size(); ++i) out << (i ? "," : "") << todo[i];
    out << R"(],"waves":[)";
}

// The wave order can differ from the pass order. Keep both before any worker starts.
void GridRouter::trace_dispatch(const std::vector<int>& nets, const std::vector<Seed>& seeds, bool wide) const {
    auto& trace = *ai_trace_;
    auto& out = trace.decisions_;
    if (trace.wave_) out << ',';
    out << R"({"wave":)" << ++trace.wave_ << R"(,"wide_index":)" << (wide ? ++trace.wide_ : 0)
        << R"(,"actions":[)";
    for (std::size_t i = 0; i < nets.size(); ++i) {
        const auto n = static_cast<std::size_t>(nets[i]);
        const bool capped = opt_.prune_unroutable && pass_index_ > 0 && !cap_whole_ripup_.empty() && cap_whole_ripup_[n];
        out << (i ? "," : "") << R"({"net":)" << n << R"(,"seeded":)" << (!seeds.empty() && seeds[i].ok)
            << R"(,"ripup_capped":)" << capped << "}";
    }
    out << "]}";
}

// Item 209 counts only wide dispatches. Save its own index and the item 206 index.
void AiRouteTrace::searches(const WaveRecord& record) {
    detail_ << R"({"pass":)" << record.pass + 1 << R"(,"wave":)" << wave_
            << R"(,"wide_index":)" << record.wave << R"(,"fingerprint":")" << record.fingerprint
            << R"(","via_cost":)" << record.via_cost << R"(,"searches":[)";
    bool first = true;
    for (const auto& search : record.searches) {
        const auto& w = search.window;
        detail_ << (first ? "" : ",") << R"({"net":)" << search.net << R"(,"window":[)"
                << w[0] << ',' << w[1] << ',' << w[2] << ',' << w[3] << R"(],"corridor":)" << search.corridor_on
                << R"(,"found":)" << search.result.found << R"(,"expansions":)" << search.result.expansions << "}";
        first = false;
    }
    detail_ << "]}";
}

std::string AiRouteTrace::json(std::string_view session) const {
    if (!pass_) return "null";
    std::ostringstream out;
    out << R"({"schema":"kr.route-trace.v1","board_sha256":")" << board_
        << R"(","options_sha256":")" << options_ << R"(","fingerprint":")" << fingerprint_
        << R"(","session_sha256":")" << input_sha256(session) << '"' << decisions_.view()
        << R"(]}],"detail":)" << (detail_.view().empty() ? "null" : detail_.view()) << '}';
    return out.str();
}

}  // namespace kr::grid_router
