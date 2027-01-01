// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_prompt_refiner.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace kr::ai_refiner {
namespace {

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::invalid_argument(reason);
}

std::string number(double value) {
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::general);
    return {buffer, result.ptr};
}

bool label(std::string_view s) {
    return !s.empty() && s.front() != ' ' && s.back() != ' ' &&
           std::all_of(s.begin(), s.end(), [](char c) { return c >= ' ' && c <= '~'; });
}

bool rf(BlockKind kind) {
    return kind == BlockKind::Wireless || kind == BlockKind::Antenna;
}

// Callbacks may inspect history but must never allocate a second candidate
// with the same ID or change which revision an intent applies to.
struct CallbackScope {
    explicit CallbackScope(bool& busy) : active(busy) {
        require(!active, "Nested refinement. Finish the current callback before editing.");
        active = true;
    }
    ~CallbackScope() { active = false; }
    bool& active;
};

// Sum loads by domain. Integer comparisons keep the headroom boundary inclusive.
// Each footprint is modelled as a square with clearance on all four sides.
DesignMetrics measure(const BoardDesignState& s) {
    DesignMetrics totals;
    totals.board_area_mm2 = s.width_mm * s.height_mm;
    require(s.width_mm > 0 && s.height_mm > 0 && std::isfinite(totals.board_area_mm2) && totals.board_area_mm2 > 0,
            "Invalid outline. Supply positive finite dimensions in mm.");
    require(s.layer_count == 1 || (s.layer_count >= 2 && s.layer_count % 2 == 0),
            "Unsupported stack. Choose one layer or an even layer count.");
    require(label(s.fab_profile), "Supply a nonempty printable fabrication profile.");
    require(s.passive_package_floor.size() == 4 &&
                s.passive_package_floor.find_first_not_of("0123456789") == std::string::npos &&
                s.passive_package_floor != "0000",
            "Specify a four-digit passive package such as 0402.");
    require(s.minimum_headroom_pct >= 0 && s.minimum_headroom_pct <= 100 && s.routing_margin_pct >= 0,
            "Choose 0-100% power headroom and a nonnegative routing margin.");

    std::map<std::string, std::int64_t> loads;
    double required = 0;
    for (const auto& [id, b] : s.blocks) {
        require(label(id) && !s.rails.contains(id), "Choose a unique printable block ID for " + id);
        require(b.kind >= BlockKind::Mcu && b.kind <= BlockKind::Other && b.area_mm2 > 0 &&
                    std::isfinite(b.area_mm2) && b.cost_cents >= 0 && b.part_count > 0,
                id + " needs a known kind, positive area and part count, and nonnegative cost.");
        require(b.minimum_keepout_mm >= 0 && b.keepout_mm >= b.minimum_keepout_mm &&
                    std::isfinite(b.keepout_mm) && (!rf(b.kind) || b.keepout_mm > 0),
                id + " needs at least " + number(b.minimum_keepout_mm) +
                    " mm clearance. Specify a positive RF keepout and respect the block minimum.");
        const double side = std::sqrt(b.area_mm2) + 2 * b.keepout_mm;
        require(side <= std::min(s.width_mm, s.height_mm),
                id + " needs " + number(side) + " mm per side including keepout. Enlarge the outline.");
        required += (b.keepout_mm == 0 ? b.area_mm2 : side * side) +
                    b.area_mm2 * (s.routing_margin_pct / 100.0);
        totals.bom_cost_cents += b.cost_cents;
        totals.part_count += b.part_count;
        if (b.rail.empty()) {
            require(b.voltage_mv == 0 && b.current_ma == 0, id + " needs a named supply rail.");
            continue;
        }
        const auto rail = s.rails.find(b.rail);
        require(rail != s.rails.end(),
                id + " depends on " + b.rail + ". Restore the rail or move its loads first.");
        require(b.current_ma >= 0, id + " needs a nonnegative current in mA.");
        require(b.voltage_mv == rail->second.voltage_mv,
                id + " needs " + std::to_string(b.voltage_mv) + " mV but " + b.rail + " supplies " +
                    std::to_string(rail->second.voltage_mv) + " mV. Select a matching regulator.");
        loads[b.rail] += b.current_ma;
    }
    require(required <= totals.board_area_mm2,
            "Blocks, routing and keepouts need " + number(required) + " mm2, available " +
                number(totals.board_area_mm2) + " mm2. Enlarge the outline or explicitly remove a block.");
    for (const auto& [id, r] : s.rails) {
        require(label(id) && r.supply >= Supply::Input && r.supply <= Supply::Buck &&
                    r.voltage_mv > 0 && r.max_current_ma > 0 && r.cost_cents >= 0,
                id + " needs a valid supply ID and type, positive voltage and rating, and nonnegative cost.");
        const auto draw = loads[id];
        const std::int64_t rating = r.max_current_ma;
        require(draw * 100 <= rating * (100 - s.minimum_headroom_pct),
                id + " draws " + std::to_string(draw) + " mA on a " + std::to_string(rating) +
                    " mA rail. Increase its rating or reduce loads to reserve " +
                    std::to_string(s.minimum_headroom_pct) + "% headroom.");
        totals.power_headroom_pct = std::min(totals.power_headroom_pct, 100.0 * (rating - draw) / rating);
        totals.bom_cost_cents += r.cost_cents;
        totals.part_count += r.supply != Supply::Input;
    }
    return totals;
}

