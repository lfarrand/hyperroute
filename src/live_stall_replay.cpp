// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/live_stall_replay.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <istream>
#include <ostream>
#include <memory>
#include <queue>
#include <utility>
#include <stdexcept>
#ifdef KR_HAS_ZSTD
#include <zstd.h>
#include <zstd_errors.h>
#endif

namespace kr {
namespace {
struct Bottleneck {
    int width;
    RouteSite site;
};

// Max-min Dijkstra. At equal width, settle the lower vertex first.
std::optional<Bottleneck> widest(std::span<const PassageCell> cells, std::size_t start,
                                 std::size_t goal, bool all, std::size_t& budget) {
    auto capacity = [&](std::size_t i) {
        const auto& c = cells[i];
        return all ? std::min(c.fixed_nm, c.movable_nm) : c.fixed_nm;
    };
    using Entry = std::pair<int, std::size_t>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
    std::vector<Bottleneck> best(cells.size(), {-1, {}});
    best[start] = {capacity(start), cells[start].site};
    queue.emplace(-best[start].width, start);
    while (!queue.empty() && budget) {
        const auto [negative, i] = queue.top();
        queue.pop();
        if (best[i].width != -negative) continue;
        --budget;
        if (i == goal) return best[i];
        for (auto j : cells[i].neighbours) {
            int width = std::min(best[i].width, capacity(j));
            if (width <= best[j].width) continue;
            best[j] = width < best[i].width ? Bottleneck{width, cells[j].site} : best[i];
            queue.emplace(-width, j);
        }
    }
    return std::nullopt;
}

RouteEvent gap(std::int64_t seq) {
    RouteEvent e;
    e.kind = RouteEventKind::OverflowResync;
    e.seq = seq;
    return e;
}
}  // namespace

PassageProbe probe_passage(std::span<const PassageCell> cells, std::size_t start, std::size_t goal,
                           int required_nm, std::size_t budget, bool clipped) {
    if (clipped || start >= cells.size() || goal >= cells.size() || required_nm <= 0) return {};
    for (const auto& c : cells) {
        if (c.fixed_nm < 0 || c.movable_nm < 0) return {};
        for (auto j : c.neighbours) if (j >= cells.size()) return {};
    }
    auto fixed = widest(cells, start, goal, false, budget);
    auto all = widest(cells, start, goal, true, budget);
    if (!fixed || !all) return {};
    auto cause = fixed->width < required_nm ? BlockerCause::FixedGap :
                 all->width < required_nm ? BlockerCause::ContestedCopper : BlockerCause::FitsLocally;
    return {ProbeStatus::Measured, fixed->width, all->width, fixed->site, all->site, cause};
}

HeatGrid::HeatGrid(int columns, int rows) : columns_(columns), rows_(rows) {
    if (columns < 1 || rows < 1 || columns > 128 || rows > 128)
        throw std::invalid_argument("heat grid dimensions outside 1..128");
    expansions_.resize(columns * rows);
    history_.resize(columns * rows);
}

void HeatGrid::add(int x, int y, std::int64_t expansions, std::int64_t history) {
    if (x < 0 || y < 0 || x >= columns_ || y >= rows_ || expansions < 0 || history < 0)
        throw std::invalid_argument("invalid heat sample");
    auto i = y * columns_ + x;
    constexpr auto limit = std::numeric_limits<std::int64_t>::max();
    expansions_[i] += std::min(expansions, limit - expansions_[i]);
    history_[i] += std::min(history, limit - history_[i]);
}

void HeatGrid::add_cell(int x, int y, int grid_width, int grid_height, std::int64_t expansions, std::int64_t history) {
    if (x < 0 || x >= grid_width || y < 0 || y >= grid_height)
        throw std::invalid_argument("invalid search cell");
    add(static_cast<int>(std::int64_t{x} * columns_ / grid_width),
        static_cast<int>(std::int64_t{y} * rows_ / grid_height), expansions, history);
}

std::vector<int> HeatGrid::normalized(bool history) const {
    const auto& data = counts(history);
    const double peak = static_cast<double>(*std::max_element(data.begin(), data.end()));
    std::vector<int> result(data.size());
    if (peak)
        for (std::size_t i = 0; i < data.size(); ++i)
            result[i] = static_cast<int>(std::sqrt(data[i] / peak) * 255 + 0.5);
    return result;
}

RouteEventQueue::RouteEventQueue(std::size_t capacity) {
    if (!capacity || capacity >= ring_.max_size()) throw std::invalid_argument("invalid queue size");
    ring_.resize(capacity + 1);
}

bool RouteEventQueue::publish(RouteEvent event) noexcept {
    const auto tail = tail_.load(std::memory_order_relaxed);
    const auto next = (tail + 1) % ring_.size();
    event.seq = ++issued_;
    const bool room = next != head_.load(std::memory_order_acquire);
    if (room) {
        ring_[tail] = std::move(event);
        tail_.store(next, std::memory_order_release);
    }
    published_.store(issued_, std::memory_order_release);
    return room;
}

std::optional<RouteEvent> RouteEventQueue::poll() {
    std::optional<RouteEvent> event;
    const auto watermark = published_.load(std::memory_order_acquire);
    const auto head = head_.load(std::memory_order_relaxed);
    if (head == tail_.load(std::memory_order_acquire)) {
        if (consumed_ >= watermark) return event;
        consumed_ = watermark;
        event.emplace(gap(consumed_));
        return event;
    }
    if (ring_[head].seq > consumed_ + 1) {
        consumed_ = ring_[head].seq - 1;
        event.emplace(gap(consumed_));
        return event;
    }
    const auto seq = ring_[head].seq;
    event.emplace(std::move(ring_[head]));
    head_.store((head + 1) % ring_.size(), std::memory_order_release);
    consumed_ = seq;
    return event;
}

StallFreeze::StallFreeze(unsigned failures, std::size_t capacity)
    : threshold_(failures), capacity_(capacity) {
    if (!failures || !capacity) throw std::invalid_argument("invalid stall limits");
}

void StallFreeze::show(const RouteEvent& e) {
    if (e.kind == RouteEventKind::AttemptStart || e.kind == RouteEventKind::OverflowResync ||
        e.seq - display_.seq != 1 || e.net != display_.net || e.attempt != display_.attempt)
        rejected_.reset();
    if (e.kind == RouteEventKind::RejectedPath) rejected_ = e;
    display_ = e;
}

void StallFreeze::receive(const RouteEvent& e) {
    const auto previous = ring_.empty() ? 0 : ring_.back().seq;
    if (e.seq <= previous) throw std::invalid_argument("out of order event");
    if (e.kind == RouteEventKind::OverflowResync || e.seq - previous > 1) {
        gap_ = e.kind == RouteEventKind::OverflowResync ? e : gap(e.seq - 1);
        streak_ = 0;
    }
    if (ring_.size() == capacity_) {
        if (ring_.front().seq > display_.seq && (!gap_ || gap_->seq < ring_.front().seq))
            gap_ = gap(ring_.front().seq);
        ring_.pop_front();
    }
    ring_.push_back(e);
    if (frozen_) return;
    show(e);
    if (e.kind == RouteEventKind::Verdict) {
        streak_ = e.outcome == AttemptOutcome::Failed ? streak_ + 1 : 0;
        frozen_ = streak_ >= threshold_;
    }
}

bool StallFreeze::single_step() {
    for (const auto& e : ring_) {
        if (e.seq <= display_.seq) continue;
        if (e.seq - display_.seq > 1 && e.kind != RouteEventKind::OverflowResync) {
            show(gap(e.seq - 1));
            gap_ = display_;
            frozen_ = true;
            return true;
        }
        show(e);
        frozen_ = true;
        return true;
    }
    return false;
}

bool StallFreeze::seek(std::int64_t seq) {
    auto target = std::find_if(ring_.begin(), ring_.end(), [&](const auto& e) { return e.seq == seq; });
    if (target == ring_.end()) return false;
    rejected_.reset();
    for (auto it = ring_.begin(); it != target + 1; ++it) show(*it);
    frozen_ = true;
    return true;
}

std::optional<RouteEvent> StallFreeze::dismiss_and_catch_up() {
    frozen_ = false;
    streak_ = 0;
    for (const auto& e : ring_) if (e.seq > display_.seq) show(e);
    return std::exchange(gap_, std::nullopt);
}

namespace {
constexpr std::size_t max_frame = 4 * 1024 * 1024;
constexpr std::array kinds{"AttemptStart", "RejectedPath", "BlockerSite", "PassSnapshot", "Verdict", "OverflowResync", "End"};

std::string encode(const RouteEvent& e) {
    if (e.seq <= 0 || e.expansions < 0 || e.path.size() > 65536)
        throw std::invalid_argument("invalid route event");
    const auto& p = e.probe;
    if (e.outcome < AttemptOutcome::None || e.outcome > AttemptOutcome::Success ||
        p.status < ProbeStatus::Unknown || p.status > ProbeStatus::Measured ||
        p.cause < BlockerCause::Unknown || p.cause > BlockerCause::FitsLocally ||
        (p.status == ProbeStatus::Unknown ? p != PassageProbe{} :
         p.cause == BlockerCause::Unknown || p.widest_gap_all_copper_nm < 0 ||
         p.widest_gap_fixed_only_nm < p.widest_gap_all_copper_nm))
        throw std::invalid_argument("inconsistent verdict or passage measurement");
    std::string line = "{\"seq\":" + std::to_string(e.seq) + ",\"kind\":\"" +
                       kinds.at(static_cast<unsigned>(e.kind)) + "\"";
    auto field = [&](const char* key, std::int64_t value) {
        line += ",\"" + std::string(key) + "\":" + std::to_string(value);
    };
    field("net", e.net);
    field("attempt", e.attempt);
    field("pass", e.pass);
    field("expansions", e.expansions);
    field("outcome", static_cast<int>(e.outcome));
    field("status", static_cast<int>(p.status));
    field("widest_gap_fixed_only_nm", p.widest_gap_fixed_only_nm);
    field("widest_gap_all_copper_nm", p.widest_gap_all_copper_nm);
    field("cause", static_cast<int>(p.cause));
    auto site = [&](RouteSite s) {
        line += "[" + std::to_string(s.x_nm) + "," + std::to_string(s.y_nm) + "," + std::to_string(s.layer) + "]";
    };
    line += ",\"fixed_site\":";
    site(p.fixed_site);
    line += ",\"all_site\":";
    site(p.all_site);
    line += ",\"path\":[";
    for (const auto& s : e.path) {
        if (line.back() != '[') line += ',';
        site(s);
    }
    line += "],\"heat\":[";
    if (e.heat) {
        line += std::to_string(e.heat->columns()) + "," + std::to_string(e.heat->rows());
        for (bool channel : {false, true})
            for (auto n : e.heat->counts(channel)) line += "," + std::to_string(n);
    }
    return line + "]}\n";
}

using Json = detail::JsonValue;
std::int64_t integer(const Json& v) {
    if (!v.is_int) throw std::invalid_argument("expected integer");
    return v.int_val;
}

int number(const Json& v) {
    auto n = integer(v);
    if (!std::in_range<int>(n)) throw std::invalid_argument("integer out of range");
    return static_cast<int>(n);
}

RouteSite decode_site(const Json& v) {
    return {integer(v.arr_val.at(0)), integer(v.arr_val.at(1)), number(v.arr_val.at(2))};
}

RouteEvent decode(std::string_view line) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(line).parse(root, error)) throw std::invalid_argument(error);
    const auto& o = root.obj_val;
    RouteEvent e;
    e.seq = integer(o.at("seq"));
    const auto& name = o.at("kind").str_val;
    e.kind = static_cast<RouteEventKind>(std::find(kinds.begin(), kinds.end(), name) - kinds.begin());
    e.net = number(o.at("net"));
    e.attempt = number(o.at("attempt"));
    e.pass = number(o.at("pass"));
    e.expansions = integer(o.at("expansions"));
    e.outcome = static_cast<AttemptOutcome>(number(o.at("outcome")));
    auto& p = e.probe;
    p.status = static_cast<ProbeStatus>(number(o.at("status")));
    p.widest_gap_fixed_only_nm = number(o.at("widest_gap_fixed_only_nm"));
    p.widest_gap_all_copper_nm = number(o.at("widest_gap_all_copper_nm"));
    p.cause = static_cast<BlockerCause>(number(o.at("cause")));
    p.fixed_site = decode_site(o.at("fixed_site"));
    p.all_site = decode_site(o.at("all_site"));
    for (const auto& v : o.at("path").arr_val) e.path.push_back(decode_site(v));
    const auto& heat = o.at("heat").arr_val;
    if (!heat.empty()) {
        e.heat.emplace(number(heat.at(0)), number(heat.at(1)));
        const int w = e.heat->columns(), count = w * e.heat->rows();
        for (int i = 0; i < count; ++i)
            e.heat->add(i % w, i / w, integer(heat.at(2 + i)), integer(heat.at(2 + count + i)));
    }
    if (encode(e) != line) throw std::invalid_argument("invalid replay schema");
    return e;
}
}  // namespace

