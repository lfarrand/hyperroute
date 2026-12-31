// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_execution_sandbox.hpp"

#include <algorithm>
#include <cerrno>
#include <optional>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kr::spice_sandbox {
namespace {
namespace fs = std::filesystem;

void check(bool ok, const char* error) {
    if (!ok) throw std::runtime_error(error);
}

void charge(std::uint64_t bytes, std::uint64_t& remaining, std::uint64_t limit) {
    check(bytes <= limit && bytes <= remaining, "SPICE model or total input too large");
    remaining -= bytes;
}

void component(const fs::path& part) {
    const auto s = part.string();
    check(!s.empty() && (s == "." || (s.front() != '.' && s.back() != '.' && s.back() != ' ' &&
                                      s.find_first_of(":\\/\0", 0, 4) == s.npos)),
          "Unsafe SPICE path component");
}

#ifdef _WIN32
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
};

std::optional<std::string> read_model(const fs::path& path, std::uint64_t& remaining,
                                      std::uint64_t limit = model_limit) {
    auto current = path.root_path();
    check(path.root_name().native().size() == 2 && path.root_name().native()[1] == L':',
          "Expected a local model root");
    std::vector<Handle> parents;
    BY_HANDLE_FILE_INFORMATION info{};
    for (const auto& part : path.relative_path()) {
        component(part);
        if (part == ".") continue;
        current /= part;
        const bool last = current == path;
        Handle file(CreateFileW(current.c_str(), last ? GENERIC_READ : FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (file.value == INVALID_HANDLE_VALUE) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
            throw std::runtime_error("Cannot open SPICE model");
        }
        check(GetFileType(file.value) == FILE_TYPE_DISK && GetFileInformationByHandle(file.value, &info) &&
                  !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                  bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != last,
              "Unsafe model file");
        parents.push_back(std::move(file)); // deny rename until the read completes
    }
    check(!parents.empty() && info.nNumberOfLinks == 1, "Linked model file");
    charge((std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow, remaining, limit);
    std::string data(info.nFileSizeLow, '\0');
    DWORD count{};
    check(ReadFile(parents.back().value, data.data(), info.nFileSizeLow, &count, nullptr) &&
              count == info.nFileSizeLow,
          "Cannot read SPICE model");
    return data;
}
#else
struct Fd {
    int value;
    ~Fd() {
        if (value >= 0) close(value);
    }
};

std::optional<std::string> read_model(const fs::path& path, std::uint64_t& remaining,
                                      std::uint64_t limit = model_limit) {
    Fd file{open(path.root_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    check(file.value >= 0, "Cannot open model root");
#ifdef __APPLE__
    // Use the physical macOS temporary roots. Never resolve a project link.
    if (path.native().starts_with("/var/") || path.native().starts_with("/tmp/")) {
        const int next = openat(file.value, "private", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        check(next >= 0, "Cannot open the macOS temporary root");
        close(std::exchange(file.value, next));
    }
#endif
    for (const auto& part : path.relative_path()) {
        component(part);
        const int next = openat(file.value, part.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (next < 0 && errno == ENOENT) return {};
        check(next >= 0, "Cannot open model component without following links");
        close(std::exchange(file.value, next));
    }
    struct stat st{};
    check(!fstat(file.value, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1, "Unsafe model file");
    charge(static_cast<std::uint64_t>(st.st_size), remaining, limit);
    std::string data(static_cast<std::size_t>(st.st_size), '\0');
    for (std::size_t pos = 0; pos < data.size();) {
        auto count = read(file.value, data.data() + pos, data.size() - pos);
        if (count < 0 && errno == EINTR) continue;
        check(count > 0, "Cannot read model file");
        pos += static_cast<std::size_t>(count);
    }
    return data;
}
#endif

std::string_view trim(std::string_view text) {
    auto start = text.find_first_not_of(" \t");
    if (start == text.npos) return {};
    return text.substr(start, text.find_last_not_of(" \t") - start + 1);
}

std::string lower(std::string_view text) {
    std::string s(text);
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string_view word(std::string_view& s) {
    const auto head = s.substr(0, s.find_first_of(" \t"));
    s = trim(s.substr(head.size()));
    return head;
}

bool one_of(std::string_view token, std::initializer_list<std::string_view> words) {
    return std::find(words.begin(), words.end(), token) != words.end();
}

// Flatten every reference while its bytes are pinned. The simulator sees only
// validated cards, never the model paths or unparsed continuation lines.
class Parser {
public:
    explicit Parser(const Options& o) : options(o) {}
    std::string parse(std::string_view cards, bool fragment = false) {
        check(cards.size() <= input_limit, "SPICE input too large");
        remaining -= cards.size();
        if (!fragment) output = "* Checked circuit\n";
        file(cards, {}, {}, fragment ? 1 : 0);
        check(elements && (fragment || ended), "Incomplete SPICE deck");
        return std::move(output);
    }

private:
    const Options& options;
    std::uint64_t remaining = input_limit;
    std::string output;
    bool ended = false, elements = false;
    unsigned references = 0;

    void include(std::string_view args, bool library, const fs::path& parent, unsigned depth) {
        check(depth < 32 && ++references <= 1024 && !args.empty(), "Invalid or recursive include");
        std::string_view name;
        if (args.front() == '"' || args.front() == '\'') {
            auto end = args.find(args.front(), 1);
            check(end != args.npos, "Unterminated model path");
            name = args.substr(1, end - 1);
            args = trim(args.substr(end + 1));
        } else
            name = word(args);
        check(!name.empty() && name.size() <= 1024 && name.front() != '/' &&
                  name.find_first_of(":\\*?\"<>|") == name.npos && (library || args.empty()) &&
                  args.find_first_of(" \t") == args.npos,
              "Unsafe model path or section");
        fs::path relative(name);
        for (auto it = relative.begin(); it != relative.end(); ++it) {
            component(*it);
            check(*it != "." || it == relative.begin(), "Invalid model path");
        }
        auto load = [&](const fs::path& root) {
            check(root.is_absolute(), "Model roots must be absolute");
            for (const auto& part : root.relative_path())
                if (!part.empty()) component(part);
            const auto candidate = (root / relative).lexically_normal();
            auto data = read_model(candidate, remaining);
            if (!data) return false;
            file(*data, candidate.parent_path(), lower(args), depth + 1);
            return true;
        };
        if (!parent.empty() && load(parent)) return;
        for (const auto& root : options.roots)
            if (load(root)) return;
        throw std::runtime_error("Model not found in allowed roots");
    }

    void card(std::string_view line, const fs::path& parent, unsigned depth, bool emit) {
        auto args = line;
        const auto op = lower(word(args));
        check(!ended && !op.empty(), "Unexpected card after end");
        if (op == ".include" || op == ".lib") {
            check(emit, "Include in unselected section");
            include(args, op == ".lib", parent, depth);
            return;
        }
        constexpr auto safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.,()+-= \t";
        const auto text = lower(line);
        check(line.find_first_not_of(safe) == line.npos && text.find("file") == text.npos,
              "Unsafe SPICE card");
        check(!one_of(op, {"shell", "system", "cd", "wrdata", "write", "save", "source", "set", "echo", "osdi"}),
              "Forbidden SPICE command");
        if (op == ".end") {
            check(!depth && args.empty(), "Invalid end");
            ended = true;
        } else if (op.front() == '.') {
            const bool model = one_of(op, {".model", ".subckt", ".ends", ".param", ".global"});
            check(model || (!depth && one_of(op, {".op", ".tran", ".dc", ".ac", ".temp", ".title",
                                                  ".noise", ".pz", ".sp", ".disto"})),
                  "Forbidden SPICE directive");
        } else {
            check(std::string_view("rclviegfhqmdxjk").find(op.front()) != op.npos && !args.empty(),
                  "Unsupported SPICE element");
            if (emit) elements = true;
        }
        if (emit) {
            output.append(line).push_back('\n');
            check(output.size() <= input_limit, "Expanded SPICE deck too large");
        }
    }

    void file(std::string_view data, const fs::path& parent, const std::string& section, unsigned depth) {
        std::string pending, active;
        bool found = false;
        auto flush = [&] {
            if (pending.empty()) return;
            std::string_view args = pending;
            const auto op = lower(word(args));
            if (!section.empty() && op == ".lib" && !args.empty() && args.find_first_of(" \t") == args.npos) {
                check(active.empty(), "Nested library section");
                active = lower(args);
                if (active == section) {
                    check(!found, "Duplicate library section");
                    found = true;
                }
            } else if (op == ".endl") {
                check(!active.empty() && (args.empty() || lower(args) == active), "Invalid library end");
                active.clear();
            } else
                card(pending, parent, depth, active == section);
            pending.clear();
        };
        while (!data.empty()) {
            auto end = data.find('\n');
            auto line = data.substr(0, end);
            data.remove_prefix(line.size() + (end != data.npos));
            if (line.ends_with('\r')) line.remove_suffix(1);
            check(line.size() <= 65536 &&
                      std::all_of(line.begin(), line.end(),
                                  [](unsigned char c) { return (c >= 32 && c < 127) || c == '\t'; }),
                  "Invalid SPICE text");
            line = trim(line);
            if (line.empty() || line.front() == '*') continue;
            line = trim(line.substr(0, line.find_first_of(";$")));
            if (line.empty()) continue;
            if (line.front() == '+') {
                check(!pending.empty(), "Orphan continuation");
                pending += ' ';
                const auto tail = trim(line.substr(1));
                check(!tail.starts_with('.') || (tail.size() > 1 && tail[1] >= '0' && tail[1] <= '9'),
                      "Directive in SPICE continuation");
                pending += tail;
                check(pending.size() <= 65536, "Card too long");
            } else {
                flush();
                pending = line;
            }
        }
        flush();
        check(active.empty() && (section.empty() || found), "Unclosed block or missing section");
    }
};

} // namespace

std::string sanitize(std::string_view cards, const Options& options) {
    return Parser(options).parse(cards);
}

std::string sanitize_elements(std::string_view cards, const std::vector<fs::path>& roots) {
    const Options options{roots};
    return Parser(options).parse(cards, true);
}

std::string read_deck(const fs::path& directory) {
    std::uint64_t remaining = input_limit;
    auto data = read_model(directory / "deck", remaining, input_limit);
    check(data.has_value(), "Missing SPICE deck");
    return std::move(*data);
}

} // namespace kr::spice_sandbox