void edit(BoardDesignState& state, const Patch& patch) {
    std::set<std::string> writes;
    auto claim = [&](const std::string& target) {
        require(writes.insert(target).second, "Conflicting edits to " + target + ". Choose one change.");
    };
    for (const auto& op : patch) {
        std::visit([&](const auto& change) {
            using T = std::decay_t<decltype(change)>;
            if constexpr (std::is_same_v<T, SwapRegulator>) {
                claim("component " + change.id);
                auto it = state.rails.find(change.id);
                require(it != state.rails.end() && it->second.supply != Supply::Input &&
                            change.replacement.supply != Supply::Input,
                        "Select an existing regulator and a regulator replacement for " + change.id);
                it->second = change.replacement;
            } else if constexpr (std::is_same_v<T, AddFunctionalBlock>) {
                claim("component " + change.id);
                require(state.blocks.emplace(change.id, change.block).second,
                        change.id + " already exists. Choose another ID.");
            } else if constexpr (std::is_same_v<T, RemoveFunctionalBlock>) {
                claim("component " + change.id);
                if (state.blocks.erase(change.id) == 0) {
                    auto it = state.rails.find(change.id);
                    require(it != state.rails.end() && it->second.supply != Supply::Input,
                            "Select an existing block or regulator to remove instead of " + change.id);
                    state.rails.erase(it);
                }
            } else if constexpr (std::is_same_v<T, SetKeepoutMargin>) {
                claim("component " + change.id);
                auto it = state.blocks.find(change.id);
                require(it != state.blocks.end(), "Select an existing block for keepout instead of " + change.id);
                it->second.keepout_mm = change.margin_mm;
            } else if constexpr (std::is_same_v<T, ResizeOutline>) {
                claim("outline");
                state.width_mm = change.width_mm;
                state.height_mm = change.height_mm;
            } else if constexpr (std::is_same_v<T, ChangeLayerCount>) {
                claim("layers");
                state.layer_count = change.layers;
            } else if constexpr (std::is_same_v<T, SetPassivePackageFloor>) {
                claim("package floor");
                state.passive_package_floor = change.package;
            } else {
                claim("fab profile");
                state.fab_profile = change.profile;
            }
        }, op);
    }
}

// Parse the whole utterance. No best-effort prefix matching or locale-dependent
// case folding. Numeric units can be attached or separated by whitespace.
struct Command {
    std::string_view rest;
    void space() { rest.remove_prefix(std::min(rest.size(), rest.find_first_not_of(" \t\r\n"))); }
    bool take(std::string_view token) {
        space();
        if (!rest.starts_with(token)) return false;
        rest.remove_prefix(token.size());
        return true;
    }
    void expect(std::string_view token) {
        require(take(token), "Expected '" + std::string(token) + "'. Check command and units.");
    }
    double quantity() {
        space();
        double value = 0;
        auto end = rest.data() + rest.size();
        auto parsed = kr::from_chars_double(rest.data(), end, value, std::chars_format::fixed);
        require(parsed.ec == std::errc{} && std::isfinite(value) && value > 0, "Enter a positive decimal value with units.");
        rest.remove_prefix(parsed.ptr - rest.data());
        return value;
    }
    void finish() {
        space();
        require(rest.empty(), "Unexpected text '" + std::string(rest) + "'. Submit one complete intent.");
    }
};

int integral(double value) {
    require(value <= std::numeric_limits<int>::max() && std::abs(value - std::round(value)) < 1e-8 && value >= 0.5,
            "Use whole layers, millivolts and milliamps within range.");
    return static_cast<int>(std::round(value));
}

std::string regulator_id(const BoardDesignState& state) {
    std::string target;
    for (const auto& [id, rail] : state.rails) {
        if (rail.supply == Supply::Input) continue;
        require(target.empty(), "Multiple regulators. Specify the target ID in a typed patch.");
        target = id;
    }
    require(!target.empty(), "No regulator to change. Supply a regulated rail first.");
    return target;
}

std::string quote(std::string_view text) {
    std::string result = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') result += '\\';
        result += c;
    }
    result += '"';
    return result;
}

