// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_voice {

enum class MicState { Off, Armed, Capturing };
enum class Trigger { PushToTalk, FootPedal };
enum class VoiceStatus { Off, Unavailable, InvalidAudio, Ready };
enum class VoiceCommand { HighlightPin, QueryConnectivity, QueryExpectedBringUp, LogBringUpNote };
enum class VoiceCommandResult { NoCommand, Resolved, NotFound, RefusedMutationForbidden, LogFailed };
enum class Quantity { Resistance, Voltage, Current };

struct Pad {
    std::string ref, pin, net, layer;
    int x_um, y_um;
    bool operator==(const Pad&) const = default;
};
struct Rect {
    std::int64_t left_um, top_um, right_um, bottom_um;
    bool operator==(const Rect&) const = default;
};
struct Window {
    std::string net;
    Quantity quantity;
    double low, high; // ohms, volts or amperes
    bool operator==(const Window&) const = default;
};
struct ProbeSnapshot {
    std::vector<Pad> pads;
    std::vector<Window> expected;
};
struct Entry {
    std::int64_t unix_ms;
    std::string note, previous_sha256, sha256;
    bool operator==(const Entry&) const = default;
};
struct Reply {
    VoiceStatus status = VoiceStatus::Ready;
    VoiceCommandResult result = VoiceCommandResult::NoCommand;
    std::string reason;
    std::optional<VoiceCommand> command;
    std::optional<Pad> pad;
    std::optional<Rect> zoom;
    std::string net;
    std::vector<std::string> connected; // sorted RefDes.pin, including the probe
    std::optional<Window> expected;
    std::optional<Entry> entry;
};

// Trusted local adapter. The loader must validate weights with whisper.cpp
// and return an empty decoder on failure. The decoder owns its model context,
// borrows samples for this call only and returns nullopt on engine failure.
using Pcm = std::span<const std::int16_t>;
using Decoder = std::function<std::optional<std::string>(Pcm)>;
using LoadWhisper = std::function<Decoder(std::span<const std::uint8_t>)>;
std::optional<std::vector<std::int16_t>> read_wav(std::span<const std::uint8_t>);

// Only the fixed bring-up journal below the project root can be written.
// A broken chain or malformed record invalidates the whole journal.
std::optional<std::vector<Entry>> read_log(const std::filesystem::path& project_root);
Reply resolve(std::string_view transcript, const ProbeSnapshot&, const std::filesystem::path& project_root,
              std::int64_t unix_ms);

class Companion {
public:
    Companion() = default;
    Companion(std::span<const std::uint8_t> weights, const LoadWhisper&);
    MicState state() const { return state_; }
    bool indicator() const { return state_ == MicState::Capturing; }
    void opt_in(Trigger);
    void off();
    void press(Trigger, bool down);
    Reply pcm(Pcm, const ProbeSnapshot&, const std::filesystem::path&, std::int64_t unix_ms) const;
    Reply wav(std::span<const std::uint8_t>, const ProbeSnapshot&, const std::filesystem::path&,
              std::int64_t unix_ms) const;

private:
    MicState state_ = MicState::Off;
    Trigger trigger_ = Trigger::PushToTalk;
    Decoder decode_;
};

} // namespace kr::ai_voice
