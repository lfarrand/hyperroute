// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/decoupling_placement.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include "kr/decoupling_names.hpp"

namespace kr {
namespace {

// The full weights of the inferred rule lost connections on five of the eight KiCad demo boards.
// With a scale of 0.25, one capacitor of the USB-C test board was not inside its limit.
// See bench/sweeps/2026-12-23_item328-decoupling-placement/ for the results with a scale of 0.5.
constexpr double kPullScale = 0.5;
constexpr const char* kNotFitted = "the capacitor is not fitted";

// Put C2 before C10 and pin 3 before pin 12.
std::pair<std::size_t, std::string> name_key(const std::string& name) { return {name.size(), name}; }

struct Pin {
    SupplyPinFact fact;
    const PlacerPart* ic = nullptr;
    int small = 0;  // the number of small capacitors at this pin
    int bulk = 0;
};

struct Capacitor {
    DecouplingCapacitorFact fact;
    const PlacerPart* part = nullptr;
    std::string source = "inferred";
    std::vector<std::size_t> pins;  // the pins that this capacitor can serve
    std::optional<double> limit_um;
};

double pad_distance(const PlacerPart& a, const std::string& net_a, const PlacerPart& b,
                    const std::string& pin_b, const std::string& net_b) {
    double best = std::numeric_limits<double>::infinity();
    for (const PlacerPin& pa : a.pins) {
        if (pa.net_name != net_a) continue;
        for (const PlacerPin& pb : b.pins) {
            if (pb.name != pin_b || pb.net_name != net_b) continue;
            best = std::min(best, norm(placer_part_pin_world(a, pa) - placer_part_pin_world(b, pb)));
        }
    }
    return best;
}

class Assignment {
public:
    Assignment(const PlacerBoard& board, const DecouplingFacts& facts, double escape_um)
        : escape_um_(escape_um),
          ids_(resolve_placer_identities(board)),
          unfitted_(facts.unfitted_parts.begin(), facts.unfitted_parts.end()) {
        for (std::size_t i = 0; i < board.parts.size(); ++i) {
            const auto& part = board.parts[i];
            if (!ids_.parts[i].shared_or_empty_ref) {
                parts_.emplace(part.ref, &part);
            }
            if (!part.uuid.empty() && ids_.uuid_to_indices.at(part.uuid).size() == 1) {
                parts_.emplace(part.uuid, &part);
            }
        }
        for (const SupplyPinFact& fact : facts.supply_pins) {
            if (const auto it = parts_.find(fact.ic_ref); it != parts_.end()) pins_.push_back({fact, it->second});
        }
        std::sort(pins_.begin(), pins_.end(), [](const Pin& a, const Pin& b) {
            return std::pair(name_key(a.fact.ic_ref), name_key(a.fact.pin)) <
                   std::pair(name_key(b.fact.ic_ref), name_key(b.fact.pin));
        });
        for (const DecouplingCapacitorFact& fact : facts.capacitors) {
            facts_.emplace(fact.ref, fact);
            ground_nets_.insert(fact.ground_net);
        }
    }