std::ostringstream output() {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::boolalpha;
    return stream;
}

std::string design_json(const BoardDesignState& s) {
    constexpr const char* supplies[] = {"input", "ldo", "buck"};
    constexpr const char* kinds[] = {"mcu", "sensor", "usb-c", "can", "wireless", "antenna", "other"};
    auto out = output();
    out << R"({"width_mm":)" << number(s.width_mm) << R"(,"height_mm":)" << number(s.height_mm)
        << R"(,"layer_count":)" << s.layer_count << R"(,"fab_profile":)" << quote(s.fab_profile)
        << R"(,"passive_package_floor":)" << quote(s.passive_package_floor)
        << R"(,"minimum_headroom_pct":)" << s.minimum_headroom_pct
        << R"(,"routing_margin_pct":)" << s.routing_margin_pct
        << R"(,"rf_advisory_banner_required":)" << s.rf_advisory_banner_required << R"(,"rails":{)";
    bool comma = false;
    for (const auto& [id, r] : s.rails) {
        if (comma) out << ',';
        comma = true;
        out << quote(id) << R"(:{"supply":)" << quote(supplies[static_cast<int>(r.supply)])
            << R"(,"voltage_mv":)" << r.voltage_mv << R"(,"max_current_ma":)" << r.max_current_ma
            << R"(,"cost_cents":)" << r.cost_cents << '}';
    }
    out << R"(},"blocks":{)";
    comma = false;
    for (const auto& [id, b] : s.blocks) {
        if (comma) out << ',';
        comma = true;
        out << quote(id) << R"(:{"kind":)" << quote(kinds[static_cast<int>(b.kind)])
            << R"(,"area_mm2":)" << number(b.area_mm2) << R"(,"cost_cents":)" << b.cost_cents
            << R"(,"rail":)" << quote(b.rail) << R"(,"voltage_mv":)" << b.voltage_mv
            << R"(,"current_ma":)" << b.current_ma << R"(,"part_count":)" << b.part_count
            << R"(,"minimum_keepout_mm":)" << number(b.minimum_keepout_mm)
            << R"(,"keepout_mm":)" << number(b.keepout_mm) << '}';
    }
    out << "}}";
    return out.str();
}

const char* status_name(VerificationStatus status) {
    if (status == VerificationStatus::Passed) return "Passed";
    if (status == VerificationStatus::Failed) return "Failed";
    return "Stale";
}

std::string proof_json(const std::optional<VerificationProof>& proof) {
    if (!proof) return "null";
    auto out = output();
    out << R"({"revision":)" << proof->revision << R"(,"state_digest":)" << quote(proof->state_digest)
        << R"(,"erc_errors":)" << proof->erc_errors << R"(,"drc_errors":)" << proof->drc_errors
        << R"(,"spice_passed":)" << proof->spice_passed
        << R"(,"rf_safety_banner_ack":)" << proof->rf_safety_banner_ack << '}';
    return out.str();
}

std::string ids_json(const std::vector<std::string>& ids) {
    std::string result = "[";
    for (const auto& id : ids) {
        if (result.size() > 1) result += ',';
        result += quote(id);
    }
    result += ']';
    return result;
}

std::string html_text(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else if (c == '&') result += "&amp;";
        else result += c;
    }
    return result;
}

std::string delta_json(const RevisionDelta& d) {
    auto out = output();
    out << R"({"bom_cost_delta_usd":)" << number(d.bom_cost_delta_usd)
        << R"(,"part_count_delta":)" << d.part_count_delta
        << R"(,"board_area_delta_mm2":)" << number(d.board_area_delta_mm2)
        << R"(,"power_headroom_delta_pct":)" << number(d.power_headroom_delta_pct)
        << R"(,"added_blocks":)" << ids_json(d.added_blocks)
        << R"(,"removed_blocks":)" << ids_json(d.removed_blocks)
        << R"(,"modified_blocks":)" << ids_json(d.modified_blocks)
        << R"(,"verification_status_before":)" << quote(status_name(d.verification_status_before))
        << R"(,"verification_status_after":)" << quote(status_name(d.verification_status_after))
        << R"(,"proof_before":)" << proof_json(d.proof_before)
        << R"(,"proof_after":)" << proof_json(d.proof_after) << '}';
    return out.str();
}

template <typename Components>
void changes(const Components& before, const Components& after, RevisionDelta& d) {
    for (const auto& [id, component] : before) {
        const auto it = after.find(id);
        if (it == after.end()) d.removed_blocks.push_back(id);
        else if (it->second != component) d.modified_blocks.push_back(id);
    }
    for (const auto& [id, component] : after)
        if (!before.contains(id)) d.added_blocks.push_back(id);
}

}  // namespace

