// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 149: versioned spatial dirty-region queue with bounded attempts
// for endgame, second chance, and repair.

#include <kr/dirty_region_queue.hpp>

#include <algorithm>
#include <limits>
#include <set>

namespace kr {

void RegionBox::expand(int x, int y) noexcept {
    if (empty()) {
        x0 = x;
        y0 = y;
        x1 = x;
        y1 = y;
        return;
    }
    x0 = std::min(x0, x);
    y0 = std::min(y0, y);
    x1 = std::max(x1, x);
    y1 = std::max(y1, y);
}

void RegionBox::merge(const RegionBox& other) noexcept {
    if (other.empty()) return;
    if (empty()) {
        *this = other;
        return;
    }
    x0 = std::min(x0, other.x0);
    y0 = std::min(y0, other.y0);
    x1 = std::max(x1, other.x1);
    y1 = std::max(y1, other.y1);
}

DirtyQueueStats& DirtyQueueStats::operator+=(const DirtyQueueStats& other) noexcept {
    attempts += other.attempts;
    repeat_unchanged_attempts += other.repeat_unchanged_attempts;
    repeat_unchanged_expansions += other.repeat_unchanged_expansions;
    repeat_skipped += other.repeat_skipped;
    attempt_cap_skipped += other.attempt_cap_skipped;
    region_bumps += other.region_bumps;
    requeued += other.requeued;
    return *this;
}

DirtyRegionQueue::DirtyRegionQueue(int nx, int ny, int tile_cells, int max_attempts) {
    reset(nx, ny, tile_cells, max_attempts);
}

void DirtyRegionQueue::reset(int nx, int ny, int tile_cells, int max_attempts) {
    nx_ = std::max(0, nx);
    ny_ = std::max(0, ny);
    tile_cells_ = std::max(1, tile_cells);
    max_attempts_ = max_attempts;
    tiles_x_ = nx_ > 0 ? (nx_ + tile_cells_ - 1) / tile_cells_ : 0;
    tiles_y_ = ny_ > 0 ? (ny_ + tile_cells_ - 1) / tile_cells_ : 0;
    const std::size_t count = static_cast<std::size_t>(tiles_x_) * static_cast<std::size_t>(tiles_y_);
    versions_.assign(count, 1);
    tile_watchers_.clear();
    tile_watchers_.resize(count);
    records_.clear();
    ready_.clear();
    net_ranks_.clear();
    phase_stats_ = {};
    total_stats_ = {};
}

std::uint64_t DirtyRegionQueue::region_version(int tx, int ty) const noexcept {
    if (tx < 0 || tx >= tiles_x_ || ty < 0 || ty >= tiles_y_) return 0;
    const std::size_t idx = static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x_) +
                            static_cast<std::size_t>(tx);
    return versions_[idx];
}

std::uint64_t DirtyRegionQueue::region_version_for_cell(int x, int y) const noexcept {
    if (nx_ <= 0 || ny_ <= 0) return 0;
    const int cx = std::clamp(x, 0, nx_ - 1);
    const int cy = std::clamp(y, 0, ny_ - 1);
    return region_version(cx / tile_cells_, cy / tile_cells_);
}

void DirtyRegionQueue::set_net_order(const std::vector<int>& order) {
    int max_net = -1;
    for (int net : order)
        if (net > max_net) max_net = net;
    net_ranks_.assign(max_net >= 0 ? static_cast<std::size_t>(max_net) + 1 : 0,
                      std::numeric_limits<std::size_t>::max());
    for (std::size_t rank = 0; rank < order.size(); ++rank) {
        const int net = order[rank];
        if (net >= 0) net_ranks_[static_cast<std::size_t>(net)] = rank;
    }
    if (ready_.empty()) return;
    std::map<ReadyKey, DirtyConnectionKey> rebuilt;
    for (const auto& entry : ready_) {
        const DirtyConnectionKey& k = entry.second;
        rebuilt.emplace(ReadyKey{net_rank(k.net), k}, k);
    }
    ready_.swap(rebuilt);
}

DirtyRegionQueue::TileRange DirtyRegionQueue::box_to_tiles(const RegionBox& box,
                                                           int margin_cells) const noexcept {
    TileRange range;
    if (box.empty() || nx_ <= 0 || ny_ <= 0) return range;
    const int pad = std::max(0, margin_cells);
    const int x0 = std::clamp(box.x0 - pad, 0, nx_ - 1);
    const int y0 = std::clamp(box.y0 - pad, 0, ny_ - 1);
    const int x1 = std::clamp(box.x1 + pad, 0, nx_ - 1);
    const int y1 = std::clamp(box.y1 + pad, 0, ny_ - 1);
    range.tx0 = x0 / tile_cells_;
    range.ty0 = y0 / tile_cells_;
    range.tx1 = x1 / tile_cells_;
    range.ty1 = y1 / tile_cells_;
    return range;
}

