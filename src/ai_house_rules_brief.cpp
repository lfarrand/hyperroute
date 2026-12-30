// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_house_rules_brief.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kr::ai_house {
namespace {
namespace fs = std::filesystem;
using rule_json::get;
using rule_json::Kind;
using rule_json::Value;
constexpr std::size_t max_bytes = 64u << 20;

void require(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

std::string clean(std::string s) {
    require(s.find_first_not_of(' ') != s.npos &&
            std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; }),
            "Expected single-line text");
    return s;
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

std::int64_t integer(const Value& obj, std::string_view key) {
    const auto& n = get(obj, key, Kind::Number);
    require(n.is_int, "Expected exact integer");
    return n.int_val;
}

struct Scoped {
    std::string scope;
    std::vector<std::string> values;
};

void read_style(std::map<std::string, Scoped>& effective, const char* scope,
                std::optional<std::string_view> json) {
    if (!json) return;
    const auto root = rule_json::parse(*json, {"schema_version", "fab_house", "stackup_id",
        "preferred_passives", "preferred_esd_ldo", "testpoint_policy", "silkscreen_policy",
        "naming_conventions"});
    for (const auto& [key, field] : root.obj_val) {
        if (key == "schema_version") continue;
        Scoped pref{scope, {}};
        if (field.kind == Kind::Array) {
            for (const auto& item : field.arr_val) pref.values.push_back(clean(rule_json::text(item)));
            require(!pref.values.empty(), "Empty preference list");
        } else {
            pref.values.push_back(clean(rule_json::text(field)));
        }
        effective[key] = std::move(pref);
    }
}

std::string record(const GhostEdit& e) {
    const bool tweak = e.feedback == Feedback::Tweak;
    require((tweak || e.feedback == Feedback::Reject) && tweak == e.chosen_nm.has_value() &&
            e.proposed_nm > 0 && (!tweak || (*e.chosen_nm > 0 && *e.chosen_nm != e.proposed_nm)),
            "Invalid Ghost Diff feedback");
    require(e.dimension == Dimension::TraceWidth || e.dimension == Dimension::PinDistance,
            "Unknown intent dimension");
    std::string out = tweak ? "{\"feedback\":\"tweak\"" : "{\"feedback\":\"reject\"";
    out += ",\"target\":" + quote(clean(e.target));
    out += e.dimension == Dimension::TraceWidth ? ",\"dimension\":\"trace_width\"" :
                                                  ",\"dimension\":\"pin_distance\"";
    out += ",\"proposed_nm\":" + std::to_string(e.proposed_nm);
    if (tweak) out += ",\"chosen_nm\":" + std::to_string(*e.chosen_nm);
    return out + "}";
}

std::string checked_record(const Value& v) {
    rule_json::fields(v, {"feedback", "target", "dimension", "proposed_nm", "chosen_nm"});
    const auto& feedback = rule_json::text(v, "feedback");
    const auto& dimension = rule_json::text(v, "dimension");
    require(feedback == "tweak" || feedback == "reject", "Unknown feedback");
    require(dimension == "trace_width" || dimension == "pin_distance", "Unknown dimension");
    GhostEdit e{feedback == "tweak" ? Feedback::Tweak : Feedback::Reject,
                dimension == "trace_width" ? Dimension::TraceWidth : Dimension::PinDistance,
                rule_json::text(v, "target"), integer(v, "proposed_nm"), {}};
    if (v.obj_val.contains("chosen_nm")) e.chosen_nm = integer(v, "chosen_nm");
    return record(e);
}

std::optional<std::string> contents(const fs::path& path) {
    const auto status = fs::symlink_status(path);
    if (!fs::exists(status)) return {};
    require(fs::is_regular_file(status), "Invalid intent file");
    const auto size = fs::file_size(path);
    require(size <= max_bytes, "Intent file too large");
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    std::string data(size, '\0');
    in.read(data.data(), static_cast<std::streamsize>(data.size()));
    return data;
}

void replace(const fs::path& path, const std::optional<std::string>& expected,
             const std::optional<std::string>& replacement) {
    // Exclusive directory on the same filesystem. Never reuse another
    // writer's temp file. Both directions reject an intervening edit.
    struct Lock {
        fs::path dir, temp;
        ~Lock() {
            std::error_code ec;
            fs::remove(temp, ec);
            fs::remove(dir, ec);
        }
    };
    const auto dir = path.parent_path() / ".hrintent.lock";
    require(fs::create_directory(dir), "Intent editor busy");
    const Lock lock{dir, dir / "pending"};
    require(contents(path) == expected, "Stale intent edit");
    if (!replacement) {
        require(fs::remove(path), "Intent disappeared");
        return;
    }
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(lock.temp, std::ios::binary);
    out << *replacement;
    out.close();
    fs::rename(lock.temp, path);
}

} // namespace