Patch parse_prompt(std::string_view prompt, const BoardDesignState& state) {
    prompt = prompt.substr(0, prompt.find_last_not_of(" \t\r\n") + 1);
    std::string lower(prompt);
    for (char& c : lower)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    Command cmd{lower};
    if (cmd.take("swap ")) {
        const bool buck = cmd.take("buck ");
        if (!buck) cmd.expect("ldo ");
        cmd.expect("to ");
        const int mv = integral(cmd.quantity() * 1000);
        cmd.expect("v");
        cmd.take("/");
        const double current = cmd.quantity();
        const bool milli = cmd.take("ma");
        if (!milli) cmd.expect("a");
        cmd.finish();
        // Local planning estimates in cents. A typed patch can carry catalog prices.
        return {SwapRegulator{regulator_id(state), {buck ? Supply::Buck : Supply::Ldo, mv,
                                                    integral(current * (milli ? 1 : 1000)), buck ? 125 : 35}}};
    }
    if (cmd.take("add ")) {
        cmd.expect("2.4ghz meander antenna with ");
        const double margin = cmd.quantity();
        cmd.expect("mm");
        cmd.expect("keepout");
        cmd.finish();
        return {AddFunctionalBlock{"2.4GHz meander antenna",
                                   {BlockKind::Antenna, 36, 15, "", 0, 0, 8, margin}}};
    }
    const bool shrink = cmd.take("shrink board to ");
    if (shrink || cmd.take("resize board to ")) {
        const double width = cmd.quantity();
        if (!cmd.take("x")) cmd.expect("×");
        const double height = cmd.quantity();
        cmd.expect("mm");
        cmd.finish();
        require(!shrink || width * height < state.width_mm * state.height_mm,
                "Requested dimensions do not shrink the area. Use 'resize board to' for a larger board.");
        return {ResizeOutline{width, height}};
    }
    const bool upgrade = cmd.take("upgrade to ");
    if (upgrade || cmd.take("change to ")) {
        const int layers = integral(cmd.quantity());
        cmd.expect("layers");
        cmd.finish();
        require(!upgrade || layers > state.layer_count,
                "Upgrade requires more layers. Use 'change to' to reduce the layer count.");
        return {ChangeLayerCount{layers}};
    }
    // Preserve spelling of IDs and profile names while folding command words.
    auto remainder = [&] {
        cmd.space();
        return std::string(prompt.substr(prompt.size() - cmd.rest.size()));
    };
    if (cmd.take("remove ")) {
        const auto id = remainder();
        if (cmd.rest == "regulator") {
            require(!state.blocks.contains(id), "Ambiguous regulator label. Specify a typed removal.");
            return {RemoveFunctionalBlock{regulator_id(state)}};
        }
        return {RemoveFunctionalBlock{id}};
    }
    if (cmd.take("set keepout for ")) {
        auto id = remainder();
        const auto pos = cmd.rest.find(" to ");
        require(pos != cmd.rest.npos, "Use 'set keepout for ID to 8mm'.");
        cmd.rest.remove_prefix(pos + 4);
        const double margin = cmd.quantity();
        cmd.expect("mm");
        cmd.finish();
        return {SetKeepoutMargin{id.substr(0, pos), margin}};
    }
    if (cmd.take("set passive package floor to ")) return {SetPassivePackageFloor{remainder()}};
    if (cmd.take("set fab profile to ")) {
        auto profile = remainder();
        require(profile.find_first_of(" \t\r\n") == profile.npos,
                "Specify a single profile ID or use a typed patch for a name with spaces.");
        return {SetFabProfile{std::move(profile)}};
    }
    throw std::invalid_argument("Unknown refinement. Try 'swap buck to 3.3V 2A' or supply a typed patch.");
}

VerificationStatus Revision::status() const {
    if (!proof) return VerificationStatus::Stale;
    if (proof->erc_errors || proof->drc_errors || !proof->spice_passed ||
        (state.rf_advisory_banner_required && !proof->rf_safety_banner_ack))
        return VerificationStatus::Failed;
    return VerificationStatus::Passed;
}

RefinementEngine::RefinementEngine(BoardDesignState initial, const OfflineVerifier& verify) {
    publish(std::move(initial), std::nullopt, verify);
}

