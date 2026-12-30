// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_kv_offload_manager.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace kr::ai_kv_offload {
namespace {
namespace fs = std::filesystem;

bool valid_digest(const std::string& value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::string checksum(const Snapshot& bytes) {
    return input_sha256(std::string_view(bytes.data(), bytes.size()));
}

#ifdef _WIN32
bool same_path_ci(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto ca = a[i] == L'/' ? L'\\' : a[i];
        auto cb = b[i] == L'/' ? L'\\' : b[i];
        if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return true;
}

bool starts_with_ci(std::wstring_view value, std::wstring_view prefix) {
    return value.size() >= prefix.size() && same_path_ci(value.substr(0, prefix.size()), prefix);
}

bool ends_with_ci(std::wstring_view value, std::wstring_view suffix) {
    return value.size() >= suffix.size() && same_path_ci(value.substr(value.size() - suffix.size()), suffix);
}

bool handle_is_fixed_disk(HANDLE handle) {
    if (GetFileType(handle) != FILE_TYPE_DISK) return false;
    struct IoStatusBlock {
        union {
            LONG status;
            void* pointer;
        };
        ULONG_PTR information;
    };
    struct FileFsDeviceInformation {
        ULONG device_type;
        ULONG characteristics;
    };
    using NtQueryVolumeInformationFileFn = LONG(NTAPI*)(HANDLE, IoStatusBlock*, void*, ULONG, ULONG);
    auto* ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    auto nt_query_vol = reinterpret_cast<NtQueryVolumeInformationFileFn>(
        GetProcAddress(ntdll, "NtQueryVolumeInformationFile"));
    if (!nt_query_vol) return false;
    IoStatusBlock iosb{};
    FileFsDeviceInformation dev{};
    constexpr ULONG kFileFsDeviceInformation = 4;
    constexpr ULONG kFileDeviceDisk = 0x00000007;
    constexpr ULONG kFileRemovableMedia = 0x00000001;
    constexpr ULONG kFileRemoteDevice = 0x00000010;
    const LONG status = nt_query_vol(handle, &iosb, &dev, sizeof(dev), kFileFsDeviceInformation);
    return status >= 0 && dev.device_type == kFileDeviceDisk &&
           (dev.characteristics & (kFileRemovableMedia | kFileRemoteDevice)) == 0;
}

std::wstring final_path_by_handle(HANDLE handle, DWORD flags) {
    const DWORD needed = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
    if (needed == 0) return {};
    std::wstring resolved(needed, L'\0');
    const DWORD written = GetFinalPathNameByHandleW(handle, resolved.data(), needed, flags);
    if (written == 0 || written >= needed) return {};
    resolved.resize(written);
    return resolved;
}
#endif

bool safe_directory(const fs::path& root) {
    if (!root.is_absolute() || root.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
        return false;
#ifdef _WIN32
    if (root.root_name().native().size() != 2) return false;
    const UINT drive_type = GetDriveTypeW(root.root_path().make_preferred().c_str());
    bool fixed_drive_verified = false;
    if (drive_type == DRIVE_FIXED) {
        fixed_drive_verified = true;
    } else if (drive_type != DRIVE_NO_ROOT_DIR && drive_type != DRIVE_UNKNOWN) {
        return false;
    }
#endif
    auto current = root.root_path();
    for (const auto& part : root.relative_path()) {
        if (part == ".." || part == ".") return false;
        current /= part;
#ifdef _WIN32
        if (part.native().find_first_of(L":") != std::wstring::npos ||
            (!part.empty() && (part.native().back() == L'.' || part.native().back() == L' '))) return false;
        const auto attrs = GetFileAttributesW(current.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            if (GetLastError() != ERROR_ACCESS_DENIED) return false;
            continue;
        }
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
#else
        std::error_code ec;
        if (!fs::is_directory(fs::symlink_status(current, ec))) return false;
#endif
    }
#ifdef _WIN32
    HANDLE handle = CreateFileW(current.c_str(), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    struct HandleGuard {
        HANDLE h;
        ~HandleGuard() { CloseHandle(h); }
    } guard{handle};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return false;
    if (!fixed_drive_verified && !handle_is_fixed_disk(handle)) return false;
    std::wstring resolved = final_path_by_handle(handle, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (resolved.empty()) {
        // Inside a Windows AppContainer, FILE_NAME_NORMALIZED may fail when ancestor
        // directories deny traversal; FILE_NAME_OPENED still resolves junctions.
        resolved = final_path_by_handle(handle, FILE_NAME_OPENED | VOLUME_NAME_DOS);
    }
    if (!resolved.empty()) {
        std::wstring_view resolved_view(resolved);
        if (resolved_view.starts_with(L"\\\\?\\")) resolved_view.remove_prefix(4);
        while (resolved_view.size() > 3 && resolved_view.back() == L'\\') resolved_view.remove_suffix(1);
        const std::wstring expected = current.make_preferred().native();
        std::wstring_view expected_view(expected);
        while (expected_view.size() > 3 && expected_view.back() == L'\\') expected_view.remove_suffix(1);
        if (!same_path_ci(resolved_view, expected_view)) return false;
    } else {
        // On Windows Server AppContainers, MountPointManager can deny VOLUME_NAME_DOS and
        // QueryDosDeviceW also returns ERROR_ACCESS_DENIED. Verify the handle directly via
        // fixed-disk kernel metadata, exact volume-relative path, and single-segment local NT device.
        if (!handle_is_fixed_disk(handle)) return false;
        std::wstring vol_rel = final_path_by_handle(handle, FILE_NAME_NORMALIZED | VOLUME_NAME_NONE);
        if (vol_rel.empty()) vol_rel = final_path_by_handle(handle, FILE_NAME_OPENED | VOLUME_NAME_NONE);
        std::wstring nt_path = final_path_by_handle(handle, FILE_NAME_OPENED | VOLUME_NAME_NT);
        if (vol_rel.empty() || nt_path.empty()) return false;
        std::wstring_view vol_rel_view(vol_rel);
        while (vol_rel_view.size() > 1 && vol_rel_view.back() == L'\\') vol_rel_view.remove_suffix(1);
        std::wstring_view nt_view(nt_path);
        while (nt_view.size() > 1 && nt_view.back() == L'\\') nt_view.remove_suffix(1);
        const std::wstring rel = current.relative_path().make_preferred().native();
        const std::wstring expected_rel = rel.empty() ? std::wstring(L"\\") : (L"\\" + rel);
        std::wstring_view expected_rel_view(expected_rel);
        while (expected_rel_view.size() > 1 && expected_rel_view.back() == L'\\')
            expected_rel_view.remove_suffix(1);
        if (!same_path_ci(vol_rel_view, expected_rel_view)) return false;
        if (!ends_with_ci(nt_view, expected_rel_view)) return false;
        const auto dev_prefix = nt_view.substr(0, nt_view.size() - expected_rel_view.size());
        constexpr std::wstring_view kDevicePrefix = L"\\Device\\";
        if (!starts_with_ci(dev_prefix, kDevicePrefix) || dev_prefix.size() <= kDevicePrefix.size() ||
            dev_prefix.find(L'\\', kDevicePrefix.size()) != std::wstring_view::npos ||
            same_path_ci(dev_prefix, L"\\Device\\Mup") ||
            same_path_ci(dev_prefix, L"\\Device\\LanmanRedirector") ||
            same_path_ci(dev_prefix, L"\\Device\\WebDavRedirector"))
            return false;
    }
#endif
    return true;
}

constexpr auto filename = "slot0.kv";

// A single rename publishes both the SHA-256 header and the binary payload.
// The trusted copy of the digest stays in the manager, even for disk offload.
bool publish(const fs::path& root, const Snapshot& bytes, const std::string& digest) {
    if (!safe_directory(root)) return false;
    const auto target = root / filename;
    const auto temp = root / "slot0.tmp";
    std::error_code ec;
    if (fs::symlink_status(target, ec).type() != fs::file_type::not_found) return false;
#ifdef _WIN32
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, temp.c_str(), L"wbx") != 0) return false;
#else
    const int fd = ::open(temp.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd == -1) return false;
    auto* file = ::fdopen(fd, "wb");
    if (!file) ::close(fd);
#endif
    if (file) {
        const bool written = std::fwrite(digest.data(), 1, digest.size(), file) == digest.size() &&
                             std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
        if (std::fclose(file) == 0 && written) {
            fs::rename(temp, target, ec);
            if (!ec) return true;
        }
    }
    fs::remove(temp, ec);
    return false;
}

Snapshot read_disk(const fs::path& root, std::uint64_t size, const std::string& digest) {
    if (!safe_directory(root)) return {};
    const auto path = root / filename;
    std::error_code ec;
#ifdef _WIN32
    if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return {};
#endif
    if (!fs::is_regular_file(fs::symlink_status(path, ec)) || fs::hard_link_count(path, ec) != 1 ||
        fs::file_size(path, ec) != size + digest.size()) return {};
    std::ifstream in(path, std::ios::binary);
    std::array<char, 64> header{};
    if (!in.read(header.data(), header.size()) || std::string_view(header.data(), header.size()) != digest)
        return {};
    Snapshot bytes(static_cast<std::size_t>(size));
    if (!in.read(bytes.data(), static_cast<std::streamsize>(size)) || in.peek() != EOF) return {};
    return bytes;
}

bool remove_disk(const fs::path& root) {
    if (!safe_directory(root)) return false;
    std::error_code ec;
    const auto path = root / filename;
    const auto status = fs::symlink_status(path, ec);
    if (status.type() == fs::file_type::not_found) return true;
    // Never remove directories. Removing a leaf symlink unlinks only the link.
    return (fs::is_regular_file(status) || fs::is_symlink(status)) && fs::remove(path, ec);
}

}  // namespace

Slot0Manager::Slot0Manager(Policy policy, Backend backend)
    : policy_(std::move(policy)), backend_(std::move(backend)) {
    if (!backend_.prefill || !backend_.save || !backend_.restore || !backend_.free_gpu ||
        !backend_.gpu_bytes || backend_.gpu_bytes() != 0)
        throw std::invalid_argument("Slot 0 needs a complete backend with an empty GPU slot");
}

Slot0Manager::~Slot0Manager() {
    purge();
}

void Slot0Manager::advance(std::uint64_t now_ms) {
    if (now_ms < now_) throw std::invalid_argument("Slot 0 clock moved backwards");
    now_ = now_ms;
}

bool Slot0Manager::active() const {
    return std::any_of(leases_.begin(), leases_.end(), [](auto id) { return id != 0; });
}

bool Slot0Manager::free_gpu() {
    backend_.free_gpu();
    stats_.gpu_kv_bytes = backend_.gpu_bytes();
    return stats_.gpu_kv_bytes == 0;
}

bool Slot0Manager::purge() {
    leases_.fill(0);
    key_ = {};
    digest_.clear();
    Snapshot{}.swap(ram_);
    stats_.ram_kv_bytes = 0;
    stats_.residency = Residency::Evicted;
    // Keep failed cleanup visible and retry before admitting another prefix.
    if (stats_.gpu_kv_bytes && !free_gpu()) return false;
    if (stats_.disk_kv_bytes && !remove_disk(policy_.cache_directory)) return false;
    stats_.disk_kv_bytes = 0;
    return true;
}

Lease Slot0Manager::acquire_slot0(const KvPrefixKey& key, Consumer consumer, std::uint64_t now_ms) {
    const std::lock_guard lock(mutex_);
    const auto index = static_cast<std::size_t>(consumer);
    if (index >= leases_.size() || !valid_digest(key.model_pack_sha256) || !valid_digest(key.board_sha256) ||
        !valid_digest(key.rules_sha256) || !valid_digest(key.datasheet_bundle_sha256) ||
        key.kv_quant_type.empty() || key.kv_quant_type.find('\0') != std::string::npos)
        throw std::invalid_argument("Invalid slot 0 key or consumer");
    advance(now_ms);
    auto result = Acquisition::FreshPrefill;
    if (stats_.residency == Residency::Evicted) {
        if (!purge()) return {Acquisition::PurgeFailed, consumer, 0};
    } else if (key != key_) {
        ++stats_.stale_invalidations;
        result = Acquisition::InvalidatedStale;
        if (!purge()) return {Acquisition::PurgeFailed, consumer, 0};
    } else if (stats_.residency == Residency::GpuResident) {
        ++stats_.hit_gpu_count;
        leases_[index] = ++sequence_;
        return {Acquisition::HitGpu, consumer, sequence_};
    } else {
        const bool disk = stats_.residency == Residency::DiskOffloaded;
        Snapshot bytes = disk ? read_disk(policy_.cache_directory, stats_.disk_kv_bytes, digest_)
                              : std::move(ram_);
        const bool valid = !bytes.empty() && checksum(bytes) == digest_;
        if (!purge()) return {Acquisition::PurgeFailed, consumer, 0};
        if (!valid) {
            ++stats_.corrupt_rejections;
            result = Acquisition::CorruptSnapshotPurged;
        } else {
            const bool restored = backend_.restore(bytes);
            stats_.gpu_kv_bytes = backend_.gpu_bytes();
            if (!restored || !stats_.gpu_kv_bytes) {
                purge();
                return {Acquisition::BackendFailure, consumer, 0};
            }
            if (disk) {
                ++stats_.restore_disk_count;
                result = Acquisition::RestoredFromDisk;
            } else {
                ++stats_.restore_ram_count;
                result = Acquisition::RestoredFromRam;
            }
            stats_.residency = Residency::GpuResident;
        }
    }
    if (stats_.residency == Residency::Evicted) {
        const bool filled = backend_.prefill(key);
        stats_.gpu_kv_bytes = backend_.gpu_bytes();
        if (!filled || !stats_.gpu_kv_bytes) {
            purge();
            return {Acquisition::BackendFailure, consumer, 0};
        }
        stats_.residency = Residency::GpuResident;
    }
    key_ = key;
    leases_[index] = ++sequence_;
    return {result, consumer, sequence_};
}

bool Slot0Manager::release(const Lease& lease, std::uint64_t now_ms) {
    const std::lock_guard lock(mutex_);
    advance(now_ms);
    const auto index = static_cast<std::size_t>(lease.consumer);
    if (!lease.id || index >= leases_.size() || leases_[index] != lease.id) return false;
    leases_[index] = 0;
    if (!active()) idle_since_ = now_ms;
    return true;
}

bool Slot0Manager::offload_if_idle(std::uint64_t now_ms) {
    const std::lock_guard lock(mutex_);
    advance(now_ms);
    return now_ms - idle_since_ >= policy_.idle_ms && offload(false);
}

bool Slot0Manager::offload_to_ram() {
    const std::lock_guard lock(mutex_);
    return offload(false);
}

bool Slot0Manager::offload_to_disk() {
    const std::lock_guard lock(mutex_);
    return offload(true);
}

bool Slot0Manager::offload(bool disk) {
    if (active()) return false;
    if (stats_.residency == Residency::RamOffloaded && disk) {
        if (checksum(ram_) != digest_) {
            ++stats_.corrupt_rejections;
            purge();
            return false;
        }
        if (!publish(policy_.cache_directory, ram_, digest_)) return false;
        stats_.disk_kv_bytes = ram_.size();
        Snapshot{}.swap(ram_);
        stats_.ram_kv_bytes = 0;
        stats_.residency = Residency::DiskOffloaded;
        return true;
    }
    if (stats_.residency != Residency::GpuResident) return false;
    auto bytes = backend_.save();
    if (bytes.empty()) return false;
    // A different key always invalidates the previous prefix. The sole LRU
    // entry must therefore spill or be evicted if it exceeds the RAM budget.
    if (!disk && bytes.capacity() > policy_.max_ram_cache_bytes) {
        if (policy_.cache_directory.empty()) return purge();
        disk = true;
    }
    digest_ = checksum(bytes);
    if (disk) {
        if (!publish(policy_.cache_directory, bytes, digest_)) return false;
        stats_.disk_kv_bytes = bytes.size();
    }
    if (!free_gpu()) {
        // A partial free may have damaged the resident sequence. Never hit it.
        stats_.residency = Residency::Evicted;
        return false;
    }
    if (disk) {
        stats_.residency = Residency::DiskOffloaded;
    } else {
        ram_ = std::move(bytes);
        stats_.ram_kv_bytes = ram_.size();
        stats_.residency = Residency::RamOffloaded;
    }
    return true;
}

Telemetry Slot0Manager::telemetry() const {
    const std::lock_guard lock(mutex_);
    auto stats = stats_;
    const auto count = std::count_if(leases_.begin(), leases_.end(), [](auto id) { return id != 0; });
    if (count > 1) stats.deduplicated_vram_saved_bytes = stats.gpu_kv_bytes * (count - 1);
    return stats;
}

std::string to_json(const Telemetry& stats) {
    static constexpr std::array states{"Evicted", "GpuResident", "RamOffloaded", "DiskOffloaded"};
    using std::to_string;
    return std::string("{\"schema_version\":1,\"residency\":\"") +
           states.at(static_cast<std::size_t>(stats.residency)) +
           "\",\"gpu_kv_bytes\":" + to_string(stats.gpu_kv_bytes) +
           ",\"ram_kv_bytes\":" + to_string(stats.ram_kv_bytes) +
           ",\"disk_kv_bytes\":" + to_string(stats.disk_kv_bytes) +
           ",\"deduplicated_vram_saved_bytes\":" + to_string(stats.deduplicated_vram_saved_bytes) +
           ",\"hit_gpu_count\":" + to_string(stats.hit_gpu_count) +
           ",\"restore_ram_count\":" + to_string(stats.restore_ram_count) +
           ",\"restore_disk_count\":" + to_string(stats.restore_disk_count) +
           ",\"stale_invalidations\":" + to_string(stats.stale_invalidations) +
           ",\"corrupt_rejections\":" + to_string(stats.corrupt_rejections) + "}";
}

}  // namespace kr::ai_kv_offload
