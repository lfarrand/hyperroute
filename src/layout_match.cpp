// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layout_match.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

#include "kr/teardrops.hpp"

namespace kr {
namespace {

std::string upper(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (!std::isspace(u)) out += static_cast<char>(std::toupper(u));
    }
    return out;
}

bool digit(char c) { return c >= '0' && c <= '9'; }

// Put C2 before C10.
std::pair<std::size_t, std::string> name_key(const std::string& name) { return {name.size(), name}; }

std::string_view kind_of(const std::string& ref) {
    const auto end = std::find_if(ref.begin(), ref.end(), [](char c) { return digit(c); });
    const std::string prefix = upper(std::string_view(ref.data(), static_cast<std::size_t>(end - ref.begin())));
    if (prefix == "C") return "capacitor";
    if (prefix == "R") return "resistor";
    if (prefix == "L") return "inductor";
    if (prefix == "D") return "diode";
    if (prefix == "Q") return "transistor";
    if (prefix == "Y" || prefix == "X" || prefix == "XTAL") return "crystal";
    return "";
}

// Compare the name in the schematic with the name in the datasheet: "~{EN}" and "EN", "VIN_1" and "VIN".
bool same_pin_name(const std::string& a, const std::string& b) {
    const auto plain = [](const std::string& s) {
        std::string out;
        for (const char c : upper(s)) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-') out += c;
        }
        return out;
    };
    const std::string x = plain(a), y = plain(b);
    if (x.empty() || y.empty()) return x == y;
    return x.find(y) != std::string::npos || y.find(x) != std::string::npos;
}

std::vector<std::size_t> pads_of(const PlacerPart& ic, const LayoutTemplate& t, const std::string& number) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < ic.pins.size(); ++i) {
        if (number != kLayoutExposedPad) {
            if (ic.pins[i].name == number) out.push_back(i);
            continue;
        }
        const bool listed = std::any_of(t.pins.begin(), t.pins.end(), [&](const LayoutTemplatePin& p) {
            return p.number == ic.pins[i].name;
        });
        if (!listed) out.push_back(i);
    }
    return out;
}

// Give the reason that the footprint is not the IC of the template. Empty if it is.
std::string pin_fault(const PlacerPart& ic, const LayoutPartFacts& facts, const LayoutTemplate& t) {
    std::set<std::string> numbers;
    for (const PlacerPin& p : ic.pins) numbers.insert(p.name);
    int named = 0, different = 0;
    std::string first;
    for (const LayoutTemplatePin& pin : t.pins) {
        if (pin.number == kLayoutExposedPad) continue;
        if (!numbers.erase(pin.number)) {
            if (pin.function == "no_connect") continue;
            return "the footprint has no pad " + pin.number + " (" + pin.name + ")";
        }
        const auto it = facts.pin_functions.find(pin.number);
        if (it == facts.pin_functions.end() || it->second.empty() || pin.function == "no_connect") continue;
        ++named;
        if (!same_pin_name(it->second, pin.name)) {
            ++different;
            if (first.empty()) first = "pad " + pin.number + " is " + it->second + ", but the datasheet has " + pin.name;
        }
    }
    // Manufacturers and libraries use different names for a pin. More than half is a different part.
    if (2 * different > named) return first;
    // The other pads must be a thermal pad.
    if (numbers.size() > 1) return "the footprint has more pads than the package in the datasheet";
    for (const LayoutTemplatePin& pin : t.pins) {
        if (pin.function != "supply_in" && pin.function != "switch" && pin.function != "output") continue;
        for (const std::size_t i : pads_of(ic, t, pin.number)) {
            if (is_canonical_ground_net(ic.pins[i].net_name)) {
                return "pad " + pin.number + " (" + pin.name + ") is on the ground net " + ic.pins[i].net_name;
            }
        }
    }
    return {};
}

Vec2 pads_center(const PlacerPart& part) {
    Box box;
    for (const PlacerPin& p : part.pins) box.add(p.local_pos_um);
    return {0.5 * (box.x0 + box.x1), 0.5 * (box.y0 + box.y1)};
}