const Revision& RefinementEngine::publish(BoardDesignState state, std::optional<RevisionId> parent,
                                          const OfflineVerifier& verify) {
    require(!in_callback_, "Nested refinement. Finish the current callback before editing.");
    const auto metrics = measure(state);
    for (const auto& [id, b] : state.blocks)
        if (rf(b.kind)) state.rf_advisory_banner_required = true;
    auto digest = input_sha256(design_json(state));
    Revision next{size(), parent, std::move(state), metrics, std::move(digest), std::nullopt};
    if (verify) {
        CallbackScope scope(in_callback_);
        auto proof = verify(next);
        require(proof.revision == next.id && proof.state_digest == next.state_digest,
                "Proof identity mismatch. Rerun verification for this revision and digest.");
        require(proof.erc_errors >= 0 && proof.drc_errors >= 0,
                "Invalid verification counts. Report nonnegative ERC and DRC errors.");
        next.proof = std::move(proof);
    }
    revisions_.push_back(std::move(next));
    active_ = size() - 1;
    return current();
}

const Revision& RefinementEngine::apply(const Patch& patch, const OfflineVerifier& verify) {
    BoardDesignState state = current().state;
    edit(state, patch);
    require(state != current().state, "No design change. Specify a different value.");
    return publish(std::move(state), active_, verify);
}

const Revision& RefinementEngine::refine(std::string_view prompt, const OfflineVerifier& verify,
                                         const OfflineParser& parse) {
    require(static_cast<bool>(parse), "Provide an offline parser or use the default parser.");
    Patch patch;
    {
        CallbackScope scope(in_callback_);
        patch = parse(prompt, current().state);
    }
    return apply(patch, verify);
}

const Revision& RefinementEngine::revert_to(RevisionId id) {
    require(!in_callback_, "Nested revert. Finish the current callback before editing.");
    const auto& target = revision(id);
    active_ = id;
    return target;
}

const Revision& RefinementEngine::branch_from(RevisionId id, const OfflineVerifier& verify) {
    return publish(revision(id).state, id, verify);
}

const Revision& RefinementEngine::reverify(const OfflineVerifier& verify) {
    require(static_cast<bool>(verify), "Supply an offline verifier for this recheck.");
    return branch_from(active_, verify);
}

RevisionDelta RefinementEngine::compare(RevisionId before, RevisionId after) const {
    const auto& a = revision(before);
    const auto& b = revision(after);
    const auto& x = a.metrics;
    const auto& y = b.metrics;
    RevisionDelta d{};
    d.bom_cost_delta_usd = (y.bom_cost_cents - x.bom_cost_cents) / 100.0;
    d.part_count_delta = y.part_count - x.part_count;
    d.board_area_delta_mm2 = y.board_area_mm2 - x.board_area_mm2;
    d.power_headroom_delta_pct = y.power_headroom_pct - x.power_headroom_pct;
    d.verification_status_before = a.status();
    d.verification_status_after = b.status();
    d.proof_before = a.proof;
    d.proof_after = b.proof;
    changes(a.state.rails, b.state.rails, d);
    changes(a.state.blocks, b.state.blocks, d);
    return d;
}

std::string RefinementEngine::to_json() const {
    auto out = output();
    out << R"({"schema_version":1,"active_revision":)" << active_
        << R"(,"active_proof":)" << proof_json(current().proof) << R"(,"revisions":[)";
    for (const auto& rev : revisions_) {
        if (rev.id != 0) out << ',';
        out << R"({"id":)" << rev.id << R"(,"parent":)"
            << (rev.parent ? std::to_string(*rev.parent) : "null")
            << R"(,"state_digest":)" << quote(rev.state_digest)
            << R"(,"bom_cost_cents":)" << rev.metrics.bom_cost_cents
            << R"(,"part_count":)" << rev.metrics.part_count
            << R"(,"board_area_mm2":)" << number(rev.metrics.board_area_mm2)
            << R"(,"power_headroom_pct":)" << number(rev.metrics.power_headroom_pct)
            << R"(,"state":)" << design_json(rev.state)
            << R"(,"verification_status":)" << quote(status_name(rev.status()))
            << R"(,"proof":)" << proof_json(rev.proof) << R"(,"delta":)"
            << (rev.parent ? delta_json(compare(*rev.parent, rev.id)) : "null") << '}';
    }
    out << "]}";
    return out.str();
}

