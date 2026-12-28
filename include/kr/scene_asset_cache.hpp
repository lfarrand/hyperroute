// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class SceneAssetKind { model, sheet };

struct SceneAssetRequest {
    SceneAssetKind kind = SceneAssetKind::model;
    std::string object_id;  // The stable footprint or sheet instance ID.
    std::string exporter_version;
    // Use a row-major affine matrix. Give the translation in micrometres.
    std::array<double, 12> transform{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::array<double, 3> datum_um{};
    double thickness_um = 1600;
    // Put the main file first. Include all child paths, also for files that do not exist.
    std::vector<std::string> paths;
};

struct SceneAsset {
    std::string geometry;
    std::string object_links;
    bool operator==(const SceneAsset&) const = default;
};

// Each position corresponds to one path. A failed read gives nullopt.
using SceneAssetFiles = std::vector<std::optional<std::string>>;
using SceneAssetExporter = std::function<SceneAsset(const SceneAssetRequest&, const SceneAssetFiles&)>;

enum class SceneAssetStatus { built, hit, joined, stale };

struct SceneAssetResult {
    std::uint64_t revision;
    SceneAssetStatus status;
    std::shared_ptr<const SceneAsset> asset;  // Empty only for a stale result.
};

// Use one cache for each approved directory. Give only relative UTF-8 paths.
// Call get on worker threads. The exporter must use only the supplied data.
// Stop all callers before you destroy the cache.
class SceneAssetCache {
public:
    SceneAssetCache(const std::filesystem::path& root, std::size_t byte_limit);
    ~SceneAssetCache();

    // Revisions increase. A new revision cancels pending exports but keeps complete assets.
    void advance(std::uint64_t revision);
    SceneAssetResult get(std::uint64_t revision, SceneAssetRequest request,
                         const SceneAssetExporter& export_asset);

    // Call this function on a file system event. Each get also checks its own files.
    void refresh();
    std::size_t bytes() const;
    std::size_t joined_requests() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace kr
