// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/where_used_eol.hpp"

#include "assembly_csv.hpp"
#include "kr/assembly_variant.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

using namespace std::chrono;
using Text = std::string_view;

std::string key(Text value) {
    while (!value.empty() && value.front() == ' ') value.remove_prefix(1);
    while (!value.empty() && value.back() == ' ') value.remove_suffix(1);
    std::string result(value);
    for (char& c : result) {
        if (static_cast<unsigned char>(c) < 32) throw std::invalid_argument("control character in field");
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return result;
}

void required(Text value) {
    if (key(value).empty()) throw std::invalid_argument("missing required field");
}

std::string part_key(const PartIdentity& part) {
    return key(part.manufacturer) + '\n' + key(part.mpn);
}

bool matches(const PartIdentity& part, const PartIdentity& target) {
    return part_key(part) == part_key(target) &&
           (target.revision.empty() || target.revision == part.revision);
}

std::optional<sys_days> date(Text text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return {};
    auto number = [&](std::size_t offset, std::size_t count) {
        unsigned n = 0;
        for (char c : text.substr(offset, count)) {
            if (c < '0' || c > '9') return 0U;
            n = n * 10 + static_cast<unsigned>(c - '0');
        }
        return n;
    };
    const year_month_day d{year{static_cast<int>(number(0, 4))}, month{number(5, 2)}, day{number(8, 2)}};
    if (!d.ok() || int(d.year()) == 0) return {};
    return sys_days{d};
}

std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    return out;
}

void write_part(std::ostream& out, const PartIdentity& p) {
    out << "{\"manufacturer\":" << std::quoted(p.manufacturer) << ",\"mpn\":" << std::quoted(p.mpn)
        << ",\"revision\":" << std::quoted(p.revision) << '}';
}

auto location(const WhereUsedLine& line) {
    return std::tie(line.variant, line.reference);
}

ProjectSnapshot canonical(ProjectSnapshot p) {
    required(p.id);
    required(p.board);
    required(p.revision);
    required(p.owner);
    for (const auto& cert : p.certifications) required(cert);
    std::sort(p.lines.begin(), p.lines.end(), [](const auto& a, const auto& b) {
        return location(a) < location(b);
    });
    const WhereUsedLine* previous = nullptr;
    for (auto& line : p.lines) {
        required(line.reference);
        key(line.variant);
        key(line.ipn);
        key(line.build_date);
        if (previous && location(*previous) == location(line))
            throw std::invalid_argument("duplicate variant/reference");
        previous = &line;
        if (line.annual_units < 0 || line.build_units < 0)
            throw std::invalid_argument("negative exposure");
        std::set<std::string> seen;
        auto check = [&](const PartIdentity& part) {
            required(part.mpn);
            key(part.revision);
            if (!seen.insert(part_key(part)).second)
                throw std::invalid_argument("duplicate approved source");
        };
        check(line.primary);
        std::sort(line.approved_alternates.begin(), line.approved_alternates.end());
        for (const auto& part : line.approved_alternates) check(part);
    }
    return p;
}

// Quoted fields with explicit collection boundaries make the snapshot
// unambiguous even when identifiers contain separators or quotation marks.
std::string fingerprint(const ProjectSnapshot& p) {
    auto out = stream();
    out << "where-used/1 " << std::quoted(p.id) << std::quoted(p.board) << std::quoted(p.revision)
        << std::quoted(p.owner) << static_cast<int>(p.stage) << '[';
    for (const auto& cert : p.certifications) out << std::quoted(cert);
    out << ']';
    for (const auto& [variant, digest] : p.source_digests)
        out << std::quoted(variant) << std::quoted(digest);
    for (const auto& l : p.lines) {
        out << '{' << std::quoted(l.variant) << std::quoted(l.reference) << std::quoted(l.ipn)
            << std::quoted(l.build_date) << l.populated << ' ' << l.annual_units << ' ' << l.build_units;
        write_part(out, l.primary);
        for (const auto& part : l.approved_alternates) write_part(out, part);
        const auto& e = l.requirements;
        out << std::quoted(e.package) << std::quoted(e.footprint) << std::quoted(e.courtyard) << '[';
        for (const auto& [pin, signal] : e.pin_signals) out << std::quoted(pin) << std::quoted(signal);
        out << ']' << e.voltage_mv << ' ' << e.current_ma << ' ' << e.power_mw << ' ' << e.minimum_c
            << ' ' << e.maximum_c << ' ' << e.tolerance_ppm << ' ' << e.msl << ' ' << e.peak_reflow_c
            << ' ' << e.rohs << e.reach << e.aec_q << '}';
    }
    return input_sha256(out.str());
}

}  // namespace

