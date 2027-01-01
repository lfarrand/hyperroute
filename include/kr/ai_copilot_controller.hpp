// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_ghost_diff_preview.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::ai_copilot {

struct Point {
    double x_mm, y_mm;
};
using Focus = std::optional<Point>;
using Names = std::set<std::string>;

struct Component {
    std::string value, footprint;
    Names nets;
    Focus focus;
};
struct Finding {
    std::string summary;
    Names refs, nets;
    Focus focus;
};
struct BoardSnapshot {
    std::string board_sha256, variant_id, summary, stackup, rules;
    std::map<std::string, Component> components;
    std::map<std::string, Focus> nets;
    std::map<std::string, Finding> findings;
    Names files;  // Approved local document IDs only. Never interpret model text as a path.
    // Native revisions must go through the CPU preview, even with verification disabled.
    std::shared_ptr<const GhostDesign> native_design{};
};
using Board = std::shared_ptr<const BoardSnapshot>;

using Page = std::pair<std::string, unsigned>;
struct Selection {
    std::string view, layer;
    Names refs, nets, findings;
    std::map<Page, std::string> datasheets; // (document ID, page) -> excerpt
    std::size_t max_context_tokens = 4096;
};

struct Context {
    std::string board_prefix, selection_focus, kv_prefix_sha256;
    std::set<Page> packed_pages;
    // Conservative byte-token bound, excluding the user's question and decoder framing.
    std::size_t context_tokens = 0, quarantined_fields = 0;
    bool kv_cache_hit = false, truncated = false;
};
Context pack_context(const BoardSnapshot&, const Selection&);

enum class CitationStatus { Resolved, Unresolved };
enum class Target { RefDes, Net, FindingId, DatasheetPage, File };
struct Citation {
    Target target;
    std::string id;
    unsigned page = 0;
    std::size_t offset = 0, length = 0; // UTF-8 byte range, including brackets
    CitationStatus status = CitationStatus::Unresolved;
    Focus focus;
};

using TurnId = std::uint64_t;
enum class TurnState { Idle, Streaming, Finished, Cancelled };
// A local backend may keep KV data by hash or return its immutable prefix
// state here. It must exclude selection, question and answer tokens.
struct PrefixState {
    virtual ~PrefixState() = default;
};
using KvState = std::shared_ptr<const PrefixState>;
struct InferenceRequest {
    TurnId id;
    Context context;
    std::string question;
    std::shared_ptr<const std::atomic_bool> cancelled;
    KvState cached_kv;
};
// Enqueue on a local worker and return immediately. Use the prefix hash to
// look up resident KV data and replay board_prefix on a backend cache miss.
using Enqueue = std::function<bool(InferenceRequest)>;

enum class Edit { SetNetWidth, SetClearance, MoveComponent, AddDecouplingNote, UpdateRule };
struct Operation {
    Edit kind;
    std::string target; // net for dimensions, ref for move/note, rule ID for update
    double value_mm = 0;
    Point position{};
    std::string text;
};
struct CopilotPatchCard {
    std::string card_id, board_sha256, summary;
    std::vector<Operation> operations;
    std::string diff; // Generated locally from the typed edits, independent of the model summary.
    bool verifier_passed = false;
};

// Build the entire candidate privately. Commit must compare the live revision
// with expected and install replacement atomically or leave the board alone.
// Keep immutable editor revisions alive with the Board handles for undo/redo.
struct Editor {
    std::function<Board(const Board& base, const CopilotPatchCard&)> prepare;
    std::function<bool(const Board& expected, const Board& replacement)> commit;
    bool require_verifier_pass = true;
};
using Verify = std::function<bool(const Board&, const CopilotPatchCard&)>;

enum class PatchResult { Applied, Missing, AlreadyApplied, Stale, Unverified, Rejected };

// One HUD thread owns all calls. Marshal worker events back with their original
// turn ID. Editor callbacks must not re-enter the controller.
class Controller {
public:
    explicit Controller(Board board, Editor editor = {});
    ~Controller();
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;
    void set_board(Board); // external revision, drops undo history
    // Returns zero if busy, if the budget cannot hold the board identity,
    // or if the local worker declined the request.
    TurnId begin_turn(Selection, std::string question, const Enqueue& enqueue = {});
    bool push_stream_chunk(TurnId, std::string_view);
    // Optional separate JSON output channel. No edits are inferred from prose.
    // Operations have op, target and either value_mm, x_mm/y_mm or text.
    bool finish_turn(TurnId, std::string_view patch_json = {}, KvState prefix_kv = {});
    // Keep only results that the host verified for this turn.
    bool cancel_turn(TurnId, std::string_view verified = {});
    TurnState state() const { return state_; }
    const Context& context() const { return context_; }
    const std::string& buffer() const { return buffer_; }
    const std::vector<Citation>& citations() const { return citations_; }

    // The preview contains every proposed operation in order. Only trusted
    // host verification can promote a proposal, even if it claims a pass.
    std::optional<CopilotPatchCard> preview_patch(const std::string& card_id) const;
    std::optional<GhostEdit> prepare_ghost(const std::string& card_id) const;
    bool verify_patch(const std::string& card_id, const Verify&);
    PatchResult apply_patch(const std::string& card_id);
    bool undo_last_patch();
    bool redo_last_patch();
    std::size_t undo_depth() const { return cursor_; }
    std::string to_json() const;

private:
    struct Proposal {
        CopilotPatchCard card;
        std::string revision;
        bool applied = false;
    };
    struct Frame {
        Proposal* proposal;
        Board before, after;
    };
    void reset_turn();
    bool install(const Board&);
    void resolve(std::string_view tag, std::size_t offset);
    Board board_;
    Editor editor_;
    TurnId id_ = 0;
    TurnState state_ = TurnState::Idle;
    std::shared_ptr<std::atomic_bool> cancelled_;
    std::string view_, layer_;
    Context context_;
    std::string cached_prefix_, buffer_;
    KvState cached_kv_;
    std::size_t tag_start_ = std::string::npos, subscript_depth_ = 0;
    std::vector<Citation> citations_;
    std::map<std::string, Proposal> cards_;
    std::vector<Frame> history_;
    std::size_t cursor_ = 0;
};

} // namespace kr::ai_copilot
