// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/worker_protocol.hpp"

#include "kr/version.hpp"
#include "aperture_check.hpp"
#include "strict_json.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace kr::worker {
namespace {

using Json = detail::JsonValue;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid worker message");
}

const Json& field(const Json& root, const char* key, Json::Kind kind) {
    const auto it = root.obj_val.find(key);
    require(it != root.obj_val.end() && it->second.kind == kind);
    return it->second;
}

Id number(const Json& root, const char* key) {
    const auto& value = field(root, key, Json::Kind::Number);
    require(value.is_int && value.int_val > 0);
    return value.int_val;
}

// The envelope has exactly one object-valued member. Preserve its original
// number tokens and escapes for the Phase 2 parser, in any member order.
std::string_view payload(std::string_view bytes) {
    bool quoted = false;
    std::size_t start = 0;
    int depth = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const char c = bytes[i];
        if (quoted && c == '\\') ++i;
        else if (c == '"') quoted = !quoted;
        else if (!quoted && c == '{' && ++depth == 2) start = i;
        else if (!quoted && c == '}' && --depth == 1) return bytes.substr(start, i - start + 1);
    }
    throw std::invalid_argument("Missing worker payload");
}

constexpr std::array capabilities{"ping", "run_job", "cancel", "shutdown",
                                  "open_document", "close_document", "route_document", "activity"};
constexpr std::size_t legacy_count = 4;
constexpr std::size_t document_count = 7;

Id count(const Json& root, const char* key) {
    const auto& value = field(root, key, Json::Kind::Number);
    require(value.is_int && value.int_val >= 0);
    return value.int_val;
}

// StrictJsonParser decodes escapes. Also reject malformed raw UTF-8 and
// embedded NULs before passing a string to a filesystem API.
void check_text(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto first = static_cast<unsigned char>(s[i++]);
        require(first != 0);
        if (first < 128) continue;
        const std::size_t n = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        require(first >= 0xc2 && first <= 0xf4 && s.size() - i >= n);
        const auto next = static_cast<unsigned char>(s[i]);
        require(!(first == 0xe0 && next < 0xa0) && !(first == 0xed && next >= 0xa0) &&
                !(first == 0xf0 && next < 0x90) && !(first == 0xf4 && next >= 0x90));
        for (std::size_t j = 0; j < n; ++j) require((s[i++] & 0xc0) == 0x80);
    }
}

std::string quote(std::string_view s) {
    check_text(s);
    return detail::plot_json_string(s);
}

const std::string& text(const Json& root, const char* key) {
    const auto& s = field(root, key, Json::Kind::String).str_val;
    check_text(s);
    return s;
}

std::string decimal(double value) {
    require(std::isfinite(value));
    std::array<char, 32> buf{};
    const auto end = std::to_chars(buf.data(), buf.data() + buf.size(), value == 0 ? 0.0 : value);
    require(end.ec == std::errc{});
    return {buf.data(), end.ptr};
}

std::string length(double value) {
    require(value >= 0 && value <= 1e6);
    return decimal(value);
}

constexpr auto max_regions = activity::Snapshot{}.regions.size();

void parse_regions(const Json& root, DocumentProgress& p) {
    const auto& regions = field(root, "regions", Json::Kind::Array).arr_val;
    require(regions.size() <= max_regions);
    for (const auto& region : regions) {
        const auto& a = region.arr_val;
        require(region.kind == Json::Kind::Array && a.size() == 4);
        for (const auto& v : a) require(v.kind == Json::Kind::Number && std::isfinite(v.num_val));
        require(a[0].num_val <= a[2].num_val && a[1].num_val <= a[3].num_val);
        p.regions.push_back({a[0].num_val, a[1].num_val, a[2].num_val, a[3].num_val});
    }
}

std::string identity(const Document& doc) {
    require(doc.revision >= 0 && doc.document_id.size() <= 128);
    return R"("document_id":)" + quote(doc.document_id) + R"(,"revision":)" + std::to_string(doc.revision);
}

std::string_view status_name(const DocumentResult& r) {
    if (r.exit_code == kExitOk && r.status == JobStatus::Ok) return "ok";
    if (r.exit_code == kExitPartial && r.status == JobStatus::Partial) return "partial";
    if (r.exit_code == kExitPartial && r.status == JobStatus::Cancelled) return "cancelled";
    if (r.exit_code == kExitError && r.status == JobStatus::Error) return "error";
    throw std::invalid_argument("Invalid document status or exit code");
}

