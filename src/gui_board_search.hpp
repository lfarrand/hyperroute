// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/board_search.hpp"

#include <condition_variable>
#include <thread>

namespace kr {

// One controller follows one GuiDocument and its monotonically increasing revisions.
// The UI retains a page for one frame. A replacement query invalidates it
// immediately, including clicks that arrive before the new page is ready.
struct GuiSearchPage {
    std::shared_ptr<const BoardSearchIndex> index;
    BoardSearchResult result;
    std::string error;
};

class GuiBoardSearch {
public:
    ~GuiBoardSearch();
    void load(const GuiSnapshot& snapshot);
    void search(BoardSearchQuery query);
    std::shared_ptr<const GuiSearchPage> page(std::uint64_t revision) const;
    std::optional<BoardSearchHit> select(const GuiSearchPage& page, std::size_t row,
                                         std::uint64_t revision) const;

private:
    void invalidate();
    void run();

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<GuiSnapshot> snapshot_;
    BoardSearchQuery query_;
    std::shared_ptr<const GuiSearchPage> page_;
    std::atomic<std::uint64_t> generation_{0};
    bool stopping_ = false;
    std::jthread worker_;
};

}  // namespace kr
