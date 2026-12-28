// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/scene_asset_cache.hpp"

#include "kr/board_input.hpp"

#include <algorithm>
#include <bit>
#include <exception>
#include <fstream>
#include <future>
#include <list>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
namespace fs = std::filesystem;
using Asset = std::shared_ptr<const SceneAsset>;

std::optional<std::string> read_source(const fs::path& root, const std::string& name) {
    // Check the path before a lookup and before publication. Do not expand variables.
    if (name.empty() || name.front() == '/' || static_cast<unsigned char>(name.front()) <= ' ' ||
        name.find("//") != std::string::npos ||
        name.find_first_of("\\:$%\r\n\t") != std::string::npos || name.find('\0') != std::string::npos)
        throw std::invalid_argument("Invalid scene file name.");
    const fs::path relative(std::u8string(name.begin(), name.end()));
    for (const auto& part : relative) {
        if (part.empty() || part == "." || part == ".." || part.has_root_path() ||
            part.native().back() == ' ' || part.native().back() == '.')
            throw std::invalid_argument("Invalid scene path component.");
    }
    fs::path file = root;
    std::error_code ec;
    for (const auto& part : relative) {
        file /= part;
        const auto status = fs::symlink_status(file, ec);
        if (ec) return std::nullopt;
        if (fs::is_symlink(status)) throw std::invalid_argument("The scene path contains a link.");
        const auto resolved = fs::canonical(file, ec);
        if (ec) return std::nullopt;
        if (resolved != file) throw std::invalid_argument("The scene path leaves the approved directory.");
    }
    if (!fs::is_regular_file(file, ec)) return std::nullopt;
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const auto length = in.tellg();
    if (length < 0 || static_cast<std::uintmax_t>(length) > std::string{}.max_size()) return std::nullopt;
    std::string data(static_cast<std::size_t>(length), '\0');
    if (!in.seekg(0).read(data.data(), length) || in.peek() != std::char_traits<char>::eof())
        return std::nullopt;
    return data;
}

struct Source {
    std::string path;
    std::string digest;  // The empty string identifies a failed read. An empty file has a digest.
    bool operator==(const Source&) const = default;
};

struct Key {
    SceneAssetKind kind;
    std::string object_id;
    std::string version;
    std::array<std::uint64_t, 16> placement;
    std::vector<Source> sources;
    bool operator==(const Key&) const = default;
};

Key make_key(const SceneAssetRequest& request) {
    if (request.paths.empty() || request.exporter_version.empty())
        throw std::invalid_argument("Specify a scene file and an exporter version.");
    Key key{request.kind, request.object_id, request.exporter_version, {}, {}};
    // Keep the exact bits, including the sign of zero.
    auto bits = [](double value) { return std::bit_cast<std::uint64_t>(value); };
    auto next = std::transform(request.transform.begin(), request.transform.end(), key.placement.begin(), bits);
    next = std::transform(request.datum_um.begin(), request.datum_um.end(), next, bits);
    *next = bits(request.thickness_um);
    return key;
}

struct Flight {
    std::promise<Asset> promise;
    std::shared_future<Asset> result = promise.get_future().share();
};

struct Entry {
    Key key;
    std::shared_ptr<Flight> flight;
    Asset asset;
    std::size_t charge = 0;
};

std::size_t charge_for(const Key& key, const SceneAsset& asset) {
    // Include both list pointers, the key and the buffers. Charge small strings in full.
    std::size_t bytes = sizeof(Entry) + 2 * sizeof(void*) + sizeof(SceneAsset) +
                        key.sources.capacity() * sizeof(Source);
    for (const auto& source : key.sources)
        bytes += source.path.capacity() + source.digest.capacity() + 2;
    return bytes + key.object_id.capacity() + key.version.capacity() +
           asset.geometry.capacity() + asset.object_links.capacity() + 4;
}
}  // namespace

struct SceneAssetCache::State {
    fs::path root;
    std::size_t limit;
    mutable std::mutex mutex;
    std::uint64_t revision = 0;
    std::size_t used = 0, joined = 0;
    std::list<Entry> entries;  // Order of first request, independent of completion order.

    void advance(std::uint64_t next) {
        if (next <= revision) return;
        revision = next;
        entries.remove_if([](const Entry& entry) { return entry.flight != nullptr; });
    }

