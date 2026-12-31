// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/tooling_fixture_replay.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace kr {
namespace {

using Failure = ReuseFailure;

ToolDecision decision(Failure failure, const std::string& subject = {}) {
    ToolDecision out;
    out.failure = failure;
    out.subject = subject;
    return out;
}

bool named(const std::string& id) {
    return id.find_first_not_of(" \t\r\n") != id.npos && id.find('\0') == id.npos;
}

bool side(const std::string& id) { return id == "F.Cu" || id == "B.Cu"; }

bool length(double n) { return n >= 0.001 && n < 1e7; }
bool nonnegative(double n) { return n >= 0 && n < 1e7; }
bool point(Vec2 p) { return nonnegative(std::abs(p.x)) && nonnegative(std::abs(p.y)); }

bool rectangle(Box b) {
    return point({b.x0, b.y0}) && point({b.x1, b.y1}) && length(b.x1 - b.x0) && length(b.y1 - b.y0);
}

bool tolerance(const std::optional<Vec2>& t) {
    return t && nonnegative(t->x) && nonnegative(t->y);
}

bool valid(const ToolRegistration& r) {
    return tolerance(r.tolerance_um) && !r.degrees.empty() &&
           std::all_of(r.degrees.begin(), r.degrees.end(), [](int d) {
               return d >= 0 && d < 360 && d % 90 == 0;
           });
}

Vec2 place(Vec2 p, ToolSetup setup) {
    for (int d = 0; d < setup.degrees; d += 90) p = {-p.y, p.x};
    return p + setup.offset_um;
}

std::array<Vec2, 4> corners(Vec2 t) {
    return {{{-t.x, -t.y}, {-t.x, t.y}, {t.x, -t.y}, {t.x, t.y}}};
}

Vec2 limit(Vec2 error, Vec2 t) {
    return {std::clamp(error.x, -t.x, t.x), std::clamp(error.y, -t.y, t.y)};
}

double overlap(Box a, Box b, Vec2 error) {
    const double x = std::min(a.x1 + error.x, b.x1) - std::max(a.x0 + error.x, b.x0);
    const double y = std::min(a.y1 + error.y, b.y1) - std::max(a.y0 + error.y, b.y0);
    return std::max(0.0, x) * std::max(0.0, y);
}

ToolDecision print(const ExistingFoil& foil, const RevisedPasteFace& face, ToolSetup setup) {
    const auto t = *foil.registration.tolerance_um;
    const auto bound = *foil.fiducial_limit_um;
    ToolDecision out;
    out.setup = setup;
    for (const auto& [id, mark] : foil.fiducials_um) {
        const auto delta = place(mark, setup) - face.fiducials_um.at(id);
        for (auto e : corners(t)) {
            if (std::abs(delta.x + e.x) > bound.x || std::abs(delta.y + e.y) > bound.y) {
                out.failure = Failure::Fiducial;
                out.subject = id;
                out.error_um = e;
                return out;
            }
        }
    }

    for (std::size_t i = 0; i < foil.apertures.size(); ++i) {
        const auto& a = foil.apertures[i];
        const auto [x0, y0, x1, y1] = a.bounds_um;
        Box image;
        image.add(place({x0, y0}, setup));
        image.add(place({x1, y1}, setup));
        const auto& target = face.lands.at(a.site);
        // Each axis has a single interval of maximum overlap. The minimum
        // on that axis occurs at an end. The area is the product of both spans.
        const double area = (image.x1 - image.x0) * (image.y1 - image.y0);
        for (auto e : corners(t)) {
            if (overlap(image, target.copper_um, e) / area < a.min_overlap) {
                out.failure = Failure::Coverage;
                out.aperture = i;
                out.subject = a.site;
                out.error_um = e;
                return out;
            }
        }

        // Move the centres as close as the tolerance permits on each axis.
        // This tests the maximum deposit, even between all four corners.
        const auto forbidden = [&](const std::string& id, Box b) {
            const auto e = limit({(b.x0 + b.x1 - image.x0 - image.x1) / 2,
                                  (b.y0 + b.y1 - image.y0 - image.y1) / 2}, t);
            if (overlap(image, b, e) == 0) return false;
            out.failure = Failure::ForbiddenPaste;
            out.aperture = i;
            out.subject = id;
            out.error_um = e;
            return true;
        };
        for (const auto& [id, land] : face.lands)
            if (id != a.site && forbidden(id, land.copper_um)) return out;
        for (const auto& [id, box] : face.keepouts_um)
            if (forbidden(id, box)) return out;
    }
    out.failure = Failure::None;
    return out;
}

} // namespace