void ProjectSnapshot::add_variant(const AssemblyVariantReport& assembly, Text build_date,
                                  std::int64_t annual_boards, std::int64_t build_boards) {
    if (!assembly.findings.empty() || assembly.revision != revision || annual_boards < 0 || build_boards < 0)
        throw std::invalid_argument("inconsistent assembly report");
    required(assembly.board_sha256);
    required(assembly.project_sha256);
    auto provenance = stream();
    provenance << std::quoted(assembly.board_sha256) << std::quoted(assembly.project_sha256)
               << std::quoted(assembly.bom_sha256);
    if (!source_digests.emplace(assembly.variant, input_sha256(provenance.str())).second)
        throw std::invalid_argument("duplicate assembly variant");
    for (const auto& part : assembly.parts) {
        WhereUsedLine line;
        line.variant = assembly.variant;
        line.reference = part.reference;
        line.primary = {part.manufacturer, part.mpn, {}};
        line.requirements.footprint = part.package;
        line.populated = !part.dnp;
        line.build_date = build_date;
        line.annual_units = annual_boards;
        line.build_units = build_boards;
        lines.push_back(std::move(line));
    }
}

WhereUsedIndex::WhereUsedIndex(const Portfolio& projects) {
    for (const auto& project : projects) {
        const auto p = canonical(project);
        if (!baselines_.emplace(p.id, fingerprint(p)).second)
            throw std::invalid_argument("duplicate project");
        for (const auto& l : p.lines) {
            const auto& e = l.requirements;
            auto add = [&](const PartIdentity& part, bool alternate) {
                const auto i = uses_.size();
                parts_[part_key(part)].push_back(i);
                if (!key(l.ipn).empty()) ipns_[key(l.ipn)].push_back(i);
                if (!key(e.footprint).empty()) footprints_[key(e.footprint)].push_back(i);
                if (!key(e.package).empty()) packages_[key(e.package)].push_back(i);
                variants_[key(l.variant)].push_back(i);
                uses_.push_back({p.id, p.board, p.revision, l.variant, l.reference, l.ipn,
                                 e.footprint, e.package, p.stage, part, l.populated, alternate});
            };
            add(l.primary, false);
            for (const auto& alt : l.approved_alternates) add(alt, true);
        }
    }
}

std::string WhereUsedIndex::digest(const ProjectSnapshot& project) {
    return fingerprint(canonical(project));
}

void WhereUsedIndex::require_current(const Portfolio& projects) const {
    std::map<std::string, std::string> now;
    for (const auto& p : projects) now.emplace(p.id, digest(p));
    if (now.size() != projects.size() || now != baselines_) throw std::invalid_argument("stale where-used index");
}

std::vector<ComponentUse> WhereUsedIndex::lookup(const Lookup& table, const std::string& k) const {
    std::vector<ComponentUse> result;
    if (const auto it = table.find(k); it != table.end())
        for (auto i : it->second) result.push_back(uses_[i]);
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.project < b.project;
    });
    return result;
}

std::vector<ComponentUse> WhereUsedIndex::by_part(const PartIdentity& part) const {
    required(part.manufacturer);
    required(part.mpn);
    auto result = lookup(parts_, part_key(part));
    std::erase_if(result, [&](const auto& use) { return !matches(use.part, part); });
    return result;
}

std::vector<ComponentUse> WhereUsedIndex::by_ipn(Text ipn) const { return lookup(ipns_, key(ipn)); }
std::vector<ComponentUse> WhereUsedIndex::by_footprint(Text name) const { return lookup(footprints_, key(name)); }
std::vector<ComponentUse> WhereUsedIndex::by_package(Text name) const { return lookup(packages_, key(name)); }
std::vector<ComponentUse> WhereUsedIndex::by_variant(Text name) const { return lookup(variants_, key(name)); }

