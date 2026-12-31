// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_voice_lab_companion.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kr::ai_voice {
namespace {
namespace fs = std::filesystem;
constexpr std::size_t max_samples = 30 * 16000;
constexpr std::size_t max_log = 16 * 1024 * 1024;
constexpr std::size_t max_text = 4096;
std::mutex journal_mutex;

Reply failure(VoiceStatus status, std::string reason) {
    Reply reply;
    reply.status = status;
    reply.reason = std::move(reason);
    return reply;
}

Reply refused() {
    auto reply = failure(VoiceStatus::Ready, "Board edits require manual click confirmation.");
    reply.result = VoiceCommandResult::RefusedMutationForbidden;
    return reply;
}

bool printable(std::string_view s) {
    return !s.empty() && s.size() <= max_text &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 32 && c < 127; });
}

std::string payload(const Entry& e) {
    std::string escaped;
    for (char c : e.note) {
        if (c == '"' || c == '\\') escaped += '\\';
        escaped += c;
    }
    return "{\"schema_version\":1,\"unix_ms\":" + std::to_string(e.unix_ms) + ",\"previous_sha256\":\"" +
           e.previous_sha256 + "\",\"note\":\"" + escaped + "\"}";
}

std::string record(const Entry& e) {
    auto body = payload(e);
    body.pop_back();
    return body + ",\"sha256\":\"" + e.sha256 + "\"}";
}

constexpr auto journal = "bring-up.jsonl";
std::string previous(const std::vector<Entry>& entries) {
    return entries.empty() ? std::string(64, '0') : entries.back().sha256;
}

std::optional<std::vector<Entry>> verify(std::istream& in) {
    namespace json = rule_json;
    std::vector<Entry> entries;
    std::string line;
    while (std::getline(in, line)) {
        if (in.eof() || line.size() > 2 * max_text + 256) return {};
        const auto obj = json::parse(line, {"schema_version", "unix_ms", "previous_sha256", "note", "sha256"});
        const auto& time = json::get(obj, "unix_ms", json::Kind::Number);
        Entry e{time.int_val, json::text(obj, "note"), json::text(obj, "previous_sha256"),
                json::text(obj, "sha256")};
        if (!time.is_int || e.unix_ms < 0 || !printable(e.note) || e.previous_sha256 != previous(entries) ||
            e.sha256 != input_sha256(payload(e)) || record(e) != line)
            return {};
        entries.push_back(std::move(e));
    }
    if (in.bad()) return {};
    return entries;
}

#if defined(__unix__) || defined(__APPLE__)
struct Handle {
    int fd;
    ~Handle() {
        if (fd >= 0) ::close(fd);
    }
};
#endif

