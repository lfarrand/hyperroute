// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_native_worker_protocol.hpp"
#include "strict_json.hpp"
#include "kr/ai_tool_reasoning_loop.hpp"
#include "kr/input_sha256.hpp"

#include <cstdlib>
#include <fstream>
#include <map>

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <objbase.h>
#include <sddl.h>
#include <userenv.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kr::ai_worker_proto {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Value = detail::JsonValue;
using Kind = Value::Kind;
constexpr std::array ops{"probe_capabilities", "load_model", "infer_stream", "cancel",
                         "onnx_score",         "self_test",  "shutdown", "prewarm_board",
                         "load_vision", "infer_vision", "evict_kv", "restore_kv", "engineering", "yield_kv"};
constexpr std::array events{"capabilities", "loaded", "token", "done", "score", "self_test", "shutdown", "error",
                            "token_delta", "tool_start", "tool_progress", "tool_complete", "cancelled"};

void check(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid native worker frame");
}

void io(bool ok) {
    if (!ok) throw std::runtime_error("Native worker transport failed");
}

template <class T, std::size_t N> T lookup(const std::array<const char*, N>& names, const std::string& name) {
    auto it = std::find(names.begin(), names.end(), name);
    check(it != names.end());
    return static_cast<T>(it - names.begin());
}

bool utf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        unsigned c = static_cast<unsigned char>(s[i++]);
        if (c < 128) continue;
        if (c < 194 || c > 244) return false;
        int n = c < 224 ? 1 : c < 240 ? 2 : 3;
        unsigned cp = c & (63U >> n);
        for (int j = 0; j < n; ++j) {
            if (i == s.size()) return false;
            unsigned b = static_cast<unsigned char>(s[i++]);
            if ((b & 192U) != 128) return false;
            cp = (cp << 6) | (b & 63U);
        }
        if ((n == 2 && cp < 2048) || (n == 3 && cp < 65536) || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
            return false;
    }
    return true;
}

std::string quote(std::string_view text) {
    check(utf8(text));
    std::string out = "\"";
    for (char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 32) {
            constexpr char hex[] = "0123456789abcdef";
            out += "\\u00";
            out += hex[u >> 4];
            out += hex[u & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
    }
    out += '"';
    return out;
}

template <class T> std::string number(T f) {
    check(std::isfinite(f));
    char buf[64];
    auto result = std::to_chars(buf, buf + sizeof(buf), f);
    check(result.ec == std::errc{});
    return {buf, result.ptr};
}

struct Frame {
    Value root;
    explicit Frame(std::string_view line, std::string* request_id = nullptr) {
        std::string error;
        check(line.size() <= max_line && line.find('\n') == line.npos && utf8(line) &&
              detail::StrictJsonParser(line).parse(root, error));
        if (request_id) {
            const auto id = str("id", "");
            check(id.size() <= 128);
            *request_id = id;
        }
        integer("protocol_version", protocol_version, protocol_version);
    }
    const Value& field(const char* key, Kind kind) const {
        auto it = root.obj_val.find(key);
        check(it != root.obj_val.end() && it->second.kind == kind);
        return it->second;
    }
    std::string str(const char* key, const char* fallback = nullptr) const {
        if (fallback && !root.obj_val.contains(key)) return fallback;
        auto& s = field(key, Kind::String).str_val;
        check(s.find('\0') == s.npos);
        return s;
    }
    int integer(const char* key, int low, int high, int fallback = -1) const {
        if (fallback >= 0 && !root.obj_val.contains(key)) return fallback;
        auto& v = field(key, Kind::Number);
        check(v.is_int && v.int_val >= low && v.int_val <= high);
        return static_cast<int>(v.int_val);
    }
    std::uint64_t bytes(const char* key) const {
        if (!root.obj_val.contains(key)) return 0;
        const auto& v = field(key, Kind::Number);
        check(v.is_int && v.int_val >= 0);
        return static_cast<std::uint64_t>(v.int_val);
    }
    bool optional_flag(const char* key) const { return root.obj_val.contains(key) && flag(key); }
    double metric(const char* key) const {
        if (!root.obj_val.contains(key)) return 0;
        auto n = field(key, Kind::Number).num_val;
        check(n >= 0 && std::isfinite(n));
        return n;
    }
    bool flag(const char* key) const { return field(key, Kind::Bool).bool_val; }
};

float fp32(const Value& v) {
    check(v.kind == Kind::Number && std::abs(v.num_val) <= std::numeric_limits<float>::max());
    return static_cast<float>(v.num_val);
}

std::string start(const std::string& id) {
    check(id.size() <= 128);
    return "{\"protocol_version\":" + std::to_string(protocol_version) + ",\"id\":" + quote(id);
}
std::string finish(std::string out) {
    check(out.size() < max_line);
    out += '}';
    return out;
}
const char* boolean(bool b) { return b ? "true" : "false"; }
} // namespace

namespace {
namespace fs = std::filesystem;
constexpr auto provider_dll = "onnxruntime_vitisai_ep.dll";

bool local_entry(const fs::path& p) {
#ifdef _WIN32
    return p.root_name().native().size() == 2 &&
           !(GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return !fs::is_symlink(fs::symlink_status(p));
#endif
}

std::string dll_digest(const fs::path& path) {
    io(local_entry(path) && fs::is_regular_file(path));
    const auto size = fs::file_size(path);
    io(size && size <= 512ULL * 1024 * 1024);
    std::ifstream file(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    io(file.read(bytes.data(), static_cast<std::streamsize>(size)) && file.peek() == EOF);
    return input_sha256(bytes);
}

bool no_spaces(const fs::path& path) {
    return path.generic_u8string().find_first_of(u8" \t\r\n") == std::u8string::npos;
}
} // namespace

bool is_xdna2(std::string_view id) {
    constexpr std::string_view prefix = "PCI\\VEN_1022&DEV_17F0";
    return id.size() >= prefix.size() &&
           (id.size() == prefix.size() || id[prefix.size()] == '&' || id[prefix.size()] == '\\') &&
           std::equal(prefix.begin(), prefix.end(), id.begin(), [](char a, char b) {
               return a == (b >= 'a' && b <= 'z' ? b - 'a' + 'A' : b);
           });
}

NpuInfo npu_policy(bool xdna2, bool strict_fp32) {
    NpuInfo result;
    result.detected = xdna2;
    if (xdna2) result.vendor = "AMD";
    if (strict_fp32) {
        result.precision_mode = "FP32_CPU";
        result.fallback_reason = "strict_fp32_avoids_bfp16_lowering";
    } else if (!xdna2) {
        result.fallback_reason = "xdna2_not_detected";
    }
    return result;
}

fs::path vitisai_override() {
#ifdef _WIN32
    std::wstring value(32768, L'\0');
    const auto size = GetEnvironmentVariableW(L"KR_VITISAI_EP_DIR", value.data(), static_cast<DWORD>(value.size()));
    if (!size || size >= value.size()) return {};
    value.resize(size);
    return fs::path(value);
#else
    const auto* value = std::getenv("KR_VITISAI_EP_DIR");
    return value ? fs::path(value) : fs::path{};
#endif
}

fs::path discover_vitisai(const fs::path& windows_apps, const fs::path& override_dir) {
    std::vector<fs::path> roots;
    if (!override_dir.empty()) {
        if (!override_dir.is_absolute()) return {};
        roots.push_back(override_dir);
    } else {
        if (!windows_apps.is_absolute()) return {};
        std::error_code ec;
        for (fs::directory_iterator it(windows_apps, ec), end; !ec && it != end; it.increment(ec))
            if (it->path().filename().u8string().starts_with(u8"WindowsWorkload.EP.AMD.VitisAI.Framework."))
                roots.push_back(it->path());
        std::sort(roots.rbegin(), roots.rend());
    }
    for (const auto& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec) || !local_entry(root)) continue;
        fs::path best;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            const auto& path = it->path();
            if (!local_entry(path) || it.depth() > 8) {
                it.disable_recursion_pending();
                continue;
            }
            if (path.filename() == provider_dll && it->is_regular_file(ec) && (best.empty() || path < best))
                best = path;
        }
        if (!best.empty()) return best;
    }
    return {};
}