DocumentResult document_result(const Json& root) {
    require(root.obj_val.size() == 12);
    DocumentResult r;
    r.document = {text(root, "document_id"), count(root, "revision")};
    r.fingerprint = text(root, "fingerprint");
    const auto code = count(root, "exit_code");
    require(code <= kExitPartial);
    r.exit_code = static_cast<int>(code);
    const auto& status = text(root, "status");
    r.status = status == "cancelled" ? JobStatus::Cancelled : job_status(r.exit_code);
    require(status == status_name(r));
    r.error = text(root, "error");
    r.connections = count(root, "connections");
    r.connections_routed = count(root, "connections_routed");
    r.expansions = count(root, "expansions");
    r.board_cache_hit = field(root, "board_cache_hit", Json::Kind::Bool).bool_val;
    r.grid_cache_hit = field(root, "grid_cache_hit", Json::Kind::Bool).bool_val;
    const auto& artifacts = field(root, "artifacts", Json::Kind::Object);
    for (const auto& entry : artifacts.obj_val) {
        require(entry.first == "session" || entry.first == "report");
        r.artifacts.emplace(entry.first, text(artifacts, entry.first.c_str()));
    }
    return r;
}

void parse_route(const Json& root, DocumentRoute& route) {
    route.session = text(root, "session");
    route.report = text(root, "report");
    const auto threads = count(root, "threads");
    require(threads <= 1024);
    route.threads = static_cast<int>(threads);
    route.max_expansions = count(root, "max_expansions");
    for (const auto& net : field(root, "only_nets", Json::Kind::Array).arr_val) {
        require(net.kind == Json::Kind::String && !net.str_val.empty());
        check_text(net.str_val);
        route.only_nets.push_back(net.str_val);
    }
}

}  // namespace

std::string serialize_rules(const Rules& rules) {
    return R"({"min_clearance_um":)" + length(rules.min_clearance_um) +
           R"(,"edge_clearance_um":)" + length(rules.edge_clearance_um) +
           R"(,"hole_clearance_um":)" + length(rules.hole_clearance_um) +
           R"(,"hole_to_hole_um":)" + length(rules.hole_to_hole_um) + "}";
}

std::string serialize_document_result(const DocumentResult& r) {
    auto s = "{" + identity(r.document) + R"(,"fingerprint":)" + quote(r.fingerprint) +
             R"(,"status":)" + quote(status_name(r)) + R"(,"exit_code":)" + std::to_string(r.exit_code) +
             R"(,"error":)" + quote(r.error) + R"(,"connections":)" + std::to_string(r.connections) +
             R"(,"connections_routed":)" + std::to_string(r.connections_routed) +
             R"(,"expansions":)" + std::to_string(r.expansions) +
             R"(,"board_cache_hit":)" + (r.board_cache_hit ? "true" : "false") +
             R"(,"grid_cache_hit":)" + (r.grid_cache_hit ? "true" : "false") + R"(,"artifacts":{)";
    for (const auto& [key, path] : r.artifacts) {
        if (s.back() != '{') s += ',';
        s += quote(key) + ":" + quote(path);
    }
    return s + "}}";
}

std::string encode(const Message& m) {
    std::string s = R"({"v":1,"type":")";
    if (m.kind == Kind::Hello || m.kind == Kind::Ready) {
        s += m.kind == Kind::Hello ? "hello" : "ready";
        s += R"(","engine_version":")" KR_VERSION R"(","max_frame_bytes":)" +
             std::to_string(max_frame_bytes) + R"(,"capabilities":[)";
        const auto n = !m.documents ? legacy_count : m.overlay ? capabilities.size() : document_count;
        for (std::size_t i = 0; i < n; ++i) {
            if (i) s += ',';
            s += quote(capabilities[i]);
        }
        return s + "]}";
    }
    require(m.id > 0);
    const auto id = R"(","id":)" + std::to_string(m.id);
    if (m.kind == Kind::Cancel) return s + "cancel" + id + "}";
    if (m.kind == Kind::Result)
        s += "result" + id + R"(,"result":)" +
             (m.document_result ? serialize_document_result(*m.document_result) : serialize_job_result(m.result));
    else if (m.kind == Kind::Progress || m.kind == Kind::Heartbeat) {
        require(m.sequence > 0);
        s += "event" + id + R"(,"sequence":)" + std::to_string(m.sequence) + R"(,"event":")" +
             (m.kind == Kind::Progress ? "progress" : "heartbeat") + '"';
        if (m.progress) {
            const auto& p = *m.progress;
            s += R"(,"phase":)" + quote(p.phase) + R"(,"pass":)" + std::to_string(p.pass) +
                 R"(,"nets_in_conflict":)" + std::to_string(p.nets_in_conflict) +
                 R"(,"routed":)" + std::to_string(p.routed) + R"(,"total":)" + std::to_string(p.total) +
                 R"(,"expansions":)" + std::to_string(p.expansions) + R"(,"revision":)" + std::to_string(p.revision);
            if (!p.regions.empty()) {
                require(p.regions.size() <= max_regions);
                s += R"(,"regions":[)";
                for (const auto& r : p.regions) {
                    require(r.left <= r.right && r.top <= r.bottom);
                    if (s.back() != '[') s += ',';
                    s += "[" + decimal(r.left) + "," + decimal(r.top) + "," +
                         decimal(r.right) + "," + decimal(r.bottom) + "]";
                }
                s += ']';
            }
        }
    } else {
        s += "request" + id + R"(,"method":")";
        if (m.kind == Kind::RunJob) s += R"(run_job","job":)" + serialize_job_request(m.job);
        else if (m.kind == Kind::OpenDocument)
            s += R"(open_document","path":)" + quote(m.path) + R"(,"rules":)" + serialize_rules(m.rules);
        else if (m.kind == Kind::CloseDocument) s += R"(close_document",)" + identity(m.route.document);
        else if (m.kind == Kind::RouteDocument) {
            const auto& r = m.route;
            require(r.threads >= 0 && r.threads <= 1024 && r.max_expansions >= 0);
            s += R"(route_document",)" + identity(r.document) + R"(,"session":)" + quote(r.session) +
                 R"(,"report":)" + quote(r.report) + R"(,"threads":)" + std::to_string(r.threads) +
                 R"(,"max_expansions":)" + std::to_string(r.max_expansions) + R"(,"only_nets":[)";
            for (const auto& net : r.only_nets) {
                require(!net.empty());
                if (s.back() != '[') s += ',';
                s += quote(net);
            }
            s += ']';
        }
        else s += m.kind == Kind::Ping ? "ping\"" : "shutdown\"";
    }
    s += '}';
    check_frame_size(s.size());
    return s;
}