    DecouplingPlan run(const FloorplanSpec& user, const std::vector<DecouplingLoopSpec>& loops) {
        plan_.enabled = true;
        read_user_rules(user, loops);
        std::vector<Capacitor> fixed, small, bulk;
        for (const auto& [ref, fact] : facts_) {
            const auto part = parts_.find(ref);
            if (part == parts_.end() || done_.contains(ref)) continue;
            if (unfitted_.contains(ref)) {
                skip(ref, kNotFitted);
                continue;
            }
            Capacitor cap{fact, part->second, "inferred", {}, {}};
            for (std::size_t i = 0; i < pins_.size(); ++i) {
                if (pins_[i].fact.net == fact.supply_net) cap.pins.push_back(i);
            }
            if (cap.pins.empty()) {
                skip(ref, "no IC has a supply pin on net " + fact.supply_net);
            } else if (cap.part->locked) {
                fixed.push_back(std::move(cap));
            } else {
                (fact.bulk ? bulk : small).push_back(std::move(cap));
            }
        }
        for (const Capacitor& cap : fixed) serve_nearest(cap);

        // The smallest value goes first. An unknown value goes last.
        const auto by_value = [](const Capacitor& a, const Capacitor& b) {
            const auto key = [](const Capacitor& c) {
                return std::pair(c.fact.value_uf.value_or(std::numeric_limits<double>::infinity()),
                                 name_key(c.fact.ref));
            };
            return key(a) < key(b);
        };
        std::sort(small.begin(), small.end(), by_value);
        std::sort(bulk.begin(), bulk.end(), by_value);
        // First the free pins on the same sheet, then the other free pins, then a second round.
        for (const bool same_sheet : {true, false}) {
            std::erase_if(small, [&](const Capacitor& cap) {
                std::vector<std::size_t> free;
                for (std::size_t i : cap.pins) {
                    if (pins_[i].small == 0 && (!same_sheet || on_sheet(cap, pins_[i]))) free.push_back(i);
                }
                if (free.empty()) return false;
                add_rule(cap, best_pin(cap, free));
                return true;
            });
        }
        for (const Capacitor& cap : small) add_rule(cap, best_pin(cap, cap.pins));
        for (const Capacitor& cap : bulk) add_rule(cap, best_pin(cap, cap.pins));

        for (const Pin& pin : pins_) {
            if (pin.small + pin.bulk == 0) {
                plan_.pins_without_capacitor.push_back({pin.fact.ic_ref, pin.fact.pin, pin.fact.net});
            }
        }
        return std::move(plan_);
    }

private:
    void skip(const std::string& ref, std::string reason) {
        plan_.skipped.push_back({ref, std::move(reason)});
        done_.insert(ref);
    }

    static bool on_sheet(const Capacitor& cap, const Pin& pin) {
        return cap.part->sheet_name == pin.ic->sheet_name;
    }

    // A capacitor on a bias or reference pin does not serve the supply pins of that IC.
    // Keep the load and spacing of supply capacitors independent of those local references.
    static bool same_group(const Pin& a, const Pin& b) {
        return a.ic == b.ic && a.fact.reference == b.fact.reference;
    }

    int ic_load(const Pin& pin, bool bulk) const {
        int load = 0;
        for (const Pin& other : pins_) {
            if (same_group(pin, other)) load += bulk ? other.bulk : other.small;
        }
        return load;
    }

    // The distance to the nearest pin of the same IC that has a capacitor, in micrometers.
    double spread(const Pin& pin) const {
        double best = std::numeric_limits<double>::infinity();
        for (const Pin& other : pins_) {
            if (!same_group(pin, other) || &other == &pin || other.small + other.bulk == 0) continue;
            for (const PlacerPin& a : pin.ic->pins) {
                if (a.name != pin.fact.pin) continue;
                for (const PlacerPin& b : pin.ic->pins) {
                    if (b.name == other.fact.pin) best = std::min(best, norm(a.local_pos_um - b.local_pos_um));
                }
            }
        }
        return std::isfinite(best) ? std::round(best) : best;
    }

    std::size_t best_pin(const Capacitor& cap, const std::vector<std::size_t>& candidates) const {
        const bool bulk = cap.fact.bulk;
        const auto key = [&](std::size_t i) {
            const Pin& pin = pins_[i];
            // The pins are in name order, so the index is the last tie-break.
            return std::tuple(bulk && pin.fact.ic_ref != cap.fact.target_ic_ref, !on_sheet(cap, pin),
                              bulk ? pin.bulk : pin.small, bulk && pin.small > 0, ic_load(pin, bulk),
                              -spread(pin), i);
        };
        return *std::min_element(candidates.begin(), candidates.end(),
                                 [&](std::size_t a, std::size_t b) { return key(a) < key(b); });
    }