std::size_t DirtyRegionQueue::net_rank(int net) const noexcept {
    if (net >= 0 && static_cast<std::size_t>(net) < net_ranks_.size()) {
        const std::size_t rank = net_ranks_[static_cast<std::size_t>(net)];
        if (rank != std::numeric_limits<std::size_t>::max()) return rank;
    }
    return std::numeric_limits<std::size_t>::max();
}

bool DirtyRegionQueue::any_tile_newer(const Record& rec) const noexcept {
    for (const auto& [tile_idx, saved_ver] : rec.touched_versions) {
        if (tile_idx < versions_.size() && versions_[tile_idx] > saved_ver) return true;
    }
    return false;
}

void DirtyRegionQueue::detach_watchers(const DirtyConnectionKey& key, const Record& rec) {
    for (const auto& [tile_idx, saved_ver] : rec.touched_versions) {
        (void)saved_ver;
        if (tile_idx >= tile_watchers_.size()) continue;
        auto& list = tile_watchers_[tile_idx];
        const auto it = std::find(list.begin(), list.end(), key);
        if (it != list.end()) {
            *it = list.back();
            list.pop_back();
        }
    }
}

void DirtyRegionQueue::attach_watchers(const DirtyConnectionKey& key, const Record& rec) {
    for (const auto& [tile_idx, saved_ver] : rec.touched_versions) {
        (void)saved_ver;
        if (tile_idx < tile_watchers_.size()) tile_watchers_[tile_idx].push_back(key);
    }
}

void DirtyRegionQueue::enqueue_ready(const DirtyConnectionKey& key, Record& rec) {
    if (rec.in_ready) return;
    ready_.emplace(ReadyKey{net_rank(key.net), key}, key);
    rec.in_ready = true;
}

void DirtyRegionQueue::remove_ready(const DirtyConnectionKey& key, Record& rec) {
    if (!rec.in_ready) return;
    ready_.erase(ReadyKey{net_rank(key.net), key});
    rec.in_ready = false;
}

std::size_t DirtyRegionQueue::bump_box(const RegionBox& box, int margin_cells) {
    const TileRange tr = box_to_tiles(box, margin_cells);
    if (tr.empty()) return 0;
    std::size_t bumped = 0;
    ++phase_stats_.region_bumps;
    ++total_stats_.region_bumps;
    for (int ty = tr.ty0; ty <= tr.ty1; ++ty) {
        const std::size_t row = static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x_);
        for (int tx = tr.tx0; tx <= tr.tx1; ++tx) {
            const std::size_t tile_idx = row + static_cast<std::size_t>(tx);
            ++versions_[tile_idx];
            ++bumped;
            for (const DirtyConnectionKey& key : tile_watchers_[tile_idx]) {
                const auto it = records_.find(key);
                if (it == records_.end()) continue;
                Record& rec = it->second;
                if (!rec.has_valid_failure || rec.in_ready) continue;
                if (max_attempts_ > 0 && rec.attempts >= max_attempts_) continue;
                enqueue_ready(key, rec);
                ++phase_stats_.requeued;
                ++total_stats_.requeued;
            }
        }
    }
    return bumped;
}

std::size_t DirtyRegionQueue::bump_box(int x0, int y0, int x1, int y1, int margin_cells) {
    return bump_box(RegionBox{x0, y0, x1, y1}, margin_cells);
}

DirtyCheck DirtyRegionQueue::check(const DirtyConnectionKey& key, std::uint64_t context_sig,
                                   bool enforce_cap) const noexcept {
    const auto it = records_.find(key);
    if (it == records_.end()) return DirtyCheck::Run;
    const Record& rec = it->second;
    if (enforce_cap && max_attempts_ > 0 && rec.attempts >= max_attempts_) {
        return DirtyCheck::AttemptCapHit;
    }
    if (!rec.has_valid_failure) return DirtyCheck::Run;
    if (context_sig != 0 && rec.context_sig != 0 && rec.context_sig != context_sig) {
        return DirtyCheck::Run;
    }
    return any_tile_newer(rec) ? DirtyCheck::Run : DirtyCheck::UnchangedRepeat;
}

bool DirtyRegionQueue::net_has_dirty_work(int net, DirtyRegime regime) const noexcept {
    const DirtyConnectionKey lo{net, std::numeric_limits<int>::min(), regime};
    auto it = records_.lower_bound(lo);
    bool saw_any = false;
    for (; it != records_.end() && it->first.net == net; ++it) {
        if (it->first.regime != regime) continue;
        saw_any = true;
        const Record& rec = it->second;
        if (max_attempts_ > 0 && rec.attempts >= max_attempts_) continue;
        if (!rec.has_valid_failure || any_tile_newer(rec)) return true;
    }
    return !saw_any;
}

