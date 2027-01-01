// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/visual_time_machine.hpp"
#include "kr/native_build_replay.hpp"

#include "file_set.hpp"
#include "gui_runner.hpp"
#include "project_files.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace kr::history {
namespace fs = std::filesystem;
using inspect::Pixel;

void ReviewCamera::fit(Box region) {
    region_ = region;
    center_ = {std::midpoint(region.min.x, region.max.x), std::midpoint(region.min.y, region.max.y)};
    const auto width = std::max(500000., double(region.max.x) - region.min.x);
    const auto height = std::max(500000., double(region.max.y) - region.min.y);
    scale_ = std::clamp(900000 * std::min(size_.x / width, size_.y / height), .000001, 1e6);
}

void ReviewCamera::resize(Pixel size) {
    if (size_.x == size.x && size_.y == size.y) return;
    size_ = size;
    fit(region_);
}

inspect::Viewport ReviewCamera::viewport() const {
    return {center_, {size_.x / 2, size_.y / 2}, scale_};
}

void ReviewCamera::navigate(Pixel mouse, Pixel drag, double wheel) {
    const auto grip = viewport().screen_to_world({mouse.x - drag.x, mouse.y - drag.y});
    scale_ = std::clamp(scale_ * std::pow(1.2, wheel), .000001, 1e6);
    const auto target = viewport().screen_to_world(mouse);
    center_.x += grip.x - target.x;
    center_.y += grip.y - target.y;
}

Box extent(const Review& review) {
    std::optional<Box> result;
    for (const auto& pane : review.panes) {
        for (const auto& [key, obj] : pane.snapshot->objects) {
            if (!obj.bounds || (obj.domain != review.domain &&
                                !(review.domain == Domain::Pcb && obj.domain == Domain::Setup)))
                continue;
            const auto& b = *obj.bounds;
            if (!result) result = b;
            result->min.x = std::min(result->min.x, b.min.x);
            result->min.y = std::min(result->min.y, b.min.y);
            result->max.x = std::max(result->max.x, b.max.x);
            result->max.y = std::max(result->max.y, b.max.y);
        }
    }
    return result.value_or(Box{});
}

namespace {
void check_local(const fs::path& file, const char* extension) {
    if (file.extension() != extension || !project_files::local(file))
        throw std::invalid_argument("Select a local file without links.");
}

Version checkpoint(Project p, Event event, Attribution by) {
    // Use the same identity rules for editor and Git snapshots.
    p.object_keys.clear();
    return {std::make_shared<Revision>(std::move(p)), std::move(by), event, {}};
}

bool same(const Project& a, const Project& b) {
    return a.board == b.board && a.schematic == b.schematic && a.project == b.project && a.rules == b.rules;
}
} // namespace

VisualTimeMachine::VisualTimeMachine(fs::path board, Project current)
    : Timeline({checkpoint(std::move(current), Event::Edit, {})}), board_(fs::absolute(board)) {
    check_local(board_, ".kicad_pcb");
}

LocalGit VisualTimeMachine::repository() const {
    auto root = board_.parent_path();
    while (root != root.root_path() && !fs::exists(root / ".git"))
        root = root.parent_path();
    if (!project_files::local(root / ".git") || !fs::exists(root / ".git"))
        throw std::runtime_error("No local Git repository.");
    return {root, gui_generic_path(board_.lexically_relative(root).replace_extension())};
}

void VisualTimeMachine::observe(Project p, Event event, Attribution by) {
    if (same(version(head()).snapshot->bytes, p)) return;
    log_.push_back(checkpoint(std::move(p), event, std::move(by)));
    undo_.clear();
    redo_.clear();
    back_to_now();
}

void VisualTimeMachine::observe(const GuiBuild& build) {
    const auto& frames = build.frames;
    const auto& project = version(head()).snapshot->bytes;
    if (frames.size() < 2 || !frames.front() || frames.front()->pcb != project.board) return;
    std::vector<Version> steps;
    for (std::size_t i = 1; i < frames.size(); ++i) {
        if (!frames[i] || !frames[i]->callout) throw std::invalid_argument("Missing build step.");
        auto next = project;
        next.board = frames[i]->pcb;
        const auto cursor = frames[i]->callout->anchor_um;
        Attribution by;
        by.actor = Actor::LocalAI;
        by.author = "Autorouter";
        by.turn = "Build " + std::to_string(head() + 1);
        by.cursor = Point{std::llround(cursor.x * 1000), std::llround(cursor.y * 1000)};
        if (i + 1 == frames.size()) by.elapsed_ms = build.elapsed_ms;
        steps.push_back(checkpoint(std::move(next), Event::Edit, std::move(by)));
    }
    log_.insert(log_.end(), steps.begin(), steps.end());
    undo_.clear();
    redo_.clear();
    back_to_now();
}