class Matcher {
public:
    Matcher(const PlacerBoard& board, const std::vector<LayoutPartFacts>& facts) {
        for (const LayoutPartFacts& f : facts) facts_.emplace(f.ref, f);
        for (const PlacerPart& p : board.parts) {
            order_.push_back(&p);
            refs_[p.ref] += 1;
        }
        std::sort(order_.begin(), order_.end(), [](const PlacerPart* a, const PlacerPart* b) {
            return name_key(a->ref) < name_key(b->ref);
        });
    }

    LayoutPlan run(const std::vector<LayoutTemplate>& templates) {
        plan_.enabled = true;
        for (const PlacerPart* part : order_) {
            const auto f = facts_.find(part->ref);
            if (f == facts_.end() || !f->second.fitted || part->ref.empty() || refs_[part->ref] > 1) continue;
            const std::string& name = f->second.mpn.empty() ? f->second.value : f->second.mpn;
            LayoutIcMatch match;
            match.ic_ref = part->ref;
            std::vector<const LayoutTemplate*> found;
            std::string fault;
            for (const LayoutTemplate& t : templates) {
                if (!layout_part_number_matches(t.mpn, name)) continue;
                const std::string why = pin_fault(*part, f->second, t);
                if (why.empty()) found.push_back(&t);
                else if (fault.empty()) fault = t.mpn + ": " + why;
            }
            if (found.size() > 1) {
                // An exact part number wins over a base number.
                std::vector<const LayoutTemplate*> exact;
                for (const auto* t : found) {
                    if (upper(t->mpn) == upper(name)) exact.push_back(t);
                }
                if (exact.size() == 1) found = exact;
            }
            if (found.empty()) {
                if (fault.empty()) continue;  // not a part with a template
                match.state = LayoutMatchState::PinMismatch;
                match.reason = fault;
            } else if (found.size() > 1) {
                match.state = LayoutMatchState::Ambiguous;
                match.reason = "more than one template matches:";
                for (const auto* t : found) match.reason += " " + t->mpn + (t->package.empty() ? "" : "/" + t->package);
            } else {
                match.source = *found.front();
                used_.insert(part->ref);
                match_parts(*part, match);
            }
            plan_.matches.push_back(std::move(match));
        }
        return std::move(plan_);
    }

private:
    struct Candidate {
        const PlacerPart* part = nullptr;
        std::vector<std::vector<int>> pads;  // for each terminal
        std::vector<std::string> nets;       // for each terminal
    };

    // Try to put each terminal on a different net of the part.
    std::optional<Candidate> join(const PlacerPart& part, const LayoutTemplatePart& row,
                                  const std::map<std::string, std::string>& nets,
                                  const std::set<std::string>& ground_nodes,
                                  const std::map<std::string, std::set<std::string>>& split) const {
        std::map<std::string, std::vector<int>> pads;
        for (std::size_t i = 0; i < part.pins.size(); ++i) {
            if (!part.pins[i].net_name.empty()) pads[part.pins[i].net_name].push_back(static_cast<int>(i));
        }
        if (row.terminals.size() == 2 && pads.size() != 2 && row.kind != "crystal") return {};
        Candidate out;
        out.part = &part;
        std::set<std::string> taken;
        const auto fits = [&](const LayoutTerminal& t, const std::string& net) {
            if (taken.contains(net)) return false;
            if (!t.pad.empty() && std::none_of(pads[net].begin(), pads[net].end(), [&](int i) {
                    return part.pins[static_cast<std::size_t>(i)].name == t.pad;
                })) {
                return false;
            }
            const auto bound = nets.find(t.node);
            if (bound != nets.end()) return bound->second == net;
            if (const auto s = split.find(t.node); s != split.end()) return s->second.contains(net);
            if (is_canonical_ground_net(net) != ground_nodes.contains(t.node)) return false;
            // Two nodes of the example cannot be the same net.
            return std::none_of(nets.begin(), nets.end(), [&](const auto& kv) { return kv.second == net; });
        };
        const auto place = [&](const auto& self, std::size_t k) -> bool {
            if (k == row.terminals.size()) return true;
            for (const auto& [net, list] : pads) {
                if (!fits(row.terminals[k], net)) continue;
                taken.insert(net);
                out.nets.push_back(net);
                out.pads.push_back(list);
                if (self(self, k + 1)) return true;
                taken.erase(net);
                out.nets.pop_back();
                out.pads.pop_back();
            }
            return false;
        };
        if (!place(place, 0)) return {};
        return out;
    }