// Validate and append under one lock. On POSIX, also lock across processes
// and operate on the same non-linked file descriptor throughout.
std::optional<std::vector<Entry>> transact(const fs::path& root, Entry* add) {
    std::lock_guard lock(journal_mutex);
    try {
        const auto dir = root / ".hrvault";
        const auto file = dir / journal;
        if (root.empty() || fs::is_symlink(dir) || fs::is_symlink(file)) return {};
        if (!add && !fs::exists(file)) return std::vector<Entry>{};
        if (add) fs::create_directory(dir);
#if defined(__unix__) || defined(__APPLE__)
        Handle vault{::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
        if (vault.fd < 0) return {};
        const int mode = add ? O_RDWR | O_CREAT | O_APPEND : O_RDONLY;
        Handle log{::openat(vault.fd, journal, mode | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600)};
        struct stat info{};
        if (log.fd < 0 || ::flock(log.fd, add ? LOCK_EX : LOCK_SH) || ::fstat(log.fd, &info) ||
            !S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_size < 0 ||
            static_cast<std::uintmax_t>(info.st_size) > max_log)
            return {};
        const auto size = static_cast<std::size_t>(info.st_size);
        std::string bytes(size, '\0');
        if (::read(log.fd, bytes.data(), size) != static_cast<ssize_t>(size)) return {};
        std::istringstream in(std::move(bytes));
#else
        if (!fs::exists(file)) std::ofstream(file, std::ios::binary | std::ios::app).close();
        if (!fs::is_regular_file(file) || fs::hard_link_count(file) != 1) return {};
        const auto size = fs::file_size(file);
        if (size > max_log) return {};
        std::ifstream in(file, std::ios::binary);
        if (!in) return {};
#endif
        auto entries = verify(in);
        if (!entries || !add) return entries;
        add->previous_sha256 = previous(*entries);
        add->sha256 = input_sha256(payload(*add));
        const auto line = record(*add) + "\n";
        if (size > max_log - line.size()) return {};
#if defined(__unix__) || defined(__APPLE__)
        if (::write(log.fd, line.data(), line.size()) != static_cast<ssize_t>(line.size()) || ::fsync(log.fd))
            return {};
#else
        in.close();
        std::ofstream out(file, std::ios::binary | std::ios::app);
        out << line;
        out.close();
        if (!out) return {};
#endif
        return entries;
    } catch (const std::exception&) {
        return {};
    }
}

struct Token {
    std::string word;
    std::size_t end;
};
using Words = std::vector<Token>;
Words words(std::string_view s) {
    Words result;
    // Split letters and digits, so U4 and U 4 take the very same path.
    for (std::size_t i = 0; i < s.size();) {
        auto category = [](char c) {
            if (c >= '0' && c <= '9') return 1;
            return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) ? 2 : 0;
        };
        const int kind = category(s[i]);
        const auto start = i++;
        if (!kind) continue;
        while (i < s.size() && category(s[i]) == kind) ++i;
        auto word = std::string(s.substr(start, i - start));
        for (auto& c : word)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 'a' - 'A');
        static constexpr std::string_view numbers[]{
            "zero",     "one",     "two",     "three",     "four",     "five",     "six",
            "seven",    "eight",   "nine",    "ten",       "eleven",   "twelve",   "thirteen",
            "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen", "twenty"};
        auto it = std::find(std::begin(numbers), std::end(numbers), word);
        if (it != std::end(numbers)) word = std::to_string(it - std::begin(numbers));
        result.push_back({std::move(word), i});
    }
    return result;
}

bool number(const std::string& s) {
    return s.front() >= '0' && s.front() <= '9';
}

std::string rail(const Words& w, std::size_t i) {
    if (w.size() == i + 3 && number(w[i].word)) {
        if (w[i + 1].word == "v" && number(w[i + 2].word)) return w[i].word + "v" + w[i + 2].word;
        if (number(w[i + 1].word) && w[i + 2].word == "v") return w[i].word + "v" + w[i + 1].word;
    }
    if (w.size() == i + 4 && number(w[i].word) && w[i + 1].word == "point" && number(w[i + 2].word) &&
        (w[i + 3].word == "v" || w[i + 3].word == "volts"))
        return w[i].word + "v" + w[i + 2].word;
    if (w.size() == i + 1) return w[i].word;
    return {};
}

bool edit_word(const Token& token) {
    static constexpr std::string_view edits[]{
        "delete",    "remove",  "erase",     "rip",     "cut",     "add",        "insert", "place",
        "move",      "rotate",  "swap",      "replace", "change",  "modify",     "edit",   "set",
        "update",    "route",   "reroute",   "unroute", "connect", "disconnect", "wire",   "rewire",
        "draw",      "resize",  "widen",     "shrink",  "flip",    "patch",      "apply",  "fix",
        "autofix",   "approve", "accept",    "waive",   "waiver",  "override",   "ignore", "commit",
        "save",      "undo",    "redo",      "rename",  "disable", "enable",     "clear",  "reset",
        "push",      "merge",   "create",    "paste",   "drop",    "assign",     "short",  "copper",
        "schematic", "bom",     "footprint", "rule",    "rules"};
    return std::find(std::begin(edits), std::end(edits), token.word) != std::end(edits);
}

} // namespace