std::string RefinementEngine::to_html() const {
    auto out = output();
    out << "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>PCB refinements</title>"
           "<style>body{font:16px system-ui;margin:2em}td,th{padding:.5em;text-align:left}"
           "pre{white-space:pre-wrap;overflow-wrap:anywhere}</style><h1>PCB refinements</h1>"
           "<p>Active revision " << active_ << "</p>";
    if (current().state.rf_advisory_banner_required)
        out << "<strong>RF safety advisory. Verify antenna clearances, exposure and regulatory "
               "compliance before use.</strong>";
    out << "<table><tr><th>Revision<th>Parent<th>Δ USD<th>Δ parts<th>Δ mm²<th>Δ headroom (pp)"
           "<th>Block changes<th>Verification<th>ERC errors<th>DRC errors<th>SPICE<th>RF advisory";
    for (const auto& rev : revisions_) {
        out << "<tr><td>" << rev.id;
        if (rev.parent) {
            const auto d = compare(*rev.parent, rev.id);
            out << "<td>" << *rev.parent << "<td>" << number(d.bom_cost_delta_usd)
                << "<td>" << d.part_count_delta << "<td>" << number(d.board_area_delta_mm2)
                << "<td>" << number(d.power_headroom_delta_pct) << "<td>";
            for (const auto& id : d.added_blocks) out << "Added " << html_text(id) << "<br>";
            for (const auto& id : d.removed_blocks) out << "Removed " << html_text(id) << "<br>";
            for (const auto& id : d.modified_blocks) out << "Modified " << html_text(id) << "<br>";
        } else {
            out << "<td colspan=\"6\">Initial design";
        }
        out << "<td>" << status_name(rev.status());
        if (rev.proof)
            out << "<td>" << rev.proof->erc_errors << "<td>" << rev.proof->drc_errors
                << "<td>" << (rev.proof->spice_passed ? "Passed" : "Failed");
        else
            out << "<td colspan=\"3\">Stale";
        out << "<td>";
        if (!rev.state.rf_advisory_banner_required) out << "—";
        else if (rev.proof && rev.proof->rf_safety_banner_ack) out << "Acknowledged";
        else out << "Required";
    }
    out << "</table><details><summary>Designs, deltas and proof (JSON)</summary><pre>";
    out << html_text(to_json()) << "</pre></details></html>";
    return out.str();
}