ToolDecision replay_foil(const ExistingFoil& foil, const RevisedPasteFace& face) {
    if (!side(foil.side) || foil.side != face.side || !valid(foil.registration) ||
        foil.offsets_um.empty() || !std::all_of(foil.offsets_um.begin(), foil.offsets_um.end(), point) ||
        !length(foil.thickness_um) || !tolerance(foil.fiducial_limit_um) ||
        foil.fiducials_um.size() < 2 || foil.apertures.empty())
        return decision(Failure::MissingData, "foil");

    std::set<std::pair<double, double>> marks, targets;
    for (const auto& [id, p] : foil.fiducials_um) {
        const auto it = face.fiducials_um.find(id);
        if (!named(id) || !point(p) || it == face.fiducials_um.end() || !point(it->second) ||
            !marks.emplace(p.x, p.y).second || !targets.emplace(it->second.x, it->second.y).second)
            return decision(Failure::Mapping, id);
    }
    for (const auto& [id, box] : face.keepouts_um)
        if (!named(id) || !rectangle(box)) return decision(Failure::MissingData, id);
    for (const auto& [id, land] : face.lands)
        if (!named(id) || !named(land.net) || !rectangle(land.copper_um) ||
            (land.paste != PasteUse::Required && land.paste != PasteUse::NoPaste && land.paste != PasteUse::Unfitted))
            return decision(Failure::MissingData, id);

    std::set<std::string> printed;
    for (std::size_t i = 0; i < foil.apertures.size(); ++i) {
        const auto& a = foil.apertures[i];
        const auto it = face.lands.find(a.site);
        auto out = decision(Failure::MissingData, a.site);
        out.aperture = i;
        if (!rectangle(a.bounds_um) || !(a.min_overlap > 0 && a.min_overlap <= 1)) return out;
        out.failure = Failure::Mapping;
        if (it == face.lands.end() || a.net != it->second.net) return out;
        if (it->second.paste != PasteUse::Required) {
            out.failure = Failure::ForbiddenPaste;
            return out;
        }
        printed.insert(a.site);
    }
    for (const auto& [id, land] : face.lands)
        if (land.paste == PasteUse::Required && !printed.contains(id)) return decision(Failure::Mapping, id);

    // Keep the first setup that passed the longest prefix. Its next opening
    // removes the last possible common setup.
    ToolDecision best;
    for (int d : foil.registration.degrees) {
        for (auto offset : foil.offsets_um) {
            auto out = print(foil, face, {d, offset});
            if (out.reusable()) return out;
            if (!best.setup || out.aperture > best.aperture) best = out;
        }
    }
    return best;
}

namespace {

using Pins = std::map<std::size_t, const TestContact*>;

ToolDecision collect(const ElectricalTestProgram& program, Pins& pins) {
    std::set<std::string> sites;
    for (const auto& c : program.contacts) {
        if (!c.pin) continue; // The generator also lists sites without a pin.
        if (!pins.emplace(c.pin, &c).second || !sites.insert(c.site).second ||
            !named(c.site) || !named(c.net) || !side(c.side) || !point(c.position_um) ||
            !length(c.diameter_um) || !c.rejection.empty()) {
            auto out = decision(c.rejection.empty() ? Failure::Mapping : Failure::Contact, c.site);
            out.pin = c.pin;
            return out;
        }
    }
    return decision(Failure::None);
}

bool same_check(const ElectricalTestStep& a, const ElectricalTestStep& b) {
    return named(a.operation) && named(a.unit) && a.reason.empty() && b.reason.empty() &&
           a.operation == b.operation && a.from == b.from && a.to == b.to &&
           a.from_site == b.from_site && a.to_site == b.to_site &&
           a.references == b.references && a.guard_nets == b.guard_nets &&
           a.unit == b.unit && a.minimum == b.minimum && a.maximum == b.maximum &&
           a.nominal == b.nominal && (a.minimum || a.maximum) &&
           (!a.minimum || std::isfinite(*a.minimum)) && (!a.maximum || std::isfinite(*a.maximum)) &&
           (!a.nominal || std::isfinite(*a.nominal)) &&
           (!a.minimum || !a.maximum || *a.minimum <= *a.maximum) &&
           a.connections.size() == 2 + a.guard_nets.size() && a.connections.size() == b.connections.size();
}

ToolDecision electrical(const ElectricalTestProgram& original, const ElectricalTestProgram& revised) {
    if (original.steps.empty()) return decision(Failure::MissingData, "checks");
    for (std::size_t i = 0; i < original.steps.size(); ++i) {
        const auto& a = original.steps[i];
        auto out = decision(Failure::LostCheck, a.operation);
        out.check = i;
        if (i >= revised.steps.size() || !same_check(a, revised.steps[i])) return out;
        std::set<std::size_t> channels, pins;
        for (std::size_t j = 0; j < a.connections.size(); ++j) {
            const auto x = a.connections[j], y = revised.steps[i].connections[j];
            if (x.contact >= original.contacts.size()) return out;
            const auto& c = original.contacts[x.contact];
            const auto& net = j == 0 ? a.from : j == 1 ? a.to : a.guard_nets[j - 2];
            out.pin = c.pin;
            if (y.contact >= revised.contacts.size() || !c.pin || c.net != net || !x.channel || !channels.insert(x.channel).second ||
                !pins.insert(c.pin).second || (j == 0 && !a.from_site.empty() && c.site != a.from_site) ||
                (j == 1 && !a.to_site.empty() && c.site != a.to_site)) return out;
            if (x.channel != y.channel || revised.contacts[y.contact].pin != c.pin) {
                out.failure = Failure::Channel;
                out.subject = c.site;
                out.actual_pin = revised.contacts[y.contact].pin;
                out.expected_channel = x.channel;
                out.actual_channel = y.channel;
                return out;
            }
        }
    }
    return decision(Failure::None);
}

bool valid(const FixedProbe& p) {
    return length(p.tip_radius_um) && length(p.body_radius_um) && p.body_radius_um >= p.tip_radius_um &&
           length(p.free_reach_um) && p.min_stroke_um && p.max_stroke_um && nonnegative(*p.min_stroke_um) &&
           *p.min_stroke_um <= *p.max_stroke_um && *p.max_stroke_um <= p.free_reach_um;
}

ToolDecision probe(const DrilledPlate& plate, const RevisedFixture& board, const Pins& pins,
                   const Pins& targets, ToolSetup setup) {
    const auto t = *plate.registration.tolerance_um;
    for (const auto& [pin, c] : pins) {
        const auto& p = plate.probes.at(pin);
        const auto pos = place(c->position_um, setup);
        const auto& target = *targets.at(pin);
        auto out = decision(Failure::Contact, c->site);
        out.setup = setup;
        out.pin = pin;
        // The farthest point of the error box from the disc centre is a corner.
        for (auto e : corners(t)) {
            if (norm(pos + e - target.position_um) + p.tip_radius_um > board.exposed_radius_um.at(c->site)) {
                out.error_um = e;
                return out;
            }
        }
        for (const auto& part : *board.parts) {
            if (part.side != c->side) continue;
            // Use the full cylindrical body down to the board. Find the closest
            // pair of points on the swept centre box and the part outline.
            const auto b = part.bounds_um;
            const Vec2 nearest{std::clamp(pos.x, b.x0, b.x1), std::clamp(pos.y, b.y0, b.y1)};
            const auto e = limit(nearest - pos, t);
            if (norm(pos + e - nearest) <= p.body_radius_um) {
                out.failure = Failure::ProbeCollision;
                out.subject = part.reference;
                out.error_um = e;
                return out;
            }
        }
    }
    auto out = decision(Failure::None);
    out.setup = setup;
    return out;
}

} // namespace

