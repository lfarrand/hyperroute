// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0A00
#endif
#include "kr/worker_shm_transport.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <new>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#ifdef _MSC_VER
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "bcrypt.lib")
#endif
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#include <cstdlib>
#else
#include <sys/random.h>
#endif
#endif

namespace kr::worker {
namespace {

static_assert(std::endian::native == std::endian::little);
static_assert(std::atomic<Id>::is_always_lock_free && std::atomic<std::uint64_t>::is_always_lock_free);
constexpr std::uint32_t protocol_version = 1;
constexpr std::uint32_t snapshot_magic = 0x53535248;  // HRSS
constexpr std::uint32_t ring_magic = 0x47525248;      // HRRG
constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
constexpr std::size_t token_size = 24;  // 144 random bits, fits Darwin's name limit.

void require(bool condition) {
    if (!condition) throw std::invalid_argument("Invalid worker shared memory");
}

[[noreturn]] void fail(const char* operation) {
#ifdef _WIN32
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
#else
    throw std::system_error(errno, std::generic_category(), operation);
#endif
}

std::string random_token() {
    std::array<unsigned char, token_size> bytes{};
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("Cannot generate worker capability");
#elif defined(__APPLE__)
    arc4random_buf(bytes.data(), bytes.size());
#else
    for (std::size_t pos = 0; pos < bytes.size();) {
        const auto n = getrandom(bytes.data() + pos, bytes.size() - pos, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail("getrandom");
        pos += static_cast<std::size_t>(n);
    }
#endif
    std::string token;
    for (const auto b : bytes) token += alphabet[b & 63];
    return token;
}

std::string digest(std::string_view bytes) {
#if defined(__APPLE__) || defined(_WIN32)
    std::array<unsigned char, 32> hash{};
#ifdef __APPLE__
    if (!CC_SHA256(bytes.data(), static_cast<CC_LONG>(bytes.size()), hash.data()))
        throw std::runtime_error("Cannot hash worker snapshot");
#else
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                   reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())), static_cast<ULONG>(bytes.size()),
                   hash.data(), static_cast<ULONG>(hash.size())) != 0)
        throw std::runtime_error("Cannot hash worker snapshot");
#endif
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : hash) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
#else
    return input_sha256(bytes);
#endif
}

// Prefix shared by a snapshot and its pipe descriptor. Fixed offsets, no
// pointer, padding, platform-sized integer or nul terminator on the wire.
struct Identity {
    std::uint32_t magic, version;
    Id snapshot_id;
    std::uint64_t payload_bytes;
    std::array<char, 64> sha256_hex;
    bool operator==(const Identity&) const = default;
};
struct SnapshotHeader {
    Identity identity;
    std::atomic<std::uint64_t> committed{0};
};
static_assert(sizeof(Identity) == 88 && sizeof(SnapshotHeader) == 96);

std::string describe(const Identity& identity, std::string_view token) {
    std::string bytes(reinterpret_cast<const char*>(&identity), sizeof(identity));
    bytes.append(token);
    return bytes;
}

std::string checked_descriptor(std::string_view bytes) {
    require(bytes.size() == sizeof(Identity) + token_size);
    return std::string(bytes);
}

Identity parse(std::string_view bytes, std::uint32_t magic) {
    require(bytes.size() == sizeof(Identity) + token_size);
    Identity identity{};
    std::memcpy(&identity, bytes.data(), sizeof(identity));
    require(identity.magic == magic && identity.version == protocol_version);
    if (magic == ring_magic) require(identity.snapshot_id == 0 && identity.sha256_hex == std::array<char, 64>{});
    return identity;
}

std::size_t snapshot_size(Id id, std::uint64_t bytes) {
    require(id > 0 && bytes && bytes <= ShmSnapshotSlot::max_payload);
    return sizeof(SnapshotHeader) + static_cast<std::size_t>(bytes);
}

std::size_t snapshot_size(std::string_view descriptor) {
    auto identity = parse(descriptor, snapshot_magic);
    return snapshot_size(identity.snapshot_id, identity.payload_bytes);
}

std::size_t ring_size(std::uint64_t capacity, std::size_t header) {
    require(capacity >= 8 && capacity <= ShmSegment::max_bytes - header && std::has_single_bit(capacity));
    return header + static_cast<std::size_t>(capacity);
}

}  // namespace

struct ShmSegment::Mapping {
    std::string token;
    char* data = nullptr;
    std::size_t size = 0;
#ifdef _WIN32
    HANDLE handle = nullptr;
    ~Mapping() {
        if (data) UnmapViewOfFile(data);
        if (handle) CloseHandle(handle);
    }

