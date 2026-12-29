// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/job_spec.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

#include "aperture_check.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;

void check_size(std::size_t size) {
    if (size > kMaxJobBytes) throw std::invalid_argument("Job JSON exceeds 1 MiB");
}

// StrictJsonParser checks escape sequences. Also check the raw UTF-8 and
// decoded strings, including map keys and NUL from a Unicode escape.
void check_text(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto first = static_cast<unsigned char>(s[i++]);
        if (!first) throw std::invalid_argument("NUL in job text");
        if (first < 128) continue;
        const int n = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        std::uint32_t cp = first & (0x3f >> n);
        if (first < 0xc2 || first > 0xf4 || s.size() - i < static_cast<std::size_t>(n))
            throw std::invalid_argument("Invalid UTF-8 in job text");
        for (int j = 0; j < n; ++j) {
            const auto next = static_cast<unsigned char>(s[i++]);
            if ((next & 0xc0) != 0x80) throw std::invalid_argument("Invalid UTF-8 continuation");
            cp = (cp << 6) | (next & 63);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
            throw std::invalid_argument("Invalid UTF-8 code point");
    }
}

const Json& field(const Json& root, const char* key, Kind kind) {
    const auto it = root.obj_val.find(key);
    if (it == root.obj_val.end() || it->second.kind != kind)
        throw std::invalid_argument(std::string("Missing or invalid job field: ") + key);
    return it->second;
}

std::int64_t integer(const Json& root, const char* key) {
    const auto& value = field(root, key, Kind::Number);
    if (!value.is_int || value.int_val < 0)
        throw std::invalid_argument(std::string("Expected a nonnegative integer: ") + key);
    return value.int_val;
}

Json parse(std::string_view bytes, std::string_view schema, std::initializer_list<std::string_view> keys) {
    check_size(bytes.size());
    check_text(bytes);
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(root, error)) throw std::invalid_argument(error);
    if (field(root, "schema", Kind::String).str_val != schema || integer(root, "v") != 1)
        throw std::invalid_argument("Unsupported job schema or version");
    for (const auto& [name, value] : root.obj_val) {
        check_text(name);
        if (name != "schema" && name != "v" && name != "request_id" && name != "revision" &&
            std::find(keys.begin(), keys.end(), name) == keys.end())
            throw std::invalid_argument("Unknown job field: " + name);
    }
    return root;
}

const std::string& text(const Json& value) {
    if (value.kind != Kind::String) throw std::invalid_argument("Expected a job string");
    check_text(value.str_val);
    return value.str_val;
}

std::optional<std::string> optional_text(const Json& root, const char* name) {
    const auto it = root.obj_val.find(name);
    if (it == root.obj_val.end()) return std::nullopt;
    return text(it->second);
}

std::string quote(const std::string& value) {
    check_text(value);
    return detail::plot_json_string(value);
}

void optional_field(std::ostream& out, const char* key, const std::optional<std::string>& value) {
    if (value) out << ",\"" << key << "\":" << quote(*value);
}

void header(std::ostringstream& out, const char* schema, const auto& job) {
    if (job.v != 1 || (job.revision && *job.revision < 0))
        throw std::invalid_argument("Invalid job version or revision");
    out.imbue(std::locale::classic());
    out << "{\"schema\":\"" << schema << "\",\"v\":1";
    optional_field(out, "request_id", job.request_id);
    if (job.revision) out << ",\"revision\":" << *job.revision;
}

void validate(const JobRequest& job) {
    if ((job.working_dir && job.working_dir->empty()) || (job.result_path && job.result_path->empty()))
        throw std::invalid_argument("Empty job path");
    if (std::find(job.args.begin(), job.args.end(), "--job-file") != job.args.end())
        throw std::invalid_argument("Nested --job-file");
}

const char* status_name(const JobResult& result) {
    if (!std::isfinite(result.elapsed_ms) || result.elapsed_ms < 0)
        throw std::invalid_argument("Invalid job duration");
    const auto expected = job_status(result.exit_code);
    if (result.status == JobStatus::Cancelled && expected == JobStatus::Partial) return "cancelled";
    if (result.status != expected) throw std::invalid_argument("Job status and exit code disagree");
    switch (expected) {
        case JobStatus::Ok: return "ok";
        case JobStatus::Partial: return "partial";
        case JobStatus::DrcFailed: return "drc_failed";
        case JobStatus::UsageError: return "usage_error";
        default: return "error";
    }
}

}  // namespace