namespace {

struct Notice {
    PartIdentity part;
    std::string id, issued, from, through, status, ltb, evidence;
    int version = 0;
};

using Notices = std::map<std::string, std::vector<Notice>>; // Exact order code.

Notices read_notices(Text csv, Text as_of) {
    using detail::Row;
    const Row header{"id", "version", "issued", "manufacturer", "mpn", "revision", "from",
                     "through", "status", "last_time_buy_date", "evidence"};
    const auto rows = detail::read_csv(csv, "lifecycle notices");
    if (rows.empty() || rows.front() != header || !date(as_of))
        throw std::invalid_argument("invalid notice header or as-of date");
    std::map<std::pair<std::string, int>, Row> versions;
    std::map<std::string, Notice> latest;
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const auto& r = rows[i];
        if (r.size() != header.size()) throw std::invalid_argument("invalid lifecycle row");
        for (const auto& field : r) key(field);
        required(r[0]);
        required(r[4]);
        int v = 0;
        const auto end = r[1].data() + r[1].size();
        const auto parsed = std::from_chars(r[1].data(), end, v);
        if (parsed.ec != std::errc{} || parsed.ptr != end || v < 1)
            throw std::invalid_argument("invalid notice version");
        const auto [it, inserted] = versions.emplace(std::make_pair(r[0], v), r);
        if (!inserted && it->second != r) throw std::invalid_argument("conflicting notice version");
        if (date(r[2]) && r[2] > as_of) continue;
        auto& n = latest[r[0]];
        if (v > n.version) n = {{r[3], r[4], r[5]}, r[0], r[2], r[6], r[7], r[8], r[9], r[10], v};
    }
    Notices result;
    for (const auto& [id, n] : latest) result[key(n.part.mpn)].push_back(n);
    return result;
}

struct SourceRisk {
    bool active = false, threatened = false, critical = false, declining = false;
    std::vector<NoticeEvidence> findings;
};

SourceRisk assess(const Notices& notices, const PartIdentity& part, bool alternate,
                  const WhereUsedLine& line, sys_days today) {
    SourceRisk risk;
    const auto it = notices.find(key(part.mpn));
    if (it == notices.end()) return risk;
    const auto manufacturer = key(part.manufacturer);
    for (const auto& n : it->second) {
        const auto maker = key(n.part.manufacturer);
        if (!maker.empty() && !manufacturer.empty() && maker != manufacturer) continue;
        if (!n.part.revision.empty() && !part.revision.empty() && n.part.revision != part.revision) continue;
        NoticeEvidence f{part, alternate, n.id, n.issued, n.evidence, "unassessed", n.version, {}, {},
                         n.from, n.through, n.ltb, n.status, {}};
        auto& reason = f.unresolved_reason;
        if (maker.empty() || manufacturer.empty()) reason = "manufacturer";
        else if (!n.part.revision.empty() && part.revision.empty()) reason = "component_revision";
        else if (!date(n.issued)) reason = "issue_date";
        else if (key(n.evidence).empty()) reason = "evidence";
        if (!n.from.empty() || !n.through.empty()) {
            const auto build = date(line.build_date);
            const auto first = date(n.from), until = date(n.through);
            if ((!n.from.empty() && !first) || (!n.through.empty() && !until) ||
                (first && until && *first > *until)) reason = "notice_range";
            else if (!build) reason = "build_date";
            else if ((first && *build < *first) || (until && *build > *until)) continue;
        }
        if (reason.empty()) {
            if (n.status == "ACTIVE") {
                risk.active = true;
                continue;
            }
            if (n.status == "LTB" || (n.status == "PDN" && !n.ltb.empty())) {
                if (const auto deadline = date(n.ltb)) {
                    const auto days_left = static_cast<int>((*deadline - today).count());
                    f.days_to_ltb = days_left;
                    f.urgency = days_left < 0 ? "expired" : days_left <= 30 ? "urgent" :
                                days_left <= 90 ? "soon" : "monitor";
                    risk.critical |= days_left <= 30;
                } else reason = "last_time_buy_date";
            } else if (n.status == "EOL" || n.status == "OBSOLETE" || n.status == "PDN") {
                risk.critical = true;
            } else if (n.status != "NRND" && n.status != "PCN_DIE_SHRINK" && n.status != "PCN_PACKAGE_CHANGE") {
                reason = "lifecycle_status";
            }
        }
        if (reason.empty()) {
            f.status = n.status;
            risk.threatened = true;
            risk.declining |= n.status == "EOL" || n.status == "OBSOLETE" || n.status == "NRND" ||
                              n.status == "PDN";
        }
        risk.findings.push_back(std::move(f));
    }
    risk.active &= risk.findings.empty();
    return risk;
}