std::optional<std::vector<Entry>> read_log(const fs::path& root) {
    return transact(root, nullptr);
}

Reply resolve(std::string_view text, const ProbeSnapshot& board, const fs::path& root, std::int64_t time) {
    if (!printable(text)) return refused();
    const auto w = words(text);
    if (w.empty() || std::any_of(w.begin(), w.end(), edit_word)) return refused();
    Reply r;
    r.result = VoiceCommandResult::NotFound;
    r.reason = "missing_or_ambiguous_probe";
    auto starts = [&](std::initializer_list<std::string_view> prefix) {
        return w.size() >= prefix.size() &&
               std::equal(prefix.begin(), prefix.end(), w.begin(),
                          [](auto expected, const Token& actual) { return expected == actual.word; });
    };
    if (starts({"log", "bring", "up", "note"}) || starts({"log", "bringup", "note"})) {
        const std::size_t n = w[1].word == "bring" ? 4 : 3;
        if (w.size() <= n) return refused();
        const auto start = text.find_first_not_of(" :,", w[n - 1].end);
        r.command = VoiceCommand::LogBringUpNote;
        Entry entry{time, std::string(text.substr(start)), {}, {}};
        if (time >= 0 && transact(root, &entry)) r.entry = std::move(entry);
        r.result = r.entry ? VoiceCommandResult::Resolved : VoiceCommandResult::LogFailed;
        r.reason = r.entry ? "" : "vault_append_failed";
        return r;
    }
    if (starts({"show", "expected"}) && w.size() >= 5 && w[3].word == "on") {
        r.command = VoiceCommand::QueryExpectedBringUp;
        Quantity quantity;
        if (w[2].word == "resistance")
            quantity = Quantity::Resistance;
        else if (w[2].word == "voltage")
            quantity = Quantity::Voltage;
        else if (w[2].word == "current")
            quantity = Quantity::Current;
        else
            return refused();
        // A leading minus is part of a supply name. Never silently map a
        // negative rail to its positive counterpart by stripping punctuation.
        if (text.substr(w[3].end).find('-') != text.npos) return refused();
        const auto name = rail(w, 4);
        if (name.empty()) return refused();
        for (const auto& window : board.expected) {
            if (window.quantity != quantity || window.net.find('-') != std::string::npos ||
                rail(words(window.net), 0) != name)
                continue;
            if (r.expected || !std::isfinite(window.low) || !std::isfinite(window.high) ||
                window.low > window.high) {
                r.expected.reset();
                return r;
            }
            r.expected = window;
        }
        if (!r.expected) return r;
        r.net = r.expected->net;
    } else {
        std::string ref, pin;
        if (starts({"highlight"}) && w.size() == 5 && !number(w[1].word) && number(w[2].word) &&
            w[3].word == "pin" && number(w[4].word)) {
            r.command = VoiceCommand::HighlightPin;
            ref = (w[1].word == "you" ? "u" : w[1].word) + w[2].word;
            pin = w[4].word;
        } else if (((starts({"what", "connects", "to", "tp"}) && w.size() == 5) ||
                    (starts({"what", "connects", "to", "test", "point"}) && w.size() == 6)) &&
                   number(w.back().word)) {
            r.command = VoiceCommand::QueryConnectivity;
            ref = "tp" + w.back().word;
        } else
            return refused();
        for (auto& c : ref)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c + 'A' - 'a');
        const Pad* found = nullptr;
        for (const auto& p : board.pads) {
            if (p.ref != ref || (!pin.empty() && p.pin != pin)) continue;
            if (found) return r;
            found = &p;
        }
        if (!found || (pin.empty() && found->net.empty())) return r;
        r.pad = *found;
        r.net = found->net;
        if (!pin.empty()) {
            constexpr std::int64_t radius = 1000;
            r.zoom =
                Rect{found->x_um - radius, found->y_um - radius, found->x_um + radius, found->y_um + radius};
        } else {
            for (const auto& p : board.pads)
                if (p.net == r.net) r.connected.push_back(p.ref + "." + p.pin);
            std::sort(r.connected.begin(), r.connected.end());
        }
    }
    r.reason.clear();
    r.result = VoiceCommandResult::Resolved;
    return r;
}