Version VisualTimeMachine::resolve(const std::string& ref) const {
    return repository().read(ref);
}

void VisualTimeMachine::load_git(std::string_view trace) {
    std::vector<Version> history;
    if (trace.empty()) {
        history = repository().first_parent();
    } else {
        detail::JsonValue report;
        std::string error;
        if (!detail::StrictJsonParser(trace).parse(report, error))
            throw std::invalid_argument("Invalid Git trace. " + error);
        const auto& commits = report.obj_val.at("commits").arr_val;
        if (commits.empty() || commits.size() > 100)
            throw std::invalid_argument("Expected 1 to 100 commits.");
        std::vector<std::string> ids;
        for (const auto& row : commits) {
            const auto& id = row.obj_val.at("commit").str_val;
            if ((id.size() != 40 && id.size() != 64) || id.find_first_not_of("abcdef0123456789") != id.npos)
                throw std::invalid_argument("Invalid commit ID.");
            ids.push_back(id);
        }
        history = repository().first_parent(ids.back(), ids.size());
        if (history.size() != ids.size()) throw std::invalid_argument("Incomplete Git trace.");
        for (std::size_t i = 0; i < ids.size(); ++i)
            if (history[i].commit != ids[i]) throw std::invalid_argument("Inconsistent Git trace.");
    }
    const auto count = history.size();
    history.insert(history.end(), log_.begin() + prefix_, log_.end());
    log_.swap(history);
    prefix_ = count;
    back_to_now();
}

Lanes VisualTimeMachine::lanes(Filter filter) const {
    Lanes result;
    for (auto dot : versions({Domain::All, filter.actor, filter.include_undo_redo})) {
        for (auto domain : step(dot).domains)
            result.dots[static_cast<std::size_t>(domain) - 1].push_back(dot);
    }
    result.cards = timeline(filter);
    return result;
}

void VisualTimeMachine::publish(Event event, inspect::ProjectLock& lock) {
    using inspect::Action;
    const bool undo = event == Event::Undo, redo = event == Event::Redo;
    if (event == Event::Restore ? !earlier_version()
                                : earlier_version() || !(undo ? can_undo() : redo && can_redo()))
        throw std::logic_error("Select an available history action.");
    const auto action = undo ? Action::Undo : redo ? Action::Redo : Action::Restore;
    if (!lock.mutate(inspect::Source::Gui, action, [&] {
            auto& source = undo ? undo_ : redo_;
            auto& dest = undo ? redo_ : undo_;
            auto prior = version(head()).snapshot;
            Version next{undo || redo ? source.back() : view().snapshot, {}, event, {}};
            const auto& a = prior->bytes;
            const auto& b = next.snapshot->bytes;
            if (!b.board) throw std::invalid_argument("Select a revision with a PCB.");
            read_kicad_pcb(*b.board, UnknownBoardToken::Preserve);
            std::vector<detail::FileUpdate> updates;
            const auto add = [&](const char* ext, const auto& old, const auto& target) {
                auto path = fs::path(board_).replace_extension(ext);
                check_local(path, ext);
                auto& update = updates.emplace_back(path);
                if (update.original != old)
                    throw std::runtime_error("The files changed. Save or reload the project.");
                if (target) update.candidate = &*target;
            };
            add(".kicad_pcb", a.board, b.board);
            add(".kicad_sch", a.schematic, b.schematic);
            add(".kicad_pro", a.project, b.project);
            add(".kicad_dru", a.rules, b.rules);
            log_.reserve(log_.size() + 1);
            dest.reserve(dest.size() + 1);
            detail::replace_files(updates);
            dest.push_back(std::move(prior));
            if (undo || redo)
                source.pop_back();
            else
                source.clear();
            log_.push_back(std::move(next));
            back_to_now();
        }))
        throw std::logic_error("The project is read-only.");
}

void export_review(const Review& review, const fs::path& file) {
    check_local(file, ".html");
    detail::FileUpdate output(file);
    if (output.original) throw std::runtime_error("Select a new HTML file.");
    const auto html = review.html();
    output.candidate = &html;
    detail::publish_files({&output, 1}, {});
}
} // namespace kr::history
