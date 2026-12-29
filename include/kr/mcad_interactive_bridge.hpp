// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/idx_exchange.hpp"
#include "kr/worker_frame.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr {

enum class McadSide { ECAD, MCAD };
enum class McadState {
    PROPOSED, ACCEPTED, REJECTED, COUNTER_PROPOSED, APPLIED_VERIFIED, ROLLED_BACK, STALE_BASELINE
};

struct McadDatum {
    std::array<double, 3> origin_mm{}; // Must be exact to the nearest nm.
    int quarter_turns = 0; // Counterclockwise about assembly Z after reversing board Y.
    std::string unit = "mm", Z_up_handedness = "right";
    bool operator==(const McadDatum&) const = default;
};

struct McadRect {
    IdxPoint low, high;
    bool operator==(const McadRect&) const = default;
};
struct McadFocus {
    std::array<std::int64_t, 3> low_nm{}, high_nm{};
    bool operator==(const McadFocus&) const = default;
};
struct McadPart {
    std::string refdes;
    IdxPoint half_size_nm; // Centred courtyard at zero rotation.
    bool operator==(const McadPart&) const = default;
};

// The host owns this live assembly. Serialize edits and calls on its event loop.
struct McadHostSession {
    IdxMessage board; // Trusted IDX baseline, keyed by persistent instance ID.
    McadDatum datum;
    std::map<std::string, McadPart> parts;
    std::map<std::string, McadRect> copper_nm; // Trace and zone exclusion envelopes.
    int clearance_nm = 0;
};

struct MoveComponent { IdxPoint offset_nm; };
struct RotateComponent { int delta_mdeg; };
struct EditBoardOutline { McadRect bounds_nm; };
struct EditMountingHole { IdxPoint offset_nm; };
struct EditKeepoutRegion { McadRect bounds_nm; };
struct SetMaxHeightZone { int height_nm; };
struct HighlightSelection { std::optional<McadFocus> focus; };

using McadDelta = std::variant<MoveComponent, RotateComponent, EditBoardOutline, EditMountingHole,
                               EditKeepoutRegion, SetMaxHeightZone, HighlightSelection>;
struct McadProposal {
    std::string proposal_id;
    McadSide author_side;
    std::string baseline_sha256, rationale, target;
    McadDelta delta;
    std::string override_lock_ack;
    std::string counter_to;
};

struct McadInterference {
    std::string obstacle;
    McadRect overlap_nm; // Clearance overlap or the first strip outside the outline.
};
struct McadReview {
    McadProposal request;
    McadState state = McadState::PROPOSED;
    std::string reason;
    IdxItem before, proposed;
    std::optional<McadInterference> interference;
    std::optional<IdxPoint> counter_offset_nm; // Additional translation from proposed.
    std::optional<McadFocus> focus;
    std::string refdes;
};

class McadInteractiveBridge {
public:
    // Trusted ECAD callback must verify the signature over the entire request.
    // Without a verifier, locked edits fail closed. The wire cannot install one.
    using VerifyLock = std::function<bool(const McadProposal&)>;
    explicit McadInteractiveBridge(McadHostSession& host, VerifyLock verify = {});
    void handshake(std::string_view host, std::string_view baseline_sha256, const McadDatum& datum);
    const McadReview& propose(McadProposal request);
    const McadReview& decide(const std::string& id, McadSide reviewer, IdxDecision decision);
    const McadReview& review(const std::string& id) const;
    std::string commit(const std::vector<std::string>& ids);
    std::string rollback();
    std::optional<IdxMessage> sync(std::string_view known_sha256);
    std::string transcript_json() const;

    // JSON-RPC 2.0 profile with string IDs. The embedding host assigns each
    // endpoint's side locally. Pipes are inherited local IPC, never opened by URI.
    std::string rpc(McadSide peer, std::string_view request);
    bool serve_once(McadSide peer, worker::Pipe input, worker::Pipe output);

private:
    McadHostSession& host_;
    McadHostSession observed_;
    VerifyLock verify_;
    bool connected_ = false;
    std::map<std::string, McadReview> reviews_;
    std::vector<std::string> events_;
    std::optional<IdxMessage> undo_;
    std::vector<std::string> applied_;

    bool unchanged() const;
    void check_host();
    void expire_pending();
    void transition(McadReview& row, McadState state, std::string reason);
    IdxItems accepted_items() const;
    void preview(McadReview& row);
    bool authorized(const McadReview& row) const;
};

}  // namespace kr
