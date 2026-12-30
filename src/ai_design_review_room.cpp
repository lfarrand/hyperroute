// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_design_review_room.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace kr::ai_design {
namespace {
using std::string;
using std::to_string;
using enum Specialist;
enum class Bound { Maximum, Minimum, Forbidden };
using enum Bound;
struct Rule {
    Specialist specialist;
    const char* id;
    Bound bound;
};
constexpr Rule rules[] = {{SiEmc, "si.return_gap_um", Maximum},
                          {SiEmc, "si.crosstalk_mv", Maximum},
                          {SiEmc, "si.impedance_error_mohm", Maximum},
                          {SiEmc, "si.skew_ps", Maximum},
                          {SiEmc, "si.esd_return_um", Maximum},
                          {PowerThermal, "power.ir_drop_mv", Maximum},
                          {PowerThermal, "power.commutation_loop_um2", Maximum},
                          {PowerThermal, "power.junction_mc", Maximum},
                          {PowerThermal, "power.aged_mlcc_pf", Minimum},
                          {PowerThermal, "power.electrolytic_life_hours", Minimum},
                          {DfmDfaCost, "dfm.fab_cost_cents", Maximum},
                          {DfmDfaCost, "dfm.solder_bridge_risk", Forbidden},
                          {DfmDfaCost, "dfm.pad_spacing_um", Minimum},
                          {DfmDfaCost, "dfm.available_units", Minimum},
                          {DfmDfaCost, "dfm.double_sided", Forbidden},
                          {FirmwareBringUp, "fw.pinmux_conflict", Forbidden},
                          {FirmwareBringUp, "fw.boot_conflict", Forbidden},
                          {FirmwareBringUp, "fw.sequence_us", Minimum},
                          {FirmwareBringUp, "fw.test_point_permille", Minimum},
                          {FirmwareBringUp, "fw.smoke_risk", Forbidden}};
static_assert(std::size(rules) == static_cast<unsigned>(EngineCheck::SmokeRisk) + 1);
constexpr const char* specialists[] = {"SI/EMC", "Power/Thermal", "DFM/DFA Cost", "Firmware/Bring-Up"};
constexpr const char* actions[] = {"Open", "AcceptGhostFix", "Defer", "WaiveWithRationale"};
constexpr const char* waivers[] = {"None", "Active", "StaleInvalidated", "Withdrawn"};

bool text(const string& s) {
    return s.find_first_not_of(' ') != s.npos &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 32 && c <= 126; });
}
bool fails(EngineCheck check, const ReviewEvidence& e) {
    auto bound = rules[static_cast<unsigned>(check)].bound;
    if (!text(e.object_id) || !e.anchor.valid() || !e.measured || !e.limit)
        throw std::invalid_argument("incomplete engine evidence");
    auto m = *e.measured, l = *e.limit;
    if (l < 0 || (check == EngineCheck::JunctionMc && m < -273150) ||
        (m < 0 && check != EngineCheck::JunctionMc && check != EngineCheck::SequenceUs) ||
        (bound == Forbidden && (m > 1 || l != 0)) ||
        (check == EngineCheck::TestPointCoveragePermille && (m > 1000 || l > 1000)))
        throw std::invalid_argument("out of range engine evidence");
    return bound == Minimum ? m < l : m > l;
}

string scope(const string& revision, const string& id, const ReviewEvidence& e) {
    auto& a = e.anchor;
    string bytes = revision + id + "\n" + a.layer + "\n" + a.refdes + "\n" + a.net + "\n" +
                   to_string(a.x_um) + "," + to_string(a.y_um) + "," + to_string(*e.measured) + "," +
                   to_string(*e.limit);
    for (auto& line : e.crop_um)
        for (int x : line)
            bytes += "," + to_string(x);
    bytes += "\n";
    for (int x : e.spice_mv)
        bytes += "," + to_string(x);
    return input_sha256(bytes);
}
bool resolved(const ReviewEngine& engine, const Revision& rev, EngineCheck check,
              const string& object) {
    auto samples = engine(rev, check);
    if (!samples) return false;
    bool found = false;
    for (auto& e : *samples) {
        if (e.object_id != object) continue;
        if (found || fails(check, e)) return false;
        found = true;
    }
    return found;
}
} // namespace