    void add_rule(const Capacitor& cap, std::size_t pin_index) {
        Pin& pin = pins_[pin_index];
        const DecouplingStrength pull = decoupling_strength(cap.fact.bulk, pin.fact.fine_ic);
        DecouplingRule rule;
        rule.cap_ref = cap.fact.ref;
        rule.ic_ref = pin.fact.ic_ref;
        rule.pin = pin.fact.pin;
        rule.supply_net = pin.fact.net;
        rule.ground_net = cap.fact.ground_net;
        rule.source = cap.source;
        rule.bulk = cap.fact.bulk;
        rule.rank = cap.fact.bulk ? pin.bulk : pin.small;
        rule.limit_um = cap.limit_um.value_or(1000.0 * pull.max_distance_mm);
        rule.escape_um = pin.fact.fine_pitch ? escape_um_ : 0.0;
        // A fixed capacitor does not pull. The rule only reports its distance.
        if (!cap.part->locked) rule.weight = kPullScale * pull.weight / (rule.rank + 1);

        // A fixed capacitor outside its limit does not serve the pin.
        if (!cap.part->locked || !pin.ic->locked ||
            pad_distance(*cap.part, rule.supply_net, *pin.ic, rule.pin, rule.supply_net) <= rule.limit_um) {
            ++(cap.fact.bulk ? pin.bulk : pin.small);
        }
        done_.insert(rule.cap_ref);
        plan_.rules.push_back(std::move(rule));
    }

    void serve_nearest(const Capacitor& cap) {
        std::optional<std::pair<double, std::size_t>> best;
        for (std::size_t i : cap.pins) {
            if (!pins_[i].ic->locked) continue;
            const double d = std::round(pad_distance(*cap.part, pins_[i].fact.net, *pins_[i].ic,
                                                     pins_[i].fact.pin, pins_[i].fact.net));
            if (!best || std::pair(d, i) < *best) best = {d, i};
        }
        if (best) {
            add_rule(cap, best->second);
        } else {
            skip(cap.fact.ref, "the capacitor is fixed and each IC on net " + cap.fact.supply_net + " can move");
        }
    }

    // True if a user rule means this pin. The check of `max_distance_mm` in the floorplan report
    // (evaluate_part_floorplan_rules) also accepts a net name and ignores the letter case.
    static bool names_pin(const std::string& wanted, const std::string& pin, const std::string& net) {
        const auto same = [&](const std::string& name) {
            return std::equal(wanted.begin(), wanted.end(), name.begin(), name.end(), [](unsigned char a, unsigned char b) {
                return std::tolower(a) == std::tolower(b);
            });
        };
        return wanted.empty() || same(pin) || same(net);
    }

    // Find the pins of the IC that a user rule means and that are on one of the nets.
    std::vector<std::size_t> named_pins(const PlacerPart& ic, const std::string& pin,
                                        const std::set<std::string>& nets) {
        std::vector<std::size_t> found;
        for (std::size_t i = 0; i < pins_.size(); ++i) {
            const SupplyPinFact& fact = pins_[i].fact;
            if (pins_[i].ic == &ic && nets.contains(fact.net) && names_pin(pin, fact.pin, fact.net)) found.push_back(i);
        }
        if (!found.empty()) return found;
        // The user can also name a pin that the inference does not know.
        for (const PlacerPin& p : ic.pins) {
            if (!nets.contains(p.net_name) || !names_pin(pin, p.name, p.net_name)) continue;
            SupplyPinFact fact{ic.ref, p.name, p.net_name, false, false};
            for (const Pin& known : pins_) {
                if (known.ic != &ic) continue;
                fact.fine_ic = known.fact.fine_ic;
                fact.fine_pitch = known.fact.fine_pitch;
            }
            found.push_back(pins_.size());
            pins_.push_back({std::move(fact), &ic});
            break;
        }
        return found;
    }

