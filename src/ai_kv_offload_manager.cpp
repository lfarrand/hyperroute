// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_kv_offload_manager.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <chrono>
#ifdef KR_SLOT_OPENSSL
#include <openssl/evp.h>
#include <memory>
#endif
#include <cstdio>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#endif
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

std::string checksum(const Snapshot& bytes, std::stop_token stop = {}) {
    if (stop.stop_requested()) return {};
#ifdef KR_SLOT_OPENSSL
    // Check cancellation between 1 MiB blocks. Do not copy the entire payload.
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (ctx && EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) == 1) {
        bool ok = true;
        constexpr std::size_t block = 1 << 20;
        for (std::size_t pos = 0; ok && pos < bytes.size(); pos += block) {
            if (stop.stop_requested()) return {};
            ok = EVP_DigestUpdate(ctx.get(), bytes.data() + pos, std::min(block, bytes.size() - pos)) == 1;
        }
        unsigned char digest[32];
        unsigned length = 0;
        if (ok && EVP_DigestFinal_ex(ctx.get(), digest, &length) == 1 && length == 32) {
            constexpr char hex[] = "0123456789abcdef";
            std::string result;
            for (auto byte : digest) {
                result += hex[byte >> 4];
                result += hex[byte & 15];
            }
            return result;
        }
    }
#endif
#ifdef __APPLE__
    // Avoid staging another copy of the whole KV allocation on unified memory.
    if (bytes.size() <= UINT32_MAX) {
        unsigned char digest[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256(bytes.data(), static_cast<CC_LONG>(bytes.size()), digest);
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        for (auto byte : digest) {
            result += hex[byte >> 4];
            result += hex[byte & 15];
        }
        return result;
    }
#endif
    return input_sha256(std::string_view(bytes.data(), bytes.size()));
}

// The first four fields have fixed width. Include the model pack (both
// models and runtime format), board state, rules, evidence and KV encoding.
std::string fingerprint(const KvPrefixKey& key) {
    return input_sha256("slot0-v2:" + key.model_pack_sha256 + key.board_sha256 + key.rules_sha256 +
                        key.datasheet_bundle_sha256 + key.kv_quant_type);
}

// RFC 2104 HMAC-SHA256 with a fixed 32-byte key. Authenticate the two
// fixed-width hex digests together. The inner hash enters the outer hash raw.
std::string authenticate(const std::string& key, std::string_view header) {
    std::string inner(64, 0x36), outer(64, 0x5c);
    for (std::size_t i = 0; i < key.size(); ++i) {
        inner[i] ^= key[i];
        outer[i] ^= key[i];
    }
    const auto hex = input_sha256(inner.append(header));
    constexpr std::string_view digits = "0123456789abcdef";
    for (std::size_t i = 0; i < hex.size(); i += 2)
        outer.push_back(static_cast<char>(digits.find(hex[i]) * 16 + digits.find(hex[i + 1])));
    return input_sha256(outer);
}

