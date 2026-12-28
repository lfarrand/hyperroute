// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/save_review_markers.hpp"

#include "kr/board_input.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/input_facts.hpp"

#include <algorithm>
#include <fstream>
#include <utility>

namespace kr {
namespace {
namespace fs = std::filesystem;

std::string name(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

// Include the field length. Paths can contain delimiters.
void append(std::string& data, const std::string& field) {
    data += std::to_string(field.size()) + ":" + field;
}

std::string uuid(const KiCadSExpr& node) {
    const auto* field = node.find("uuid");
    std::string id = field ? field->atom_at(1) : "";
    for (auto& c : id)
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    return id;
}

struct Capture {
    ReviewInputs inputs;
    std::set<fs::path> ancestors;
    std::string manifest;
    InputBudget budget;
    std::size_t instances = 0;

    void problem(const std::string& message) {
        if (inputs.problem.empty()) inputs.problem = message;
    }

    const std::string* read(const fs::path& path, bool optional = false) {
        if (auto it = inputs.bytes.find(path); it != inputs.bytes.end()) return &it->second;
        std::error_code error;
        const auto status = fs::status(path, error);
        if (optional && status.type() == fs::file_type::not_found) return nullptr;
        if (fs::is_regular_file(status)) {
            const auto size = fs::file_size(path, error);
            if (!error && size <= budget.bytes) {
                budget.bytes -= size;
                std::ifstream stream(path, std::ios::binary);
                std::string bytes(size, '\0');
                if (stream.read(bytes.data(), static_cast<std::streamsize>(size)) &&
                    stream.peek() == std::char_traits<char>::eof() && !stream.bad())
                    return &inputs.bytes.emplace(path, std::move(bytes)).first->second;
            }
        }
        problem("Cannot read the review input " + name(path));
        return nullptr;
    }

    void sheet(const fs::path& path, const std::string& instance, bool optional = false) {
        if (path.extension() != ".kicad_sch" || ++instances > 4096) {
            problem("Check the sheet file and the number of instances at " + name(path));
            return;
        }
        const auto* bytes = read(path, optional);
        if (!bytes) return;
        if (ancestors.size() >= 64 || !ancestors.insert(path).second) {
            problem("Check the sheet hierarchy at " + name(path));
            return;
        }
        try {
            const auto root = parse_kicad_sexpr(*bytes);
            const auto key = instance.empty() ? "/" + uuid(root) : instance;
            if (root.head() != "kicad_sch" || key.ends_with('/') ||
                (instance.empty() && key.find('/', 1) != std::string::npos) || !inputs.sheets.emplace(key, path).second)
                problem("Invalid sheet identity in " + name(path));
            for (const auto* child : root.find_all("sheet")) {
                std::string file;
                for (const auto* field : child->find_all("property"))
                    if (field->atom_at(1) == "Sheetfile") file = field->atom_at(2);
                std::replace(file.begin(), file.end(), '\\', '/');
                const auto id = uuid(*child);
                if (file.empty() || id.empty() || id.find('/') != std::string::npos) {
                    problem("Invalid child sheet in " + name(path));
                    continue;
                }
                const fs::path relative(std::u8string(file.begin(), file.end()));
                sheet((path.parent_path() / relative).lexically_normal(), key + "/" + id);
            }
        } catch (const ParseError& error) {
            problem("Cannot read " + name(path) + ". " + error.what());
        }
        ancestors.erase(path);
    }

    ReviewInputs run(const ReviewSources& sources) {
        inputs.board = sources.board.lexically_normal();
        read(inputs.board);
        append(manifest, name(inputs.board));
        for (const auto* suffix : {".kicad_pro", ".kicad_dru"})
            read(fs::path(inputs.board).replace_extension(suffix), true);
        const auto root = sources.schematic.empty() ? fs::path(inputs.board).replace_extension(".kicad_sch")
                                                    : sources.schematic.lexically_normal();
        append(manifest, name(root));
        sheet(root, {}, sources.schematic.empty());
        read(fs::path(root).replace_extension(".net"), true);
        for (const auto& file : sources.fabrication) inputs.fabrication.insert(file.lexically_normal());
        append(manifest, std::to_string(inputs.fabrication.size()));
        for (const auto& file : inputs.fabrication) {
            append(manifest, name(file));
            read(file);
        }
        append(manifest, sources.partial_fabrication ? "partial" : "full");
        if (sources.partial_fabrication) problem("The fabrication view is incomplete.");
        append(manifest, inputs.problem);
        for (const auto& [file, bytes] : inputs.bytes) {
            append(manifest, name(file));
            append(manifest, input_sha256(bytes));
        }
        inputs.digest = input_sha256(manifest);
        return std::move(inputs);
    }
};

bool matches(const ReviewInputs& inputs, const ReviewMarker& marker) {
    if (marker.object.empty() || !inputs.bytes.contains(marker.file)) return false;
    if (marker.view == ReviewView::sheet) {
        const auto it = inputs.sheets.find(marker.instance);
        return it != inputs.sheets.end() && it->second == marker.file;
    }
    if (!marker.instance.empty()) return false;
    if (marker.view == ReviewView::board) return marker.file == inputs.board;
    return inputs.fabrication.contains(marker.file);
}
}  // namespace

void ReviewSources::link(const GerberView& view) {
    fabrication = view.inputs;
    partial_fabrication = view.partial;
}

SaveReviewMarkers::SaveReviewMarkers(std::map<std::string, ReviewCost> scopes) : scopes_(std::move(scopes)) {
    for (const auto& entry : scopes_) results_.try_emplace(entry.first);
}

void SaveReviewMarkers::saved(ReviewSources sources) {
    sources_ = std::move(sources);
    changed();
}

void SaveReviewMarkers::changed() {
    ++revision_;
    digest_.clear();
    pending_.clear();
    for (auto& [scope, result] : results_) {
        if (result.outcome.state == ReviewState::not_run)
            result = {revision_, {}, {}};
        else
            result.outcome.state = ReviewState::stale;
        if (scopes_.at(scope) == ReviewCost::local) pending_.insert(scope);
    }
}

bool SaveReviewMarkers::request(const std::string& scope) {
    if (!revision_ || !scopes_.contains(scope)) return false;
    if (!active_ || active_->revision != revision_ || !active_->scopes.contains(scope)) pending_.insert(scope);
    return true;
}

SaveReviewMarkers::Ticket SaveReviewMarkers::take_job() {
    if (active_ || pending_.empty()) return {};
    auto inputs = Capture{}.run(sources_);
    // The files can change before the file system sends an event.
    if (!digest_.empty() && digest_ != inputs.digest) changed();
    if (pending_.empty()) return {};
    digest_ = inputs.digest;
    active_ = std::make_shared<const ReviewJob>(ReviewJob{revision_, std::move(pending_), std::move(inputs)});
    pending_.clear();
    return active_;
}

bool SaveReviewMarkers::finish(const Ticket& ticket, std::map<std::string, ReviewOutcome> outcomes) {
    // The ticket also distinguishes two checks of the same revision.
    if (!ticket || ticket != active_) return false;
    active_.reset();
    if (ticket->revision != revision_) return false;
    if (Capture{}.run(sources_).digest != ticket->inputs.digest) {
        changed();
        return false;
    }
    for (const auto& scope : ticket->scopes) {
        auto outcome = std::move(outcomes[scope]);
        if (outcome.state == ReviewState::not_run) outcome.markers.clear();
        if (outcome.state == ReviewState::passed && !ticket->inputs.problem.empty()) {
            outcome.state = ReviewState::incomplete;
            outcome.detail = ticket->inputs.problem;
        }
        results_.at(scope) = {revision_, digest_, std::move(outcome)};
    }
    return true;
}

ReviewLink SaveReviewMarkers::select(const std::string& scope, std::uint64_t revision, const ReviewMarker& marker) {
    const auto result = results_.find(scope);
    if (result == results_.end() || result->second.revision != revision ||
        std::ranges::find(result->second.outcome.markers, marker) == result->second.outcome.markers.end())
        return {ReviewSelection::stale, {}, "The review marker is no longer available."};

    std::error_code error;
    const bool missing = !fs::is_regular_file(marker.file, error);
    if (revision == revision_) {
        const auto inputs = Capture{}.run(sources_);
        if (inputs.digest != digest_) changed();
        if (revision == revision_ && result->second.outcome.state != ReviewState::stale && !missing) {
            if (matches(inputs, marker)) return {ReviewSelection::ready, marker, {}};
            return {ReviewSelection::missing_target, {}, "Cannot locate " + marker.object + " in " + name(marker.file)};
        }
    }
    if (missing) return {ReviewSelection::missing_target, {}, "Cannot open the file " + name(marker.file)};
    return {ReviewSelection::stale, {}, "The input files changed. Wait for the new review."};
}

}  // namespace kr
