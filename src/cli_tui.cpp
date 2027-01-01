// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cli_tui.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#include <climits>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
#include <charconv>
#include <cmath>
#include <utility>

namespace kr {
namespace {
constexpr std::array tiers{"Global", "Project", "File"};
using Type = GuiOptionType;

std::string safe_text(std::string s) {
    for (char& c : s) if (static_cast<unsigned char>(c) < 32 || c == 127) c = '?';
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

std::string decimal(double value) {
    char buf[64];
    auto end = std::to_chars(buf, buf + sizeof buf, value).ptr;
    return {buf, end};
}

std::string builtin(const GuiOptionSpec& s) {
    switch (s.type) {
        case Type::BoolFlag: return s.default_bool ? "true" : "false";
        case Type::TriStateFlag: return "auto";
        case Type::Int: return std::to_string(s.default_int);
        case Type::Double: return decimal(s.default_double);
        default: return s.default_string;
    }
}

// Parse before replacing any previous value. A repeatable list uses the
// existing argument tokenizer so quoted items can contain spaces.
bool apply(GuiOptionState& state, const GuiOptionSpec& s, std::string& v) {
    if (v.empty() || safe_text(v) != v) return false;
    const auto& id = s.id;
    if (s.type == Type::BoolFlag || s.type == Type::TriStateFlag) {
        if (s.type == Type::TriStateFlag && v == "auto") state.set_tri(id, GuiTriState::Auto);
        else if (v != "true" && v != "false") return false;
        else if (s.type == Type::BoolFlag) state.set_bool(id, v == "true");
        else state.set_tri(id, v == "true" ? GuiTriState::On : GuiTriState::Off);
    } else if (s.type == Type::Int || s.type == Type::Double) {
        auto parse = [&](auto& n) {
            auto end = v.data() + v.size();
            auto r = std::from_chars(v.data(), end, n);
            return r.ec == std::errc{} && r.ptr == end && std::isfinite(n) &&
                   !(s.has_min && (s.min_exclusive ? n <= s.min_val : n < s.min_val)) &&
                   !(s.has_max && n > s.max_val);
        };
        if (s.type == Type::Int) {
            std::int64_t n;
            if (!parse(n)) return false;
            state.set_int(id, n);
            v = std::to_string(n);
        } else {
            double n;
            if (!parse(n)) return false;
            state.set_double(id, n);
            v = decimal(n);
        }
    } else if (s.type == Type::RepeatableList) {
        std::vector<std::string> items;
        std::string error;
        if (!gui_split_command_line(v, items, error) || items.empty()) return false;
        state.set_list(id, std::move(items));
    } else {
        if (s.type == Type::EnumChoice && std::find(s.choices.begin(), s.choices.end(), v) == s.choices.end())
            return false;
        state.set_string(id, v);
    }
    return true;
}
}  // namespace

CliTui::CliTui() { search(""); }

bool CliTui::set(TuiScope scope, const std::string& id, std::string value) {
    const auto* spec = gui_find_option(id);
    GuiOptionState scratch;
    if (!spec || !apply(scratch, *spec, value)) {
        error_ = "Invalid value for " + safe_text(id);
        return false;
    }
    values_.at(static_cast<unsigned>(scope))[id] = std::move(value);
    error_.clear();
    return true;
}

void CliTui::reset(TuiScope scope, const std::string& id) {
    values_.at(static_cast<unsigned>(scope)).erase(id);
}

std::optional<TuiScope> CliTui::provenance(const std::string& id) const {
    for (int i = 2; i >= 0; --i) if (values_[i].contains(id)) return static_cast<TuiScope>(i);
    return {};
}

GuiOptionState CliTui::effective() const {
    GuiOptionState state;
    for (const auto& tier : values_)
        for (auto [id, value] : tier) apply(state, *gui_find_option(id), value);
    return state;
}

std::string CliTui::serialize() const {
    std::string out = "{";
    for (std::size_t i = 0; i < tiers.size(); ++i) {
        if (i) out += ',';
        out += quote(tiers[i]) + ":{";
        for (const auto& [id, value] : values_[i]) {
            if (out.back() != '{') out += ',';
            out += quote(id) + ":" + quote(value);
        }
        out += '}';
    }
    return out + "}\n";
}

void CliTui::search(std::string query) {
    query_ = safe_text(std::move(query));
    visible_ = gui_filter_options(effective(), query_, false, GuiCategory::QuickStart, true, false);
    cursor_ = 0;
}

std::string CliTui::selected() const {
    return visible_.empty() ? "" : gui_option_catalog()[visible_[cursor_].option_index].id;
}

void CliTui::key(TuiKey k, std::string_view text) {
    error_.clear();
    if (k == TuiKey::Esc) {
        if (mode_ == Mode::Browse) search("");
        mode_ = Mode::Browse;
        input_.clear();
    } else if (mode_ != Mode::Browse) {
        if (k == TuiKey::Text) input_ += safe_text(std::string(text));
        if (k == TuiKey::Slash) input_ += '/';
        if (k == TuiKey::Backspace && !input_.empty()) {
            auto last = input_.size() - 1;
            while (last && (static_cast<unsigned char>(input_[last]) & 0xc0) == 0x80) --last;
            input_.erase(last);
        }
        if (k == TuiKey::Enter) {
            if (mode_ == Mode::Search) search(input_);
            else if (!set(scope_, selected(), input_)) return;
            mode_ = Mode::Browse;
            input_.clear();
        }
    } else if (k == TuiKey::Tab) scope_ = static_cast<TuiScope>((static_cast<int>(scope_) + 1) % 3);
    else if (k == TuiKey::Slash) mode_ = Mode::Search;
    else if (k == TuiKey::Enter && !visible_.empty()) mode_ = Mode::Edit;
    else if (k == TuiKey::Up && cursor_) --cursor_;
    else if (k == TuiKey::Down && cursor_ + 1 < visible_.size()) ++cursor_;
}

void CliTui::update(TuiJob job) { jobs_.insert_or_assign(job.pid, std::move(job)); }
void CliTui::remove(std::uint64_t pid) { jobs_.erase(pid); }

std::string CliTui::render(bool ansi, std::size_t rows) const {
    std::string out = ansi ? "\x1b[H\x1b[2J" : "";
    out += "Options [" + std::string(tiers[static_cast<unsigned>(scope_)]) + "] /" + query_ + "\n";
    auto first = cursor_ < rows ? 0 : cursor_ + 1 - rows;
    for (auto i = first; i < visible_.size() && i - first < rows; ++i) {
        const auto& s = gui_option_catalog()[visible_[i].option_index];
        auto source = provenance(s.id);
        out += i == cursor_ ? "> " : "  ";
        out += s.flag + " = ";
        if (source) {
            auto index = static_cast<unsigned>(*source);
            out += values_[index].at(s.id) + " [" + tiers[index] + "]";
        } else out += builtin(s) + " [Default]";
        out += '\n';
    }
    if (mode_ != Mode::Browse) out += (mode_ == Mode::Search ? "/" : "Value > ") + input_ + "\n";
    if (!error_.empty()) out += "! " + error_ + "\n";
    out += "PID Board Phase Completed Expansions\n";
    for (const auto& [pid, j] : jobs_)
        out += std::to_string(pid) + " " + safe_text(j.board) + " " + safe_text(j.phase) + " " +
               std::to_string(j.completed) + "/" + std::to_string(j.total) + " " + std::to_string(j.expansions) + "\n";
    return out;
}

bool CliTui::progress(std::uint64_t pid, const std::string& board, std::string_view line) {
    detail::JsonValue root;
    std::string why;
    if (!detail::StrictJsonParser(line).parse(root, why)) return false;
    const auto& fields = root.obj_val;
    for (const char* key : {"routed", "total", "expansions"})
        if (!fields.contains(key) || !fields.at(key).is_int || fields.at(key).int_val < 0) return false;
    if (!fields.contains("progress") || fields.at("progress").str_val.empty() ||
        fields.at("routed").int_val > INT_MAX || fields.at("total").int_val > INT_MAX) return false;
    update({pid, board, fields.at("progress").str_val, static_cast<int>(fields.at("routed").int_val),
            static_cast<int>(fields.at("total").int_val), static_cast<std::uint64_t>(fields.at("expansions").int_val)});
    return true;
}

void CliTui::command(const std::string& line) {
    error_.clear();
    if (line.starts_with('/')) search(line.substr(1));
    else if (line == "j") key(TuiKey::Down);
    else if (line == "k") key(TuiKey::Up);
    else if (line == "tab") key(TuiKey::Tab);
    else if (line == "reset") reset(scope_, selected());
    else if (line.starts_with('=')) set(scope_, selected(), line.substr(1));
    else if (!line.empty()) error_ = "Unknown command";
}

int run_tui(const std::vector<std::string>& args, std::istream& in, std::ostream& out, std::ostream& err) {
    CliTui ui;
    std::map<std::uint64_t, std::string> logs;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const auto& arg = args[i];
        const auto split = arg.find('=');
        std::uint64_t pid = 0;
        const auto* end = arg.data() + std::min(split, arg.size());
        const auto result = std::from_chars(arg.data(), end, pid);
        if (result.ec != std::errc{} || result.ptr != end || !pid || split >= arg.size() - 1 ||
            !logs.emplace(pid, arg.substr(split + 1)).second) {
            err << "Use hyperroute tui [PID=PROGRESS_FILE ...]\n";
            return kExitUsage;
        }
    }
    // Read only complete lines from the tail. Ignore diagnostics interleaved
    // with progress. The command loop and refresh thread share only this UI.
    std::mutex mutex;
    std::string previous;
#ifdef _WIN32
    const bool ansi = &out == &std::cout && _isatty(_fileno(stdout));
#else
    const bool ansi = &out == &std::cout && isatty(STDOUT_FILENO);
#endif
    auto refresh = [&] {
        for (const auto& [pid, name] : logs) {
            const std::filesystem::path path(std::u8string(name.begin(), name.end()));
            std::error_code ec;
            ui.update({pid, name, "waiting", 0, 0, 0});
            if (!std::filesystem::is_regular_file(path, ec)) continue;
            std::ifstream file(path, std::ios::binary | std::ios::ate);
            const auto size = static_cast<std::streamoff>(file.tellg());
            if (size < 0) continue;
            constexpr std::streamoff limit = 65536;
            file.seekg(std::max<std::streamoff>(0, size - limit));
            std::string data(static_cast<std::size_t>(std::min(size, limit)), '\0');
            file.read(data.data(), static_cast<std::streamsize>(data.size()));
            std::istringstream lines(data);
            std::string line;
            if (size > limit) std::getline(lines, line);
            while (std::getline(lines, line) && !lines.eof())
                if (line.starts_with('{')) ui.progress(pid, name, line);
        }
        auto screen = ui.render(ansi);
        if (screen != previous) {
            out << screen << "/search  j/k  tab  =value  reset  args  json  q\n" << std::flush;
            previous = std::move(screen);
        }
    };
    refresh();
    std::jthread watch;
    if (!logs.empty()) watch = std::jthread([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            std::lock_guard guard(mutex);
            refresh();
        }
    });
    for (std::string line; std::getline(in, line) && line != "q";) {
        std::lock_guard guard(mutex);
        if (line == "json") out << ui.serialize();
        else if (line == "args") {
#ifdef _WIN32
            constexpr auto shell = GuiShellStyle::PowerShell;
#else
            constexpr auto shell = GuiShellStyle::Posix;
#endif
            out << "hyperroute";
            for (const auto& arg : gui_build_cli_args(ui.effective())) out << ' ' << gui_quote_arg(arg, shell);
            out << '\n';
        } else {
            ui.command(line);
            refresh();
        }
    }
    return kExitOk;
}
}  // namespace kr