bool matches_tag(std::string_view stored, const std::string& expected) {
    unsigned difference = 0;
    for (std::size_t i = 0; i < 64; ++i)
        difference |= static_cast<unsigned char>(stored[i] ^ expected[i]);
    return difference == 0;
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
constexpr std::size_t chunk = 1 << 20;

// A single rename publishes both the SHA-256 header and the binary payload.
// Ephemeral offloads keep a trusted digest in memory. Persistent headers include a MAC.
bool publish(const fs::path& root, const Snapshot& bytes, const std::string& digest, std::stop_token stop = {}) {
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
        bool written = std::fwrite(digest.data(), 1, digest.size(), file) == digest.size();
        for (std::size_t pos = 0; written && pos < bytes.size(); pos += chunk) {
            const auto count = std::min(chunk, bytes.size() - pos);
            written = !stop.stop_requested() && std::fwrite(bytes.data() + pos, 1, count, file) == count;
        }
        if (std::fclose(file) == 0 && written && !stop.stop_requested()) {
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
    if (!policy_.persistence_key.empty() &&
        (policy_.persistence_key.size() != 32 || !safe_directory(policy_.cache_directory) ||
         !policy_.max_snapshot_bytes || policy_.max_snapshot_bytes > SIZE_MAX / 2))
        throw std::invalid_argument("Invalid persistent slot configuration");
    if (!backend_.prefill || !backend_.save || !backend_.restore || !backend_.free_gpu ||
        !backend_.gpu_bytes || backend_.gpu_bytes() != 0)
        throw std::invalid_argument("Slot 0 needs a complete backend with an empty GPU slot");
}

Slot0Manager::~Slot0Manager() {
    if (!policy_.persistence_key.empty()) stats_.disk_kv_bytes = 0;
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
    return acquire_locked(key, consumer, {}, false, now_ms);
}

bool Slot0Manager::prewarm(const KvPrefixKey& key, std::stop_token stop) {
    const std::lock_guard lock(mutex_);
    if (active() || stop.stop_requested() || !backend_.prewarm) return false;
    return acquire_locked(key, Consumer::CopilotDrawer, stop, true, now_).id != 0;
}

bool Slot0Manager::yield_gpu(std::uint64_t budget_bytes) {
    const std::lock_guard lock(mutex_);
    if (stats_.gpu_kv_bytes <= budget_bytes) return true;
    if (active()) return false;
    // Never start a save while the foreground is waiting. A missing
    // checkpoint is cheaper to rebuild in the next idle window.
    if (!stats_.disk_kv_bytes || policy_.persistence_key.empty()) return purge();
    return offload(true);
}

bool Slot0Manager::persist(const KvPrefixKey& key, const Snapshot& bytes, std::stop_token stop) {
    if (stop.stop_requested() || bytes.empty() || bytes.size() > policy_.max_snapshot_bytes) return false;
    const auto header = fingerprint(key) + checksum(bytes, stop);
    if (stop.stop_requested()) return false;
    if (!publish(policy_.cache_directory, bytes, header + authenticate(policy_.persistence_key, header), stop))
        return false;
    stats_.disk_kv_bytes = bytes.size();
    return true;
}

Acquisition Slot0Manager::restore_persistent(const KvPrefixKey& key, std::stop_token stop) {
    using namespace std::chrono;
    const auto start = steady_clock::now();
    const auto& root = policy_.cache_directory;
    if (!safe_directory(root)) return Acquisition::PurgeFailed;
    const auto path = root / filename;
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (status.type() == fs::file_type::not_found) {
        stats_.disk_kv_bytes = 0;
        return Acquisition::FreshPrefill;
    }
    auto reject = [&](bool stale) {
        if (stale) ++stats_.stale_invalidations;
        else ++stats_.corrupt_rejections;
        if (!remove_disk(root)) return Acquisition::PurgeFailed;
        stats_.disk_kv_bytes = 0;
        return stale ? Acquisition::InvalidatedStale : Acquisition::CorruptSnapshotPurged;
    };
#ifdef _WIN32
    if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return reject(false);
#endif
    if (!fs::is_regular_file(status) || fs::hard_link_count(path, ec) != 1) return reject(false);
    std::string header(192, 0);
    const auto size = fs::file_size(path, ec);
    if (ec || size <= header.size() || size - header.size() > policy_.max_snapshot_bytes) return reject(false);
    std::ifstream file(path, std::ios::binary);
    const bool read = !!file.read(header.data(), 192);
    const std::string_view view(header);
    if (!read || !matches_tag(view.substr(128), authenticate(policy_.persistence_key, view.substr(0, 128)))) {
        file.close();
        return reject(false);
    }
    if (view.substr(0, 64) != fingerprint(key)) {
        file.close();
        return reject(true);
    }
    Snapshot bytes(static_cast<std::size_t>(size - header.size()));
    for (std::size_t pos = 0; file && pos < bytes.size(); pos += chunk) {
        if (stop.stop_requested()) return Acquisition::BackendFailure;
        file.read(bytes.data() + pos, static_cast<std::streamsize>(std::min(chunk, bytes.size() - pos)));
    }
    const bool complete = file && file.peek() == EOF;
    file.close();
    const auto digest = checksum(bytes, stop);
    if (stop.stop_requested()) return Acquisition::BackendFailure;
    if (!complete || digest != view.substr(64, 64)) return reject(false);
    const bool restored = backend_.restore(bytes);
    stats_.gpu_kv_bytes = backend_.gpu_bytes();
    if (!restored || !stats_.gpu_kv_bytes) {
        if (!free_gpu()) return Acquisition::PurgeFailed;
        return reject(false);
    }
    stats_.disk_kv_bytes = bytes.size();
    stats_.residency = Residency::GpuResident;
    ++stats_.restore_disk_count;
    const auto elapsed = steady_clock::now() - start;
    stats_.last_restore_us = duration_cast<microseconds>(elapsed).count();
    if (elapsed > milliseconds(200)) ++stats_.restore_over_budget;
    return Acquisition::RestoredFromDisk;
}

Lease Slot0Manager::acquire_locked(const KvPrefixKey& key, Consumer consumer, std::stop_token stop,
                                   bool background, std::uint64_t now_ms) {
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
        if (!background) leases_[index] = ++sequence_;
        return {Acquisition::HitGpu, consumer, sequence_};
    } else if (stats_.residency == Residency::DiskOffloaded && !policy_.persistence_key.empty()) {
        stats_.residency = Residency::Evicted;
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
    if (stats_.residency == Residency::Evicted && !policy_.persistence_key.empty()) {
        const auto disk = restore_persistent(key, stop);
        if (disk == Acquisition::PurgeFailed || disk == Acquisition::BackendFailure) {
            if (stats_.disk_kv_bytes && !stats_.gpu_kv_bytes) stats_.residency = Residency::DiskOffloaded;
            return {disk, consumer, 0};
        }
        if (disk != Acquisition::FreshPrefill) result = disk;
    }
    if (stats_.residency == Residency::Evicted) {
        if (stop.stop_requested()) return {Acquisition::BackendFailure, consumer, 0};
        const bool filled = background ? backend_.prewarm(key, stop) : backend_.prefill(key);
        stats_.gpu_kv_bytes = backend_.gpu_bytes();
        if (!filled || !stats_.gpu_kv_bytes) {
            purge();
            return {Acquisition::BackendFailure, consumer, 0};
        }
        stats_.residency = Residency::GpuResident;
    }
    key_ = key;
    if (!policy_.persistence_key.empty() && !stats_.disk_kv_bytes && !stop.stop_requested() &&
        !persist(key, backend_.save(), stop) && !stop.stop_requested())
        ++stats_.snapshot_write_failures;
    ++sequence_;
    if (!background) leases_[index] = sequence_;
    else idle_since_ = now_;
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
    if (!policy_.persistence_key.empty() && stats_.residency == Residency::GpuResident) {
        if (!stats_.disk_kv_bytes && !persist(key_, backend_.save())) return false;
        stats_.residency = Residency::Evicted;
        if (!free_gpu()) return false;
        stats_.residency = Residency::DiskOffloaded;
        return true;
    }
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
    auto json = std::string("{\"schema_version\":1,\"residency\":\"") +
           states.at(static_cast<std::size_t>(stats.residency)) +
           "\",\"gpu_kv_bytes\":" + to_string(stats.gpu_kv_bytes) +
           ",\"ram_kv_bytes\":" + to_string(stats.ram_kv_bytes) +
           ",\"disk_kv_bytes\":" + to_string(stats.disk_kv_bytes) +
           ",\"deduplicated_vram_saved_bytes\":" + to_string(stats.deduplicated_vram_saved_bytes) +
           ",\"hit_gpu_count\":" + to_string(stats.hit_gpu_count) +
           ",\"restore_ram_count\":" + to_string(stats.restore_ram_count) +
           ",\"restore_disk_count\":" + to_string(stats.restore_disk_count) +
           ",\"stale_invalidations\":" + to_string(stats.stale_invalidations) +
           ",\"corrupt_rejections\":" + to_string(stats.corrupt_rejections);
    if (stats.last_restore_us || stats.restore_over_budget || stats.snapshot_write_failures)
        json += ",\"last_restore_us\":" + to_string(stats.last_restore_us) +
                ",\"restore_over_budget\":" + to_string(stats.restore_over_budget) +
                ",\"snapshot_write_failures\":" + to_string(stats.snapshot_write_failures);
    return json + "}";
}

}  // namespace kr::ai_kv_offload