    void match_parts(const PlacerPart& ic, LayoutIcMatch& match) {
        const LayoutTemplate& t = *match.source;
        std::map<std::string, std::string>& nets = match.nets;
        std::set<std::string> ground_nodes;
        std::map<std::string, std::set<std::string>> split;  // a pin name with more than one net
        for (const LayoutTemplatePin& pin : t.pins) {
            if (pin.function == "ground") ground_nodes.insert(pin.name);
            if (pin.function == "no_connect") continue;
            for (const std::size_t i : pads_of(ic, t, pin.number)) {
                const std::string& net = ic.pins[i].net_name;
                if (net.empty()) continue;
                const auto [it, added] = nets.emplace(pin.name, net);
                if (added || it->second == net) continue;
                if (!split.contains(pin.name)) match.notes.push_back("the pads of " + pin.name + " are on more than one net");
                split[pin.name].insert({it->second, net});
            }
        }
        for (const auto& [node, all] : split) nets.erase(node);
        for (const LayoutTemplatePart& row : t.parts) {
            for (const LayoutTerminal& terminal : row.terminals) {
                if (is_canonical_ground_net(terminal.node)) ground_nodes.insert(terminal.node);
            }
        }

        std::vector<std::optional<Candidate>> chosen(t.parts.size());
        match.parts.resize(t.parts.size());
        for (std::size_t i = 0; i < t.parts.size(); ++i) {
            match.parts[i].id = t.parts[i].id;
            match.parts[i].role = t.parts[i].role;
        }
        const auto known = [&](const LayoutTerminal& terminal) { return nets.contains(terminal.node); };
        // A common return cannot identify a free rail. Defer that row until a signal
        // (for example SW through the inductor or FB through the divider) binds the rail.
        // A split pin already restricts the candidates to nets of the IC.
        const auto ground_only = [&](const LayoutTemplatePart& row) {
            const auto signal = [&](const LayoutTerminal& terminal) {
                return known(terminal) && !ground_nodes.contains(terminal.node) &&
                       !is_canonical_ground_net(nets.at(terminal.node));
            };
            const auto free_node = [&](const LayoutTerminal& terminal) {
                return !known(terminal) && !split.contains(terminal.node);
            };
            return std::none_of(row.terminals.begin(), row.terminals.end(), signal) &&
                   std::any_of(row.terminals.begin(), row.terminals.end(), free_node);
        };
        for (std::set<std::size_t> open = all_open(t); !open.empty();) {
            const auto key = [&](std::size_t i) {
                const auto& row = t.parts[i];
                const auto bound = std::count_if(row.terminals.begin(), row.terminals.end(), known);
                const bool complete = static_cast<std::size_t>(bound) == row.terminals.size();
                return std::tuple(!complete, ground_only(row), bound == 0, row.kind != "inductor", i);
            };
            const std::size_t i = *std::min_element(open.begin(), open.end(),
                                                    [&](std::size_t a, std::size_t b) { return key(a) < key(b); });
            open.erase(i);
            const LayoutTemplatePart& row = t.parts[i];
            if (std::none_of(row.terminals.begin(), row.terminals.end(), known)) {
                match.parts[i].reason = "no net of the board is known for this part";
                continue;
            }
            if (ground_only(row)) {
                match.parts[i].reason = "only ground is known for " + names(row, nets);
                continue;
            }
            std::vector<Candidate> found;
            for (const PlacerPart* p : order_) {
                if (p == &ic || used_.contains(p->ref) || kind_of(p->ref) != row.kind || refs_[p->ref] > 1) continue;
                const auto f = facts_.find(p->ref);
                if (f != facts_.end() && !f->second.fitted) continue;
                if (auto c = join(*p, row, nets, ground_nodes, split)) found.push_back(std::move(*c));
            }
            if (found.empty()) {
                match.parts[i].reason = "no fitted " + row.kind + " joins " + names(row, nets);
                continue;
            }
            // References can break a tie between parts on the same nets, never between rails.
            if (std::any_of(found.begin(), found.end(), [&](const Candidate& c) { return c.nets != found.front().nets; })) {
                match.parts[i].reason = "more than one set of nets joins " + names(row, nets);
                continue;
            }
            const auto rank = [&](const Candidate& c) {
                // Read positions only if they are the input of the user, not a result of the placer.
                const double d = ic.locked && c.part->locked ? std::round(norm(c.part->pos_um - ic.pos_um)) : 0.0;
                return std::tuple(c.part->sheet_name != ic.sheet_name, d, name_key(c.part->ref));
            };
            const auto best = std::min_element(found.begin(), found.end(), [&](const Candidate& a, const Candidate& b) {
                return rank(a) < rank(b);
            });
            match.parts[i].ref = best->part->ref;
            match.parts[i].alternatives = static_cast<int>(found.size()) - 1;
            used_.insert(best->part->ref);
            for (std::size_t k = 0; k < row.terminals.size(); ++k) nets.emplace(row.terminals[k].node, best->nets[k]);
            chosen[i] = std::move(*best);
        }
        const auto matched = std::count_if(chosen.begin(), chosen.end(), [](const auto& c) { return c.has_value(); });
        if (static_cast<std::size_t>(matched) < chosen.size()) {
            match.state = LayoutMatchState::Partial;
            match.reason = std::to_string(matched) + " of " + std::to_string(chosen.size()) + " parts of the example are on the board";
        }
        fit_frames(ic, match);
        add_targets(ic, match, chosen);
    }

