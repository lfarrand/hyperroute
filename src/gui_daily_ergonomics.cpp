// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_daily_ergonomics.hpp"

#include "kr/audit_report.hpp"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using D = EditDimension;
using Kind = QuickPlacement::Kind;

std::string footprint(Kind kind, std::string_view package) {
    if (kind == Kind::Inductor && package == "4020") return "Inductor_SMD:L_Coilcraft_XAL4020-XXX";
    struct Size { std::string_view imperial, metric, types; };
    constexpr Size sizes[] = {
        {"01005", "0402", "RCL"}, {"0201", "0603", "RCL"}, {"0402", "1005", "RCL"},
        {"0603", "1608", "RCL"}, {"0805", "2012", "RCL"}, {"1008", "2520", "L"},
        {"1206", "3216", "RCL"}, {"1210", "3225", "RCL"}, {"1812", "4532", "RCL"},
        {"2010", "5025", "RL"}, {"2512", "6332", "RL"}, {"2220", "5750", "C"}
    };
    const std::string library = kind == Kind::Resistor ? "Resistor_SMD:R" :
                                kind == Kind::Capacitor ? "Capacitor_SMD:C" : "Inductor_SMD:L";
    // A bare code that has both meanings is imperial. Use 0603Metric for 0201.
    const bool metric = package.ends_with("Metric");
    if (metric) package.remove_suffix(6);
    for (const auto& size : sizes) {
        if (size.types.find(library.back()) == size.types.npos) continue;
        if ((!metric && package == size.imperial) ||
            (package == size.metric && (metric || (package != "0402" && package != "0603"))))
            return library + "_" + std::string(size.imperial) + "_" + std::string(size.metric) + "Metric";
    }
    throw std::invalid_argument("Use a known package for this component.");
}

std::optional<double> resistance(std::string_view value) {
    if (value.ends_with("Ohm") || value.ends_with("ohm")) return edit_measurement(value, D::resistance);
    // R, k and M can replace a decimal point. A bare number has no component class.
    const auto marker = value.find_first_of("RkMG");
    if (marker == value.npos || marker == 0) return {};
    const auto whole = value.substr(0, marker);
    const auto fraction = value.substr(marker + 1);
    if (whole.find_first_not_of("0123456789.") != whole.npos || whole.ends_with('.')) return {};
    std::string decimal(whole);
    if (!fraction.empty()) {
        if (whole.find_first_not_of("0123456789") != whole.npos ||
            fraction.find_first_not_of("0123456789") != fraction.npos) return {};
        decimal += ".";
        decimal += fraction;
    }
    if (value[marker] != 'R') decimal += value[marker];
    return edit_measurement(decimal + "Ohm", D::resistance);
}

}  // namespace

QuickPlacement parse_quick_place(std::string_view specification) {
    if (specification.find_first_of("\r\n\v\f") != specification.npos)
        throw std::invalid_argument("Enter one part per line.");
    auto next = [&]() {
        const auto start = specification.find_first_not_of(" \t");
        if (start == specification.npos) return std::string_view{};
        specification.remove_prefix(start);
        auto word = specification.substr(0, specification.find_first_of(" \t"));
        specification.remove_prefix(word.size());
        return word;
    };

    QuickPlacement result;
    auto& part = result.part;
    auto& symbol = result.symbol;
    part.value = next();
    std::optional<double> magnitude;
    if (part.value.ends_with('F')) {
        result.kind = Kind::Capacitor;
        part.unit = "F";
        magnitude = edit_measurement(part.value, D::capacitance);
    } else if (part.value.ends_with('H')) {
        result.kind = Kind::Inductor;
        part.unit = "H";
        magnitude = edit_measurement(part.value, D::inductance);
    } else {
        result.kind = Kind::Resistor;
        part.unit = "ohm";
        magnitude = resistance(part.value);
    }
    if (!magnitude || part.value.starts_with('-') || (*magnitude == 0 && result.kind != Kind::Resistor))
        throw std::invalid_argument("Specify a resistance, capacitance or inductance.");
    part.magnitude = *magnitude;
    part.package = next();
    symbol.footprint = footprint(result.kind, part.package);
    symbol.reference = result.kind == Kind::Resistor ? "R" : result.kind == Kind::Capacitor ? "C" : "L";
    symbol.lib_id = "Device:" + symbol.reference;
    symbol.reference += "?";
    symbol.value = part.value;

    for (auto word = next(); !word.empty(); word = next()) {
        auto& property = symbol.extra_properties.emplace_back();
        property.value = word;
        property.hide = true;
        auto rating = [&](std::optional<double>& field, D dimension, const char* name) {
            if (field) throw std::invalid_argument(std::string("Duplicate rating for ") + name);
            field = edit_measurement(word, dimension);
            if (!field || *field <= 0 || (dimension == D::percent && *field > 100))
                throw std::invalid_argument(std::string("Invalid rating for ") + name);
            property.key = name;
        };
        if (word.ends_with('V')) rating(part.volts, D::voltage, "Voltage");
        else if (word.ends_with('W') && result.kind == Kind::Resistor) rating(part.watts, D::power, "Power");
        else if (word.ends_with('%')) rating(part.tolerance_percent, D::percent, "Tolerance");
        else if (result.kind == Kind::Capacitor && part.dielectric.empty() &&
                 (word == "C0G" || word == "NP0" || word == "X7R" || word == "X5R")) {
            part.dielectric = word;
            property.key = "Dielectric";
        } else throw std::invalid_argument("Unknown or incompatible part rating.");
    }
    return result;
}