// The trusted installation and worker-private cache have no other writers.
// Include sidecars in the key. Never reuse a partial, modified or augmented set.
fs::path stage_vitisai(const fs::path& dll, const fs::path& cache) {
    io(dll.is_absolute() && dll.filename() == provider_dll && cache.is_absolute() && no_spaces(cache));
    io(local_entry(dll.parent_path()));
    std::map<fs::path, std::string> files;
    for (const auto& entry : fs::directory_iterator(dll.parent_path())) {
        auto ext = entry.path().extension().string();
        for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (ext == ".dll" || ext == ".exe") {
            io(no_spaces(entry.path().filename()));
            files.emplace(entry.path().filename(), dll_digest(entry.path()));
        }
    }
    io(files.contains(dll.filename()));
    std::string manifest;
    for (const auto& [name, hash] : files) {
        const auto utf8_name = name.u8string();
        manifest.append(utf8_name.begin(), utf8_name.end());
        manifest += '\0';
        manifest += hash;
    }
    io(cache == cache.lexically_normal());
    auto current = cache.root_path();
    for (const auto& part : cache.relative_path()) {
        current /= part;
        if (fs::symlink_status(current).type() == fs::file_type::not_found) fs::create_directory(current);
        io(local_entry(current) && fs::is_directory(current));
    }
    io(no_spaces(fs::canonical(cache)));
    const auto stage = cache / input_sha256(manifest);
    fs::create_directory(stage);
    io(local_entry(stage));
    // An interrupted copy may have left only part of the set. Fill gaps
    // without overwriting any existing file, then verify the entire directory.
    for (const auto& entry : files) {
        const auto dest = stage / entry.first;
        if (fs::symlink_status(dest).type() == fs::file_type::not_found)
            fs::copy_file(dll.parent_path() / entry.first, dest, fs::copy_options::skip_existing);
    }
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(stage)) {
        const auto it = files.find(entry.path().filename());
        io(it != files.end() && fs::hard_link_count(entry.path()) == 1 && dll_digest(entry.path()) == it->second);
        ++count;
    }
    io(count == files.size());
    return stage / dll.filename();
}

bool probe_answer(std::string_view json, std::string_view expected_net) {
    Value value;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(value, error) || value.kind != Kind::Object ||
        value.obj_val.size() != 1 || !value.obj_val.contains("net")) return false;
    const auto& net = value.obj_val.at("net");
    return expected_net.empty() ? net.kind == Kind::Null :
           net.kind == Kind::String && net.str_val == expected_net;
}

std::string encode(const Request& r) {
    auto out = start(r.id) + ",\"op\":" + quote(ops.at(static_cast<std::size_t>(r.op)));
    if (r.op == Operation::load_model || r.op == Operation::onnx_score)
        out += ",\"pack_path\":" + quote(r.pack_path) + ",\"sha256\":" + quote(r.sha256);
    if (r.gpu_budget_bytes && (r.op == Operation::load_model || r.op == Operation::prewarm_board))
        out += ",\"gpu_budget_bytes\":" + std::to_string(*r.gpu_budget_bytes);
    if (r.stream_events) out += ",\"stream_events\":true";
    if (r.strict_fp32) out += ",\"strict_fp32\":true";
    if (r.op == Operation::onnx_score && r.int8_qdq) out += ",\"int8_qdq\":true";
    if (r.op == Operation::engineering) {
        out += ",\"prompt\":" + quote(r.prompt) + ",\"snapshot\":" + quote(r.snapshot) +
               ",\"max_steps\":" + std::to_string(r.max_steps);
        if (!r.replay.empty()) {
            out += ",\"replay\":[";
            for (const auto& frame : r.replay) {
                if (out.back() != '[') out += ',';
                out += quote(frame);
            }
            out += ']';
        }
    } else if (r.op == Operation::evict_kv || r.op == Operation::restore_kv) {
        out += ",\"board_sha256\":" + quote(r.board_sha256) + ",\"slot_id\":" + std::to_string(r.slot_id);
        if (r.op == Operation::evict_kv) out += ",\"storage\":" + quote(r.storage);
    } else if (r.op == Operation::load_model) {
        out += ",\"kv_type\":" + quote(r.kv_type) + ",\"n_cpu_moe\":" + std::to_string(r.n_cpu_moe);
        if (r.flash_attn) out += std::string(",\"flash_attn\":") + boolean(*r.flash_attn);
        out += ",\"backend\":" + quote(r.backend) + ",\"context_size\":" + std::to_string(r.context_size) +
               ",\"kv_slots\":" + std::to_string(r.kv_slots) +
               ",\"draft_model_path\":" + quote(r.draft_model_path) + ",\"draft_sha256\":" + quote(r.draft_sha256);
    } else if (r.op == Operation::load_vision) {
        out += ",\"mmproj_path\":" + quote(r.mmproj_path) + ",\"expected_sha256\":" + quote(r.expected_sha256);
    } else if (r.op == Operation::prewarm_board) {
        if (r.persist_prefix) out += ",\"persist_prefix\":true";
        out += ",\"board_sha256\":" + quote(r.board_sha256) + ",\"prefix_text\":" + quote(r.prefix_text) +
               ",\"slot_id\":" + std::to_string(r.slot_id);
    } else if (r.op == Operation::infer_stream || r.op == Operation::infer_vision) {
        out += ",\"board_sha256\":" + quote(r.board_sha256) + ",\"prompt\":" + quote(r.prompt) +
               ",\"grammar\":" + quote(r.grammar) + ",\"max_tokens\":" + std::to_string(r.max_tokens) +
               ",\"temperature\":0,\"seed\":0";
        if (r.op == Operation::infer_stream) {
            if (r.prefix_reuse) out += ",\"prefix_reuse\":true";
            out += ",\"speculative_k\":" + std::to_string(r.speculative_k);
        } else {
            out += ",\"image_path\":" + quote(r.image_path) + ",\"rgba_hex\":" + quote(r.rgba_hex) +
                   ",\"image_width\":" + std::to_string(r.image_width) +
                   ",\"image_height\":" + std::to_string(r.image_height) +
                   ",\"geometry_context\":" + quote(r.geometry_context) + ",\"roi_bounds_mm\":[";
            for (auto v : r.roi_bounds_mm) {
                if (out.back() != '[') out += ',';
                out += number(v);
            }
            out += ']';
        }
    } else if (r.op == Operation::onnx_score) {
        if (!r.tensors.empty()) {
            check(r.features.empty() && r.tensors.size() <= 16);
            out += ",\"tensors\":[";
            for (const auto& t : r.tensors) {
                if (out.back() != '[') out += ',';
                check(!t.name.empty() && t.name.size() <= 128 && !t.shape.empty() && t.shape.size() <= 8);
                std::size_t expected = 1;
                out += "{\"name\":" + quote(t.name) + ",\"shape\":[";
                for (auto dim : t.shape) {
                    check(dim > 0 && static_cast<std::size_t>(dim) <= (1u << 20) / expected);
                    expected *= static_cast<std::size_t>(dim);
                    if (out.back() != '[') out += ',';
                    out += std::to_string(dim);
                }
                check(t.data.size() == expected);
                out += "],\"data\":[";
                for (auto v : t.data) {
                    if (out.back() != '[') out += ',';
                    out += number(v);
                }
                out += "]}";
            }
            out += ']';
        } else {
            out += ",\"features\":[";
            for (auto f : r.features) {
                if (out.back() != '[') out += ',';
                out += number(f);
            }
            out += ']';
        }
    }
    return finish(std::move(out));
}