std::optional<std::vector<std::int16_t>> read_wav(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 44 || bytes.size() > max_samples * 2 + 4096) return {};
    auto tag = [&](std::size_t i) {
        return std::string_view(reinterpret_cast<const char*>(bytes.data() + i), 4);
    };
    auto u16 = [&](std::size_t i) -> std::uint16_t { return bytes[i] | (bytes[i + 1] << 8); };
    auto u32 = [&](std::size_t i) { return u16(i) | (std::uint32_t{u16(i + 2)} << 16); };
    if (tag(0) != "RIFF" || u32(4) != bytes.size() - 8 || tag(8) != "WAVE") return {};
    bool format = false;
    std::vector<std::int16_t> samples;
    for (std::size_t i = 12; i < bytes.size();) {
        if (bytes.size() - i < 8) return {};
        auto id = tag(i);
        const std::size_t size = u32(i + 4);
        i += 8;
        if (size > bytes.size() - i || (size & 1) > bytes.size() - i - size) return {};
        if (id == "fmt ") {
            if (format || (size != 16 && !(size == 18 && u16(i + 16) == 0)) || u16(i) != 1 || u16(i + 2) != 1 ||
                u32(i + 4) != 16000 || u32(i + 8) != 32000 || u16(i + 12) != 2 || u16(i + 14) != 16)
                return {};
            format = true;
        } else if (id == "data") {
            if (!format || !samples.empty() || size == 0 || size % 2 || size > max_samples * 2) return {};
            samples.reserve(size / 2);
            for (std::size_t j = 0; j < size; j += 2)
                samples.push_back(std::bit_cast<std::int16_t>(u16(i + j)));
        }
        i += size + (size & 1);
    }
    if (samples.empty()) return {};
    return samples;
}

Companion::Companion(std::span<const std::uint8_t> weights, const LoadWhisper& loader) {
    try {
        if (!weights.empty() && loader) decode_ = loader(weights);
    } catch (...) {
        decode_ = {};
    }
}

void Companion::opt_in(Trigger t) {
    trigger_ = t;
    state_ = MicState::Armed;
}
void Companion::off() {
    state_ = MicState::Off;
}
void Companion::press(Trigger t, bool down) {
    if (state_ != MicState::Off && trigger_ == t) state_ = down ? MicState::Capturing : MicState::Armed;
}

Reply Companion::pcm(Pcm samples, const ProbeSnapshot& board, const fs::path& root, std::int64_t time) const {
    if (!decode_) return failure(VoiceStatus::Unavailable, "whisper_model_absent");
    if (!indicator()) return failure(VoiceStatus::Off, "mic_off");
    if (samples.empty() || samples.size() > max_samples)
        return failure(VoiceStatus::InvalidAudio, "invalid_pcm");
    std::optional<std::string> transcript;
    try {
        transcript = decode_(samples);
    } catch (...) {
        transcript.reset();
    }
    if (!transcript) return failure(VoiceStatus::Unavailable, "whisper_model_absent");
    return resolve(*transcript, board, root, time);
}

Reply Companion::wav(std::span<const std::uint8_t> bytes, const ProbeSnapshot& board, const fs::path& root,
                     std::int64_t time) const {
    if (!decode_ || !indicator()) return pcm({}, board, root, time);
    const auto audio = read_wav(bytes);
    if (!audio) return failure(VoiceStatus::InvalidAudio, "invalid_wav");
    return pcm(*audio, board, root, time);
}

} // namespace kr::ai_voice