namespace {

std::string pointer_token(std::string_view id) {
    std::string token;
    for (char c : id) {
        if (c == '/') token += "~1";
        else if (c == '~') token += "~0";
        else token += c;
    }
    return token;
}

bool protects(const std::set<std::string>& paths, std::string_view path) {
    for (auto end = path.find('/'); ; end = path.find('/', end + 1)) {
        if (paths.contains(std::string(path.substr(0, end)))) return true;
        if (end == path.npos) return false;
    }
}

std::string value_json(const CoDesignValue& value) {
    if (const auto* text = std::get_if<std::string>(&value)) {
        require(label(*text), "Use a printable ID or value.");
        return quote(*text);
    }
    if (const auto* mm = std::get_if<double>(&value)) {
        require(std::isfinite(*mm), "Supply a finite parameter.");
        return number(*mm);
    }
    return std::to_string(std::get<int>(value));
}

std::string fields_json(const auto& fields) {
    std::string result = "{";
    for (const auto& [id, value] : fields) {
        require(label(id), "Supply a printable field ID.");
        if (result.size() > 1) result += ',';
        result += quote(id) + ":" + value_json(value);
    }
    return result + "}";
}

std::string protection_json(const std::set<std::string>& paths) {
    for (const auto& path : paths) {
        require(path.empty() || (label(path) && path.front() == '/'), "Use absolute JSON Pointers.");
        for (auto pos = path.find('~'); pos != path.npos; pos = path.find('~', pos + 2))
            require(pos + 1 < path.size() && (path[pos + 1] == '0' || path[pos + 1] == '1'),
                    "Escape ~ and / in JSON Pointer tokens.");
    }
    return ids_json({paths.begin(), paths.end()});
}

// Resolve the entire intent against a private candidate. Only replace existing
// leaves. A missing dependent model, ambiguous ID or trailing clause fails the
// whole turn, even if earlier operations have already been staged.
CoDesignTurn prepare(std::string_view prompt, CoDesignState& candidate, RevisionId base_revision) {
    require(label(prompt), "Supply one printable refinement.");
    CoDesignTurn turn;
    turn.base_revision = base_revision;
    turn.prompt = prompt;
    turn.base_digest = input_sha256(candidate.to_json());
    auto replace = [&](std::string path, auto& field, const auto& value, std::string identity = {}) {
        if (field == value) return;
        auto locked = [&](const auto& paths) {
            return protects(paths, path) || (!identity.empty() &&
                   (protects(paths, identity) || protects(paths, "/schematic" + identity)));
        };
        if (locked(candidate.user_locked) || locked(candidate.manually_edited))
            turn.conflicts.push_back(path);
        turn.operations.push_back({std::move(path), field, value});
        field = value;
    };
    auto lookup = [](auto& fields, const std::string& id) -> auto& {
        auto it = fields.find(id);
        require(it != fields.end(), "Unknown co-design target " + id);
        return it->second;
    };

    std::string lower(prompt);
    for (char& c : lower)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    Command cmd{lower};
    auto word = [&] {
        cmd.space();
        const auto length = std::min(cmd.rest.size(), cmd.rest.find(' '));
        require(length != 0, "Specify a target or part ID.");
        std::string id(prompt.substr(prompt.size() - cmd.rest.size(), length));
        cmd.rest.remove_prefix(length);
        return id;
    };
    auto target = [&](const auto& fields) {
        if (!cmd.take("to ")) {
            auto id = word();
            cmd.expect("to ");
            return id;
        }
        require(fields.size() == 1, "Specify an unambiguous target ID.");
        return fields.begin()->first;
    };
    if (cmd.take("move ")) {
        cmd.take("the ");
        cmd.take("connector ");
        const auto ref = target(candidate.connector_edges);
        cmd.take("the ");
        const auto edge = cmd.rest.substr(0, cmd.rest.find(' '));
        require(edge == "left" || edge == "right" || edge == "top" || edge == "bottom",
                "Choose the left, right, top or bottom edge.");
        cmd.rest.remove_prefix(edge.size());
        cmd.expect("edge");
        const auto token = pointer_token(ref);
        replace("/pcb_constraints/connector_edges/" + token, lookup(candidate.connector_edges, ref),
                std::string(edge), "/components/" + token);
    } else if (cmd.take("swap ")) {
        cmd.take("the ");
        if (cmd.take("buck ") || cmd.take("ldo ")) cmd.take("regulator ");
        else cmd.expect("regulator ");
        const auto ref = target(candidate.spice_models);
        const auto part = word();
        const auto token = pointer_token(ref);
        const auto identity = "/components/" + token;
        replace("/schematic/components/" + token, lookup(candidate.components, ref), part, identity);
        replace("/bom/parts/" + token, lookup(candidate.bom_parts, ref), part, identity);
        replace("/ngspice_checks/models/" + token, lookup(candidate.spice_models, ref), part, identity);
    } else {
        const bool shrink = cmd.take("shrink ");
        const bool tighten = !shrink && cmd.take("tighten ");
        if (!shrink && !tighten) cmd.expect("set ");
        cmd.take("the ");
        if (!shrink && cmd.take("clearance ")) {
            cmd.take("for ");
            const auto net = target(candidate.clearance_mm);
            const auto token = pointer_token(net);
            const auto clearance = cmd.quantity();
            cmd.expect("mm");
            auto& field = lookup(candidate.clearance_mm, net);
            require(!tighten || clearance >= field, "Use set to reduce minimum clearance.");
            replace("/pcb_constraints/clearance_mm/" + token, field, clearance, "/nets/" + token);
        } else if (!shrink && cmd.take("bom ")) {
            cmd.expect("budget to ");
            const auto budget = integral(cmd.quantity());
            cmd.expect("cents");
            require(!tighten || candidate.max_cost_cents == 0 || budget <= candidate.max_cost_cents,
                    "Use set to raise the BOM budget.");
            replace("/bom/max_cost_cents", candidate.max_cost_cents, budget);
        } else {
            cmd.take("code-mode ");
            cmd.take("3d ");
            cmd.expect("enclosure height to ");
            const auto height = cmd.quantity();
            cmd.expect("mm");
            auto& field = lookup(candidate.enclosure_parameters, "height_mm");
            require((!tighten && !shrink) || height <= field, "Use set to increase enclosure height.");
            replace("/enclosure_code_mode/parameters/height_mm", field, height);
        }
    }
    cmd.finish();
    std::sort(turn.operations.begin(), turn.operations.end(),
              [](const auto& a, const auto& b) { return a.path < b.path; });
    std::sort(turn.conflicts.begin(), turn.conflicts.end());
    turn.candidate_digest = input_sha256(candidate.to_json());
    return turn;
}

}  // namespace

std::string CoDesignState::to_json() const {
    auto out = output();
    out << R"({"bom":{"max_cost_cents":)" << max_cost_cents << R"(,"parts":)" << fields_json(bom_parts)
        << R"(},"enclosure_code_mode":{"parameters":)" << fields_json(enclosure_parameters)
        << R"(},"manually_edited":)" << protection_json(manually_edited)
        << R"(,"ngspice_checks":{"models":)" << fields_json(spice_models)
        << R"(},"pcb_constraints":{"clearance_mm":)" << fields_json(clearance_mm)
        << R"(,"connector_edges":)" << fields_json(connector_edges)
        << R"(},"schematic":{"components":)" << fields_json(components)
        << R"(,"nets":)" << fields_json(nets) << R"(},"user_locked":)" << protection_json(user_locked) << '}';
    return out.str();
}