void ReviewRoom::evaluate(const Revision& rev, const ReviewEngine& engine, const CopyChecks& copies) {
    if (!engine) throw std::invalid_argument("missing review engine");
    ReviewRoom next;
    next.board_sha256_ = rev.board_sha256();
    next.revision_sha256_ = rev.digest();
    next.audit_ = audit_;
    std::array<string, 4> records;
    for (size_t i = 0; i < std::size(rules); ++i) {
        auto check = static_cast<EngineCheck>(i);
        const auto& rule = rules[i];
        auto index = static_cast<size_t>(rule.specialist);
        auto& pass = next.passes_[index];
        auto samples = engine(rev, check);
        auto& record = records[index];
        record += string(rule.id) + "\n";
        if (!samples) {
            pass.unassessed.emplace_back(rule.id);
            record += "unassessed\n";
            continue;
        }
        ++pass.assessed;
        std::sort(samples->begin(), samples->end(),
                  [](auto& a, auto& b) { return a.object_id < b.object_id; });
        string previous;
        for (auto& e : *samples) {
            bool failed = fails(check, e);
            if (previous == e.object_id) throw std::invalid_argument("duplicate engine evidence");
            previous = e.object_id;
            string id = string(rule.id) + "/" + e.object_id;
            auto digest = scope(next.revision_sha256_, id, e);
            record += digest + (failed ? " fail\n" : " pass\n");
            if (!failed) continue;
            auto fix = copies.verify(rev, id, [&](const Revision& copy) {
                return resolved(engine, copy, check, e.object_id);
            });
            if (fix) record += fix->handle + " " + fix->after_sha256 + "\n";
            next.findings_.emplace(id, ReviewFinding{rule.specialist, id, rule.id, digest, e, fix});
        }
    }
    for (size_t i = 0; i < records.size(); ++i)
        next.passes_[i].sha256 = input_sha256(next.revision_sha256_ + records[i]);

    for (auto& [id, old] : findings_) {
        auto it = next.findings_.find(id);
        bool present = it != next.findings_.end();
        if (present && board_sha256_ == next.board_sha256_ &&
            old.scope_sha256 == it->second.scope_sha256) {
            auto& current = it->second;
            if (old.triage != Triage::AcceptGhostFix ||
                (current.fix && old.fix && old.fix->after_sha256 == current.fix->after_sha256 &&
                 old.fix->handle == current.fix->handle)) {
                current.triage = old.triage;
                current.waiver = old.waiver;
            }
        } else if (old.waiver == WaiverState::Active) {
            if (present) it->second.waiver = WaiverState::StaleInvalidated;
            next.audit_.push_back({id,
                                   board_sha256_,
                                   old.scope_sha256,
                                   Triage::Open,
                                   WaiverState::StaleInvalidated,
                                   {},
                                   {},
                                   "invalidated on " + next.revision_sha256_});
        }
    }
    *this = std::move(next);
}

void ReviewRoom::triage(const string& id, Triage action, string reviewer, string timestamp,
                        string rationale) {
    auto& f = findings_.at(id);
    bool waive = action == Triage::WaiveWithRationale;
    if (static_cast<unsigned>(action) >= std::size(actions) ||
        (action == Triage::AcceptGhostFix && !f.fix) ||
        ((waive || !reviewer.empty()) && !text(reviewer)) ||
        ((waive || !timestamp.empty()) && !text(timestamp)) ||
        ((waive || !rationale.empty()) && !text(rationale)))
        throw std::invalid_argument("invalid review decision");
    auto state = waive ? WaiverState::Active
                       : (f.waiver == WaiverState::Active ? WaiverState::Withdrawn : WaiverState::None);
    audit_.push_back(
        {id, board_sha256_, f.scope_sha256, action, state, reviewer, timestamp, rationale});
    f.triage = action;
    f.waiver = state;
}