JobStatus job_status(int code) {
    switch (code) {
        case kExitOk: return JobStatus::Ok;
        case kExitPartial: return JobStatus::Partial;
        case kExitDrcFailed: return JobStatus::DrcFailed;
        case kExitUsage: return JobStatus::UsageError;
        case kExitError:
        case kExitSimulationFailed: return JobStatus::Error;
        default: throw std::invalid_argument("Unknown job exit code");
    }
}

JobRequest parse_job_request(std::string_view bytes) {
    const auto root = parse(bytes, "kr.job.v1", {"args", "document_id", "working_dir", "result_path"});
    JobRequest job;
    job.request_id = optional_text(root, "request_id");
    job.document_id = optional_text(root, "document_id");
    if (root.obj_val.contains("revision")) job.revision = integer(root, "revision");
    job.working_dir = optional_text(root, "working_dir");
    job.result_path = optional_text(root, "result_path");
    for (const auto& arg : field(root, "args", Kind::Array).arr_val) job.args.push_back(text(arg));
    validate(job);
    return job;
}

JobResult parse_job_result(std::string_view bytes) {
    const auto root = parse(bytes, "kr.job-result.v1", {"exit_code", "status", "elapsed_ms", "summary", "error", "artifacts"});
    JobResult result;
    result.request_id = optional_text(root, "request_id");
    if (root.obj_val.contains("revision")) result.revision = integer(root, "revision");
    const auto code = integer(root, "exit_code");
    if (code > std::numeric_limits<int>::max()) throw std::invalid_argument("Job exit code out of range");
    result.exit_code = static_cast<int>(code);
    const auto& status = field(root, "status", Kind::String).str_val;
    result.status = status == "cancelled" ? JobStatus::Cancelled : job_status(result.exit_code);
    result.elapsed_ms = field(root, "elapsed_ms", Kind::Number).num_val;
    if (status != status_name(result)) throw std::invalid_argument("Invalid job status");
    result.summary = optional_text(root, "summary");
    result.error = optional_text(root, "error");
    for (const auto& [name, path] : field(root, "artifacts", Kind::Object).obj_val) {
        check_text(name);
        result.artifacts.emplace(name, text(path));
    }
    return result;
}

std::string serialize_job_request(const JobRequest& job) {
    validate(job);
    std::ostringstream out;
    header(out, "kr.job.v1", job);
    optional_field(out, "document_id", job.document_id);
    optional_field(out, "working_dir", job.working_dir);
    optional_field(out, "result_path", job.result_path);
    out << ",\"args\":[";
    bool first = true;
    for (const auto& arg : job.args) {
        if (!first) out << ',';
        first = false;
        out << quote(arg);
    }
    out << "]}";
    check_size(out.view().size());
    return out.str();
}

std::string serialize_job_result(const JobResult& result) {
    std::ostringstream out;
    header(out, "kr.job-result.v1", result);
    out << ",\"exit_code\":" << result.exit_code << ",\"status\":\"" << status_name(result)
        << "\",\"elapsed_ms\":" << std::setprecision(std::numeric_limits<double>::max_digits10)
        << (result.elapsed_ms == 0 ? 0.0 : result.elapsed_ms);
    optional_field(out, "summary", result.summary);
    optional_field(out, "error", result.error);
    out << ",\"artifacts\":{";
    bool first = true;
    for (const auto& [name, path] : result.artifacts) {
        if (!first) out << ',';
        first = false;
        out << quote(name) << ':' << quote(path);
    }
    out << "}}";
    check_size(out.view().size());
    return out.str();
}

std::string read_job_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open job file");
    std::string bytes(kMaxJobBytes + 1, '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (in.bad()) throw std::runtime_error("Cannot read job file");
    bytes.resize(static_cast<std::size_t>(in.gcount()));
    check_size(bytes.size());
    return bytes;
}

}  // namespace kr