    // Remove all users of an old file, including exports that are still in progress.
    void invalidate(const std::string& path, const std::string* digest) {
        entries.remove_if([&](const Entry& entry) {
            for (const auto& source : entry.key.sources) {
                if (source.path == path && (!digest || source.digest != *digest)) {
                    used -= entry.charge;
                    return true;
                }
            }
            return false;
        });
    }

    std::string check(const std::string& path, std::optional<std::string>& data) {
        try {
            data = read_source(root, path);
        } catch (...) {
            invalidate(path, nullptr);
            throw;
        }
        auto digest = data ? input_sha256(*data) : std::string{};
        invalidate(path, &digest);
        return digest;
    }

    auto find(const std::shared_ptr<Flight>& flight) {
        return std::find_if(entries.begin(), entries.end(),
                            [&](const Entry& entry) { return entry.flight == flight; });
    }

    Asset publish(const std::shared_ptr<Flight>& flight, Asset asset) {
        auto slot = find(flight);
        if (slot == entries.end()) return {};
        const auto charge = charge_for(slot->key, *asset);
        if (charge > limit) {
            entries.erase(slot);
            return asset;
        }
        slot->asset = asset;
        slot->flight.reset();
        slot->charge = charge;
        // Evict in request order. A late export can evict itself.
        auto oldest = entries.begin();
        while (used > limit - charge) {
            if (oldest->flight) {
                ++oldest;
            } else if (oldest == slot) {
                entries.erase(slot);
                return asset;
            } else {
                used -= oldest->charge;
                oldest = entries.erase(oldest);
            }
        }
        used += charge;
        return asset;
    }
};

SceneAssetCache::SceneAssetCache(const fs::path& root, std::size_t byte_limit)
    : state_(std::make_unique<State>()) {
    state_->root = fs::canonical(root);
    if (!fs::is_directory(state_->root)) throw std::invalid_argument("Specify a scene directory.");
    state_->limit = byte_limit;
}

SceneAssetCache::~SceneAssetCache() = default;

void SceneAssetCache::advance(std::uint64_t revision) {
    std::lock_guard lock(state_->mutex);
    state_->advance(revision);
}

SceneAssetResult SceneAssetCache::get(std::uint64_t revision, SceneAssetRequest request,
                                     const SceneAssetExporter& export_asset) {
    auto& state = *state_;
    std::unique_lock lock(state.mutex);
    if (revision < state.revision) return {revision, SceneAssetStatus::stale, {}};
    state.advance(revision);
    auto key = make_key(request);
    SceneAssetFiles files(request.paths.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& path = request.paths[i];
        key.sources.push_back({path, state.check(path, files[i])});
    }
    for (const auto& entry : state.entries) {
        if (entry.key != key) continue;
        if (entry.asset) return {revision, SceneAssetStatus::hit, entry.asset};
        auto result = entry.flight->result;
        ++state.joined;
        lock.unlock();
        auto asset = result.get();
        lock.lock();
        if (state.revision != revision) asset.reset();
        return {revision, asset ? SceneAssetStatus::joined : SceneAssetStatus::stale, asset};
    }

    auto flight = std::make_shared<Flight>();
    state.entries.push_back({std::move(key), flight, {}});
    lock.unlock();
    try {
        auto built = std::make_shared<const SceneAsset>(export_asset(request, files));
        lock.lock();
        // A file can change during the export, even in the same board revision.
        if (state.find(flight) != state.entries.end()) {
            for (const auto& path : request.paths) {
                std::optional<std::string> data;
                state.check(path, data);
            }
        }
        auto asset = state.publish(flight, std::move(built));
        flight->promise.set_value(asset);
        return {revision, asset ? SceneAssetStatus::built : SceneAssetStatus::stale, asset};
    } catch (...) {
        if (!lock.owns_lock()) lock.lock();
        const auto slot = state.find(flight);
        if (slot != state.entries.end()) state.entries.erase(slot);
        flight->promise.set_exception(std::current_exception());
        throw;
    }
}

void SceneAssetCache::refresh() {
    std::lock_guard lock(state_->mutex);
    std::set<std::string> paths;
    for (const auto& entry : state_->entries)
        for (const auto& source : entry.key.sources) paths.insert(source.path);
    for (const auto& path : paths) {
        std::optional<std::string> data;
        state_->check(path, data);
    }
}

std::size_t SceneAssetCache::bytes() const {
    std::lock_guard lock(state_->mutex);
    return state_->used;
}

std::size_t SceneAssetCache::joined_requests() const {
    std::lock_guard lock(state_->mutex);
    return state_->joined;
}

}  // namespace kr
