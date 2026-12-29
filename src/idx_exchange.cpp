// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/idx_exchange.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;
constexpr std::size_t max_bytes = 16 * 1024 * 1024;
constexpr std::size_t max_items = 10000;
constexpr std::array kinds{"Outline", "Cutout", "MountingHole", "Component", "Keepout", "Keepin",
                           "HeightKeepout", "Bend"};
constexpr std::array shapes{"Pose", "Rect", "Circle", "Line", "Arc", "Polygon"};
constexpr std::array types{"Baseline", "SendChanges", "Response"};
constexpr std::array choices{"Accept", "Reject"};
constexpr auto frame = "board-x-right-y-down-nm-mdeg";

void check(bool good) {
    if (!good) throw std::invalid_argument("Invalid or unsupported IDX record.");
}

void token(const std::string& value) {
    check(!value.empty() && value.size() <= 128 &&
          value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.:") ==
              std::string::npos);
}

void digest(const std::string& value) {
    check(value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string::npos);
}

void validate(const IdxMessage& m) {
    check(m.version == "3.0" || m.version == "4.0");
    token(m.transaction);
    digest(m.board_sha256);
    digest(m.base_sha256);
    check(m.sequence > 0 && !m.items.empty() && m.items.size() <= max_items);
    if (m.type == IdxType::Response) {
        digest(m.proposal_sha256);
        check(m.decisions.size() == m.items.size());
    } else {
        check(m.proposal_sha256.empty() && m.decisions.empty());
    }
    std::size_t count = 0;
    for (const auto& [id, i] : m.items) {
        token(id);
        if (m.type == IdxType::Response) check(m.decisions.contains(id));
        if (!i.source.empty()) digest(i.source);
        const auto n = i.points.size();
        check(n > 0 && n <= 4096);
        count += n;
        check(count <= 100000);
        check(i.height >= 0 && i.drill >= 0 && i.angle >= -360000 && i.angle <= 360000);
        const bool pose = i.kind == IdxKind::Component || i.kind == IdxKind::MountingHole;
        check((i.shape == IdxShape::Pose) == pose);
        check(i.kind == IdxKind::MountingHole ? i.drill > 0 : i.drill == 0);
        if (!pose) check(!i.back && i.angle == 0);
        if (i.kind == IdxKind::HeightKeepout) check(i.height > 0);
        else if (i.kind != IdxKind::Component) check(i.height == 0);
        if (i.kind == IdxKind::Keepout) check(i.shape == IdxShape::Polygon);
        if (i.kind == IdxKind::Keepin || i.kind == IdxKind::HeightKeepout || i.kind == IdxKind::Bend)
            check(i.shape == IdxShape::Rect);
        if (pose) check(n == 1);
        else if (i.shape == IdxShape::Polygon) check(n >= 3);
        else if (i.shape == IdxShape::Arc) check(n == 3);
        else check(n == 2 && i.points[0] != i.points[1]);
        if (i.shape == IdxShape::Rect)
            check(i.points[0].x != i.points[1].x && i.points[0].y != i.points[1].y);
    }
}

std::string header(const IdxMessage& m) {
    return std::string(R"({"schema":"idx-1","frame":")") + frame + R"(","version":")" + m.version +
        R"(","type":")" + types.at(static_cast<size_t>(m.type)) + R"(","transaction":")" + m.transaction +
        R"(","sequence":)" + std::to_string(m.sequence) + R"(,"board_sha256":")" + m.board_sha256 +
        R"(","base_sha256":")" + m.base_sha256 + R"(","proposal_sha256":")" + m.proposal_sha256 + "\"}";
}

std::string item_json(const IdxMessage& m, const std::string& id, const IdxItem& item) {
    auto out = R"({"id":")" + id + R"(","kind":")" + kinds.at(static_cast<size_t>(item.kind)) +
        R"(","shape":")" + shapes.at(static_cast<size_t>(item.shape)) + R"(","points":[)";
    for (auto p : item.points) {
        if (out.back() != '[') out += ',';
        out += "[" + std::to_string(p.x) + "," + std::to_string(p.y) + "]";
    }
    out += R"(],"angle":)" + std::to_string(item.angle) + R"(,"height":)" + std::to_string(item.height) +
        R"(,"drill":)" + std::to_string(item.drill) + R"(,"back":)" + (item.back ? "true" : "false") +
        R"(,"locked":)" + (item.locked ? "true" : "false") + R"(,"source":")" + item.source + "\"";
    if (m.type == IdxType::Response)
        out += std::string(R"(,"decision":")") + choices.at(static_cast<size_t>(m.decisions.at(id))) + "\"";
    return out + "}";
}

