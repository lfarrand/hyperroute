// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace kr {

bool GhostDiffPreview::record(State next, std::string reviewer) {
    using ai_provenance::Decision;
    auto entry = turn_;
    entry.reviewer = std::move(reviewer);
    entry.verifier_outcome = delta_.json();
    entry.patch_applied = next == State::Accepted;
    switch (next) {
    case State::Pending: entry.reviewer_decision = Decision::Pending; break;
    case State::Accepted: entry.reviewer_decision = Decision::Approved; break;
    case State::Rejected: entry.reviewer_decision = Decision::Rejected; break;
    case State::Undone: entry.reviewer_decision = Decision::RolledBack; break;
    }
    try {
        ledger_.append(entry);
    } catch (const std::invalid_argument&) {
        refusal_ = "Missing or invalid provenance or reviewer";
        return false;
    }
    state_ = next;
    return true;
}

} // namespace kr

namespace kr::ai_autofix_studio {
namespace {

bool digest(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
}

bool named(std::string_view value) {
    return value.find_first_not_of(" \t\r\n") != value.npos;
}

bool permitted(const Request& request, const Patch& patch) {
    return named(patch.operations) && !patch.objects.empty() &&
           std::all_of(patch.objects.begin(), patch.objects.end(), [&](const auto& id) {
               return named(id) && request.scope.contains(id) &&
                      !request.locked_parts.contains(id) && !request.protected_copper.contains(id);
           });
}

auto key(const Finding& f) { return std::tie(f.discipline, f.finding_id); }

bool earlier(const Finding& a, const Finding& b) { return key(a) < key(b); }

// Rebuild one ledger entry from the host snapshots. Its digest binds the
// measurements, project, solver inputs, model pack and prompt to the review.
std::string qualify_copper(const Callbacks& host, const Preview& preview,
                           std::optional<VerificationDelta>* evidence = nullptr) {
    auto inputs = host.copper_inputs();
    if (!inputs || input_sha256(inputs->base.pcb) != preview.base_sha256 ||
        input_sha256(inputs->replacement_pcb) != preview.board_sha256) return {};

    ai_provenance::ReviewLedger ledger;
    GhostEdit edit{GhostDomain::Copper, inputs->base.sha256(), std::move(inputs->replacement_pcb)};
    auto review = AutoFix::preview_edit(inputs->base, edit, inputs->project, std::move(inputs->turn), ledger);
    if (evidence) *evidence = review.delta();
    if (!review.can_accept()) return {};
    return ledger.checkpoint().head_sha256;
}

// Removing one finding cannot offset a new finding in any discipline.
Status compare(const Audit& audit, Attempt& attempt) {
    const auto& target = audit.request.target;
    attempt.resolved = true;
    for (const auto& f : attempt.after) {
        auto old = std::lower_bound(audit.before.begin(), audit.before.end(), f, earlier);
        if (old == audit.before.end() || key(*old) != key(f)) {
            attempt.introduced.push_back(f);
            continue;
        }
        if (f.severity > old->severity || f.magnitude > old->magnitude)
            attempt.worsened.push_back(f);
        if (key(f) == key(target)) {
            attempt.resolved = false;
            if (f.magnitude > 0 && f.magnitude < target.magnitude)
                attempt.target_reduction = target.magnitude - f.magnitude;
        }
    }
    if (!attempt.introduced.empty() || !attempt.worsened.empty()) return Status::RejectedRegression;
    if (!attempt.resolved && !attempt.target_reduction) return Status::NoImprovement;
    return Status::ReadyForHumanApproval;
}

}  // namespace

GhostDiffPreview AutoFix::preview_edit(const GhostDesign& live, const GhostEdit& edit,
                                       const GhostProject& project, ai_provenance::ReviewTurn turn,
                                       ai_provenance::ReviewLedger& ledger) {
    return {live, edit, project, std::move(turn), ledger};
}

bool AutoFix::verify(const std::string& sha, std::vector<Finding>& results) {
    bool valid = true;
    for (auto discipline : audit_.request.active) {
        auto report = host_.verify(sha, discipline);
        if (!report.complete || report.board_sha256 != sha) valid = false;
        for (auto& f : report.findings) {
            if (f.discipline != discipline || !named(f.finding_id) || f.magnitude < 0 ||
                f.severity < Severity::Info || f.severity > Severity::Critical)
                valid = false;
            results.push_back(std::move(f));
        }
    }
    std::sort(results.begin(), results.end(), earlier);
    return valid && std::adjacent_find(results.begin(), results.end(), [](const auto& a, const auto& b) {
        return key(a) == key(b);
    }) == results.end();
}

Status AutoFix::evaluate(Attempt& attempt) {
    attempt.preview = host_.apply(attempt.patch);
    const auto& preview = attempt.preview;
    if (preview.base_sha256 != audit_.request.board_sha256 || !digest(preview.board_sha256) ||
        preview.board_sha256 == preview.base_sha256)
        return Status::StaleBoard;
    if (!verify(preview.board_sha256, attempt.after)) return Status::VerificationFailed;
    const auto verdict = compare(audit_, attempt);
    if (verdict == Status::RejectedRegression) return verdict;
    if (preview.touched != attempt.patch.objects) return Status::RejectedScope;
    if (verdict != Status::ReadyForHumanApproval) return verdict;

    // Keep the preview for review. Only a complete check can permit publication.
    const auto& checks = audit_.request.active;
    if (!checks.contains(Discipline::DRC) || !checks.contains(Discipline::ERC) ||
        !checks.contains(Discipline::SI) || !host_.copper_inputs) return verdict;
    attempt.review_sha256 = qualify_copper(host_, preview, &attempt.copper);
    attempt.verified = !attempt.review_sha256.empty();
    return attempt.verified ? verdict : Status::VerificationFailed;
}

bool AutoFix::discard(Status reason) {
    auto& attempt = audit_.attempts.back();
    audit_.status = Status::RollbackFailed;
    try {
        attempt.rollback_sha256 = host_.rollback(audit_.request.board_sha256);
        if (*attempt.rollback_sha256 != audit_.request.board_sha256) return false;
        audit_.status = reason;
        return true;
    } catch (...) {
        return false;
    }
}

AutoFix::AutoFix(Request request, Callbacks callbacks) : host_(std::move(callbacks)) {
    audit_.request = std::move(request);
    const auto& r = audit_.request;
    if (!digest(r.board_sha256) || r.scope.empty() || r.active.empty() || !r.active.contains(r.target.discipline) ||
        *r.active.begin() < Discipline::DRC || *r.active.rbegin() > Discipline::Thermal ||
        r.max_attempts < 1 || r.max_attempts > 3 || !host_.apply || !host_.propose ||
        !host_.verify || !host_.rollback || !host_.exchange)
        return;

    try {
        if (!verify(r.board_sha256, audit_.before) ||
            std::find(audit_.before.begin(), audit_.before.end(), r.target) == audit_.before.end()) {
            audit_.status = Status::VerificationFailed;
            return;
        }
        audit_.attempts.reserve(r.max_attempts);
        for (int i = 0; i < r.max_attempts; ++i) {
            auto proposal = host_.propose(r, i ? &audit_.attempts.back() : nullptr);
            if (!proposal) {
                if (!i) audit_.status = Status::NoProposal;
                return;
            }
            auto& attempt = audit_.attempts.emplace_back();
            attempt.patch = std::move(*proposal);
            if (attempt.patch.base_sha256 != r.board_sha256) {
                audit_.status = attempt.status = Status::StaleBoard;
                return;
            }
            if (!permitted(r, attempt.patch)) {
                audit_.status = attempt.status = Status::RejectedScope;
                continue;
            }
            try {
                audit_.status = attempt.status = evaluate(attempt);
            } catch (...) {
                attempt.status = Status::CallbackFailed;
                discard(attempt.status);
                return;
            }
            if (attempt.status == Status::ReadyForHumanApproval || !discard(attempt.status)) return;
            if (attempt.status == Status::VerificationFailed || attempt.status == Status::StaleBoard) return;
        }
    } catch (...) {
        audit_.status = Status::CallbackFailed;
    }
}

AutoFix::~AutoFix() { reject_and_rollback(); }

bool AutoFix::reject_and_rollback() {
    return audit_.status == Status::ReadyForHumanApproval && discard(Status::RejectedByHuman);
}

bool AutoFix::approve_and_commit(const std::string& live_sha256) {
    if (audit_.status != Status::ReadyForHumanApproval) return false;
    const auto& attempt = audit_.attempts.back();
    UndoRecord record{audit_.request.board_sha256, attempt.preview.board_sha256};
    try {
        if (live_sha256 != record.before_sha256) {
            discard(Status::StaleBoard);
            return false;
        }
        std::vector<Finding> before, after;
        if (!attempt.verified || !verify(record.before_sha256, before) || before != audit_.before ||
            !verify(record.after_sha256, after) || after != attempt.after ||
            qualify_copper(host_, attempt.preview) != attempt.review_sha256) {
            discard(Status::VerificationFailed);
            return false;
        }
        if (host_.exchange(record.before_sha256, record.after_sha256)) {
            audit_.undo = std::move(record);
            audit_.status = Status::Committed;
            return true;
        }
        discard(Status::StaleBoard);
    } catch (...) {
        discard(Status::CallbackFailed);
    }
    return false;
}

bool AutoFix::undo() {
    if (audit_.status != Status::Committed) return false;
    const auto& record = *audit_.undo;
    try {
        if (!host_.exchange(record.after_sha256, record.before_sha256)) return false;
        audit_.status = Status::Undone;
        return true;
    } catch (...) {
        return false;
    }
}

namespace {
using Wide = std::int64_t;

Wide ceil_div(Wide n, Wide d) { return (n + d - 1) / d; }

Wide reserve_margin(Wide amount, int percent) {
    return amount + ceil_div(amount * percent, 100);
}

bool positive(int value) { return value > 0 && value <= 1000000; }

// Walk leaves first. Propagate actual input demand, rounding up each conversion.
// Headroom is checked at each rail, never charged again as downstream load.
void power(ComposedBoardPlan& plan) {
    struct Node {
        const Block* producer;
        int children = 0;
        Wide load = 0;
    };
    std::map<std::string, Node> rails;
    auto& errors = plan.diagnostics;
    const auto start = errors.size();
    for (const auto& b : plan.intent.blocks) {
        const bool source = b.kind == BlockKind::Source;
        const bool buck = b.kind == BlockKind::Buck;
        const bool stage = buck || b.kind == BlockKind::LDO;
        if ((source || stage) != b.output.has_value())
            errors.push_back(b.id + ": Which rail does this block produce?");
        if (source && (!b.supply.empty() || b.input_mv || b.draw_ma))
            errors.push_back(b.id + ": External source cannot also consume a board rail.");
        if (!source && (!positive(b.input_mv) || b.draw_ma < 0 || b.draw_ma > 1000000 ||
                        (!stage && b.draw_ma == 0)))
            errors.push_back(b.id + ": Specify input voltage and load current.");
        if (buck && (b.efficiency_percent < 1 || b.efficiency_percent > 100))
            errors.push_back(b.id + ": What is the buck efficiency?");
        if (!b.output) continue;
        const auto& rail = *b.output;
        if (!named(rail.id) || !positive(rail.mv) || !positive(rail.capacity_ma) ||
            !rails.emplace(rail.id, Node{&b}).second)
            errors.push_back(b.id + ": Invalid or duplicate output rail " + rail.id);
    }
    std::vector<const Block*> ready;
    for (const auto& b : plan.intent.blocks) {
        if (b.kind != BlockKind::Source) {
            auto rail = rails.find(b.supply);
            if (rail == rails.end()) {
                errors.push_back(b.id + ": Which rail supplies this block?");
            } else {
                ++rail->second.children;
                if (rail->second.producer->output->mv != b.input_mv)
                    errors.push_back(b.id + ": Supply voltage mismatch on " + b.supply);
            }
        }
        if (!b.output) ready.push_back(&b);
    }
    if (errors.size() != start) return;
    for (const auto& [id, node] : rails)
        if (node.children == 0) ready.push_back(node.producer);

    for (std::size_t i = 0; i < ready.size(); ++i) {
        const auto& b = *ready[i];
        Wide input = b.draw_ma;
        if (b.output) {
            const auto& rail = *b.output;
            if (b.kind != BlockKind::Source && rail.mv >= b.input_mv) {
                errors.push_back(b.id + ": Step-down output must be below input voltage.");
                return;
            }
            const Wide load = rails.at(rail.id).load;
            const Wide required = reserve_margin(load, plan.intent.headroom_percent);
            plan.power_tree.push_back({rail, b.id, load, required});
            if (required > rail.capacity_ma) {
                errors.push_back(rail.id + ": Current overload including headroom.");
                // No usable operating point to propagate to the next stage.
                return;
            }
            if (b.kind == BlockKind::Source) continue;
            input += b.kind == BlockKind::LDO ? load :
                ceil_div(load * rail.mv * 100, Wide{b.input_mv} * b.efficiency_percent);
        }
        auto& parent = rails.at(b.supply);
        parent.load += input;
        if (--parent.children == 0) ready.push_back(parent.producer);
    }
    if (ready.size() != plan.intent.blocks.size())
        errors.push_back("Power dependency cycle. Which rail is the external source?");
}

int pin_count(Protocol protocol) {
    switch (protocol) {
    case Protocol::GPIO: return 1;
    case Protocol::SPI:
    case Protocol::Ethernet: return 4;
    case Protocol::I2C:
    case Protocol::UART:
    case Protocol::USB:
    case Protocol::CAN:
    case Protocol::SWD:
    case Protocol::RS485: return 2;
    }
    return 0;
}

// Match physical pins to wires. Fixed assignments are reserved first, then a
// breadth-first alternating path can move a flexible wire off a scarce pin.
// Only publish assignments once every requested wire in this block fits.
void allocate(Block& block, std::vector<std::string>& errors) {
    struct Wire {
        Port* port;
        const std::vector<std::string>* choices;
        std::string assigned;
    };
    std::vector<Wire> wires;
    std::set<std::string> fixed;
    const auto start = errors.size();
    for (auto& port : block.ports) {
        const auto count = static_cast<std::size_t>(pin_count(port.protocol));
        const auto label = block.id + "." + port.name;
        if (port.pins.empty() && port.pin_choices.size() == count) {
            for (const auto& choices : port.pin_choices)
                wires.push_back({&port, &choices, {}});
            continue;
        }
        if (port.pins.size() != count || (!port.pin_choices.empty() && port.pin_choices.size() != count)) {
            errors.push_back(label + ": Allocate all required pins.");
            continue;
        }
        for (std::size_t i = 0; i < count; ++i) {
            const auto& pin = port.pins[i];
            if (!named(pin) || !fixed.insert(pin).second)
                errors.push_back(label + ": Missing pin or pin-mux conflict on " + pin);
            if (!port.pin_choices.empty()) {
                const auto& legal = port.pin_choices[i];
                if (std::find(legal.begin(), legal.end(), pin) == legal.end())
                    errors.push_back(label + ": Unsupported pin " + pin);
            }
        }
    }
    if (errors.size() != start) return;
    std::map<std::string, std::size_t> owner;
    for (std::size_t next = 0; next < wires.size(); ++next) {
        std::vector<std::size_t> queue{next}, parent(next + 1, wires.size());
        for (std::size_t i = 0; i < queue.size() && wires[next].assigned.empty(); ++i) {
            auto current = queue[i];
            for (const auto& pin : *wires[current].choices) {
                if (!named(pin) || fixed.contains(pin)) continue;
                auto taken = owner.find(pin);
                if (taken == owner.end()) {
                    auto free_pin = pin;
                    while (current != wires.size()) {
                        owner[free_pin] = current;
                        free_pin.swap(wires[current].assigned);
                        current = parent[current];
                    }
                    break;
                }
                const auto previous = taken->second;
                if (parent[previous] == wires.size()) {
                    parent[previous] = current;
                    queue.push_back(previous);
                }
            }
        }
        if (wires[next].assigned.empty()) {
            errors.push_back(block.id + "." + wires[next].port->name + ": No conflict-free pin allocation.");
            return;
        }
    }
    for (auto& wire : wires) wire.port->pins.push_back(std::move(wire.assigned));
}

void signals(ComposedBoardPlan& plan) {
    struct Binding {
        const Bus* bus;
        int mv = 0;
        std::set<std::string> blocks;
    };
    std::map<std::string, Binding> bindings;
    auto& errors = plan.diagnostics;
    for (const auto& bus : plan.intent.buses) {
        if (!named(bus.id) || !pin_count(bus.protocol) ||
            !bindings.emplace(bus.id, Binding{&bus, 0, {}}).second)
            errors.push_back(bus.id + ": Specify a unique bus and protocol.");
        if (bus.protocol == Protocol::I2C && !bus.pullups)
            errors.push_back(bus.id + ": Missing I2C pull-ups.");
        if ((bus.protocol == Protocol::CAN || bus.protocol == Protocol::USB ||
             bus.protocol == Protocol::RS485) && !bus.terminated)
            errors.push_back(bus.id + ": Missing bus termination.");
    }
    for (auto& b : plan.intent.blocks) {
        allocate(b, errors);
        std::set<std::string> ports;
        for (const auto& p : b.ports) {
            const auto label = b.id + "." + p.name;
            if (!named(p.name) || !ports.insert(p.name).second)
                errors.push_back(label + ": Ambiguous interface name.");
            auto it = bindings.find(p.bus);
            if (it == bindings.end() || it->second.bus->protocol != p.protocol) {
                errors.push_back(label + ": Which compatible bus serves this required interface?");
                continue;
            }
            auto& binding = it->second;
            if (!positive(p.io_mv) ||
                (binding.mv && binding.mv != p.io_mv && !binding.bus->level_shifted))
                errors.push_back(label + ": I/O voltage mismatch. Specify a level shifter or compatible domain.");
            binding.mv = p.io_mv;
            if (!binding.blocks.insert(b.id).second)
                errors.push_back(label + ": Duplicate endpoint on " + p.bus);
        }
    }
    for (const auto& [id, binding] : bindings) {
        if (binding.blocks.size() < 2) errors.push_back(id + ": Which blocks are the bus endpoints?");
        const auto protocol = binding.bus->protocol;
        if (binding.blocks.size() > 2 && (protocol == Protocol::USB || protocol == Protocol::UART ||
                                         protocol == Protocol::Ethernet || protocol == Protocol::SWD))
            errors.push_back(id + ": Specify separate point-to-point links.");
    }
}

bool separated(const Zone& a, const Zone& b) {
    const Wide gap = Wide{a.keepout_mm} + b.keepout_mm;
    return Wide{a.x_mm} + a.width_mm + gap <= b.x_mm ||
           Wide{b.x_mm} + b.width_mm + gap <= a.x_mm ||
           Wide{a.y_mm} + a.height_mm + gap <= b.y_mm ||
           Wide{b.y_mm} + b.height_mm + gap <= a.y_mm;
}

void placement(ComposedBoardPlan& plan) {
    const auto& board = plan.intent;
    auto& errors = plan.diagnostics;
    for (const auto& b : board.blocks) {
        const auto& z = b.zone;
        const bool sensitive = b.kind == BlockKind::RF || b.kind == BlockKind::Analog ||
                               b.kind == BlockKind::ADC;
        if (z.keepout_mm < 0 || (sensitive && !z.keepout_mm))
            errors.push_back(b.id + ": Invalid keepout. Specify a positive sensitive-zone keepout.");
        if (!positive(z.width_mm) || !positive(z.height_mm) || z.x_mm < z.keepout_mm ||
            z.y_mm < z.keepout_mm || Wide{z.x_mm} + z.width_mm + z.keepout_mm > board.width_mm ||
            Wide{z.y_mm} + z.height_mm + z.keepout_mm > board.height_mm)
            errors.push_back(b.id + ": Zone or keepout outside board outline.");
        if (!positive(b.footprint_mm2)) {
            errors.push_back(b.id + ": What is the footprint area?");
        } else {
            const Wide area = reserve_margin(b.footprint_mm2, board.routing_percent);
            plan.required_mm2 += area;
            if (area > Wide{z.width_mm} * z.height_mm)
                errors.push_back(b.id + ": Zone too small including routing margin.");
        }
        for (const auto& other : board.blocks) {
            if (&other == &b) break;
            if (!separated(z, other.zone))
                errors.push_back(b.id + " and " + other.id + ": Zones or keepouts overlap.");
        }
    }
    if (plan.required_mm2 > Wide{board.width_mm} * board.height_mm)
        errors.push_back("Board area overflow including routing margin.");
}
}  // namespace

ComposedBoardPlan compose(BoardIntent intent) {
    ComposedBoardPlan plan;
    plan.intent = std::move(intent);
    const auto& board = plan.intent;
    // Bound arithmetic and the pairwise zone checks even for malformed briefs.
    if (board.blocks.empty() || board.blocks.size() > 4096 || !positive(board.width_mm) ||
        !positive(board.height_mm) || board.headroom_percent < 0 || board.headroom_percent > 100 ||
        board.routing_percent < 0 || board.routing_percent > 100) {
        plan.diagnostics.push_back("Specify 1-4096 blocks, a board outline and margins from 0 to 100 percent.");
        return plan;
    }
    std::set<std::string> ids;
    for (const auto& b : board.blocks)
        if (!named(b.id) || !ids.insert(b.id).second || b.kind < BlockKind::Source || b.kind > BlockKind::RF)
            plan.diagnostics.push_back(b.id + ": Specify a unique block ID and kind.");
    power(plan);
    signals(plan);
    placement(plan);
    return plan;
}

namespace {
template <typename Enum, std::size_t N>
const char* label(Enum value, const char* const (&names)[N]) {
    const auto index = static_cast<std::size_t>(value);
    return index < N ? names[index] : "Unknown";
}

const char* name(Status s) {
    return label(s, {"InvalidRequest", "VerificationFailed", "NoProposal", "RejectedScope",
                     "RejectedRegression", "NoImprovement", "StaleBoard", "CallbackFailed",
                     "RollbackFailed", "ReadyForHumanApproval", "RejectedByHuman", "Committed", "Undone"});
}

const char* name(Discipline d) { return label(d, {"DRC", "ERC", "DFM", "SI", "EMC", "Thermal"}); }
const char* name(Severity s) { return label(s, {"Info", "Warning", "Error", "Critical"}); }
const char* name(Protocol p) {
    return label(p, {"SPI", "I2C", "UART", "USB", "CAN", "SWD", "GPIO", "RS485", "Ethernet"});
}
const char* name(BlockKind k) {
    return label(k, {"Source", "Buck", "LDO", "MCU", "FPGA", "Interface", "Sensor", "ADC", "Analog", "RF"});
}

std::string quote(std::string_view value) {
    constexpr auto hex = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

struct Json {
    std::ostringstream out;
    Json() {
        out.imbue(std::locale::classic());
        out << std::boolalpha << "{\"schema_version\":" << schema_version;
    }

    void array(const auto& list, auto write) {
        out << '[';
        bool first = true;
        for (const auto& item : list) {
            if (!first) out << ',';
            first = false;
            write(item);
        }
        out << ']';
    }

    void strings(const auto& list) {
        array(list, [&](const auto& s) { out << quote(s); });
    }

    void finding(const Finding& f) {
        out << "{\"finding_id\":" << quote(f.finding_id) << ",\"discipline\":" << quote(name(f.discipline))
            << ",\"severity\":" << quote(name(f.severity)) << ",\"refdes\":" << quote(f.refdes)
            << ",\"net\":" << quote(f.net) << ",\"x_um\":" << f.x_um << ",\"y_um\":" << f.y_um
            << ",\"message\":" << quote(f.message) << ",\"magnitude\":" << f.magnitude << '}';
    }

    void findings(const std::vector<Finding>& rows) {
        array(rows, [&](const Finding& f) { finding(f); });
    }

    void rail(const Rail& r) {
        out << "{\"id\":" << quote(r.id) << ",\"mv\":" << r.mv << ",\"capacity_ma\":" << r.capacity_ma << '}';
    }
};
}  // namespace

std::string diff_summary(const Audit& audit) {
    std::string summary = audit.request.target.finding_id + " " + name(audit.status);
    for (const auto& a : audit.attempts) {
        summary += " | ";
        summary += name(a.status);
        if (!a.verified) {
            if (a.status == Status::ReadyForHumanApproval) summary += " (review only, incomplete copper checks)";
            continue;
        }
        summary += " " + std::to_string(audit.before.size()) +
                   " -> " + std::to_string(a.after.size()) + " findings, " +
                   std::to_string(a.introduced.size()) + " new, " + std::to_string(a.worsened.size()) + " worse";
        if (a.target_reduction) summary += ", target reduced by " + std::to_string(*a.target_reduction);
    }
    return summary;
}

std::string diff_summary(const ComposedBoardPlan& plan) {
    return std::to_string(plan.intent.blocks.size()) + " blocks, " +
           std::to_string(plan.power_tree.size()) + " budgeted rails, " +
           std::to_string(plan.intent.buses.size()) + " buses, " +
           std::to_string(plan.required_mm2) + " mm2 required, " +
           std::to_string(plan.diagnostics.size()) + " blockers";
}

std::string to_json(const Audit& audit) {
    Json j;
    auto& out = j.out;
    const auto& r = audit.request;
    out << ",\"board_sha256\":" << quote(r.board_sha256) << ",\"status\":" << quote(name(audit.status))
        << ",\"max_attempts\":" << r.max_attempts << ",\"active\":";
    j.array(r.active, [&](Discipline d) { out << quote(name(d)); });
    out << ",\"scope\":";
    j.strings(r.scope);
    out << ",\"locked_parts\":";
    j.strings(r.locked_parts);
    out << ",\"protected_copper\":";
    j.strings(r.protected_copper);
    out << ",\"target\":";
    j.finding(r.target);
    out << ",\"before\":";
    j.findings(audit.before);
    out << ",\"attempts\":";
    j.array(audit.attempts, [&](const Attempt& a) {
        out << "{\"status\":" << quote(name(a.status)) << ",\"patch\":{\"base_sha256\":"
            << quote(a.patch.base_sha256) << ",\"operations\":" << quote(a.patch.operations)
            << ",\"objects\":";
        j.strings(a.patch.objects);
        out << "},\"preview\":{\"base_sha256\":" << quote(a.preview.base_sha256)
            << ",\"board_sha256\":" << quote(a.preview.board_sha256) << ",\"touched\":";
        j.strings(a.preview.touched);
        out << "},\"review_sha256\":" << quote(a.review_sha256)
            << ",\"copper\":" << (a.copper ? a.copper->json() : "null") << ",\"after\":";
        j.findings(a.after);
        out << ",\"introduced\":";
        j.findings(a.introduced);
        out << ",\"worsened\":";
        j.findings(a.worsened);
        out << ",\"verified\":" << a.verified << ",\"resolved\":" << a.resolved << ",\"target_reduction\":"
            << (a.target_reduction ? std::to_string(*a.target_reduction) : "null")
            << ",\"rollback_sha256\":" << (a.rollback_sha256 ? quote(*a.rollback_sha256) : "null") << '}';
    });
    out << ",\"undo\":";
    if (audit.undo)
        out << "{\"before_sha256\":" << quote(audit.undo->before_sha256)
            << ",\"after_sha256\":" << quote(audit.undo->after_sha256) << '}';
    else
        out << "null";
    out << ",\"diff_summary\":" << quote(diff_summary(audit)) << '}';
    return out.str();
}

std::string to_json(const ComposedBoardPlan& plan) {
    Json j;
    auto& out = j.out;
    const auto& board = plan.intent;
    out << ",\"valid\":" << plan.valid() << ",\"width_mm\":" << board.width_mm
        << ",\"height_mm\":" << board.height_mm << ",\"routing_percent\":" << board.routing_percent
        << ",\"headroom_percent\":" << board.headroom_percent << ",\"required_mm2\":" << plan.required_mm2
        << ",\"blocks\":";
    j.array(board.blocks, [&](const Block& b) {
        out << "{\"id\":" << quote(b.id) << ",\"kind\":" << quote(name(b.kind))
            << ",\"supply\":" << quote(b.supply) << ",\"input_mv\":" << b.input_mv
            << ",\"draw_ma\":" << b.draw_ma << ",\"efficiency_percent\":" << b.efficiency_percent
            << ",\"output\":";
        if (b.output) j.rail(*b.output);
        else out << "null";
        const auto& z = b.zone;
        out << ",\"footprint_mm2\":" << b.footprint_mm2 << ",\"zone\":{\"x_mm\":" << z.x_mm
            << ",\"y_mm\":" << z.y_mm << ",\"width_mm\":" << z.width_mm << ",\"height_mm\":"
            << z.height_mm << ",\"keepout_mm\":" << z.keepout_mm << "},\"ports\":";
        j.array(b.ports, [&](const Port& p) {
            out << "{\"name\":" << quote(p.name) << ",\"bus\":" << quote(p.bus)
                << ",\"protocol\":" << quote(name(p.protocol)) << ",\"io_mv\":" << p.io_mv << ",\"pins\":";
            j.strings(p.pins);
            out << ",\"pin_choices\":";
            j.array(p.pin_choices, [&](const auto& choices) { j.strings(choices); });
            out << '}';
        });
        out << '}';
    });
    out << ",\"power_tree\":";
    j.array(plan.power_tree, [&](const RailBudget& b) {
        out << "{\"rail\":";
        j.rail(b.rail);
        out << ",\"producer\":" << quote(b.producer) << ",\"load_ma\":" << b.load_ma
            << ",\"required_ma\":" << b.required_ma << '}';
    });
    out << ",\"buses\":";
    j.array(board.buses, [&](const Bus& b) {
        out << "{\"id\":" << quote(b.id) << ",\"protocol\":" << quote(name(b.protocol))
            << ",\"pullups\":" << b.pullups << ",\"terminated\":" << b.terminated
            << ",\"level_shifted\":" << b.level_shifted << '}';
    });
    out << ",\"diagnostics\":";
    j.strings(plan.diagnostics);
    out << ",\"diff_summary\":" << quote(diff_summary(plan)) << '}';
    return out.str();
}

}  // namespace kr::ai_autofix_studio