void add_units(std::int64_t& total, std::int64_t count) {
    if (count > std::numeric_limits<std::int64_t>::max() - total)
        throw std::overflow_error("portfolio exposure overflow");
    total += count;
}

std::vector<std::pair<PartIdentity, bool>> sources(const WhereUsedLine& line) {
    std::vector<std::pair<PartIdentity, bool>> result{{line.primary, false}};
    for (const auto& part : line.approved_alternates) result.emplace_back(part, true);
    return result;
}

}  // namespace

PortfolioImpact ObsolescenceImpactAnalyzer::analyze(const WhereUsedIndex& index, const Portfolio& current,
                                                   Text notices_csv, Text as_of) {
    index.require_current(current);
    const auto notices = read_notices(notices_csv, as_of);
    const auto today = *date(as_of);
    PortfolioImpact report;
    report.as_of = as_of;
    for (const auto& project : current) {
        const auto p = canonical(project);
        for (const auto& l : p.lines) {
            if (!l.populated) continue;
            LineImpact row{};
            row.sole_source = l.approved_alternates.empty();
            row.all_alternates_at_risk = !row.sole_source;
            bool threatened = false, critical = false;
            for (const auto& [part, alternate] : sources(l)) {
                const auto risk = assess(notices, part, alternate, l, today);
                if (risk.active) row.active_sources.push_back(part);
                if (alternate) row.all_alternates_at_risk &= risk.declining;
                critical |= risk.critical;
                threatened |= risk.threatened;
                row.findings.insert(row.findings.end(), risk.findings.begin(), risk.findings.end());
            }
            if (row.findings.empty()) continue;
            row.project = p.id;
            row.board = p.board;
            row.revision = p.revision;
            row.stage = p.stage;
            row.owner = p.owner;
            row.certifications = p.certifications;
            row.variant = l.variant;
            row.reference = l.reference;
            row.build_date = l.build_date;
            row.baseline_sha256 = index.baselines().at(p.id);
            row.severity = ImpactSeverity::Unassessed;
            if (threatened) {
                row.severity = !row.active_sources.empty() ? ImpactSeverity::Mitigated :
                               critical ? ImpactSeverity::Critical : ImpactSeverity::High;
                row.annual_units = l.annual_units;
                row.build_units = l.build_units;
                add_units(report.annual_units, row.annual_units);
                add_units(report.build_units, row.build_units);
                report.affected_projects.insert(p.id);
            }
            report.lines.push_back(std::move(row));
        }
    }
    std::sort(report.lines.begin(), report.lines.end(), [](const auto& a, const auto& b) {
        return std::tie(a.severity, a.project, a.variant, a.reference) <
               std::tie(b.severity, b.project, b.variant, b.reference);
    });
    return report;
}