    void open(bool create, bool read_only) {
        const auto name = L"Local\\hr-" + std::wstring(token.begin(), token.end());
        const DWORD access = read_only ? FILE_MAP_READ : FILE_MAP_WRITE;
        if (create) {
            // Protected DACL. Grant access only to the owner of this object.
            PSECURITY_DESCRIPTOR acl = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    L"D:P(A;;GA;;;OW)", SDDL_REVISION_1, &acl, nullptr)) fail("worker DACL");
            SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), acl, FALSE};
            handle = CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0,
                                        static_cast<DWORD>(size), name.c_str());
            const auto error = GetLastError();
            LocalFree(acl);
            if (!handle || error == ERROR_ALREADY_EXISTS)
                throw std::system_error(static_cast<int>(error), std::system_category(), "CreateFileMappingW");
        } else {
            handle = OpenFileMappingW(access, FALSE, name.c_str());
            if (!handle) fail("OpenFileMappingW");
        }
        data = static_cast<char*>(MapViewOfFile(handle, access, 0, 0, size));
        if (!data) fail("MapViewOfFile");
    }
#else
    std::string name;
    bool owner = false;
    ~Mapping() {
        if (owner) shm_unlink(name.c_str());
        if (data) munmap(data, size);
    }

    void open(bool create, bool read_only) {
        name = "/hr-" + token;
        const int flags = create ? O_CREAT | O_EXCL | O_RDWR : (read_only ? O_RDONLY : O_RDWR);
        struct File {
            int fd;
            ~File() { if (fd >= 0) close(fd); }
        } file{shm_open(name.c_str(), flags, 0600)};
        if (file.fd < 0) fail("shm_open");
        owner = create;
        if (create) {
            if (ftruncate(file.fd, static_cast<off_t>(size))) fail("ftruncate");
#ifdef __linux__
            // Reserve the pages before writing. A sparse tmpfs mapping can
            // otherwise deliver SIGBUS if the shared memory quota runs out.
            const int error = posix_fallocate(file.fd, 0, static_cast<off_t>(size));
            if (error) throw std::system_error(error, std::generic_category(), "posix_fallocate");
#endif
        }
        struct stat info{};
        if (fstat(file.fd, &info)) fail("fstat");
        require(info.st_uid == geteuid() && (info.st_mode & 0777) == 0600);
        auto extent = size;
#ifdef __APPLE__
        const auto page = static_cast<std::size_t>(getpagesize());
        extent = (size + page - 1) / page * page;
#endif
        require(info.st_size == static_cast<off_t>(extent));
        // The receiver consumes the name. Either side can now die without
        // leaking it. Until attachment the owner rolls back on every error.
        if (!create && shm_unlink(name.c_str())) fail("shm_unlink");
        void* view = mmap(nullptr, size, read_only ? PROT_READ : PROT_READ | PROT_WRITE, MAP_SHARED, file.fd, 0);
        if (view == MAP_FAILED) fail("mmap");
        data = static_cast<char*>(view);
    }
#endif
};

ShmSegment::ShmSegment(std::size_t bytes) : map_(std::make_unique<Mapping>()) {
    require(bytes && bytes <= max_bytes);
    map_->token = random_token();
    map_->size = bytes;
    map_->open(true, false);
}

ShmSegment::ShmSegment(std::string_view token, std::size_t bytes, bool read_only)
    : map_(std::make_unique<Mapping>()) {
    require(bytes && bytes <= max_bytes && token.size() == token_size &&
            token.find_first_not_of(alphabet) == std::string_view::npos);
    map_->token = token;
    map_->size = bytes;
    map_->open(false, read_only);
}

ShmSegment::~ShmSegment() = default;
ShmSegment::ShmSegment(ShmSegment&&) noexcept = default;
ShmSegment& ShmSegment::operator=(ShmSegment&&) noexcept = default;
std::string_view ShmSegment::token() const { return map_->token; }
std::span<const char> ShmSegment::bytes() const { return {map_->data, map_->size}; }
char* ShmSegment::writable() const { return map_->data; }

void ShmSegment::seal() {
#ifdef _WIN32
    DWORD previous = 0;
    if (!VirtualProtect(map_->data, map_->size, PAGE_READONLY, &previous)) fail("VirtualProtect");
#else
    if (mprotect(map_->data, map_->size, PROT_READ)) fail("mprotect");
#endif
}

ShmSnapshotSlot::ShmSnapshotSlot(Id id, std::string_view bytes) : segment_(snapshot_size(id, bytes.size())) {
    auto* h = ::new (segment_.writable()) SnapshotHeader{};
    auto* data = segment_.writable() + sizeof(*h);
    std::memcpy(data, bytes.data(), bytes.size());
    h->identity = {snapshot_magic, protocol_version, id, bytes.size(), {}};
    const auto sha = digest({data, bytes.size()});
    std::copy(sha.begin(), sha.end(), h->identity.sha256_hex.begin());
    descriptor_ = describe(h->identity, segment_.token());
    h->committed.store(1, std::memory_order_release);
    segment_.seal();
}