Request decode_request(std::string_view line, std::string* request_id, bool* unknown_operation) {
    if (request_id) request_id->clear();
    if (unknown_operation) *unknown_operation = false;
    Frame f(line, request_id);
    Request r;
    auto op = f.str("op");
    if (op == "probe") op = "probe_capabilities";
    if (op == "probe_capabilities" || op == "onnx_score") r.strict_fp32 = f.optional_flag("strict_fp32");
    if (op == "onnx_score") r.int8_qdq = f.optional_flag("int8_qdq");
    if (unknown_operation) *unknown_operation = std::find(ops.begin(), ops.end(), op) == ops.end();
    r.op = lookup<Operation>(ops, op);
    r.stream_events = f.optional_flag("stream_events");
    check(!r.stream_events || r.op == Operation::infer_stream || r.op == Operation::engineering);
    r.id = f.str("id", "");
    if (f.root.obj_val.contains("gpu_budget_bytes")) r.gpu_budget_bytes = f.bytes("gpu_budget_bytes");
    if (f.root.obj_val.contains("request_id")) {
        auto alias = f.str("request_id");
        check(!f.root.obj_val.contains("id") || alias == r.id);
        r.id = std::move(alias);
    }
    check(r.id.size() <= 128);
    if (r.op == Operation::load_model || r.op == Operation::onnx_score) {
        r.pack_path = f.str("pack_path", "");
        r.sha256 = f.str("sha256", "");
    }
    if (r.op == Operation::engineering) {
        r.prompt = f.str("prompt");
        r.snapshot = f.str("snapshot");
        for (const auto& field : f.root.obj_val) {
            const auto& name = field.first;
            check(name == "protocol_version" || name == "op" || name == "id" || name == "request_id" ||
                  name == "stream_events" || name == "snapshot" || name == "prompt" || name == "max_steps" || name == "replay");
        }
        check(!r.id.empty() && !r.prompt.empty() && r.prompt.size() <= 16384 && !r.snapshot.empty());
        r.board_sha256 = input_sha256(r.snapshot);
        r.max_steps = f.integer("max_steps", 1, static_cast<int>(ai_reasoning::hard_step_limit), 6);
        if (f.root.obj_val.contains("replay")) {
            const auto& frames = f.field("replay", Kind::Array).arr_val;
            check(!frames.empty() && frames.size() <= static_cast<std::size_t>(r.max_steps));
            for (const auto& frame : frames) {
                check(frame.kind == Kind::String && frame.str_val.size() <= 512);
                r.replay.push_back(frame.str_val);
            }
        }
    } else if (r.op == Operation::load_model) {
        r.kv_type = f.str("kv_type", "f16");
        check(r.kv_type == "f16" || r.kv_type == "q8_0" || r.kv_type == "q4_0");
        if (f.root.obj_val.contains("flash_attn")) r.flash_attn = f.flag("flash_attn");
        check(r.kv_type == "f16" || r.flash_attn.value_or(true));
        r.n_cpu_moe = f.integer("n_cpu_moe", -1, 65536, 0);
        r.backend = f.str("backend", "auto");
        r.context_size = f.integer("context_size", 32, 131072, r.context_size);
        r.kv_slots = f.integer("kv_slots", 1, 16, r.kv_slots);
        check(r.kv_slots * r.context_size <= 262144);
        r.draft_model_path = f.str("draft_model_path", "");
        r.draft_sha256 = f.str("draft_sha256", "");
    } else if (r.op == Operation::load_vision) {
        r.mmproj_path = f.str("mmproj_path");
        r.expected_sha256 = f.str("expected_sha256");
    } else if (r.op == Operation::infer_stream || r.op == Operation::infer_vision ||
               r.op == Operation::evict_kv || r.op == Operation::restore_kv || r.op == Operation::prewarm_board) {
        r.board_sha256 = f.str("board_sha256");
        check(!r.id.empty() && r.board_sha256.size() == 64 &&
              r.board_sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
        if (r.op == Operation::evict_kv || r.op == Operation::restore_kv) {
            r.slot_id = f.integer("slot_id", 0, 0, 0);
            r.storage = f.str("storage", "ram");
            check(r.storage == "ram" || r.storage == "nvme" || r.storage == "disk");
            return r;
        }
        if (r.op == Operation::prewarm_board) {
            r.persist_prefix = f.optional_flag("persist_prefix");
            r.prefix_text = f.str("prefix_text");
            r.slot_id = f.integer("slot_id", 0, 0, 0);
            return r;
        }
        if (r.op == Operation::infer_stream) {
            r.prefix_reuse = f.optional_flag("prefix_reuse");
            r.speculative_k = f.integer("speculative_k", 0, 16, r.speculative_k);
        } else {
            r.image_path = f.str("image_path", "");
            r.rgba_hex = f.str("rgba_hex", "");
            r.image_width = f.integer("image_width", 0, 131072, 0);
            r.image_height = f.integer("image_height", 0, 131072, 0);
            r.geometry_context = f.str("geometry_context", "");
            const auto& bounds = f.field("roi_bounds_mm", Kind::Array).arr_val;
            check(bounds.size() == 4);
            for (const auto& v : bounds) r.roi_bounds_mm.push_back(fp32(v));
            check(r.roi_bounds_mm[0] < r.roi_bounds_mm[2] && r.roi_bounds_mm[1] < r.roi_bounds_mm[3]);
        }
        r.prompt = f.str("prompt", "");
        r.grammar = f.str("grammar", "");
        r.max_tokens = f.integer("max_tokens", 1, 32768, r.max_tokens);
        check(r.grammar.size() <= 65536);
        if (f.root.obj_val.contains("temperature")) check(f.field("temperature", Kind::Number).num_val == 0);
        f.integer("seed", 0, 0, 0);
    } else if (r.op == Operation::cancel) {
        check(!r.id.empty());
    } else if (r.op == Operation::onnx_score) {
        if (f.root.obj_val.contains("features")) {
            const auto& a = f.field("features", Kind::Array).arr_val;
            check(a.size() <= 65536);
            for (const auto& v : a)
                r.features.push_back(fp32(v));
        }
        if (f.root.obj_val.contains("tensors")) {
            const auto& arr = f.field("tensors", Kind::Array).arr_val;
            check(!arr.empty() && arr.size() <= 16);
            std::vector<std::string> seen;
            for (const auto& item : arr) {
                check(item.kind == Kind::Object);
                const auto& obj = item.obj_val;
                auto it_name = obj.find("name");
                auto it_shape = obj.find("shape");
                auto it_data = obj.find("data");
                check(it_name != obj.end() && it_name->second.kind == Kind::String &&
                      it_shape != obj.end() && it_shape->second.kind == Kind::Array &&
                      it_data != obj.end() && it_data->second.kind == Kind::Array);
                NamedTensor t;
                t.name = it_name->second.str_val;
                check(!t.name.empty() && t.name.size() <= 128 &&
                      std::find(seen.begin(), seen.end(), t.name) == seen.end());
                seen.push_back(t.name);
                const auto& dims = it_shape->second.arr_val;
                check(!dims.empty() && dims.size() <= 8);
                std::size_t expected = 1;
                for (const auto& d : dims) {
                    check(d.kind == Kind::Number && d.is_int && d.int_val > 0 &&
                          static_cast<std::size_t>(d.int_val) <= (1u << 20) / expected);
                    t.shape.push_back(d.int_val);
                    expected *= static_cast<std::size_t>(d.int_val);
                }
                const auto& vals = it_data->second.arr_val;
                check(vals.size() == expected);
                t.data.reserve(expected);
                for (const auto& v : vals) t.data.push_back(fp32(v));
                r.tensors.push_back(std::move(t));
            }
            check(r.features.empty());
        }
    }
    return r;
}

std::string encode(const Response& r) {
    auto out = start(r.id) + ",\"event\":" + quote(events.at(static_cast<std::size_t>(r.event)));
    if (r.sequence) out += ",\"sequence\":" + std::to_string(r.sequence);
    if (r.event == Event::capabilities || r.event == Event::self_test) {
        out += ",\"sandbox_enforced\":";
        out += boolean(r.sandbox_enforced);
        out += ",\"fixture\":";
        out += boolean(r.fixture);
        out += ",\"chat_user\":";
        out += boolean(r.chat_user);
        out += ",\"locality\":" + quote(r.locality);
    }
    if (r.event == Event::loaded || r.event == Event::capabilities) {
        out += ",\"kv_type\":" + quote(r.plan.kv_type) +
               ",\"flash_attn_mode\":" + quote(r.plan.flash_attn_mode) +
               ",\"n_cpu_moe\":" + std::to_string(r.plan.n_cpu_moe) +
               ",\"kv_bytes\":" + std::to_string(r.plan.kv_bytes) +
               ",\"fp16_bytes\":" + std::to_string(r.plan.fp16_bytes) +
               ",\"cpu_expert_bytes\":" + std::to_string(r.plan.cpu_expert_bytes);
        if (r.plan.flash_attn_mode != "auto")
            out += std::string(",\"flash_attn\":") + boolean(r.plan.flash_attn_mode == "on");
    }
    if (r.event == Event::capabilities || r.event == Event::score) {
        out += std::string(",\"npu_detected\":") + boolean(r.npu.detected) +
               ",\"npu_vendor\":" + quote(r.npu.vendor) + ",\"npu_ep\":" + quote(r.npu.ep) +
               ",\"npu_staged_path\":" + quote(r.npu.staged_path) +
               ",\"npu_precision_mode\":" + quote(r.npu.precision_mode) +
               ",\"npu_fallback_reason\":" + quote(r.npu.fallback_reason);
    }
    if (r.vram_total_bytes) {
        out += ",\"vram_total_bytes\":" + std::to_string(r.vram_total_bytes) +
               ",\"vram_used_bytes\":" + std::to_string(r.vram_used_bytes);
    }
    if (!r.kv_residency.empty())
        out += ",\"kv_residency\":" + quote(r.kv_residency) +
               ",\"snapshot_bytes\":" + std::to_string(r.snapshot_bytes);
    switch (r.event) {
    case Event::capabilities:
        out += ",\"recommended_tier\":" + quote(r.recommended_tier) +
               ",\"kv_quant_supported\":" + boolean(r.kv_quant_supported) +
               ",\"moe_offload_supported\":" + boolean(r.moe_offload_supported);
        out += ",\"llamacpp\":";
        out += boolean(r.llamacpp);
        out += ",\"mtmd\":";
        out += boolean(r.mtmd);
        out += ",\"onnxruntime\":";
        out += boolean(r.onnxruntime);
        out += ",\"devices\":[";
        for (const auto& d : r.devices) {
            if (out.back() != '[') out += ',';
            out += quote(d);
        }
        out += ']';
        break;
    case Event::self_test:
        out += ",\"runtime_ok\":";
        out += boolean(r.runtime_ok);
        out += ",\"model_loaded\":";
        out += boolean(r.model_loaded);
        out += ",\"grounded_json\":";
        out += boolean(r.grounded_json);
        out += ",\"missing_input_refused\":";
        out += boolean(r.missing_input_refused);
        break;
    case Event::tool_start:
    case Event::tool_progress:
    case Event::tool_complete:
        out += ",\"tool\":" + quote(r.tool) + ",\"phase\":" + quote(r.phase) +
               ",\"arguments\":" + quote(r.arguments) + ",\"snapshot_sha256\":" + quote(r.snapshot_sha256);
        if (r.event == Event::tool_complete)
            out += ",\"engineering_answer\":" + quote(r.engineering_answer);
        break;
    case Event::cancelled:
    case Event::done:
        if (!r.engineering_answer.empty())
            out += ",\"engineering_answer\":" + quote(r.engineering_answer) +
                   ",\"snapshot_sha256\":" + quote(r.snapshot_sha256);
        out += ",\"kv_cache_hit\":";
        out += boolean(r.kv_cache_hit);
        out += ",\"cancelled\":";
        out += boolean(r.cancelled);
        out += ",\"prewarmed\":";
        out += boolean(r.prewarmed);
        out += ",\"prewarm_cancelled\":";
        out += boolean(r.prewarm_cancelled);
        out += ",\"speculative_enabled\":";
        out += boolean(r.speculative_enabled);
        if (r.speculative_fallback) out += ",\"speculative_fallback\":true";
        if (r.restored_prefix) out += ",\"restored_prefix\":true";
        if (!r.token_ids_sha256.empty()) out += ",\"token_ids_sha256\":" + quote(r.token_ids_sha256);
        out += ",\"speculative_draft_tokens\":" + std::to_string(r.speculative_draft_tokens) +
               ",\"speculative_accepted_tokens\":" + std::to_string(r.speculative_accepted_tokens) +
               ",\"speculative_acceptance_rate\":" + number(r.speculative_acceptance_rate) +
               ",\"tokens_per_sec\":" + number(r.tokens_per_sec);
        out += ",\"reused_tokens\":" + std::to_string(r.reused_tokens) +
               ",\"generated_tokens\":" + std::to_string(r.generated_tokens);
        break;
    case Event::token_delta:
    case Event::token:
        out += ",\"token\":" + quote(r.token) + ",\"generated_tokens\":" + std::to_string(r.generated_tokens);
        break;
    case Event::score:
        out += ",\"score\":" + number(r.score);
        if (!r.scores.empty()) {
            out += ",\"scores\":[";
            for (auto s : r.scores) {
                if (out.back() != '[') out += ',';
                out += number(s);
            }
            out += ']';
        }
        break;
    case Event::error:
        out += ",\"error\":" + quote(r.error);
        break;
    case Event::loaded:
        out += ",\"backend\":" + quote(r.backend);
        break;
    case Event::shutdown:
        break;
    }
    return finish(std::move(out));
}

Response decode_response(std::string_view line) {
    Frame f(line);
    Response r;
    r.event = lookup<Event>(events, f.str("event"));
    if (f.root.obj_val.contains("sequence")) r.sequence = f.integer("sequence", 1, 1000000);
    check(r.event < Event::token_delta || r.sequence > 0);
    r.id = f.str("id");
    check(r.id.size() <= 128);
    if (r.event == Event::capabilities || r.event == Event::self_test) {
        r.sandbox_enforced = f.flag("sandbox_enforced");
        r.fixture = f.flag("fixture");
        r.chat_user = f.optional_flag("chat_user");
        r.locality = f.str("locality");
    }
    r.kv_residency = f.str("kv_residency", "");
    r.snapshot_bytes = f.bytes("snapshot_bytes");
    r.vram_total_bytes = f.bytes("vram_total_bytes");
    r.vram_used_bytes = f.bytes("vram_used_bytes");
    check(r.vram_used_bytes <= r.vram_total_bytes);
    if (r.event == Event::loaded || r.event == Event::capabilities) {
        r.plan.kv_type = f.str("kv_type", "f16");
        r.plan.flash_attn_mode = f.str("flash_attn_mode", "auto");
        r.plan.n_cpu_moe = f.integer("n_cpu_moe", 0, 65536, 0);
        r.plan.kv_bytes = f.bytes("kv_bytes");
        r.plan.fp16_bytes = f.bytes("fp16_bytes");
        r.plan.cpu_expert_bytes = f.bytes("cpu_expert_bytes");
    }
    if (r.event == Event::capabilities || r.event == Event::score) {
        r.npu.detected = f.optional_flag("npu_detected");
        r.npu.vendor = f.str("npu_vendor", "");
        r.npu.ep = f.str("npu_ep", "");
        r.npu.staged_path = f.str("npu_staged_path", "");
        r.npu.precision_mode = f.str("npu_precision_mode", "");
        r.npu.fallback_reason = f.str("npu_fallback_reason", "");
    }
    switch (r.event) {
    case Event::capabilities:
        r.recommended_tier = f.str("recommended_tier", "");
        r.kv_quant_supported = f.optional_flag("kv_quant_supported");
        r.moe_offload_supported = f.optional_flag("moe_offload_supported");
        r.llamacpp = f.flag("llamacpp");
        r.mtmd = f.optional_flag("mtmd");
        r.onnxruntime = f.flag("onnxruntime");
        for (const auto& v : f.field("devices", Kind::Array).arr_val) {
            check(v.kind == Kind::String);
            r.devices.push_back(v.str_val);
        }
        break;
    case Event::self_test:
        r.runtime_ok = f.flag("runtime_ok");
        r.model_loaded = f.optional_flag("model_loaded");
        r.grounded_json = f.flag("grounded_json");
        r.missing_input_refused = f.flag("missing_input_refused");
        break;
    case Event::tool_start:
    case Event::tool_progress:
    case Event::tool_complete:
        r.tool = f.str("tool");
        r.phase = f.str("phase");
        r.arguments = f.str("arguments");
        r.snapshot_sha256 = f.str("snapshot_sha256");
        check(!r.tool.empty() && r.tool.size() <= 64 && r.arguments.size() <= 512 &&
              (r.phase == "reading_datasheet" || r.phase == "running_spice" ||
               r.phase == "checking_drc" || r.phase == "computing_ghost_diff" || r.phase == "checking_board") &&
              r.snapshot_sha256.size() == 64 && r.snapshot_sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
        if (r.event == Event::tool_complete) {
            r.engineering_answer = f.str("engineering_answer");
            check(!r.engineering_answer.empty());
        } else check(!f.root.obj_val.contains("engineering_answer"));
        break;
    case Event::cancelled:
    case Event::done:
        if (f.root.obj_val.contains("engineering_answer")) {
            r.engineering_answer = f.str("engineering_answer");
            r.snapshot_sha256 = f.str("snapshot_sha256");
            check(!f.flag("cancelled") && !r.engineering_answer.empty() && r.snapshot_sha256.size() == 64 &&
                  r.snapshot_sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
        }
        r.kv_cache_hit = f.flag("kv_cache_hit");
        r.cancelled = f.flag("cancelled");
        check(!r.sequence || r.cancelled == (r.event == Event::cancelled));
        r.reused_tokens = f.integer("reused_tokens", 0, 131072);
        r.generated_tokens = f.integer("generated_tokens", 0, 32768);
        check(r.kv_cache_hit == (r.reused_tokens > 0));
        r.prewarmed = f.optional_flag("prewarmed");
        r.prewarm_cancelled = f.optional_flag("prewarm_cancelled");
        r.speculative_enabled = f.optional_flag("speculative_enabled");
        r.speculative_fallback = f.optional_flag("speculative_fallback");
        r.restored_prefix = f.optional_flag("restored_prefix");
        r.token_ids_sha256 = f.str("token_ids_sha256", "");
        check(r.token_ids_sha256.empty() || (r.token_ids_sha256.size() == 64 &&
              r.token_ids_sha256.find_first_not_of("0123456789abcdef") == std::string::npos));
        r.speculative_draft_tokens = f.integer("speculative_draft_tokens", 0, 16 * 32768, 0);
        r.speculative_accepted_tokens = f.integer("speculative_accepted_tokens", 0, r.generated_tokens, 0);
        r.speculative_acceptance_rate = f.metric("speculative_acceptance_rate");
        r.tokens_per_sec = f.metric("tokens_per_sec");
        check((!r.prewarm_cancelled || (r.cancelled && !r.prewarmed)) &&
              (r.speculative_enabled || r.speculative_draft_tokens == 0) &&
              r.speculative_accepted_tokens <= r.speculative_draft_tokens &&
              r.speculative_acceptance_rate <= 1);
        break;
    case Event::token_delta:
    case Event::token:
        r.token = f.str("token");
        r.generated_tokens = f.integer("generated_tokens", 0, 32768, 0);
        break;
    case Event::loaded:
        r.backend = f.str("backend");
        break;
    case Event::score:
        r.score = fp32(f.field("score", Kind::Number));
        if (f.root.obj_val.contains("scores")) {
            const auto& arr = f.field("scores", Kind::Array).arr_val;
            check(!arr.empty() && arr.size() <= 65536);
            r.scores.reserve(arr.size());
            for (const auto& v : arr) r.scores.push_back(fp32(v));
        }
        break;
    case Event::error:
        r.error = f.str("error");
        break;
    case Event::shutdown:
        break;
    }
    return r;
}

namespace {
#ifdef _WIN32
using Pipe = HANDLE;
constexpr Pipe invalid = nullptr;
#else
using Pipe = int;
constexpr Pipe invalid = -1;
#endif
struct Endpoint {
    Pipe value = invalid;
    Endpoint() = default;
    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;
    ~Endpoint() { close(); }
    void close() {
        if (value == invalid) return;
#ifdef _WIN32
        CloseHandle(value);
#else
        ::close(value);
#endif
        value = invalid;
    }
};

#ifdef _WIN32
enum class RuntimeObject { directory, binary, model };

[[noreturn]] void acl_error(const std::filesystem::path& path, RuntimeObject kind, DWORD error) {
    const auto bytes = path.u8string();
    const auto rights = kind == RuntimeObject::model ? "read only" : "read and execute";
    throw std::runtime_error("HyperRoute.NativeAI ACL check failed for \"" +
                             std::string(bytes.begin(), bytes.end()) + "\" (Windows error " +
                             std::to_string(error) + "). Extract a new copy in a private NTFS folder or "
                             "ask an administrator to check deny entries and grant " + rights +
                             " to HyperRoute.NativeAI with tools/package_ai_runtime.py --provision-windows-acls.");
}

// The user token alone cannot authorize a DLL load. Check the package rights
// separately. Never override an access denial or extend a write grant.
struct PackageAccess {
    DWORD allowed = 0, denied = 0;
};

PackageAccess package_access(PACL acl, PSID sid, const std::filesystem::path& path, RuntimeObject kind) {
    if (!acl) acl_error(path, kind, ERROR_INVALID_ACL);
    PackageAccess access;
    for (DWORD i = 0; i < acl->AceCount; ++i) {
        void* raw = nullptr;
        if (!GetAce(acl, i, &raw)) acl_error(path, kind, GetLastError());
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
        if ((ace->Header.AceFlags & INHERIT_ONLY_ACE) ||
            (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE && ace->Header.AceType != ACCESS_DENIED_ACE_TYPE))
            continue;
        PSID trustee = &ace->SidStart;
        if (!EqualSid(trustee, sid) && !IsWellKnownSid(trustee, WinBuiltinAnyPackageSid)) continue;
        if (ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
            access.denied |= ace->Mask;
        else
            access.allowed |= ace->Mask;
    }
    return access;
}

// Keep each handle open until the check is complete. Reject links before
// Windows propagates the directory grant to the files.
struct RuntimeFile {
    std::filesystem::path path;
    RuntimeObject kind;
    Endpoint file;
    DWORD repair_error = ERROR_SUCCESS;

    RuntimeFile(const std::filesystem::path& name, RuntimeObject type) : path(name), kind(type) {
        auto open_acl = [&](DWORD access) {
            return CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES | access,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        };
        file.value = open_acl(WRITE_DAC);
        if (file.value == INVALID_HANDLE_VALUE) {
            repair_error = GetLastError();
            file.value = open_acl(0);
            if (file.value == INVALID_HANDLE_VALUE) {
                const DWORD error = GetLastError();
                file.value = nullptr;
                acl_error(path, kind, error);
            }
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file.value, &info)) acl_error(path, kind, GetLastError());
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != (kind == RuntimeObject::directory) ||
            (kind != RuntimeObject::directory && info.nNumberOfLinks != 1))
            acl_error(path, kind, ERROR_INVALID_DATA);
    }

    void ensure_access(PSID sid) const {
        const bool model = kind == RuntimeObject::model;
        const DWORD required = model ? FILE_GENERIC_READ : FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
        for (int attempt = 0; attempt < 2; ++attempt) {
            PACL acl = nullptr;
            PSECURITY_DESCRIPTOR sd = nullptr;
            DWORD error = GetSecurityInfo(file.value, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                          nullptr, nullptr, &acl, nullptr, &sd);
            if (error != ERROR_SUCCESS) acl_error(path, kind, error);
            std::unique_ptr<void, decltype(&LocalFree)> descriptor(sd, LocalFree);
            const auto access = package_access(acl, sid, path, kind);
            constexpr DWORD unsafe = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES |
                                     FILE_WRITE_EA | FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER |
                                     GENERIC_WRITE | GENERIC_ALL;
            if ((access.denied & required) || (access.allowed & unsafe))
                acl_error(path, kind, ERROR_ACCESS_DENIED);
            const bool executable = (access.allowed & ~access.denied & FILE_EXECUTE) != 0;
            if ((access.allowed & required) == required && !(model && executable)) return;
            if (attempt || repair_error)
                acl_error(path, kind, repair_error ? repair_error : ERROR_ACCESS_DENIED);

            EXPLICIT_ACCESSW entries[2]{};
            entries[0].grfAccessPermissions = required;
            entries[0].grfAccessMode = GRANT_ACCESS;
            entries[0].grfInheritance = kind == RuntimeObject::directory
                                           ? SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
            BuildTrusteeWithSidW(&entries[0].Trustee, sid);
            // An explicit denial takes precedence over inherited execute access.
            entries[1].grfAccessPermissions = FILE_EXECUTE;
            entries[1].grfAccessMode = DENY_ACCESS;
            BuildTrusteeWithSidW(&entries[1].Trustee, sid);
            PACL updated = nullptr;
            error = SetEntriesInAclW(model ? 2 : 1, entries, acl, &updated);
            if (error != ERROR_SUCCESS) acl_error(path, kind, error);
            std::unique_ptr<void, decltype(&LocalFree)> new_acl(updated, LocalFree);
            error = SetSecurityInfo(file.value, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                    nullptr, nullptr, updated, nullptr);
            if (error != ERROR_SUCCESS) acl_error(path, kind, error);
        }
    }
};

void preflight_runtime(const std::filesystem::path& worker, PSID sid,
                       const std::vector<std::filesystem::path>& packs) {
    const auto dir = worker.parent_path();
    RuntimeFile folder(dir, RuntimeObject::directory);
    RuntimeFile program(worker, RuntimeObject::binary);
    std::vector<std::unique_ptr<RuntimeFile>> files;
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, ec);
    for (; !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        const auto ext = it->path().extension();
        if (_wcsicmp(ext.c_str(), L".dll") == 0)
            files.push_back(std::make_unique<RuntimeFile>(it->path(), RuntimeObject::binary));
        else if (_wcsicmp(ext.c_str(), L".hrpack") == 0)
            files.push_back(std::make_unique<RuntimeFile>(it->path(), RuntimeObject::model));
    }
    if (ec) acl_error(dir, RuntimeObject::directory, static_cast<DWORD>(ec.value()));
    for (const auto& pack : packs) {
        if (_wcsicmp(pack.extension().c_str(), L".hrpack") != 0)
            acl_error(pack, RuntimeObject::model, ERROR_INVALID_NAME);
        files.push_back(std::make_unique<RuntimeFile>(std::filesystem::absolute(pack), RuntimeObject::model));
    }
    folder.ensure_access(sid);
    program.ensure_access(sid);
    for (const auto& file : files) file->ensure_access(sid);
}
#else
void channel(Endpoint& parent, Endpoint& child) {
    int ends[2];
    io(socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
    parent.value = ends[0];
    child.value = ends[1];
    for (auto* end : {&parent, &child}) {
        if (end->value < 3) {
            int copy = fcntl(end->value, F_DUPFD_CLOEXEC, 3);
            io(copy >= 0);
            end->close();
            end->value = copy;
        }
        io(fcntl(end->value, F_SETFD, FD_CLOEXEC) == 0);
    }
}
#endif
} // namespace

struct NativeWorkerClient::Process {
    Endpoint requests, replies;
    std::string pending;
    std::mutex write_mutex;
#ifdef _WIN32
    Endpoint job, process;
    Process(const std::filesystem::path& path, bool fixture, bool chat_user,
            const std::vector<std::filesystem::path>& packs) {
        Endpoint input, output;
        io(CreatePipe(&input.value, &requests.value, nullptr, 0) != 0);
        io(CreatePipe(&replies.value, &output.value, nullptr, 0) != 0);
        HANDLE handles[]{input.value, output.value};
        for (auto h : handles)
            io(SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT));

        job.value = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.BasicLimitInformation.ActiveProcessLimit = 1;
        limits.ProcessMemoryLimit = static_cast<SIZE_T>(16ULL << 30);
        io(SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)));

        // No network capabilities. Attach the job at creation, with no unowned interval.
        // Serialize AppContainer profile creation/folder lookup across concurrent worker launches.
        HANDLE profile_mutex = CreateMutexW(nullptr, FALSE, L"Local\\HyperRoute.NativeAI.AppContainerProfile");
        io(profile_mutex != nullptr);
        struct MutexGuard {
            HANDLE h;
            bool locked = false;
            ~MutexGuard() {
                if (locked) ReleaseMutex(h);
                CloseHandle(h);
            }
        } profile_lock{profile_mutex, false};
        const DWORD wait_rc = WaitForSingleObject(profile_mutex, INFINITE);
        io(wait_rc == WAIT_OBJECT_0 || wait_rc == WAIT_ABANDONED);
        profile_lock.locked = true;

        SECURITY_CAPABILITIES sandbox{};
        HRESULT profile_hr =
            CreateAppContainerProfile(L"HyperRoute.NativeAI", L"HyperRoute.NativeAI", L"HyperRoute.NativeAI",
                                      nullptr, 0, &sandbox.AppContainerSid);
        if (profile_hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            profile_hr =
                DeriveAppContainerSidFromAppContainerName(L"HyperRoute.NativeAI", &sandbox.AppContainerSid);
        }
        io(SUCCEEDED(profile_hr));
        std::unique_ptr<void, decltype(&FreeSid)> sid(sandbox.AppContainerSid, FreeSid);

        preflight_runtime(path, sid.get(), packs);

        // Resolve the AppContainer's own writable folder while holding the profile mutex
        // and expand any 8.3 short path components (e.g. RUNNER~1) to canonical long paths.
        std::wstring local_appdata;
        LPWSTR sid_string = nullptr;
        if (ConvertSidToStringSidW(sandbox.AppContainerSid, &sid_string) && sid_string) {
            std::unique_ptr<void, decltype(&LocalFree)> sid_str_guard(sid_string, LocalFree);
            PWSTR ac_folder = nullptr;
            if (SUCCEEDED(GetAppContainerFolderPath(sid_string, &ac_folder)) && ac_folder) {
                std::unique_ptr<void, decltype(&CoTaskMemFree)> ac_guard(ac_folder, CoTaskMemFree);
                HANDLE ac_handle = CreateFileW(ac_folder, FILE_READ_ATTRIBUTES,
                                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                if (ac_handle != INVALID_HANDLE_VALUE) {
                    const DWORD final_len = GetFinalPathNameByHandleW(
                        ac_handle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
                    if (final_len > 0) {
                        std::wstring resolved(final_len, L'\0');
                        const DWORD written = GetFinalPathNameByHandleW(
                            ac_handle, resolved.data(), final_len, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
                        if (written > 0 && written < final_len) {
                            resolved.resize(written);
                            if (resolved.starts_with(L"\\\\?\\")) resolved.erase(0, 4);
                            local_appdata = std::move(resolved);
                        }
                    }
                    CloseHandle(ac_handle);
                }
                if (local_appdata.empty()) {
                    const DWORD long_len = GetLongPathNameW(ac_folder, nullptr, 0);
                    if (long_len > 0) {
                        std::wstring expanded(long_len, L'\0');
                        const DWORD written = GetLongPathNameW(ac_folder, expanded.data(), long_len);
                        if (written > 0 && written < long_len) {
                            expanded.resize(written);
                            local_appdata = std::move(expanded);
                        }
                    }
                }
                if (local_appdata.empty()) local_appdata = ac_folder;
            }
        }
        ReleaseMutex(profile_lock.h);
        profile_lock.locked = false;

        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
        std::vector<unsigned char> storage(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        io(InitializeProcThreadAttributeList(list, 3, 0, &size));
        std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)> guard(
            list, DeleteProcThreadAttributeList);
        io(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr,
                                     nullptr));
        io(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job.value, sizeof(job.value),
                                     nullptr, nullptr));
        io(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sandbox,
                                     sizeof(sandbox), nullptr, nullptr));
        STARTUPINFOEXW start{};
        start.StartupInfo.cb = static_cast<DWORD>(sizeof(start));
        start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        start.StartupInfo.hStdInput = input.value;
        start.StartupInfo.hStdOutput = output.value;
        start.lpAttributeList = list;
        PROCESS_INFORMATION pi{};
        // Pass SystemRoot and only the explicit provider override plus AppContainer LOCALAPPDATA.
        std::wstring sysroot(MAX_PATH, L'\0');
        const UINT syslen = GetWindowsDirectoryW(sysroot.data(), static_cast<UINT>(sysroot.size()));
        io(syslen > 0 && syslen < sysroot.size());
        sysroot.resize(syslen);
        std::wstring environment;
        if (auto dir = vitisai_override(); dir.is_absolute() && dir.root_name().native().size() == 2)
            environment = L"KR_VITISAI_EP_DIR=" + dir.native() + L'\0';
        if (!local_appdata.empty()) environment += L"KR_APPCONTAINER_DIR=" + local_appdata + L'\0';
        // Windows AppContainer process creation rewrites LOCALAPPDATA by appending
        // \Packages\<moniker>\AC. Pass the user's Local root if present (or sysroot) so
        // LOCALAPPDATA never doubles \AC\Packages\...\AC, while KR_APPCONTAINER_DIR
        // carries the exact canonical writable folder untouched.
        std::wstring host_local_appdata = sysroot;
        if (!local_appdata.empty()) {
            const fs::path ac_path(local_appdata);
            const auto base_local = ac_path.parent_path().parent_path().parent_path();
            if (ac_path.filename() == L"AC" && ac_path.parent_path().parent_path().filename() == L"Packages" &&
                base_local.is_absolute()) {
                host_local_appdata = base_local.native();
            }
        }
        environment += L"LOCALAPPDATA=" + host_local_appdata + L'\0';
        environment += L"SystemRoot=" + sysroot + L'\0';
        environment.push_back(L'\0');
        std::wstring command = L"hyperroute-ai-worker --sandbox";
        if (fixture) command += L" --fixture-mode";
        if (chat_user) command += L" --chat-user";
        io(CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, TRUE,
                          CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                          environment.data(), path.parent_path().c_str(), &start.StartupInfo, &pi));
        CloseHandle(pi.hThread);
        process.value = pi.hProcess;
    }
    ~Process() {
        if (WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT) {
            TerminateJobObject(job.value, 1);
            WaitForSingleObject(process.value, INFINITE);
        }
    }
    bool wait(Clock::time_point deadline) {
        auto ms = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        DWORD code{};
        return WaitForSingleObject(process.value, static_cast<DWORD>(std::max(0ms, ms).count())) ==
                   WAIT_OBJECT_0 &&
               GetExitCodeProcess(process.value, &code) && code == 0;
    }
