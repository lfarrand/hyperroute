// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_rule_lens.hpp"

#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <locale>
#include <sstream>

#ifndef _WIN32
#include <cerrno>
#include <cstdlib>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace kr {
namespace {
using namespace dru_author;
using K = GuiPcbKind;

void check(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

const KiCadSegment& track(const KiCadPcb& b, const GuiPcbObject& o) {
    if (o.kind == K::Arc) return b.arcs.at(o.index);
    return b.segments.at(o.index);
}

KiCadDesignRules project(const GuiDesign& d, std::string stem) {
    auto rules = d.project ? parse_kicad_project_rules(*d.project) : KiCadDesignRules{};
    rules.source_stem = std::move(stem);
    return rules;
}

ClearanceQuery query(const GuiPcb& pcb, const GuiPcbObject& o, const DruRuleEngine& engine) {
    ClearanceQuery q;
    const auto& b = pcb.board();
    q.single_net = true;
    for (auto l : o.layers) {
        const int i = engine.layer_index(pcb.layers().at(l));
        if (i < 0 || i >= 64) continue;
        q.layer_mask_a |= std::uint64_t{1} << i;
        if (q.layer_idx < 0 || l == pcb.active()) q.layer_idx = i;
    }
    if (o.kind == K::Pad) {
        const auto& pad = b.footprints.at(o.index).pads.at(o.pad);
        q.type_a = DruItemType::Pad;
        q.point_um = pad.position_um;
        q.net_a = engine.net_index(pad.net_name);
        q.pad_uuid_a = pad.uuid;
        q.footprint_ref_a = pad.footprint_ref;
    } else if (o.kind == K::Via) {
        const auto& via = b.vias.at(o.index);
        q.type_a = DruItemType::Via;
        q.point_um = via.position_um;
        q.net_a = engine.net_index(via.net_name);
    } else if (o.kind == K::Zone) {
        q.type_a = DruItemType::Zone;
        q.net_a = engine.net_index(b.zones.at(o.index).net_name);
    } else {
        q.net_a = engine.net_index(track(b, o).net_name);
        q.segment_um = {o.shape.a, o.shape.b};
    }
    return q;
}

void describe(std::ostream& out, const RuleExplanation& trace) {
    out << trace.constraint << " " << trace.effective.effective_um << " um from "
        << rule_source_kind_name(trace.effective.source_kind) << " " << trace.effective.source_name;
    for (const auto& c : trace.candidates) {
        if (c.status != "winner" && c.status != "overridden") continue;
        out << "\n" << c.status << " " << c.name << " priority " << c.priority << " order " << c.source_order;
        if (!c.source_file.empty()) out << " at " << c.source_file << ":" << c.line;
        if (!c.layer.empty()) out << " on " << c.layer;
        if (!c.condition.empty()) out << " when " << c.condition;
        if (c.min_um) out << " min " << *c.min_um << " um";
        if (c.opt_um) out << " opt " << *c.opt_um << " um";
        if (c.max_um) out << " max " << *c.max_um << " um";
    }
    if (trace.effective.conflict) out << " Conflict " << trace.effective.conflict_reason;
}

// Only a parallel conductor with positive overlap can supply an edge gap.
Context physics(const KiCadPcb& b, const KiCadSegment& t, const std::string& mate,
                std::optional<double> load) {
    Context c;
    const auto& stack = b.stackup;
    if (!stack.has_stackup) return c;
    c.current_a = load;
    c.width_mm = t.width_um / 1000;
    if (const auto* copper = stack.find_copper(t.layer)) c.thickness_um = copper->thickness_um.value_or(0);
    auto [above, below] = stack.adjacent_copper_layers(t.layer);
    const auto& ref = t.layer == "F.Cu" ? below : above;
    const auto plies = stack.dielectrics_between(t.layer, ref);
    if (plies.size() == 1) {
        c.dielectric_mm = plies[0]->thickness_um.value_or(0) / 1000;
        c.epsilon_r = plies[0]->epsilon_r.value_or(0);
    }
    const auto a = t.start_um, z = t.end_um, v = z - a;
    if (!mate.empty()) {
        for (const auto& u : b.segments) {
            if (u.net_name != mate || u.layer != t.layer || u.width_um != t.width_um ||
                cross(v, u.end_um - u.start_um) != 0)
                continue;
            const auto p = dot(v, u.start_um - a), q = dot(v, u.end_um - a);
            if (std::max(p, q) <= 0 || std::min(p, q) >= dot(v, v)) continue;
            const auto gap = (dist_segment_segment(a, z, u.start_um, u.end_um) - t.width_um) / 1000;
            if (gap > 0 && (!c.gap_mm || gap < c.gap_mm)) c.gap_mm = gap;
        }
    }
    // Check the full centre line against actual fill. A zone outline is not copper.
    for (const auto& zone : b.zones) {
        if (zone.net_name != "GND" && zone.net_name != "/GND") continue;
        for (const auto& fill : zone.filled_polygons) {
            const auto& ring = fill.pts_um;
            if (fill.layer != ref || fill.is_island || ring.size() < 3) continue;
            bool inside = point_in_polygon(a, ring);
            for (std::size_t i = 0; i < ring.size(); ++i)
                if (segments_intersect(a, z, ring[i], ring[(i + 1) % ring.size()])) {
                    inside = false;
                    c.crosses_split = true;
                    break;
                }
            if (inside) {
                c.reference_coverage = 1;
                c.crosses_split = false;
                return c;
            }
            c.reference_coverage = 0;
        }
    }
    return c;
}
} // namespace

std::string_view rule_object_id(const KiCadPcb& b, const GuiPcbObject& o) {
    if (o.kind == K::Via) return b.vias.at(o.index).uuid;
    if (o.kind == K::Pad) return b.footprints.at(o.index).pads.at(o.pad).uuid;
    if (o.kind == K::Zone) return b.zones.at(o.index).uuid;
    if (o.kind == K::Segment || o.kind == K::Arc) return track(b, o).uuid;
    return {};
}

GuiRuleLens::GuiRuleLens(const GuiSnapshot& s, const KiCadPcb& b, ai_copilot::Board context, std::string stem)
    : board_(&b), context_(std::move(context)), revision_(s.revision) {
    const auto& d = *s.design;
    check(context_ && b.raw_text == d.board && context_->board_sha256 == input_sha256(d.board) &&
              context_->rules == input_sha256(d.project.value_or("")) + input_sha256(d.rules.value_or("")),
          "The board prefix is out of date.");
    prefix_ = ai_copilot::pack_context(*context_, {});
    DruEngineConfig config;
    config.raw_dru_text = d.rules.value_or("");
    engine_ = DruRuleEngine::compile(b, project(d, std::move(stem)), config);
    for (const auto& pair : discover_diff_pairs_by_name(b)) {
        mates_[pair.net_p] = pair.net_n;
        mates_[pair.net_n] = pair.net_p;
    }
}

std::string GuiRuleLens::explain(const GuiPcb& pcb, const GuiPcbObject& o, const GuiPcbObject* peer,
                                 std::optional<double> load) const {
    if (&pcb.board() != board_ || revision_ != pcb.revision() || !engine_.ok())
        return "Rules unassessed. Check the revision and rules.";
    if (o.kind == K::Part || o.kind == K::Edge) return {};
    const auto& b = pcb.board();
    auto q = query(pcb, o, engine_);
    if (q.layer_idx < 0) return {};
    if (peer && peer->kind != K::Part && peer->kind != K::Edge && peer != &o) {
        auto other = query(pcb, *peer, engine_);
        const auto shared = q.layer_mask_a & other.layer_mask_a;
        if (!shared) return "Clearance unassessed. No common copper layer.";
        if (!(shared & (std::uint64_t{1} << q.layer_idx))) q.layer_idx = std::countr_zero(shared);
        q.single_net = false;
        q.net_b = other.net_a;
        q.type_b = other.type_a;
        q.layer_mask_b = other.layer_mask_a;
        q.point_b_um = other.point_um;
        q.segment_b_um = other.segment_um;
        q.pad_uuid_b = other.pad_uuid_a;
        q.footprint_ref_b = other.footprint_ref_a;
    }
    Context c;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << engine_.layer_name(q.layer_idx) << " ";
    if (q.type_a == DruItemType::Track) {
        describe(out,
                 engine_.explain_rule(WidthQuery{q.net_a, q.layer_idx, q.type_a, q.point_um, q.segment_um}));
        out << "\n";
        const auto& t = track(b, o);
        auto mate = mates_.find(t.net_name);
        if (o.kind == K::Segment) c = physics(b, t, mate == mates_.end() ? "" : mate->second, load);
    }
    if (q.type_a == DruItemType::Via) {
        const auto& via = b.vias.at(o.index);
        describe(out, engine_.explain_via_diameter(q.net_a, engine_.layer_index(via.start_layer),
                                                   engine_.layer_index(via.end_layer), via.position_um));
        out << "\n";
        const auto ban = engine_.query_disallow(q.type_a, q.net_a, q.layer_idx, q.point_um, {}, {},
                                                q.layer_mask_a, via.via_type);
        if (ban.disallowed) out << "Disallowed by " << ban.rule_name << "\n";
    }
    describe(out, engine_.explain_rule(q));
    Explanation e;
    e.text = out.str();
    append_physics(e, {std::string(rule_object_id(b, o)), {}, engine_.layer_name(q.layer_idx)}, c);
    return e.text;
}

#ifndef _WIN32
namespace {
namespace fs = std::filesystem;
using Names = dru_author::Names;

// Build the scope from the same bytes as the disposable project. Never accept a
// caller's object list or use known violations as a list of matching objects.
dru_author::Board inventory(const KiCadPcb& b, const KiCadDesignRules& rules) {
    dru_author::Board out;
    for (const auto& l : b.copper_layer_names())
        out.layers.insert(l);
    for (const auto& n : b.nets) {
        if (n.name.empty()) continue;
        auto classes = rules.net_classes_for_net(n.name);
        if (classes.empty()) classes.push_back("Default");
        out.nets[n.name].classes.insert(classes.begin(), classes.end());
    }
    for (const auto& pair : discover_diff_pairs_by_name(b))
        for (const auto& net : {pair.net_p, pair.net_n})
            out.nets.at(net).diff_pair = pair.name;
    Names ids;
    auto add = [&](const auto& item, dru_author::Kind kind, const std::vector<std::string>& layers,
                   const Names& courts = {}) {
        check(!item.uuid.empty() && ids.insert(item.uuid).second, "Save unique copper UUIDs in KiCad first.");
        for (const auto& l : layers)
            if (out.layers.contains(l)) out.objects.push_back({item.uuid, item.net_name, l, kind, courts});
    };
    for (const auto& t : b.segments)
        add(t, Kind::Track, {t.layer});
    for (const auto& t : b.arcs)
        add(t, Kind::Track, {t.layer});
    for (const auto& z : b.zones)
        if (!z.is_keepout) add(z, Kind::Zone, z.layers);
    for (const auto& fp : b.footprints) {
        for (const auto& pad : fp.pads)
            if (!pad.copper_layers.empty()) add(pad, Kind::Pad, pad.copper_layers);
        out.courtyards.insert(fp.reference);
    }
    for (const auto& v : b.vias) {
        Names courts;
        for (const auto& fp : b.footprints) {
            const auto p = rotate(v.position_um - fp.position_um, fp.rotation_deg);
            for (const auto* rect : b.root.items.at(fp.top_level_index).find_all("fp_rect")) {
                auto layer = rect->find("layer"), a = rect->find("start"), z = rect->find("end");
                if (!a || !z || !layer || !layer->atom_at(1).ends_with(".CrtYd")) continue;
                Box box;
                for (auto corner : {a, z})
                    box.add(Vec2{1000 * corner->number_at(1), 1000 * corner->number_at(2)});
                if (box.contains(p)) courts.insert(fp.reference);
            }
        }
        add(v, Kind::Via, v.span_layers, courts);
    }
    return out;
}

struct Finding {
    std::string type, description, severity;
    Names ids;
    auto operator<=>(const Finding&) const = default;
};
using Findings = std::multiset<Finding>;

struct Trial {
    fs::path dir;
    ~Trial() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }

    void write(const char* extension, const std::string& data) const {
        std::ofstream file(dir / extension, std::ios::binary);
        file << data;
        file.close();
        check(file.good(), "Cannot write the disposable project.");
    }

    Findings run(const std::string& rules, const Names& required) const {
        write("test.kicad_dru", rules);
        auto report = dir / "report.json";
        fs::remove(report);
        std::string args[] = {
            "kicad-cli", "pcb",  "drc", "--all-track-errors", "--severity-all",
            "--format",  "json", "-o",  report.string(),      (dir / "test.kicad_pcb").string()};
        std::vector<char*> argv;
        for (auto& arg : args)
            argv.push_back(arg.data());
        argv.push_back(nullptr);
        pid_t pid;
        check(posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) == 0,
              "Install KiCad CLI 10.0.9.");
        int status = 0;
        pid_t done;
        do {
            done = waitpid(pid, &status, 0);
        } while (done < 0 && errno == EINTR);
        check(done == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "KiCad DRC failed.");
        std::ifstream file(report);
        std::ostringstream bytes;
        bytes << file.rdbuf();
        detail::JsonValue root;
        std::string error;
        check(detail::StrictJsonParser(bytes.str()).parse(root, error), "Invalid KiCad DRC report.");
        using rule_json::text;
        auto rows = [](const auto& obj, const char* key) -> const auto& {
            return rule_json::get(obj, key, rule_json::Kind::Array).arr_val;
        };
        check(text(root, "kicad_version") == "10.0.9", "Use KiCad CLI 10.0.9.");
        for (const auto& ignored : rows(root, "ignored_checks"))
            check(!required.contains(text(ignored, "key")), "Enable all checks for the proposed rules.");
        Findings result;
        for (auto group : {"violations", "unconnected_items", "schematic_parity"}) {
            for (const auto& row : rows(root, group)) {
                Finding f{text(row, "type"), text(row, "description"), text(row, "severity"), {}};
                for (const auto& item : rows(row, "items"))
                    f.ids.insert(text(item, "uuid"));
                result.insert(std::move(f));
            }
        }
        return result;
    }
};