void DirtyRegionQueue::record_attempt(const DirtyAttemptEvent& ev) {
    if (ev.skipped_cap) {
        ++phase_stats_.attempt_cap_skipped;
        ++total_stats_.attempt_cap_skipped;
        return;
    }
    if (ev.skipped_unchanged) {
        ++phase_stats_.repeat_skipped;
        ++total_stats_.repeat_skipped;
        return;
    }
    ++phase_stats_.attempts;
    ++total_stats_.attempts;
    if (ev.unchanged_repeat) {
        ++phase_stats_.repeat_unchanged_attempts;
        ++total_stats_.repeat_unchanged_attempts;
        phase_stats_.repeat_unchanged_expansions += ev.expansions;
        total_stats_.repeat_unchanged_expansions += ev.expansions;
    }
    if (ev.succeeded) {
        record_success(ev.key);
        return;
    }
    Record& rec = records_[ev.key];
    remove_ready(ev.key, rec);
    ++rec.attempts;
    if (!ev.valid_failure) {
        detach_watchers(ev.key, rec);
        rec.touched_versions.clear();
        rec.tiles = TileRange{};
        rec.has_valid_failure = false;
        rec.context_sig = 0;
        return;
    }
    const TileRange tr = box_to_tiles(ev.touched_box, ev.margin_cells);
    if (tr.empty()) {
        detach_watchers(ev.key, rec);
        rec.touched_versions.clear();
        rec.tiles = TileRange{};
        rec.has_valid_failure = false;
        rec.context_sig = 0;
        return;
    }
    detach_watchers(ev.key, rec);
    rec.touched_versions.clear();
    rec.tiles = tr;
    const std::size_t ntiles =
        static_cast<std::size_t>(tr.tx1 - tr.tx0 + 1) * static_cast<std::size_t>(tr.ty1 - tr.ty0 + 1);
    rec.touched_versions.reserve(ntiles);
    for (int ty = tr.ty0; ty <= tr.ty1; ++ty) {
        const std::size_t row = static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x_);
        for (int tx = tr.tx0; tx <= tr.tx1; ++tx) {
            const std::size_t tile_idx = row + static_cast<std::size_t>(tx);
            rec.touched_versions.emplace_back(tile_idx, versions_[tile_idx]);
        }
    }
    rec.has_valid_failure = true;
    rec.context_sig = ev.context_sig;
    attach_watchers(ev.key, rec);
}

void DirtyRegionQueue::record_failure(const DirtyConnectionKey& key, const RegionBox& touched_box,
                                      int margin_cells, std::uint64_t expansions,
                                      std::uint64_t context_sig, bool valid_failure) {
    DirtyAttemptEvent ev;
    ev.key = key;
    ev.context_sig = context_sig;
    ev.touched_box = touched_box;
    ev.margin_cells = margin_cells;
    ev.expansions = expansions;
    ev.succeeded = false;
    ev.valid_failure = valid_failure;
    ev.unchanged_repeat = check(key, context_sig, /*enforce_cap=*/false) == DirtyCheck::UnchangedRepeat;
    record_attempt(ev);
}

void DirtyRegionQueue::record_success(const DirtyConnectionKey& key) {
    const auto it = records_.find(key);
    if (it == records_.end()) return;
    Record& rec = it->second;
    remove_ready(key, rec);
    detach_watchers(key, rec);
    rec.touched_versions.clear();
    rec.tiles = TileRange{};
    rec.has_valid_failure = false;
    rec.context_sig = 0;
}

bool DirtyRegionQueue::pop_ready(DirtyConnectionKey& out) {
    if (ready_.empty()) return false;
    const auto it = ready_.begin();
    out = it->second;
    ready_.erase(it);
    const auto rec_it = records_.find(out);
    if (rec_it != records_.end()) rec_it->second.in_ready = false;
    return true;
}

std::vector<DirtyConnectionKey> DirtyRegionQueue::drain_ready() {
    std::vector<DirtyConnectionKey> out;
    out.reserve(ready_.size());
    DirtyConnectionKey key;
    while (pop_ready(key)) out.push_back(key);
    return out;
}

std::vector<int> DirtyRegionQueue::ready_nets(DirtyRegime regime) const {
    std::vector<int> nets;
    std::set<int> seen;
    for (const auto& entry : ready_) {
        const DirtyConnectionKey& k = entry.second;
        if (k.regime != regime) continue;
        if (seen.insert(k.net).second) nets.push_back(k.net);
    }
    return nets;
}

}  // namespace kr