#else
    pid_t pid = -1;
    Process(const std::filesystem::path& path, bool fixture, bool chat_user,
            const std::vector<std::filesystem::path>&) {
        Endpoint input, output;
        channel(requests, input);
        channel(replies, output);
        posix_spawn_file_actions_t actions;
        io(posix_spawn_file_actions_init(&actions) == 0);
        struct Actions {
            posix_spawn_file_actions_t& value;
            ~Actions() { posix_spawn_file_actions_destroy(&value); }
        } a{actions};
        posix_spawnattr_t attr;
        io(posix_spawnattr_init(&attr) == 0);
        struct Attributes {
            posix_spawnattr_t& value;
            ~Attributes() { posix_spawnattr_destroy(&value); }
        } b{attr};
        io(posix_spawn_file_actions_adddup2(&actions, input.value, STDIN_FILENO) == 0);
        io(posix_spawn_file_actions_adddup2(&actions, output.value, STDOUT_FILENO) == 0);
        io(posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0);
#ifdef __APPLE__
        io(posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0);
#else
        io(posix_spawn_file_actions_addclosefrom_np(&actions, 3) == 0);
#endif
        char name[] = "hyperroute-ai-worker", sandbox[] = "--sandbox", mode[] = "--fixture-mode";
        char chat[] = "--chat-user";
        char* argv[] = {name, sandbox, nullptr, nullptr, nullptr};
        if (fixture) argv[2] = mode;
        if (chat_user) argv[fixture ? 3 : 2] = chat;
        // Pass only the host scratch directory and fixed solver locations.
        // Do not inherit the shell search path or runtime loader variables.
        std::string tmp = "TMPDIR=" + fs::temp_directory_path().string();
        char paths[] = "PATH=/usr/bin:/usr/local/bin:/opt/homebrew/bin";
        // Pass a dedicated root. Never accept a cache path or key on the wire.
        const auto* home = std::getenv("HOME");
        std::string root = "KR_SLOT_HOME=";
        if (fixture) root += fs::temp_directory_path().string();
        else if (home) root += home;
        char* env[] = {tmp.data(), paths, root.data(), nullptr};
        io(posix_spawn(&pid, path.c_str(), &actions, &attr, argv, env) == 0);
    }
    ~Process() {
        if (pid > 0) {
            kill(pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
            }
        }
    }
    bool wait(Clock::time_point deadline) {
        do {
            int status = 0;
            const auto res = waitpid(pid, &status, WNOHANG);
            if (res == pid) {
                pid = -1;
                return WIFEXITED(status) && WEXITSTATUS(status) == 0;
            }
            if (res < 0 && errno != EINTR) {
                if (errno == ECHILD) pid = -1;
                return false;
            }
            std::this_thread::sleep_for(1ms);
        } while (Clock::now() < deadline);
        return false;
    }