Message decode(std::string_view bytes) {
    check_frame_size(bytes.size());
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(root, error)) throw std::invalid_argument("Invalid worker JSON");
    require(number(root, "v") == 1);
    const auto& type = field(root, "type", Json::Kind::String).str_val;
    const auto size = root.obj_val.size();
    if (type == "hello" || type == "ready") {
        require(size == 5 && number(root, "max_frame_bytes") == static_cast<Id>(max_frame_bytes));
        require(field(root, "engine_version", Json::Kind::String).str_val == KR_VERSION);
        const auto& caps = field(root, "capabilities", Json::Kind::Array).arr_val;
        require(caps.size() == capabilities.size() || caps.size() == document_count || caps.size() == legacy_count);
        for (std::size_t i = 0; i < caps.size(); ++i) require(caps[i].str_val == capabilities[i]);
        Message hello(type == "hello" ? Kind::Hello : Kind::Ready);
        hello.documents = caps.size() >= document_count;
        hello.overlay = caps.size() == capabilities.size();
        return hello;
    }
    const Id id = number(root, "id");
    if (type == "cancel" && size == 3) return Message(Kind::Cancel, id);
    if (type == "event" && (size == 12 || size == 13) && text(root, "event") == "progress") {
        Message m(Kind::Progress, id, number(root, "sequence"));
        m.progress = DocumentProgress{id, m.sequence, count(root, "revision"), text(root, "phase"),
                                      count(root, "pass"), count(root, "nets_in_conflict"), count(root, "routed"),
                                      count(root, "total"), count(root, "expansions")};
        if (size == 13) parse_regions(root, *m.progress);
        return m;
    }
    if (type == "event" && size == 5) {
        const auto& name = field(root, "event", Json::Kind::String).str_val;
        require(name == "progress" || name == "heartbeat");
        return Message(name == "progress" ? Kind::Progress : Kind::Heartbeat, id, number(root, "sequence"));
    }
    if (type == "result" && size == 4) {
        const auto& result = field(root, "result", Json::Kind::Object);
        Message m(Kind::Result, id);
        if (result.obj_val.contains("document_id")) m.document_result = document_result(result);
        else m.result = parse_job_result(payload(bytes));
        return m;
    }
    require(type == "request");
    const auto& method = field(root, "method", Json::Kind::String).str_val;
    if (size == 4 && method == "ping") return Message(Kind::Ping, id);
    if (size == 4 && method == "shutdown") return Message(Kind::Shutdown, id);
    if (size == 6 && method == "open_document") {
        Message m(Kind::OpenDocument, id);
        m.path = text(root, "path");
        const auto& rules = field(root, "rules", Json::Kind::Object);
        require(rules.obj_val.size() == 4);
        const auto rule = [&](const char* key) {
            const double v = field(rules, key, Json::Kind::Number).num_val;
            require(v >= 0 && v <= 1e6);
            return v;
        };
        m.rules = {rule("min_clearance_um"), rule("edge_clearance_um"), rule("hole_clearance_um"),
                   rule("hole_to_hole_um")};
        return m;
    }
    if ((size == 6 && method == "close_document") || (size == 11 && method == "route_document")) {
        Message m(method == "close_document" ? Kind::CloseDocument : Kind::RouteDocument, id);
        m.route.document = {text(root, "document_id"), count(root, "revision")};
        require(m.route.document.document_id.size() <= 128);
        if (m.kind == Kind::RouteDocument) parse_route(root, m.route);
        return m;
    }
    require(size == 5 && method == "run_job");
    field(root, "job", Json::Kind::Object);
    Message m(Kind::RunJob, id);
    m.job = parse_job_request(payload(bytes));
    return m;
}

}  // namespace kr::worker
