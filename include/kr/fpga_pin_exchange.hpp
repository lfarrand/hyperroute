// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Item 684. One package, with designer-supplied rules and occupied pads.
// Coordinates are integer micrometres in a common board frame.
class FpgaPinExchange {
public:
    using Map = std::map<std::string, std::string>;
    struct Point {
        int x = 0, y = 0;
        bool operator==(const Point&) const = default;
    };
    struct Bank {
        int vcco_mv = 0;
        std::set<std::string> standards;
        bool operator==(const Bank&) const = default;
    };
    struct Pin {
        std::string bank;
        Point pad;
        std::set<std::string> capabilities;
        std::string mate, byte_lane, quad;
        bool operator==(const Pin&) const = default;
    };
    struct Device {
        std::string revision;  // Package and revision identifier from the pin table.
        std::map<std::string, Bank> banks;
        std::map<std::string, Pin> pins;
        bool operator==(const Device&) const = default;
    };
    struct Signal {
        std::string original, standard;
        Point destination;
        bool clock = false;
        std::string byte_lane;  // Scoped to the original bank.
        std::string mate;       // Reciprocal logical port name.
        bool positive = false;
        bool allow_inversion = false;  // Must be set on both legs.
        bool dqs = false;
        std::string swap_group;  // Empty means fixed. Only members of one group may exchange pads.
    };
    using Signals = std::map<std::string, Signal>;
    enum class Manifest { CSV, JSON };
    enum class Format { XDC, QSF, PCF };
    struct Constraints {
        Map locations, standards;
        std::map<std::string, bool> diff_term;
        bool operator==(const Constraints&) const = default;
    };

    // Invalid or ambiguous input throws std::invalid_argument. rewrite() edits
    // only location tokens, retaining comments, line endings and other settings.
    static Device read_manifest(Manifest format, std::string_view text);
    static std::string write_manifest(Manifest format, const Device& device);
    static Constraints parse(Format format, std::string_view text);
    static std::string emit(Format format, const Constraints& constraints);
    static std::string rewrite(Format format, std::string_view text, const Map& locations);

    FpgaPinExchange(Device device, Signals signals, std::string_view expected_revision);
    struct Issue {
        std::string source, port, pin, bank, reason;
    };
    using Issues = std::vector<Issue>;
    Issues validate(const Map& locations) const;
    struct Score {
        std::int64_t crossings = 0, manhattan_um = 0;
        auto operator<=>(const Score&) const = default;
    };
    Score score(const Map& locations) const;
    Map optimize(const Map& locations) const;

    struct Snapshot {
        Format format;
        std::string constraints;
        Map schematic;  // Logical port -> ball.
        Map pcb;        // Ball -> logical net (same names as ports).
        bool operator==(const Snapshot&) const = default;
    };
    struct Edit {
        std::string port, from, to;
        bool operator==(const Edit&) const = default;
    };
    struct Patch {
        std::string before_sha256, after_sha256;
        std::vector<Edit> edits;
        bool operator==(const Patch&) const = default;
    };
    Issues audit(const Snapshot& state) const;
    // Start with three agreeing views. A proposal may come from any view.
    Patch propose(const Snapshot& state, const Map& target) const;
    Patch propose_from_constraints(const Snapshot& state, Format format, std::string_view text) const;
    Patch propose_from_pcb(const Snapshot& state, const Map& pad_nets) const;
    Snapshot apply(const Snapshot& state, const Patch& patch, bool undo = false) const;

private:
    Device device_;
    Signals signals_;
    Map owners_;  // Original pad -> port, including fixed ports.
    std::string policy_sha256_;
    std::string digest(const Snapshot& state) const;
    std::string refusal(const Signal& signal, const std::string& ball) const;
    Issues check(const Map& locations, const std::string& source) const;
    Issue issue(std::string source, std::string port, std::string pin, std::string reason) const;
};

}  // namespace kr