std::string replay_frame(const RouteEvent& e, bool compress) {
    auto line = encode(e);
#ifdef KR_HAS_ZSTD
    if (compress) {
        std::string frame(ZSTD_compressBound(line.size()), '\0');
        std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> ctx(ZSTD_createCCtx(), ZSTD_freeCCtx);
        if (!ctx || ZSTD_isError(ZSTD_CCtx_setParameter(ctx.get(), ZSTD_c_checksumFlag, 1)))
            throw std::runtime_error("cannot initialize replay compressor");
        auto size = ZSTD_compress2(ctx.get(), frame.data(), frame.size(), line.data(), line.size());
        if (ZSTD_isError(size)) throw std::runtime_error(ZSTD_getErrorName(size));
        frame.resize(size);
        return frame;
    }
#else
    (void)compress;
#endif
    return line;
}

ReplayLog read_replay(std::string_view bytes, std::size_t* consumed) {
    ReplayLog log;
    const auto total = bytes.size();
    while (!bytes.empty()) {
        const auto offset = total - bytes.size();
        std::string_view line;
#ifdef KR_HAS_ZSTD
        std::string decoded;
        if (bytes.front() == '\x28') {
            auto size = ZSTD_findFrameCompressedSize(bytes.data(), bytes.size());
            if (ZSTD_isError(size)) {
                log.truncated = ZSTD_getErrorCode(size) == ZSTD_error_srcSize_wrong;
                log.invalid = !log.truncated;
                break;
            }
            auto raw = ZSTD_getFrameContentSize(bytes.data(), size);
            if (raw > max_frame) {
                log.invalid = true;
                break;
            }
            decoded.resize(raw);
            if (ZSTD_decompress(decoded.data(), decoded.size(), bytes.data(), size) != raw) {
                log.invalid = true;
                break;
            }
            line = decoded;
            bytes.remove_prefix(size);
        } else
#endif
        {
            auto end = bytes.find('\n');
            if (bytes.front() != '{' || (end != bytes.npos && end >= max_frame)) {
                log.invalid = true;
                break;
            }
            if (end == bytes.npos) {
                log.truncated = true;
                break;
            }
            line = bytes.substr(0, end + 1);
            bytes.remove_prefix(line.size());
        }
        try {
            auto e = decode(line);
            if (!log.events.empty()) {
                const auto last = log.events.back().seq;
                if (e.seq <= last) throw std::invalid_argument("sequence regression");
                if (e.seq - last > 1 && e.kind != RouteEventKind::OverflowResync)
                    throw std::invalid_argument("unmarked sequence gap");
            }
            log.events.push_back(std::move(e));
            log.offsets.push_back(offset);
        } catch (const std::logic_error&) {
            log.invalid = true;
            break;
        }
    }
    if (consumed) *consumed = total - bytes.size();
    return log;
}

