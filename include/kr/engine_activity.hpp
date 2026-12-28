// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct CopperDensity;
}

namespace kr::activity {

struct Region {
    double left, top, right, bottom;  // KiCad coordinates in micrometres.
    bool operator==(const Region&) const = default;
};

enum class Phase { routing, placement, negotiation, parallel_workers };

struct Activity {
    Region region;
    Phase phase;
    unsigned workers;
};

struct Chip {
    std::string_view label;
    unsigned rgb;
    unsigned workers;
};

Chip status_chip(const Activity& activity) noexcept;

struct Job {
    std::uint64_t id, revision;
    bool operator==(const Job&) const = default;
};

struct Snapshot {
    Job job{};
    std::array<Activity, 32> regions{};
    unsigned count = 0;
};

// Make one channel for each job. Only the engine coordinator writes.
// Only the display reads. Either thread can stop the job.
class Channel {
public:
    explicit Channel(Job job) noexcept : job_(job) {}
    bool try_publish(std::span<const Activity> regions) noexcept;
    void finish() noexcept { stopped_.store(true); }
    void cancel() noexcept { finish(); }
    // Keep this object on the engine stack until the job returns or throws.
    struct Lifetime {
        Channel& channel;
        explicit Lifetime(Channel& owner) noexcept : channel(owner) {}
        Lifetime(const Lifetime&) = delete;
        Lifetime& operator=(const Lifetime&) = delete;
        ~Lifetime() { channel.finish(); }
    };

    // Replace the complete display on each refresh. An empty result clears it.
    Snapshot display(Job current) noexcept;

private:
    static constexpr unsigned pending = 4;
    const Job job_;
    std::array<Snapshot, 3> slots_{};
    unsigned writer_ = 0, reader_ = 1;
    std::atomic<unsigned> middle_{2};
    std::atomic<bool> stopped_{false};
};

struct Location {
    std::uint64_t revision;
    Region region;
    bool operator==(const Location&) const = default;
};

struct DensityResult {
    Location target;
    std::string layer;
    int column, row;
    double board_mm2, fraction;
    bool outside, pair_outside;

    // Send the same zoom command to the two docked views.
    bool zoom(std::uint64_t current, Location& pcb, Location& other) const noexcept;
};

struct DensityLookup {
    std::optional<DensityResult> result;
    std::string issue;
};

DensityLookup density_cell(const CopperDensity& audit, std::uint64_t revision, std::uint64_t current,
                           std::string_view layer, int column, int row);

enum class Subject { footprint, net };
enum class Field { pads, vias, tracks, arcs };

struct Selection {
    std::uint64_t revision;
    std::string manifest;  // Item 409 input_manifest_sha256 for this revision.
    Subject subject;
    std::string name;
    Field field;
    bool operator==(const Selection&) const = default;
};

struct Profile {
    std::string url, model;
    bool local;
    bool operator==(const Profile&) const = default;
};

// Pass these fields to the Item 430 service only. The service shows the
// complete request and gets approval before it reads a key or sends data.
struct ServicePreview {
    std::uint64_t revision;  // Local check only. Do not send this value.
    Profile destination;
    std::string message;
    bool operator==(const ServicePreview&) const = default;
};

// The host adapter calls Service.request in tools/service_isolation.py.
// It must use the indicated profile and ask for consent on each call.
class ServiceGuard {
public:
    virtual ~ServiceGuard() = default;
    virtual bool request(const Profile& destination, const std::string& message) = 0;
};

// Inspector action "Ask about selection". The local answer needs no service.
// A proposal has no edit operation here. The editor must get separate approval.
class Inspector {
public:
    void set_assistant(bool enabled) noexcept { enabled_ = enabled; }
    bool assistant_enabled() const noexcept { return enabled_; }

    // Run these arguments with Python from the program directory. Do not use a shell.
    std::vector<std::string> query(const Selection& selected, std::uint64_t current,
                                   std::string_view project);
    // Read the standard output of the local query. Discard the previous answer.
    bool accept(const Selection& current, std::string_view json);
    std::optional<std::string> answer(const Selection& current) const;
    std::optional<ServicePreview> preview(const Selection& current, const Profile& profile) const;
    bool submit(const Selection& current, const Profile& profile, const ServicePreview& shown,
                ServiceGuard& guard) const;

private:
    bool enabled_ = false;
    std::optional<Selection> pending_, source_;
    std::string answer_;
};

}  // namespace kr::activity