namespace {
string escape(const string& value) {
    string out;
    for (char c : value) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case ':':
            out += "&#58;";
            break;
        default:
            out += c;
        }
    }
    return out;
}
string graphics(const ReviewEvidence& e) {
    string html;
    if (!e.crop_um.empty()) {
        std::int64_t extent = 1;
        for (auto& line : e.crop_um)
            for (std::int64_t v : line)
                extent = std::max({extent, v, -v});
        html += "<svg width=\"220\" height=\"150\" viewBox=\"-" + to_string(extent) + " -" +
                to_string(extent) + " " + to_string(2 * extent) + " " + to_string(2 * extent) +
                "\"><title>Board crop (um)</title>";
        for (auto& line : e.crop_um)
            html += "<path stroke=\"#076\" vector-effect=\"non-scaling-stroke\" d=\"M" +
                    to_string(line[0]) + " " + to_string(line[1]) + " L" + to_string(line[2]) + " " +
                    to_string(line[3]) + "\"/>";
        html += "<circle fill=\"#c32\" r=\"" + to_string(1 + extent / 32) + "\"/></svg>";
    }
    if (!e.spice_mv.empty()) {
        auto [lo, hi] = std::minmax_element(e.spice_mv.begin(), e.spice_mv.end());
        auto span = std::max<std::int64_t>(1, std::int64_t(*hi) - *lo);
        html += "<svg width=\"220\" height=\"150\" viewBox=\"0 0 220 150\"><title>SPICE (mV)</title>"
                "<polyline stroke=\"#146\" fill=\"none\" points=\"";
        size_t i = 0;
        for (int v : e.spice_mv) {
            auto x = 210 * i++ / std::max<size_t>(1, e.spice_mv.size() - 1);
            html += to_string(5 + x) + "," + to_string(5 + 120 * (std::int64_t(*hi) - v) / span) + " ";
        }
        html += "\"/><text x=\"5\" y=\"145\">" + to_string(*lo) + " to " + to_string(*hi) +
                " mV</text></svg>";
    }
    return html;
}

// One fixed-width text stream per page. Offsets count bytes including the
// binary header comment, all line endings and PDF literal string escapes.
string pdf14(const std::vector<string>& rows) {
    std::vector<string> pages;
    size_t line = 0;
    for (const auto& row : rows) {
        for (size_t i = 0; i < row.size(); i += 92) {
            if (line++ % 58 == 0) pages.emplace_back("BT /F1 9 Tf 36 754 Td 12 TL\n");
            auto& stream = pages.back();
            stream += "(";
            for (char c : row.substr(i, 92)) {
                if (c == '(' || c == ')' || c == '\\') stream += '\\';
                stream += c;
            }
            stream += ") Tj T*\n";
        }
    }
    string pdf = "%PDF-1.4\n%\xe2\xe3\xcf\xd3\n";
    std::vector<size_t> offsets;
    auto object = [&](const string& body) {
        offsets.push_back(pdf.size());
        pdf += to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    object("<< /Type /Catalog /Pages 2 0 R >>");
    string kids;
    for (size_t i = 0; i < pages.size(); ++i)
        kids += to_string(4 + 2 * i) + " 0 R ";
    object("<< /Type /Pages /Count " + to_string(pages.size()) + " /Kids [" + kids + "] >>");
    object("<< /Type /Font /Subtype /Type1 /BaseFont /Courier >>");
    for (auto& stream : pages) {
        object("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources "
               "<< /Font << /F1 3 0 R >> >> /Contents " +
               to_string(offsets.size() + 2) + " 0 R >>");
        stream += "ET\n";
        object("<< /Length " + to_string(stream.size()) + " >>\nstream\n" + stream + "endstream");
    }
    auto xref = to_string(pdf.size()), count = to_string(offsets.size() + 1);
    pdf += "xref\n0 " + count + "\n0000000000 65535 f \n";
    for (auto offset : offsets) {
        string value = to_string(offset);
        pdf += string(10 - value.size(), '0') + value + " 00000 n \n";
    }
    return pdf + "trailer\n<< /Size " + count + " /Root 1 0 R >>\nstartxref\n" + xref + "\n%%EOF\n";
}

using Rows = std::vector<string>;
void table(SignOffPacket& packet, Rows& pdf, const string& title, const Rows& labels,
           const std::vector<Rows>& rows, const Rows& images = {}) {
    packet.html += "<h2>" + title + "</h2><table><thead><tr>";
    pdf.push_back(title);
    string header;
    for (const auto& v : labels) {
        packet.html += "<th>" + v + "</th>";
        header += v + " | ";
    }
    pdf.push_back(header);
    packet.html += "</tr></thead><tbody>";
    size_t index = 0;
    for (const auto& row : rows) {
        packet.html += "<tr>";
        string line;
        for (auto& v : row) {
            packet.html += "<td>" + escape(v) + "</td>";
            line += v + " | ";
        }
        packet.html += "</tr>";
        if (!images.empty() && !images[index].empty())
            packet.html +=
                "<tr><td colspan=\"" + to_string(labels.size()) + "\">" + images[index] + "</td></tr>";
        ++index;
        pdf.push_back(line);
    }
    packet.html += "</tbody></table>";
}
} // namespace