namespace {

void qualify(ReplacementEdit& edit, const PartEnvelope& need, const PartEnvelope& have) {
    auto block = [&](bool failed, const char* reason) {
        if (failed) edit.blockers.emplace_back(reason);
    };
    const bool pin_error = need.pin_signals.empty() || need.pin_signals != have.pin_signals ||
        std::any_of(need.pin_signals.begin(), need.pin_signals.end(), [](const auto& pin) {
            return key(pin.first).empty() || key(pin.second).empty();
        });
    const bool package = key(need.package).empty() || key(need.package) != key(have.package);
    const bool footprint = key(need.footprint).empty() || key(need.footprint) != key(have.footprint);
    const bool courtyard = key(need.courtyard).empty() || need.courtyard != have.courtyard;
    edit.fit = pin_error ? ReplacementFit::SchematicRespin :
               package || footprint || courtyard ? ReplacementFit::FootprintRespin : ReplacementFit::DropIn;
    block(pin_error, "pinout");
    block(package, "package");
    block(footprint, "footprint");
    block(courtyard, "courtyard");
    block(need.voltage_mv <= 0 || have.voltage_mv < need.voltage_mv, "voltage");
    block(need.current_ma <= 0 || have.current_ma < need.current_ma, "current");
    block(need.power_mw <= 0 || have.power_mw < need.power_mw, "power");
    block(need.minimum_c >= need.maximum_c || have.minimum_c > need.minimum_c ||
          have.maximum_c < need.maximum_c, "temperature");
    block(have.tolerance_ppm <= 0 || have.tolerance_ppm > need.tolerance_ppm, "tolerance");
    block(need.msl > 6 || have.msl < 1 || have.msl > need.msl, "msl");
    block(need.peak_reflow_c <= 0 || have.peak_reflow_c < need.peak_reflow_c, "reflow");
    block(need.rohs && !have.rohs, "rohs");
    block(need.reach && !have.reach, "reach");
    block(need.aec_q && !have.aec_q, "aec_q");
}

// The project copy is private to this operation. No partially changed copy
// escapes if a position, source, or digest fails validation.
ProjectSnapshot changed(ProjectSnapshot copy, const std::vector<ReplacementEdit>& edits, bool reverse) {
    std::map<std::pair<std::string, std::string>, WhereUsedLine*> positions;
    for (auto& line : copy.lines) positions.emplace(std::make_pair(line.variant, line.reference), &line);
    for (const auto& e : edits) {
        const auto pos = positions.find({e.variant, e.reference});
        if (!e.blockers.empty() || e.fit != ReplacementFit::DropIn || pos == positions.end() ||
            !pos->second->populated)
            throw std::invalid_argument("blocked ECO position");
        auto& line = *pos->second;
        const auto& from = reverse ? e.after : e.before;
        const auto& to = reverse ? e.before : e.after;
        if (e.approved_alternate) {
            auto& alts = line.approved_alternates;
            auto alt = std::find(alts.begin(), alts.end(), from);
            if (alt == alts.end()) throw std::invalid_argument("alternate changed");
            *alt = to;
        } else {
            if (line.primary != from) throw std::invalid_argument("primary changed");
            if (e.promoted_alternate) {
                auto& alts = line.approved_alternates;
                if (reverse) alts.push_back(*e.promoted_alternate);
                else if (std::erase(alts, *e.promoted_alternate) != 1)
                    throw std::invalid_argument("promoted approval changed");
            }
            line.primary = to;
        }
    }
    return copy;
}

}  // namespace

ProjectSnapshot ProjectEco::preview(const ProjectSnapshot& current, bool reverse) const {
    if (current.id != project || proposed_sha256.empty() ||
        WhereUsedIndex::digest(current) != (reverse ? proposed_sha256 : baseline_sha256))
        throw std::invalid_argument("blocked or stale ECO");
    auto result = changed(current, edits, reverse);
    if (WhereUsedIndex::digest(result) != (reverse ? baseline_sha256 : proposed_sha256))
        throw std::invalid_argument("ECO result digest mismatch");
    return result;
}

std::vector<ProjectEco> ReplacementPropagationPlanner::stage(
    const WhereUsedIndex& index, const Portfolio& current, Text notices_csv, Text as_of,
    const PartIdentity& target, const ReplacementCandidate& candidate) {
    index.require_current(current);
    required(target.manufacturer);
    required(target.mpn);
    required(candidate.part.manufacturer);
    required(candidate.part.mpn);
    key(candidate.part.revision);
    const auto notices = read_notices(notices_csv, as_of);
    const auto today = *date(as_of);
    std::vector<ProjectEco> plans;
    for (const auto& project : current) {
        const auto p = canonical(project);
        ProjectEco plan{p.id, index.baselines().at(p.id), {}, {}};
        bool ready = true;
        for (const auto& line : p.lines) {
            if (!line.populated) continue;
            const auto approved = sources(line);
            for (const auto& [part, alternate] : approved) {
                if (!matches(part, target)) continue;
                const auto risk = assess(notices, part, alternate, line, today);
                if (risk.findings.empty()) continue;
                ReplacementEdit edit{line.variant, line.reference, alternate, part, candidate.part,
                                     ReplacementFit::DropIn, {}, {}};
                qualify(edit, line.requirements, candidate.ratings);
                if (std::any_of(risk.findings.begin(), risk.findings.end(), [](const auto& f) {
                        return f.status == "unassessed";
                    })) edit.blockers.emplace_back("unassessed");
                if (!assess(notices, candidate.part, alternate, line, today).active)
                    edit.blockers.emplace_back("candidate_lifecycle");
                for (const auto& [other, is_alt] : approved) {
                    if (part_key(other) != part_key(candidate.part)) continue;
                    if (!alternate && is_alt && other.revision == candidate.part.revision)
                        edit.promoted_alternate = other;
                    else edit.blockers.emplace_back("duplicate_source");
                }
                ready &= edit.blockers.empty();
                plan.edits.push_back(std::move(edit));
            }
        }
        if (plan.edits.empty()) continue;
        if (ready) plan.proposed_sha256 = WhereUsedIndex::digest(changed(p, plan.edits, false));
        plans.push_back(std::move(plan));
    }
    std::sort(plans.begin(), plans.end(), [](const auto& a, const auto& b) { return a.project < b.project; });
    return plans;
}