    static std::set<std::size_t> all_open(const LayoutTemplate& t) {
        std::set<std::size_t> open;
        for (std::size_t i = 0; i < t.parts.size(); ++i) open.insert(i);
        return open;
    }

    static std::string names(const LayoutTemplatePart& row, const std::map<std::string, std::string>& nets) {
        std::string out;
        for (const LayoutTerminal& t : row.terminals) {
            const auto it = nets.find(t.node);
            out += (out.empty() ? "" : " and ") + t.node + (it == nets.end() ? "" : " (" + it->second + ")");
        }
        return out;
    }

    static void fit_frames(const PlacerPart& ic, LayoutIcMatch& match) {
        const LayoutTemplate& t = *match.source;
        std::vector<std::pair<Vec2, Vec2>> exact, figure;
        for (const LayoutTemplatePin& pin : t.pins) {
            const auto pads = pads_of(ic, t, pin.number);
            if (pads.size() != 1) continue;
            const Vec2 at = ic.pins[pads.front()].local_pos_um;
            if (pin.position_mm) exact.emplace_back(*pin.position_mm * 1000.0, at);
            if (pin.figure_xy) figure.emplace_back(*pin.figure_xy, at);
        }
        match.frame = fit_layout_frame(exact, true);
        match.figure_frame = fit_layout_frame(figure, false);
        if (!exact.empty() && !match.frame) {
            match.notes.push_back("the pads of the footprint do not agree with the pin positions of the template. "
                                  "The positions of the template are not used");
        }
        if (!figure.empty() && !match.figure_frame) {
            match.notes.push_back("the labels of the figure do not agree with the pads. The figure gives no direction");
        }
    }

