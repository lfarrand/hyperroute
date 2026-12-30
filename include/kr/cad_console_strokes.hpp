// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::cad {

// Signed decimal, up to nine fractional places. Bare distances are mm.
// Round to nearest nm, ties away from zero. Reject out-of-range input.
std::optional<std::int64_t> distance_nm(std::string_view token);

struct ConsolePoint {
    std::int64_t x_nm = 0, y_nm = 0;
    bool operator==(const ConsolePoint&) const = default;
};

enum class Action { Move, Pick, ZoomFit, ZoomIn, FlipLayer, AddVia, Cancel, Undo };
struct Event {
    Action action;
    ConsolePoint position; // Absolute, including for actions captured after a relative motion.
    bool operator==(const Event&) const = default;
};
struct Result {
    std::vector<Event> events;
    std::string error;
    explicit operator bool() const { return error.empty(); }
};

// A line is a semicolon-separated program or "alias NAME program" /
// "funckey KEY program". Bindings are case sensitive and may refer forward.
// No partial output, cursor advance or recording on a failed expansion.
class Console {
  public:
    explicit Console(ConsolePoint origin = {});
    ConsolePoint cursor() const { return cursor_; }
    Result execute(std::string_view line);
    Result key(char key);
    void start_recording();
    std::vector<Event> stop_recording();
    Result replay(std::span<const Event> sequence);

  private:
    Result run(std::string_view program);
    std::map<std::string, std::string, std::less<>> aliases_;
    std::map<char, std::string> keys_;
    ConsolePoint cursor_;
    bool recording_ = false;
    std::vector<Event> tape_;
};

struct Pixel {
    double x, y;
};
struct Sample {
    Pixel point;
    std::uint64_t time_ms;
};
enum class Capture { OrdinaryDrag, GestureButton };
struct Guards {
    double travel_px = 24, speed_px_per_s = 100, max_angle_deg = 25;
};
struct Stroke {
    Action action;
    std::vector<Pixel> path;
};
// A gesture must be explicitly armed on button-down. Match an arc-length
// resampled path against templates in screen coordinates (+y down).
std::optional<Action> recognize(std::span<const Sample> input, Capture capture, std::span<const Stroke> templates,
                                Guards guards = {});

} // namespace kr::cad