ShmSnapshotSlot::ShmSnapshotSlot(std::string_view descriptor)
    : descriptor_(checked_descriptor(descriptor)),
      segment_(std::string_view(descriptor_).substr(sizeof(Identity)), snapshot_size(descriptor_), true) {
    const auto bytes = segment_.bytes();
    const auto* h = reinterpret_cast<const SnapshotHeader*>(bytes.data());
    const auto expected = parse(descriptor_, snapshot_magic);
    require(h->committed.load(std::memory_order_acquire) == 1 && h->identity == expected);
    require(digest(verified_bytes()) == std::string_view(expected.sha256_hex.data(), expected.sha256_hex.size()));
}

Id ShmSnapshotSlot::snapshot_id() const { return parse(descriptor_, snapshot_magic).snapshot_id; }

std::string_view ShmSnapshotSlot::verified_bytes() const {
    const auto payload = segment_.bytes().subspan(sizeof(SnapshotHeader));
    return {payload.data(), payload.size()};
}

struct ShmRingChannel::Header {
    std::uint32_t magic = ring_magic;
    std::uint32_t version = protocol_version;
    std::uint64_t capacity = 0;
    // Keep the three independently updated words on separate cache lines.
    char reserved[48]{};
    std::atomic<std::uint64_t> head{0};
    char after_head[56]{};
    std::atomic<std::uint64_t> tail{0};
    char after_tail[56]{};
    std::atomic<Id> cancel_epoch{0};
    char after_epoch[56]{};
};

ShmRingChannel::ShmRingChannel(std::size_t capacity) : segment_(ring_size(capacity, sizeof(Header))) {
    static_assert(sizeof(Header) == 256);
    auto* h = ::new (segment_.writable()) Header{};
    h->capacity = capacity;
    descriptor_ = describe({ring_magic, protocol_version, 0, capacity, {}}, segment_.token());
}

ShmRingChannel::ShmRingChannel(std::string_view descriptor)
    : descriptor_(checked_descriptor(descriptor)),
      segment_(std::string_view(descriptor_).substr(sizeof(Identity)),
               ring_size(parse(descriptor_, ring_magic).payload_bytes, sizeof(Header)), false) {
    const auto& h = header();
    require(h.magic == ring_magic && h.version == protocol_version &&
            h.capacity == segment_.bytes().size() - sizeof(Header));
}

ShmRingChannel::Header& ShmRingChannel::header() const {
    return *reinterpret_cast<Header*>(segment_.writable());
}

namespace {
// Use only the local view length for indexing. Unsigned counter subtraction
// and the power-of-two mask also work across a 64-bit sequence rollover.
struct Fragments {
    std::span<char> first, second;

    void write(const char* src) const {
        std::memcpy(first.data(), src, first.size());
        std::memcpy(second.data(), src + first.size(), second.size());
    }
    void read(char* dst) const {
        std::memcpy(dst, first.data(), first.size());
        std::memcpy(dst + first.size(), second.data(), second.size());
    }
};

Fragments split(std::span<char> ring, std::uint64_t position, std::size_t count) {
    const auto offset = static_cast<std::size_t>(position) & (ring.size() - 1);
    const auto first = std::min(count, ring.size() - offset);
    return {ring.subspan(offset, first), ring.first(count - first)};
}
}  // namespace

bool ShmRingChannel::try_push(std::string_view frame) {
    check_frame_size(frame.size());
    auto& h = header();
    const auto capacity = segment_.bytes().size() - sizeof(h);
    std::span ring(segment_.writable() + sizeof(h), capacity);
    const auto length = static_cast<std::uint32_t>(frame.size());
    const auto size = sizeof(length) + frame.size();
    const auto head = h.head.load(std::memory_order_relaxed);
    const auto used = head - h.tail.load(std::memory_order_acquire);
    require(used <= capacity);
    if (size > capacity - used) return false;
    split(ring, head, sizeof(length)).write(reinterpret_cast<const char*>(&length));
    split(ring, head + sizeof(length), frame.size()).write(frame.data());
    h.head.store(head + size, std::memory_order_release);
    return true;
}

std::optional<std::string> ShmRingChannel::try_pop() {
    auto& h = header();
    const auto capacity = segment_.bytes().size() - sizeof(h);
    std::span ring(segment_.writable() + sizeof(h), capacity);
    const auto tail = h.tail.load(std::memory_order_relaxed);
    const auto used = h.head.load(std::memory_order_acquire) - tail;
    if (!used) return std::nullopt;
    std::uint32_t length{};
    require(used >= sizeof(length) && used <= capacity);
    split(ring, tail, sizeof(length)).read(reinterpret_cast<char*>(&length));
    check_frame_size(length);
    require(length <= used - sizeof(length));
    std::string frame(length, '\0');
    split(ring, tail + sizeof(length), length).read(frame.data());
    h.tail.store(tail + sizeof(length) + length, std::memory_order_release);
    return frame;
}

void ShmRingChannel::cancel(Id request) {
    require(request > 0);
    auto& epoch = header().cancel_epoch;
    if (request > epoch.load(std::memory_order_relaxed)) epoch.store(request, std::memory_order_release);
}

Id ShmRingChannel::cancel_epoch() const { return header().cancel_epoch.load(std::memory_order_acquire); }

}  // namespace kr::worker