    void add_targets(const PlacerPart& ic, const LayoutIcMatch& match, const std::vector<std::optional<Candidate>>& chosen) {
        const LayoutTemplate& t = *match.source;
        std::vector<std::pair<const PlacerPart*, const Candidate*>> before;  // the parts that are already in the group
        int rank = 0;
        // A part that joins no pin of the IC on one of its nets needs the part that does. Put it later.
        std::vector<std::size_t> order;
        for (const bool late : {false, true}) {
            for (std::size_t i = 0; i < chosen.size(); ++i) {
                if (chosen[i] && late == needs_other_part(ic, *chosen[i])) order.push_back(i);
            }
        }
        for (const std::size_t i : order) {
            const LayoutTemplatePart& row = t.parts[i];
            const Candidate& c = *chosen[i];
            LayoutTarget target;
            target.part_ref = c.part->ref;
            target.ic_ref = ic.ref;
            target.part_id = row.id;
            target.rank = rank++;
            target.opposite_side = row.opposite_side;
            if (row.max_distance_mm) target.limit_um = *row.max_distance_mm * 1000.0;
            for (std::size_t k = 0; k < row.terminals.size(); ++k) {
                const std::string& net = c.nets[k];
                LayoutPull pull;
                pull.net = net;
                pull.pad = c.pads[k].front();
                std::vector<int> any, near;
                for (std::size_t p = 0; p < ic.pins.size(); ++p) {
                    if (ic.pins[p].net_name != net) continue;
                    any.push_back(static_cast<int>(p));
                    if (std::find(row.near_pins.begin(), row.near_pins.end(), ic.pins[p].name) != row.near_pins.end()) {
                        near.push_back(static_cast<int>(p));
                    }
                }
                pull.anchor_pads = near.empty() ? any : near;
                pull.anchor_ref = ic.ref;
                for (const auto& [part, other] : before) {
                    if (!pull.anchor_pads.empty()) break;
                    for (std::size_t m = 0; m < other->nets.size(); ++m) {
                        if (other->nets[m] != net) continue;
                        pull.anchor_ref = part->ref;
                        pull.anchor_pads = other->pads[m];
                    }
                }
                if (!pull.anchor_pads.empty()) target.pulls.push_back(std::move(pull));
            }
            if (row.position_mm && match.frame) {
                target.exact = true;
                target.offset_um = match.frame->apply(*row.position_mm * 1000.0);
                if (row.angle_deg) target.angle_deg = *row.angle_deg + match.frame->turn_deg;
                target.first_pad = c.pads.front().front();
                target.second_pad = c.pads.back().front();
            } else if (row.figure_xy && match.figure_frame) {
                const Vec2 d = match.figure_frame->apply(*row.figure_xy) - pads_center(ic);
                if (norm(d) > 1.0) target.direction = d * (1.0 / norm(d));
            }
            before.emplace_back(c.part, &c);
            if (!target.exact && target.pulls.empty()) continue;
            plan_.targets.push_back(std::move(target));
        }
    }

    static bool needs_other_part(const PlacerPart& ic, const Candidate& c) {
        return std::any_of(c.nets.begin(), c.nets.end(), [&](const std::string& net) {
            return std::none_of(ic.pins.begin(), ic.pins.end(), [&](const PlacerPin& p) { return p.net_name == net; });
        }) && kind_of(c.part->ref) != "inductor";
    }

    std::map<std::string, LayoutPartFacts> facts_;
    std::vector<const PlacerPart*> order_;
    std::map<std::string, int> refs_;
    std::set<std::string> used_;
    LayoutPlan plan_;
};

}  // namespace

std::vector<LayoutPartFacts> layout_part_facts(const KiCadPcb& pcb, const PlacementBoard& placement) {
    std::map<std::string, const KiCadFootprint*> footprints;
    for (const KiCadFootprint& f : pcb.footprints) footprints.emplace(f.reference, &f);
    std::vector<LayoutPartFacts> out;
    for (const PlacementPart& part : placement.parts) {
        LayoutPartFacts row;
        row.ref = part.reference;
        row.mpn = part.mpn;
        row.value = part.value;
        if (const auto it = footprints.find(part.reference); it != footprints.end()) {
            row.fitted = !it->second->dnp;
            for (const KiCadPad& pad : it->second->pads) {
                if (!pad.pin_function.empty()) row.pin_functions.emplace(pad.pad_number, pad.pin_function);
            }
        }
        out.push_back(std::move(row));
    }
    return out;
}

bool layout_part_number_matches(std::string_view mpn, std::string_view text) {
    const std::string full = upper(mpn), part = upper(text);
    if (part.empty() || full.rfind(part, 0) != 0) return false;
    if (part.size() == full.size()) return true;
    return part.size() >= 5 && std::any_of(part.begin(), part.end(), digit) &&
           !(digit(part.back()) && digit(full[part.size()]));
}

LayoutPlan build_layout_plan(const PlacerBoard& board, const std::vector<LayoutPartFacts>& facts,
                             const std::vector<LayoutTemplate>& templates) {
    return Matcher(board, facts).run(templates);
}

}  // namespace kr