ToolDecision replay_fixture(const DrilledPlate& plate, const RevisedFixture& board) {
    if (!valid(plate.registration) || !plate.offset_um || !point(*plate.offset_um) ||
        !length(plate.gap_um) || !plate.z_tolerance_um || !nonnegative(*plate.z_tolerance_um) ||
        *plate.z_tolerance_um >= plate.gap_um || !board.parts || plate.probes.empty())
        return decision(Failure::MissingData, "plate");

    if (plate.original.method != ProbeMethod::ICT || board.program.method != ProbeMethod::ICT)
        return decision(Failure::Mapping, "method");
    Pins pins, targets;
    const auto source = collect(plate.original, pins);
    if (!source.reusable()) return source;
    const auto revision = collect(board.program, targets);
    if (!revision.reusable()) return revision;

    std::set<std::string> faces;
    for (const auto& [pin, c] : pins) {
        faces.insert(c->side);
        auto out = decision(Failure::Mapping, c->site);
        out.pin = pin;
        const auto it = targets.find(pin);
        if (it == targets.end() || it->second->site != c->site || it->second->net != c->net ||
            it->second->side != c->side) return out;

        const auto tip = plate.probes.find(pin);
        const auto radius = board.exposed_radius_um.find(c->site);
        out.failure = Failure::MissingData;
        if (tip == plate.probes.end() || !valid(tip->second) || radius == board.exposed_radius_um.end() ||
            !length(radius->second) || 2 * radius->second > it->second->diameter_um) return out;
        const auto& p = tip->second;
        for (double z : {-*plate.z_tolerance_um, *plate.z_tolerance_um}) {
            const double stroke = p.free_reach_um - (plate.gap_um + z);
            if (stroke < *p.min_stroke_um || stroke > *p.max_stroke_um) {
                out.failure = Failure::Stroke;
                out.gap_error_um = z;
                return out;
            }
        }
    }
    if (pins.size() != plate.original.fixture_pins || pins.size() != plate.probes.size() ||
        pins.size() != targets.size() || targets.size() != board.program.fixture_pins)
        return decision(Failure::Mapping, "pins");
    for (const auto& part : *board.parts) {
        if (!named(part.reference) || !side(part.side) || !rectangle(part.bounds_um) ||
            !part.height_um || !length(*part.height_um)) return decision(Failure::MissingData, part.reference);
        if (faces.contains(part.side) && *part.height_um >= plate.gap_um - *plate.z_tolerance_um) {
            auto out = decision(Failure::PlateCollision, part.reference);
            out.gap_error_um = -*plate.z_tolerance_um;
            return out;
        }
    }

    const auto checks = electrical(plate.original, board.program);
    if (!checks.reusable()) return checks;
    ToolDecision best;
    for (int d : plate.registration.degrees) {
        auto out = probe(plate, board, pins, targets, {d, *plate.offset_um});
        if (out.reusable()) return out;
        if (!best.setup || out.pin > best.pin) best = out;
    }
    return best;
}

} // namespace kr