std::optional<QuickPart> quick_place(std::string_view specification) {
    try {
        return parse_quick_place(specification).part;
    } catch (const std::invalid_argument&) {
        return {};
    }
}

void ValueTabs::commit(GuiDocument& document) const {
    const auto command = finish();
    if (document.revision() != command.base_revision || document.snapshot().design->board != source_->board)
        throw std::logic_error("Start the edit on the current board.");
    document.stage(command);
    try {
        document.accept();
    } catch (...) {
        document.cancel();
        throw;
    }
}

struct GuiRotationCard::Source {
    explicit Source(const GuiSnapshot& snapshot)
        : revision(snapshot.revision), board(read_kicad_pcb(snapshot.design->board, UnknownBoardToken::Preserve)),
          connections(extract_connectivity_partition(board)) {}

    std::uint64_t revision;
    KiCadPcb board;
    ConnectivityPartition connections;
};

GuiRotationCard::GuiRotationCard(GuiDocument& document, std::string reference, double grid_um,
                                 EditClearance clear, double clearance_um)
    : document_(document), source_(std::make_unique<Source>(document.snapshot())),
      reference_(std::move(reference)), grid_um_(std::round(grid_um * 1000) / 1000),
      clear_(std::move(clear)), clearance_um_(clearance_um) {
    const auto* part = source_->board.find_footprint(reference_);
    if (!part || !std::isfinite(grid_um_) || grid_um < .001 || !clear_)
        throw std::invalid_argument("Select a part, a grid and a clearance check.");
    position_ = part->position_um;
}

GuiRotationCard::~GuiRotationCard() { cancel(); }

void GuiRotationCard::discard_preview() {
    if (const auto own = preview_.lock(); own && own.get() == document_.preview()) document_.cancel();
    preview_.reset();
}

void GuiRotationCard::update(double theta_deg, Vec2 position) {
    discard_preview();
    if (!source_ || source_->revision != document_.revision() || document_.preview())
        throw std::logic_error("Start a new rotation on the current board.");
    const auto& board = source_->board;
    const auto offset = position - board.find_footprint(reference_)->position_um;
    document_.stage(preview_pose(board, source_->revision, reference_, theta_deg, offset, clear_, clearance_um_));
    preview_ = document_.preview_handle();
    try {
        const auto moved = read_kicad_pcb(document_.preview()->board, UnknownBoardToken::Preserve);
        const auto broken = find_broken_connectivity_pair(source_->connections, extract_connectivity_partition(moved));
        if (broken) throw std::invalid_argument("The move breaks a connection on " + *broken);
        theta_deg_ = theta_deg;
        position_ = position;
    } catch (...) {
        discard_preview();
        throw;
    }
}

void GuiRotationCard::rotate(double theta_deg) { update(theta_deg, position_); }

void GuiRotationCard::nudge(Arrow arrow) {
    auto position = position_;
    const bool horizontal = arrow == Arrow::Left || arrow == Arrow::Right;
    auto& coordinate = horizontal ? position.x : position.y;
    const bool positive = arrow == Arrow::Right || arrow == Arrow::Down;
    // Round to the board resolution before stepping from an off-grid origin.
    const double index = std::round(coordinate * 1000) / std::round(grid_um_ * 1000);
    coordinate = (positive ? std::floor(index) + 1 : std::ceil(index) - 1) * grid_um_;
    update(theta_deg_, position);
}

void GuiRotationCard::cancel() {
    discard_preview();
    source_.reset();
}

void GuiRotationCard::commit() {
    const auto own = preview_.lock();
    if (!own || own.get() != document_.preview()) throw std::logic_error("Preview the move first.");
    document_.accept();
    cancel();
}

}  // namespace kr