#endif
};

NativeWorkerClient::NativeWorkerClient(const std::filesystem::path& path, bool fixture, bool chat_user,
                                       const std::vector<std::filesystem::path>& packs)
    : child_(std::make_unique<Process>(std::filesystem::absolute(path), fixture, chat_user, packs)) {}
NativeWorkerClient::~NativeWorkerClient() = default;

void NativeWorkerClient::send(const Request& r) { send_line(encode(r)); }
void NativeWorkerClient::send_engineering(std::string id, std::string question, std::string snapshot,
                                          int max_steps, std::vector<std::string> replay) {
    Request r;
    r.op = Operation::engineering;
    r.id = std::move(id);
    r.prompt = std::move(question);
    r.snapshot = std::move(snapshot);
    r.max_steps = max_steps;
    r.replay = std::move(replay);
    send(r);
}

void NativeWorkerClient::send_line(std::string_view line) {
    io(child_ != nullptr);
    check(line.size() <= max_line && line.find_first_of("\r\n") == line.npos);
    std::lock_guard lock(child_->write_mutex);
    std::string data(line);
    data += '\n';
    for (std::size_t off = 0; off < data.size();) {
#ifdef _WIN32
        DWORD n{};
        io(WriteFile(child_->requests.value, data.data() + off, static_cast<DWORD>(data.size() - off), &n,
                     nullptr) &&
           n);
#else
        auto n = ::send(child_->requests.value, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        io(n > 0);
#endif
        off += static_cast<std::size_t>(n);
    }
}

std::optional<Response> NativeWorkerClient::read(std::chrono::milliseconds timeout) {
    io(child_ != nullptr);
    const auto deadline = Clock::now() + std::clamp(timeout, 0ms, std::chrono::milliseconds(86400000));
    auto& data = child_->pending;
    auto pipe = child_->replies.value;
    for (;;) {
        auto end = data.find('\n');
        if (end != data.npos) {
            auto line = data.substr(0, end);
            data.erase(0, end + 1);
            return decode_response(line);
        }
        check(data.size() <= max_line);
        auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        if (remaining <= 0ms) return std::nullopt;
        char buf[8192];
#ifdef _WIN32
        DWORD avail{}, n{};
        io(PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr));
        if (!avail) {
            std::this_thread::sleep_for(1ms);
            continue;
        }
        io(ReadFile(pipe, buf, std::min<DWORD>(avail, sizeof(buf)), &n, nullptr) && n);
#else
        pollfd p{pipe, POLLIN, 0};
        int ready = poll(&p, 1, static_cast<int>(remaining.count()));
        if (ready < 0 && errno == EINTR) continue;
        io(ready >= 0);
        if (!ready) return std::nullopt;
        auto n = ::read(pipe, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        io(n > 0);
#endif
        data.append(buf, static_cast<std::size_t>(n));
    }
}

bool NativeWorkerClient::shutdown(std::chrono::milliseconds timeout) {
    if (!child_) return true;
    timeout = std::clamp(timeout, 0ms, std::chrono::milliseconds(86400000));
    auto deadline = Clock::now() + timeout;
    Request r;
    r.op = Operation::shutdown;
    send(r);
    // Shutdown can overtake a stream. Drain any already buffered events
    // under the same deadline, then reap only after the acknowledgement.
    bool ok = false;
    while (Clock::now() < deadline) {
        auto reply = read(std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()));
        if (!reply) break;
        if (reply->event == Event::shutdown) {
            ok = child_->wait(deadline);
            break;
        }
    }
    child_.reset();
    return ok;
}
} // namespace kr::ai_worker_proto