    void add_user_rule(const std::string& cap_ref, const std::string& ic_ref, const std::string& pin,
                       const std::string& cap_pad, double max_distance_mm, const char* source) {
        const auto part = parts_.find(cap_ref);
        const auto known = facts_.find(cap_ref);
        if (part == parts_.end() || done_.contains(cap_ref)) return;
        if (known == facts_.end() && !is_capacitor_reference(cap_ref)) return;
        if (unfitted_.contains(cap_ref)) {
            skip(cap_ref, kNotFitted);
            return;
        }
        const auto reject = [&](const std::string& why) {
            skip(cap_ref, "the user rule names " + ic_ref + (pin.empty() ? "" : ":" + pin) + ", but " + why);
        };
        // An IC that is not fitted is permitted here. Its pads stay on the board, and a different
        // assembly variant can use it.
        const auto ic = parts_.find(ic_ref);
        if (ic == parts_.end()) return reject("this part is not on the board");

        std::set<std::string> nets;
        for (const PlacerPin& p : part->second->pins) {
            if (!p.net_name.empty()) nets.insert(p.net_name);
        }
        if (nets.size() < 2) return reject("the capacitor has fewer than two nets");
        const auto is_ground = [&](const std::string& net) {
            if (known != facts_.end()) return net == known->second.ground_net;
            return ground_nets_.contains(net) || is_canonical_ground_net(net);
        };
        std::set<std::string> joined;  // the nets that join the capacitor to a pin that the rule means
        for (const PlacerPin& p : ic->second->pins) {
            if (nets.contains(p.net_name) && names_pin(pin, p.name, p.net_name)) joined.insert(p.net_name);
        }
        if (joined.empty()) return reject("no net joins it to the capacitor");
        std::erase_if(joined, is_ground);
        if (joined.empty()) return reject("only a ground net joins it to the capacitor");
        for (const PlacerPin& p : part->second->pins) {
            if (cap_pad.empty() || p.name != cap_pad) continue;
            if (!joined.contains(p.net_name)) return reject("pad " + cap_pad + " of the capacitor has a different net");
            joined = {p.net_name};
        }
        if (pin.empty() && joined.size() > 1) {
            return reject("more than one net joins it to the capacitor. Add attach_to_pin to the rule");
        }

        Capacitor cap;
        if (known != facts_.end()) cap.fact = known->second;
        cap.fact.ref = cap_ref;
        cap.part = part->second;
        cap.source = source;
        if (max_distance_mm > 0.0) cap.limit_um = 1000.0 * max_distance_mm;
        const std::size_t chosen = best_pin(cap, named_pins(*ic->second, pin, joined));
        nets.erase(pins_[chosen].fact.net);
        // A capacitor with three nets or more can have no clear ground net. The rule then has none.
        const auto ground = nets.size() == 1 ? nets.begin() : std::find_if(nets.begin(), nets.end(), is_ground);
        cap.fact.ground_net = ground == nets.end() ? "" : *ground;
        add_rule(cap, chosen);
    }

    void read_user_rules(const FloorplanSpec& user, const std::vector<DecouplingLoopSpec>& loops) {
        for (const FloorplanPartRule& rule : user.part_rules) {
            if (rule.attach_to_part.empty()) continue;
            add_user_rule(rule.ref, rule.attach_to_part, rule.attach_to_pin, "", rule.max_distance_mm, "part_rule");
        }
        for (const DecouplingLoopSpec& loop : loops) {
            std::string cap, cap_pad, ic, pin;
            if (!split_pad_spec(loop.cap_supply_pad, cap, cap_pad) || !split_pad_spec(loop.ic_supply_pin, ic, pin)) {
                continue;  // parse_decoupling_loops_json() reports this error.
            }
            // `max_loop_mm` is the length of a routed loop. It is not a limit for this distance.
            add_user_rule(cap, ic, pin, cap_pad, 0.0, "bypass_loop");
        }
    }

    double escape_um_;
    PlacerIdentityTable ids_;
    std::set<std::string> unfitted_;
    std::set<std::string> ground_nets_;
    std::map<std::string, const PlacerPart*> parts_;
    std::map<std::string, DecouplingCapacitorFact> facts_;
    std::vector<Pin> pins_;
    std::set<std::string> done_;
    DecouplingPlan plan_;
};

}  // namespace

DecouplingPlan assign_decoupling_capacitors(const PlacerBoard& board, const DecouplingFacts& facts,
                                            const FloorplanSpec& user,
                                            const std::vector<DecouplingLoopSpec>& loops,
                                            double escape_um) {
    return Assignment(board, facts, escape_um).run(user, loops);
}

}  // namespace kr