Playbook playbook(std::optional<std::string_view> user, std::optional<std::string_view> project,
                  const Check& check) {
    std::map<std::string, Scoped> fields;
    read_style(fields, "user", user);
    read_style(fields, "project", project);
    Playbook result;
    for (auto& [key, pref] : fields) {
        auto status = check ? check(key, pref.values) : Safety::Unchecked;
        std::string text = "[" + pref.scope + "/.hrstyle.json#/" + key + "] ";
        if (status == Safety::Allowed) {
            text += "Prefer";
            for (const auto& value : pref.values) text += " " + quote(value);
        } else {
            pref.values.clear();
            text += status == Safety::Blocked ? "Blocked by hard DRC or safety constraint" :
                                                "Withheld pending hard DRC and safety checks";
        }
        result.emplace(key, Preference{status, std::move(pref.values), std::move(text)});
    }
    return result;
}

IntentEdit capture(const fs::path& project, const GhostEdit& edit) {
    IntentEdit result;
    result.file_ = fs::absolute(project) / ".hrintent.json";
    result.before_ = contents(result.file_);
    result.after_ = "{\"schema_version\":1,\"rules\":[\n";
    if (result.before_) {
        const auto root = rule_json::parse(*result.before_, {"schema_version", "rules"});
        for (const auto& v : get(root, "rules", Kind::Array).arr_val)
            result.after_ += "  " + checked_record(v) + ",\n";
    }
    result.after_ += "  " + record(edit) + "\n]}\n";
    require(result.after_.size() <= max_bytes, "Intent file too large");
    return result;
}

void IntentEdit::apply() const { replace(file_, before_, after_); }
void IntentEdit::undo() const { replace(file_, after_, before_); }

Snapshot decode_snapshot(std::string_view bytes) {
    const auto root = rule_json::parse(bytes, {"schema_version", "nets"});
    Snapshot snapshot;
    for (const auto& [id, v] : get(root, "nets", Kind::Object).obj_val) {
        rule_json::fields(v, {"x_nm", "y_nm", "layer", "refdes", "net", "impedance_mohm",
                              "thermal_margin_mc", "drc_margin_nm", "return_path"});
        NetState s;
        s.at = {integer(v, "x_nm"), integer(v, "y_nm"), clean(rule_json::text(v, "layer")),
                {}, clean(rule_json::text(v, "net"))};
        if (v.obj_val.contains("refdes")) s.at.refdes = clean(rule_json::text(v, "refdes"));
        if (v.obj_val.contains("impedance_mohm")) {
            s.impedance_mohm = integer(v, "impedance_mohm");
            require(*s.impedance_mohm >= 0, "Negative impedance");
        }
        if (v.obj_val.contains("thermal_margin_mc")) s.thermal_margin_mc = integer(v, "thermal_margin_mc");
        if (v.obj_val.contains("drc_margin_nm")) s.drc_margin_nm = integer(v, "drc_margin_nm");
        if (v.obj_val.contains("return_path")) {
            const auto& path = get(v, "return_path", Kind::String).str_val;
            s.return_path = path.empty() ? path : clean(path);
        }
        snapshot.emplace(clean(id), std::move(s));
    }
    return snapshot;
}

Brief impact_brief(std::string_view before, std::string_view after, const Decode& decode) {
    Brief out{input_sha256(before), input_sha256(after), decode(before), decode(after), {}};
    for (const auto& [id, a] : out.before) {
        const auto found = out.after.find(id);
        if (found == out.after.end()) {
            out.changes.push_back({id, Change::Removed, a.at, {}});
            continue;
        }
        const auto& b = found->second;
        require(a.at.net == b.at.net && a.at.refdes == b.at.refdes, "Reused feature ID");
        auto emit = [&](Change kind, std::optional<std::int64_t> delta = {}) {
            out.changes.push_back({id, kind, b.at, delta});
        };
        auto compare = [&](Change kind, auto field) {
            const auto old = a.*field, now = b.*field;
            if (!old || !now || old == now) return;
            using Limits = std::numeric_limits<std::int64_t>;
            require(!((*old > 0 && *now < Limits::min() + *old) ||
                      (*old < 0 && *now > Limits::max() + *old)), "Margin delta overflow");
            emit(kind, *now - *old);
        };
        if (a.at != b.at) emit(Change::Moved);
        compare(Change::Impedance, &NetState::impedance_mohm);
        if (a.return_path && b.return_path && a.return_path != b.return_path)
            emit(b.return_path->empty() ? Change::ReturnBroken : Change::ReturnChanged);
        compare(Change::ThermalMargin, &NetState::thermal_margin_mc);
        compare(Change::DrcMargin, &NetState::drc_margin_nm);
    }
    for (const auto& [id, b] : out.after)
        if (!out.before.contains(id)) out.changes.push_back({id, Change::Added, b.at, {}});
    return out;
}