namespace {

const char* severity(ImpactSeverity value) {
    switch (value) {
        case ImpactSeverity::Critical: return "critical";
        case ImpactSeverity::High: return "high";
        case ImpactSeverity::Unassessed: return "unassessed";
        case ImpactSeverity::Mitigated: return "mitigated";
    }
    throw std::invalid_argument("invalid severity");
}

const char* stage_name(ProjectStage stage) {
    return stage == ProjectStage::Released ? "released" : "in_development";
}

template<class Items, class Write>
void array(std::ostream& out, const Items& items, Write write) {
    out << '[';
    bool first = true;
    for (const auto& item : items) {
        if (!first) out << ',';
        write(out, item);
        first = false;
    }
    out << ']';
}

void quoted_text(std::ostream& out, const std::string& text) {
    out << std::quoted(text);
}

void finding_json(std::ostream& out, const NoticeEvidence& f) {
    out << "{\"part\":";
    write_part(out, f.part);
    out << ",\"role\":\"" << (f.approved_alternate ? "approved_alternate" : "primary")
        << "\",\"notice\":" << std::quoted(f.notice) << ",\"version\":" << f.version
        << ",\"issued\":" << std::quoted(f.issued) << ",\"evidence\":" << std::quoted(f.evidence)
        << ",\"status\":" << std::quoted(f.status) << ",\"days_to_ltb\":";
    if (f.days_to_ltb) out << *f.days_to_ltb;
    else out << "null";
    out << ",\"urgency\":" << std::quoted(f.urgency) << ",\"from\":" << std::quoted(f.from)
        << ",\"through\":" << std::quoted(f.through)
        << ",\"reported_status\":" << std::quoted(f.reported_status)
        << ",\"unresolved_reason\":" << std::quoted(f.unresolved_reason)
        << ",\"last_time_buy_date\":" << std::quoted(f.last_time_buy_date) << '}';
}

void impact_json(std::ostream& out, const LineImpact& l) {
    out << "{\"severity\":\"" << severity(l.severity) << "\",\"project\":" << std::quoted(l.project)
        << ",\"board\":" << std::quoted(l.board) << ",\"revision\":" << std::quoted(l.revision)
        << ",\"owner\":" << std::quoted(l.owner) << ",\"stage\":\"" << stage_name(l.stage)
        << "\",\"variant\":" << std::quoted(l.variant) << ",\"reference\":" << std::quoted(l.reference)
        << ",\"build_date\":" << std::quoted(l.build_date)
        << ",\"baseline_sha256\":" << std::quoted(l.baseline_sha256)
        << ",\"annual_units\":" << l.annual_units << ",\"build_units\":" << l.build_units
        << ",\"sole_source\":" << l.sole_source << ",\"all_alternates_at_risk\":" << l.all_alternates_at_risk
        << ",\"certifications\":";
    array(out, l.certifications, quoted_text);
    out << ",\"active_sources\":";
    array(out, l.active_sources, write_part);
    out << ",\"findings\":";
    array(out, l.findings, finding_json);
    out << '}';
}

std::string escape(Text text, bool html) {
    std::string out;
    for (char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (!html && Text("|\\`*_[]~").find(c) != Text::npos)
            out += "&#" + std::to_string(static_cast<int>(c)) + ";";
        else out += c;
    }
    return out;
}

std::string executive_table(const PortfolioImpact& report, bool html) {
    auto out = stream();
    out << (html ? "<table><caption>" : "## ") << "Portfolio impact on " << report.as_of << " ("
        << report.affected_projects.size() << " projects, " << report.annual_units << " annual, "
        << report.build_units << " build)" << (html ? "</caption>\n" : "\n\n");
    auto row = [&](bool heading, const std::vector<std::string>& cells) {
        out << (html ? "<tr>" : "|");
        for (const auto& cell : cells) {
            if (html) out << (heading ? "<th>" : "<td>") << escape(cell, true) << (heading ? "</th>" : "</td>");
            else out << ' ' << escape(cell, false) << " |";
        }
        out << (html ? "</tr>\n" : "\n");
        if (heading && !html) {
            out << '|';
            for (std::size_t i = 0; i < cells.size(); ++i) out << "---|";
            out << '\n';
        }
    };
    row(true, {"Severity", "Project", "Stage", "Board / revision", "Variant / ref", "Owner",
               "Notices", "Coverage", "Annual", "Build", "Certifications"});
    for (const auto& l : report.lines) {
        std::string certs, notices;
        for (const auto& c : l.certifications) {
            if (!certs.empty()) certs += ", ";
            certs += c;
        }
        for (const auto& f : l.findings) {
            if (!notices.empty()) notices += ", ";
            notices += f.notice + " " + f.part.manufacturer + " " + f.part.mpn + " " + f.status;
            if (!f.unresolved_reason.empty()) notices += " (" + f.unresolved_reason + ")";
            if (f.days_to_ltb) notices += " " + f.urgency + " (" + std::to_string(*f.days_to_ltb) + "d)";
        }
        row(false, {severity(l.severity), l.project, stage_name(l.stage), l.board + " / " + l.revision,
                    l.variant + " / " + l.reference, l.owner, notices,
                    l.sole_source ? "sole source" : l.all_alternates_at_risk ? "all alternates at risk" :
                    l.active_sources.empty() ? "no confirmed active source" : "active source",
                    std::to_string(l.annual_units), std::to_string(l.build_units), certs});
    }
    if (html) out << "</table>\n";
    return out.str();
}

}  // namespace