// Decode a bounded batch at a time. Keep only the incomplete last frame.
// A suffix read by read_replay() may start anywhere. A file must start at 1.
bool replay_stream(std::istream& in, std::ostream& out, std::ostream& err) {
    std::int64_t last = 0;
    bool end = false, missing = false;
    std::string pending;
    std::array<char, 65536> chunk;
    while (in.read(chunk.data(), chunk.size()) || in.gcount()) {
        pending.append(chunk.data(), static_cast<std::size_t>(in.gcount()));
        std::size_t used = 0;
        const auto log = read_replay(pending, &used);
        for (const auto& e : log.events) {
            if (end || e.seq <= last || e.seq - last != 1 || e.kind == RouteEventKind::OverflowResync) {
                err << "Missing or out-of-order frames at event " << e.seq << '\n';
                missing = true;
            }
            out << replay_frame(e, false);
            last = e.seq;
            end = e.kind == RouteEventKind::End;
        }
        pending.erase(0, used);
        if (log.invalid || pending.size() > max_frame * 2) {
            err << "Invalid or unsupported frame. Playback is incomplete.\n";
            return false;
        }
    }
    if (!in.eof() || in.bad() || !out || !pending.empty() || !end) {
        err << "Empty, truncated or unreadable recording. Missing frames after " << last << ".\n";
        return false;
    }
    return !missing;
}
}  // namespace kr