#ifndef _WIN32
namespace {
// Read an exact object without inheriting Git overrides or invoking filters.
// Do not use a shell or let Git fetch missing objects. Bound the stream
// before decoding, including when the object is highly compressed.
struct Descriptor {
    int fd;
    void close() {
        if (fd >= 0) ::close(std::exchange(fd, -1));
    }
    ~Descriptor() { close(); }
};

std::string cat_file(const fs::path& repo, std::string mode, std::string object) {
    std::array<std::string, 11> args{"git", "--no-lazy-fetch", "--no-replace-objects", "-c",
        "core.fsmonitor=false", "-C", repo.string(), "--git-dir=.git", "cat-file", std::move(mode),
        std::move(object)};
    std::array<char*, 12> argv{};
    for (std::size_t i = 0; i < args.size(); ++i) argv[i] = args[i].data();
    char protocols[] = "GIT_ALLOW_PROTOCOL=";
    char global[] = "GIT_CONFIG_GLOBAL=/dev/null";
    char system[] = "GIT_CONFIG_NOSYSTEM=1";
    char* env[] = {protocols, global, system, nullptr};
    int ends[2];
#ifdef __linux__
    if (pipe2(ends, O_CLOEXEC)) throw std::runtime_error("Cannot open Git pipe");
#else
    if (pipe(ends)) throw std::runtime_error("Cannot open Git pipe");
#endif
    Descriptor reader{ends[0]}, writer{ends[1]};
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) throw std::runtime_error("Cannot prepare local Git");
    pid_t pid{};
    const int err = posix_spawn_file_actions_adddup2(&actions, writer.fd, STDOUT_FILENO) ||
                    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) ||
                    posix_spawn(&pid, "/usr/bin/git", &actions, nullptr, argv.data(), env);
    posix_spawn_file_actions_destroy(&actions);
    if (err) throw std::runtime_error("Cannot start local Git");
    writer.close();
    std::string bytes;
    std::array<char, 16384> buffer;
    ssize_t n;
    do {
        n = read(reader.fd, buffer.data(), buffer.size());
        if (n > 0) bytes.append(buffer.data(), static_cast<std::size_t>(n));
    } while ((n > 0 || (n < 0 && errno == EINTR)) && bytes.size() <= max_bytes);
    reader.close();
    int status = 0;
    pid_t done;
    do {
        done = waitpid(pid, &status, 0);
    } while (done < 0 && errno == EINTR);
    require(done == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "Missing local Git object");
    require(n == 0, "Invalid local Git snapshot size or read error");
    return bytes;
}
} // namespace
#endif

Brief git_brief(const fs::path& repository, std::string_view before_commit,
                std::string_view after_commit, std::string_view relative_file, const Decode& decode) {
#ifndef _WIN32
    const fs::path path(relative_file);
    require(!repository.empty() && !relative_file.empty() && !path.is_absolute() && relative_file.find('\0') == relative_file.npos &&
            relative_file.find(':') == relative_file.npos && repository.string().find('\0') == std::string::npos,
            "Expected a repository-relative file");
    for (const auto& part : path) require(part != ".." && part != ".", "Invalid snapshot path");
    auto blob = [&](std::string_view oid) {
        require((oid.size() == 40 || oid.size() == 64) &&
                oid.find_first_not_of("0123456789abcdef") == oid.npos, "Expected full local commit ID");
        require(cat_file(repository, "-t", std::string(oid)) == "commit\n", "Not a commit");
        return cat_file(repository, "blob", std::string(oid) + ":" + path.generic_string());
    };
    const auto before = blob(before_commit);
    return impact_brief(before, blob(after_commit), decode);
#else
    (void)repository; (void)before_commit; (void)after_commit; (void)relative_file; (void)decode;
    throw std::runtime_error("Use the host's local snapshot reader on this platform");
#endif
}

} // namespace kr::ai_house