const Json& field(const Json& parent, const char* key, Kind kind) {
    const auto it = parent.obj_val.find(key);
    check(it != parent.obj_val.end() && it->second.kind == kind);
    return it->second;
}

int integer(const Json& value) {
    check(value.is_int && value.int_val >= std::numeric_limits<int>::min() &&
          value.int_val <= std::numeric_limits<int>::max());
    return static_cast<int>(value.int_val);
}

template<class T, class Names>
T code(const Names& names, const std::string& name) {
    const auto it = std::find(names.begin(), names.end(), name);
    check(it != names.end());
    return static_cast<T>(it - names.begin());
}

std::string identifier(const std::string& id, int sequence) {
    return "<f:SystemScope>local</f:SystemScope><f:Number>" + id + "</f:Number><f:Sequence>" +
           std::to_string(sequence) + "</f:Sequence>";
}

// Ignore whitespace between elements only. The profile has no mixed content.
std::string compact(std::string_view xml) {
    check(xml.size() <= max_bytes && xml.find('&') == xml.npos && xml.find("<!") == xml.npos);
    std::string result;
    for (std::size_t i = 0; i < xml.size();) {
        if ((result.empty() || result.back() == '>') && detail::is_ascii_space(xml[i])) {
            while (i < xml.size() && detail::is_ascii_space(xml[i])) ++i;
            check(i == xml.size() || xml[i] == '<');
        } else {
            result += xml[i++];
        }
    }
    return result;
}

}  // namespace

std::string idx_json(const IdxMessage& m) {
    validate(m);
    std::string out = "{\"header\":" + header(m) + ",\"items\":[";
    for (const auto& [id, item] : m.items) {
        if (out.back() != '[') out += ',';
        out += item_json(m, id, item);
    }
    return out + "]}\n";
}

IdxMessage read_idx_json(std::string_view data) {
    check(data.size() <= max_bytes);
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(data).parse(root, error)) throw std::invalid_argument(error);
    const auto& h = field(root, "header", Kind::Object);
    auto text = [&](const char* key) { return field(h, key, Kind::String).str_val; };
    check(root.obj_val.size() == 2 && h.obj_val.size() == 9 && text("schema") == "idx-1" && text("frame") == frame);
    IdxMessage m;
    m.type = code<IdxType>(types, text("type"));
    m.version = text("version");
    m.transaction = text("transaction");
    m.sequence = integer(field(h, "sequence", Kind::Number));
    m.board_sha256 = text("board_sha256");
    m.base_sha256 = text("base_sha256");
    m.proposal_sha256 = text("proposal_sha256");
    for (const auto& row : field(root, "items", Kind::Array).arr_val) {
        check(row.obj_val.size() == (m.type == IdxType::Response ? 11u : 10u));
        const auto& id = field(row, "id", Kind::String).str_val;
        IdxItem item;
        item.kind = code<IdxKind>(kinds, field(row, "kind", Kind::String).str_val);
        item.shape = code<IdxShape>(shapes, field(row, "shape", Kind::String).str_val);
        for (const auto& p : field(row, "points", Kind::Array).arr_val) {
            check(p.arr_val.size() == 2);
            item.points.push_back({integer(p.arr_val[0]), integer(p.arr_val[1])});
        }
        item.source = field(row, "source", Kind::String).str_val;
        item.angle = integer(field(row, "angle", Kind::Number));
        item.height = integer(field(row, "height", Kind::Number));
        item.drill = integer(field(row, "drill", Kind::Number));
        item.back = field(row, "back", Kind::Bool).bool_val;
        item.locked = field(row, "locked", Kind::Bool).bool_val;
        check(m.items.emplace(id, std::move(item)).second);
        if (m.type == IdxType::Response)
            m.decisions[id] = code<IdxDecision>(choices, field(row, "decision", Kind::String).str_val);
    }
    validate(m);
    return m;
}