SignOffPacket ReviewRoom::render(bool signed_packet) const {
    if (board_sha256_.empty()) throw std::logic_error("review required");
    SignOffPacket p;
    p.state = signed_packet ? "signed" : "unsigned_dry_run";
    p.html = "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\">"
             "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; style-src "
             "'unsafe-inline'\">"
             "<title>Design review</title><style>body{font:15px system-ui;margin:3%}"
             "table{border-collapse:collapse;width:100%}td,th{padding:.5em;text-align:left;"
             "border:1px solid #bbb;overflow-wrap:anywhere}th{background:#eef3f6}</style>"
             "<h1>Design review</h1><p>" +
             p.state + "</p><p>Board SHA-256 " + board_sha256_ + "</p>";
    Rows pdf{"Design review | " + p.state, "Board SHA-256 " + board_sha256_};
    std::vector<Rows> summary, findings, events;
    Rows images;
    string digests;
    for (size_t i = 0; i < passes_.size(); ++i) {
        const auto& pass = passes_[i];
        string missing;
        for (auto& check : pass.unassessed)
            missing += check + " ";
        summary.push_back({specialists[i], to_string(pass.assessed), missing, pass.sha256});
        if (i) digests += ",";
        digests += "\"" + pass.sha256 + "\"";
    }
    table(p, pdf, "Specialists", {"Pass", "Assessed", "Unassessed", "SHA-256"}, summary);
    for (auto& [id, f] : findings_) {
        auto& e = f.evidence;
        auto& a = e.anchor;
        string location = a.layer + " " + a.refdes + " " + a.net + " (" + to_string(a.x_um) + "," +
                          to_string(a.y_um) + ")";
        findings.push_back({id, to_string(*e.measured), to_string(*e.limit), location,
                            actions[static_cast<unsigned>(f.triage)],
                            waivers[static_cast<unsigned>(f.waiver)],
                            f.fix ? f.fix->handle + " " + f.fix->after_sha256 : ""});
        images.push_back(graphics(e));
    }
    table(
        p, pdf, "Findings",
        {"Check / object", "Measured", "Limit", "Location (um)", "Decision", "Waiver", "Verified copy"},
        findings, images);
    string audit;
    for (auto& event : audit_) {
        events.push_back({event.finding_id, actions[static_cast<unsigned>(event.action)],
                          waivers[static_cast<unsigned>(event.waiver)], event.reviewer, event.timestamp,
                          event.rationale, event.board_sha256, event.scope_sha256});
        for (auto& cell : events.back())
            audit += to_string(cell.size()) + ":" + cell;
    }
    table(p, pdf, "Waiver audit",
          {"Finding", "Action", "State", "Reviewer", "Time", "Rationale", "Board", "Scope"}, events);
    p.html += "</html>\n";
    p.pdf = pdf14(pdf);
    string algorithm = signed_packet ? "Ed25519" : "none";
    p.manifest = "{\"algorithm\":\"" + algorithm + "\",\"audit_sha256\":\"" + input_sha256(audit) +
                 "\",\"board_sha256\":\"" + board_sha256_ + "\",\"html_sha256\":\"" +
                 input_sha256(p.html) + "\",\"pass_sha256\":[" + digests + "],\"pdf_sha256\":\"" +
                 input_sha256(p.pdf) + "\",\"revision_sha256\":\"" + revision_sha256_ +
                 "\",\"schema_version\":1,\"state\":\"" + p.state + "\"}\n";
    p.manifest_sha256 = input_sha256(p.manifest);
    return p;
}
SignOffPacket ReviewRoom::export_packet(const ReviewSigner& sign) const {
    auto p = render(bool(sign));
    if (sign) p.signature = sign(p.manifest_sha256);
    return p;
}
bool ReviewRoom::verify_packet(const SignOffPacket& p, const ReviewVerifier& verify) const {
    if (bool(verify) != p.signature.has_value()) return false;
    auto expected = render(bool(verify));
    return p.state == expected.state && p.html == expected.html && p.pdf == expected.pdf &&
           p.manifest == expected.manifest && p.manifest_sha256 == expected.manifest_sha256 &&
           (!verify || verify(expected.manifest_sha256, *p.signature));
}
} // namespace kr::ai_design