// KiCad can return success after it discards an invalid deck. Append a witness
// to a separate copy. Force even passing objects to report their UUIDs.
std::string witness(const DruRule& rule) {
    auto condition = rule.condition;
    const auto& kind = rule.constraints.front().kind;
    if (kind == "clearance" || kind == "creepage") {
        // English pair requests contain exactly two literal net selectors.
        const auto split = condition.find(" && B.NetName");
        check(split != std::string::npos, "Cannot prove both net selectors.");
        condition.replace(split, 5, " || A");
    }
    std::string probe = "\n(rule \"KR826 scope\"";
    if (!condition.empty()) probe += " (condition \"" + condition + "\")";
    if (!rule.layer_filter.empty())
        probe +=
            " (layer " + (rule.layer_filter == "outer" ? "outer" : "\"" + rule.layer_filter + "\"") + ")";
    const std::string items = kind == "track_width" ? "track"
                              : kind == "disallow"  ? "via"
                                                    : "track via pad zone";
    return probe + " (constraint disallow " + items + "))\n";
}
} // namespace
#endif

GuiRulePreview GuiRulePreview::verify(const GuiSnapshot& snapshot, std::string_view prompt) {
#ifndef _WIN32
    GuiRulePreview preview(snapshot);
    const auto& d = *snapshot.design;
    const auto b = read_kicad_pcb(d.board, UnknownBoardToken::Preserve);
    const auto board = inventory(b, project(d, "test"));
    const auto draft = scope_english(board, prompt);
    if (draft.status != AuthorStatus::PendingDrc) throw std::invalid_argument(draft.questions.at(0));
    auto& scope = preview.impact_ = draft.preview;
    const auto expected = parse_dru_rules(draft.dru);
    const auto prior = d.rules.value_or("(version 1)\n");
    // Preserve the user's original deck. Reject syntax outside the supported subset.
    check(!prior.empty(), "A rule file must start with (version 1).");
    preview.rules_ = prior + "\n" + draft.dru.substr(std::string_view("(version 1)\n").size());
    Inspector combined(board, {}, preview.rules_);
    std::vector<std::string> diagnostics;
    Names names;
    for (const auto& r : parse_dru_rules(preview.rules_, &diagnostics, &diagnostics))
        check(r.name != "KR826 scope" && names.insert(r.name).second, "Duplicate rule name.");
    check(diagnostics.empty(), "The native parser rejected the complete rule file.");
    auto temp = (fs::temp_directory_path() / "kr-826-XXXXXX").string();
    check(mkdtemp(temp.data()) != nullptr, "Cannot create a private directory.");
    Trial trial{temp};
    trial.write("test.kicad_pcb", d.board);
    trial.write("test.kicad_pro", d.project.value_or("{}"));
    Names required{"items_not_allowed"};
    for (const auto& rule : expected) {
        const auto& kind = rule.constraints.at(0).kind;
        if (kind == "edge_clearance")
            required.insert("copper_edge_clearance");
        else if (kind == "diff_pair_gap")
            required.insert("diff_pair_gap_out_of_range");
        else if (kind == "diff_pair_uncoupled")
            required.insert("diff_pair_uncoupled_length_too_long");
        else
            required.insert(kind);
        check(rule.condition == expected.front().condition &&
                  rule.layer_filter == expected.front().layer_filter,
              "Check each scope separately.");
    }
    auto before = trial.run(prior, required);
    const auto after = trial.run(preview.rules_, required);
    const auto probe = trial.run(preview.rules_ + witness(expected.at(0)), required);
    Names matched, ids;
    for (const auto& f : probe)
        if (f.type == "items_not_allowed" && f.description.find("'KR826 scope'") != std::string::npos)
            matched.insert(f.ids.begin(), f.ids.end());
    for (const auto* group :
         {&scope.affected_tracks, &scope.affected_vias, &scope.affected_pads, &scope.affected_zones})
        ids.insert(group->begin(), group->end());
    check(!ids.empty() && matched == ids, "KiCad scope differs from the native preview.");
    Names edges;
    for (const auto& item : b.root.items) {
        auto layer = item.find("layer"), uuid = item.find("uuid");
        if (layer && uuid && layer->atom_at(1) == "Edge.Cuts") edges.insert(uuid->atom_at(1));
    }
    auto contained = [&](const Finding& f) {
        Names objects;
        for (const auto& id : f.ids) {
            if (f.type == "copper_edge_clearance" && edges.contains(id)) continue;
            check(ids.contains(id), "DRC changed outside the preview for " + id + ". " + f.description);
            objects.insert(id);
        }
        check(!objects.empty(), "The DRC change has no matching copper.");
        return objects;
    };
    for (const auto& f : after) {
        auto old = before.find(f);
        if (old != before.end()) {
            before.erase(old);
            continue;
        }
        auto objects = contained(f);
        scope.newly_flagged_drc_items.insert(objects.begin(), objects.end());
        preview.added_.push_back({f.description, std::move(objects)});
    }
    for (const auto& f : before)
        contained(f);
    preview.removed_ = before.size();
    return preview;
#else
    (void)snapshot;
    (void)prompt;
    throw std::runtime_error("Live rule verification requires a POSIX host.");
#endif
}

bool GuiRulePreview::highlights(const KiCadPcb& b, const GuiPcbObject& o) const {
    const std::string id(rule_object_id(b, o));
    return impact_.affected_pads.contains(id) || impact_.affected_tracks.contains(id) ||
           impact_.affected_vias.contains(id) || impact_.affected_zones.contains(id);
}

void GuiRulePreview::stage(GuiDocument& doc) const {
    const auto s = doc.snapshot();
    check(s.revision == base_.revision && s.design->board == base_.design->board &&
              s.design->rules == base_.design->rules && s.design->project == base_.design->project,
          "The project changed. Check the rules again.");
    GuiCommand cmd;
    cmd.base_revision = s.revision;
    cmd.rules = rules_;
    doc.stage(cmd);
}

} // namespace kr