std::string idx_xml(const IdxMessage& m) {
    validate(m);
    const bool baseline = m.type == IdxType::Baseline;
    const auto ns = "http://www.prostep.org/ecad-mcad/edmd/" + m.version + "/";
    std::string out = "<?xml version=\""
        "1.0\" encoding=\"UTF-8\"?>\n"
        "<f:EDMDDataSet xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:f=\"" + ns +
        "foundation\" xmlns:p=\"" + ns + "pdm\" xmlns:v=\"" + ns + "property\" xmlns:a=\"" + ns +
        "administration\" xmlns:c=\"" + ns + "computational\">\n"
        "<f:Header><f:Name>" + m.transaction + "</f:Name><f:Description>" + header(m) +
        "</f:Description><f:CreatorName>HyperRoute</f:CreatorName><f:CreatorCompany>HyperRoute</f:CreatorCompany>"
        "<f:CreatorSystem>ECAD</f:CreatorSystem><f:PostProcessor>IDX</f:PostProcessor>"
        "<f:PostProcessorVersion>1</f:PostProcessorVersion>"
        "<f:CreationDateTime>1970-01-01T00:00:00Z</f:CreationDateTime></f:Header>\n"
        "<f:Body><f:System id=\"local\"><f:GlobalName>ECAD</f:GlobalName></f:System>"
        "<f:Person id=\"reviewer\"><a:SurName>Reviewer</a:SurName></f:Person>\n";
    for (const auto& [id, item] : m.items) {
        out += std::string("<f:Item><f:Name>") + kinds.at(static_cast<size_t>(item.kind)) +
            "</f:Name><f:Description>" + item_json(m, id, item) +
            "</f:Description><p:ItemType>single</p:ItemType><p:Identifier>" +
            identifier(id, m.sequence) + "</p:Identifier>";
        if (baseline) out += "<p:BaseLine><v:Value>true</v:Value></p:BaseLine>";
        if (m.type == IdxType::Response)
            out += std::string("<p:Accept><v:Value>") + (m.decisions.at(id) == IdxDecision::Accept ? "true" : "false") +
                   "</v:Value></p:Accept>";
        out += "</f:Item>\n";
    }
    out += "</f:Body>\n<f:ProcessInstruction xsi:type=\"c:EDMDProcessInstruction";
    if (baseline) out += "SendInformation\">";
    else {
        out += "SendChanges\"><c:Actor>reviewer</c:Actor>\n";
        for (const auto& entry : m.items)
            out += "<c:Changes xsi:type=\"c:EDMDChange\"><c:NewItem>" + identifier(entry.first, m.sequence) +
                   "</c:NewItem><c:PredecessorItem>" + identifier(entry.first, m.sequence - 1) +
                   "</c:PredecessorItem></c:Changes>\n";
    }
    out += "</f:ProcessInstruction>\n</f:EDMDDataSet>\n";
    check(out.size() <= max_bytes);
    return out;
}

IdxMessage read_idx_xml(std::string_view data) {
    // The local fields occupy the EDMD Description text. Reconstruct the entire
    // envelope and check every tag, identifier, predecessor and decision. There
    // is no general XML evaluator, entity resolver, URL or file lookup.
    const auto xml = compact(data);
    std::string_view rest = xml;
    constexpr std::string_view open = "<f:Description>", close = "</f:Description>";
    std::string json = "{\"header\":";
    std::size_t count = 0;
    for (;;) {
        const auto start = rest.find(open);
        if (start == rest.npos) break;
        rest.remove_prefix(start + open.size());
        const auto end = rest.find('<');
        check(end != rest.npos && rest.substr(end).starts_with(close) && count <= max_items);
        if (count == 1) json += ",\"items\":[";
        else if (count > 1) json += ',';
        json += rest.substr(0, end);
        rest.remove_prefix(end + close.size());
        ++count;
    }
    check(count >= 2);
    const auto message = read_idx_json(json + "]}");
    check(xml == compact(idx_xml(message)));
    return message;
}

}  // namespace kr