std::string PortfolioImpact::json() const {
    auto out = stream();
    out << std::boolalpha << "{\"as_of\":" << std::quoted(as_of) << ",\"affected_projects\":";
    array(out, affected_projects, quoted_text);
    out << ",\"annual_units\":" << annual_units << ",\"build_units\":" << build_units << ",\"lines\":";
    array(out, lines, impact_json);
    out << "}\n";
    return out.str();
}

std::string PortfolioImpact::markdown() const { return executive_table(*this, false); }
std::string PortfolioImpact::html() const { return executive_table(*this, true); }

std::string ProjectEco::json() const {
    auto out = stream();
    out << "{\"project\":" << std::quoted(project) << ",\"baseline_sha256\":" << std::quoted(baseline_sha256)
        << ",\"proposed_sha256\":" << std::quoted(proposed_sha256) << ",\"edits\":";
    array(out, edits, [](std::ostream& s, const ReplacementEdit& e) {
        const auto* fit = e.fit == ReplacementFit::DropIn ? "drop_in" :
                          e.fit == ReplacementFit::FootprintRespin ? "footprint_respin" : "schematic_respin";
        s << "{\"variant\":" << std::quoted(e.variant) << ",\"reference\":" << std::quoted(e.reference)
          << ",\"role\":\"" << (e.approved_alternate ? "approved_alternate" : "primary")
          << "\",\"fit\":\"" << fit << "\",\"before\":";
        write_part(s, e.before);
        s << ",\"after\":";
        write_part(s, e.after);
        if (e.promoted_alternate) {
            s << ",\"promoted_alternate\":";
            write_part(s, *e.promoted_alternate);
        }
        s << ",\"blockers\":";
        array(s, e.blockers, quoted_text);
        s << '}';
    });
    out << "}\n";
    return out.str();
}

}  // namespace kr
