// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_board_search.hpp"

#include <exception>
#include <sstream>
#include <utility>

namespace kr {

GuiBoardSearch::~GuiBoardSearch() {
    std::lock_guard lock(mutex_);
    stopping_ = true;
    invalidate();
}

void GuiBoardSearch::invalidate() {
    ++generation_;
    page_.reset();
    changed_.notify_one();
}

void GuiBoardSearch::load(const GuiSnapshot& snapshot) {
    std::lock_guard lock(mutex_);
    if (snapshot_ && snapshot_->revision >= snapshot.revision) return;
    if (!worker_.joinable()) worker_ = std::jthread([this] { run(); });
    snapshot_.emplace(snapshot);
    invalidate();
}

void GuiBoardSearch::search(BoardSearchQuery query) {
    std::lock_guard lock(mutex_);
    query_ = std::move(query);
    invalidate();
}

std::shared_ptr<const GuiSearchPage> GuiBoardSearch::page(std::uint64_t revision) const {
    std::lock_guard lock(mutex_);
    return page_ && page_->result.revision_id == revision ? page_ : nullptr;
}

std::optional<BoardSearchHit> GuiBoardSearch::select(const GuiSearchPage& page, std::size_t row,
                                                     std::uint64_t revision) const {
    std::lock_guard lock(mutex_);
    if (page_.get() != &page || page.result.revision_id != revision ||
        row >= page.result.hits.size()) return std::nullopt;
    const auto& hit = page.result.hits[row];
    if (!page.index->resolve_selection(hit)) return std::nullopt;
    return hit;
}

void GuiBoardSearch::run() {
    std::shared_ptr<const BoardSearchIndex> index;
    // Retain the published hits until the worker can release them outside the lock.
    std::shared_ptr<GuiSearchPage> next;
    std::uint64_t last = 0;
    std::unique_lock lock(mutex_);
    for (;;) {
        changed_.wait(lock, [&] { return stopping_ || generation_ != last; });
        if (stopping_) return;
        const auto snapshot = *snapshot_;
        const auto query = query_;
        last = generation_;
        lock.unlock();

        next = std::make_shared<GuiSearchPage>();
        try {
            // A keystroke can cancel a query, but must never restart the build.
            if (!index || index->revision_id() != snapshot.revision) {
                index = BoardSearchIndex::build_from_snapshot(snapshot);
            }
            const BoardSearchCancelToken token{&generation_, last};
            next->index = index;
            std::istringstream input(query.text);
            for (std::string term; input >> term; ) {
                if (term.size() < 2 || term[1] != ':' || term.find_first_of("xXyY") != 0) continue;
                std::optional<double> low, high;
                if (!parse_board_axis_range_um(term.substr(2), low, high, query.default_unit))
                    throw std::invalid_argument("Invalid coordinate filter " + term + ". Try x:0mm..25mm or y:5mm.");
            }
            if (!token.is_cancelled()) next->result = index->search(query, &token);
        } catch (const std::exception& error) {
            next->error = error.what();
            next->result.revision_id = snapshot.revision;
        }
        lock.lock();
        if (generation_ == last && !next->result.cancelled && !next->result.stale &&
            next->result.revision_id == snapshot_->revision) {
            next->result.query_generation = last;
            page_ = next;
        }
    }
}

}  // namespace kr