std::string CoDesignTurn::to_json() const {
    auto out = output();
    out << R"({"base_revision":)" << base_revision << R"(,"base_digest":)" << quote(base_digest)
        << R"(,"candidate_digest":)" << quote(candidate_digest)
        << R"(,"conflicts":)" << ids_json(conflicts) << R"(,"operations":[)";
    bool comma = false;
    for (const auto& op : operations) {
        if (comma) out << ',';
        comma = true;
        // RFC 6902 replace. The extra before member is the review preimage.
        out << R"({"op":"replace","path":)" << quote(op.path) << R"(,"before":)" << value_json(op.before)
            << R"(,"value":)" << value_json(op.after) << '}';
    }
    out << "]}";
    return out.str();
}

std::string CoDesignTurn::diff_digest() const {
    return input_sha256(to_json());
}

CoDesignEngine::CoDesignEngine(CoDesignState initial) : current_(std::move(initial)) {
    current_.to_json();  // Validate labels and protection paths before accepting a baseline.
}

namespace {

// Resolve an exact pointer, including escaped hierarchical net names. Undo
// and editor-originated replacements use the same typed leaf bindings.
void write_leaf(CoDesignState& state, std::string_view path, const CoDesignValue& value) {
    auto assign = [&](auto& field) {
        using T = std::decay_t<decltype(field)>;
        require(std::holds_alternative<T>(value), "Replacement type does not match the field.");
        field = std::get<T>(value);
    };
    if (path == "/bom/max_cost_cents") return assign(state.max_cost_cents);
    auto match = [&](std::string_view prefix, auto& fields) {
        if (!path.starts_with(prefix)) return false;
        const auto token = path.substr(prefix.size());
        for (auto& [id, field] : fields) {
            if (pointer_token(id) != token) continue;
            assign(field);
            return true;
        }
        return false;
    };
    require(match("/schematic/components/", state.components) ||
            match("/schematic/nets/", state.nets) ||
            match("/bom/parts/", state.bom_parts) ||
            match("/ngspice_checks/models/", state.spice_models) ||
            match("/pcb_constraints/connector_edges/", state.connector_edges) ||
            match("/pcb_constraints/clearance_mm/", state.clearance_mm) ||
            match("/enclosure_code_mode/parameters/", state.enclosure_parameters),
            "Select an existing co-design leaf.");
}

}  // namespace

void CoDesignEngine::record_manual(std::string path, CoDesignValue value) {
    CallbackScope scope(in_callback_);
    value_json(value);
    auto candidate = current_;
    write_leaf(candidate, path, value);
    candidate.manually_edited.insert(path);
    // Conversational undo must never rewind a later editor-originated change.
    for (auto& entry : history_)
        std::erase_if(entry.changes, [&](const auto& op) { return op.path == path; });
    current_ = std::move(candidate);
}

CoDesignTurn preview_codesign(CoDesignState state, std::string_view prompt, RevisionId revision) {
    return prepare(prompt, state, revision);
}

CoDesignTurn CoDesignEngine::preview(std::string_view prompt) const {
    return preview_codesign(current(), prompt, history_.size());
}

TurnResult CoDesignEngine::apply(const CoDesignTurn& turn, const CoDesignVerifier& verify,
                                 const DiffConfirmation& confirmation) {
    CallbackScope scope(in_callback_);
    const auto digest = turn.diff_digest();
    for (const auto& entry : history_)
        if (entry.diff_digest == digest) return TurnResult::NoChange;
    if (turn.base_digest != input_sha256(current().to_json())) return TurnResult::StaleDiff;
    auto candidate = current();
    auto expected = prepare(turn.prompt, candidate, history_.size());
    if (expected.diff_digest() != digest) return TurnResult::StaleDiff;
    if (expected.operations.empty()) return TurnResult::NoChange;
    if (!expected.conflicts.empty()) {
        if (!confirmation.allow_override_manual || confirmation.diff_digest != digest)
            return TurnResult::ManualConflict;
        // Only the editor can remove a lock. A manual diff cannot remove it.
        auto locked = current();
        locked.manually_edited.clear();
        if (!prepare(turn.prompt, locked, history_.size()).conflicts.empty())
            return TurnResult::ManualConflict;
    }
    if (!verify) return TurnResult::VerificationFailed;
    const auto id = history_.size() + 1;
    const auto proof = verify(candidate, id, expected.candidate_digest);
    if (proof.revision != id || proof.state_digest != expected.candidate_digest ||
        proof.erc_errors || proof.drc_errors || !proof.spice_passed)
        return TurnResult::VerificationFailed;
    history_.push_back({std::move(expected.operations), digest});
    current_ = std::move(candidate);
    return TurnResult::Applied;
}

bool CoDesignEngine::undo() {
    CallbackScope scope(in_callback_);
    if (history_.empty()) return false;
    auto candidate = current_;
    for (const auto& op : history_.back().changes) write_leaf(candidate, op.path, op.before);
    current_ = std::move(candidate);
    history_.pop_back();
    return true;
}

}  // namespace kr::ai_refiner
