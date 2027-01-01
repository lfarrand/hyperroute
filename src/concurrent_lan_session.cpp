// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/concurrent_lan_session.hpp"
#include "kr/input_sha256.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#ifndef KR_HAS_OPENSSL
#include <bcrypt.h>
#endif
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#if defined(KR_HAS_OPENSSL) || !defined(_WIN32)
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <utility>
#include "lan_exchange.hpp"
#include <thread>
#ifndef _WIN32
#include <poll.h>
#endif

namespace kr::concurrent {
namespace {
using wire::Reader;
using wire::Writer;
constexpr std::size_t max_frame = 1U << 20;
constexpr std::size_t tag_size = 16;

void require(bool ok) {
    if (!ok) throw std::runtime_error("LAN session refused or closed");
}

template <class T> bool contains(const std::vector<T>& values, const T& x) {
    return std::find(values.begin(), values.end(), x) != values.end();
}

void cleanse_memory(void* ptr, std::size_t size) {
#if defined(KR_HAS_OPENSSL) || !defined(_WIN32)
    OPENSSL_cleanse(ptr, size);
#else
    SecureZeroMemory(ptr, size);
#endif
}

std::string crypt_frame(const Secret& key, std::uint64_t seq, std::string_view data, bool encrypt) {
    require(seq != UINT64_MAX && data.size() <= max_frame &&
            (encrypt ? data.size() <= max_frame - tag_size : data.size() >= tag_size));
    std::array<unsigned char, 12> nonce{};
    for (unsigned i = 0; i < 8; ++i) nonce[11 - i] = static_cast<unsigned char>(seq >> (8 * i));
#if defined(KR_HAS_OPENSSL) || !defined(_WIN32)
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                        EVP_CIPHER_CTX_free);
    require(ctx &&
            EVP_CipherInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.data(), nonce.data(), encrypt) == 1);
    auto n = data.size() - (encrypt ? 0 : tag_size);
    std::string result(n + tag_size, '\0');
    auto* out = reinterpret_cast<unsigned char*>(result.data());
    int used = 0, tail = 0;
    require(EVP_CipherUpdate(ctx.get(), out, &used, reinterpret_cast<const unsigned char*>(data.data()),
                             static_cast<int>(n)) == 1);
    if (!encrypt) {
        auto tag = std::string(data.substr(n));
        require(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, tag_size, tag.data()) == 1);
    }
    require(EVP_CipherFinal_ex(ctx.get(), out + used, &tail) == 1 &&
            static_cast<std::size_t>(used + tail) == n);
    if (encrypt)
        require(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, tag_size, out + n) == 1);
    else
        result.resize(n);
    return result;
#else
    struct AlgGuard {
        BCRYPT_ALG_HANDLE h = nullptr;
        ~AlgGuard() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
    } alg;
    struct KeyGuard {
        BCRYPT_KEY_HANDLE h = nullptr;
        ~KeyGuard() { if (h) BCryptDestroyKey(h); }
    } sym;
    require(BCryptOpenAlgorithmProvider(&alg.h, BCRYPT_AES_ALGORITHM, nullptr, 0) == 0);
    const wchar_t mode[] = BCRYPT_CHAIN_MODE_GCM;
    require(BCryptSetProperty(alg.h, BCRYPT_CHAINING_MODE,
                              reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(mode)),
                              static_cast<ULONG>(sizeof(mode)), 0) == 0);
    require(BCryptGenerateSymmetricKey(alg.h, &sym.h, nullptr, 0,
                                     const_cast<PUCHAR>(key.data()),
                                     static_cast<ULONG>(key.size()), 0) == 0);
    const auto n = data.size() - (encrypt ? 0 : tag_size);
    std::string result(encrypt ? n + tag_size : n, '\0');
    std::array<unsigned char, tag_size> tag{};
    if (!encrypt) std::memcpy(tag.data(), data.data() + n, tag_size);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce.data();
    info.cbNonce = static_cast<ULONG>(nonce.size());
    info.pbTag = tag.data();
    info.cbTag = static_cast<ULONG>(tag.size());
    ULONG out_len = 0;
    auto* in_ptr = n ? reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())) : nonce.data();
    auto* out_ptr = n ? reinterpret_cast<PUCHAR>(result.data()) : nonce.data();
    const NTSTATUS status = encrypt
        ? BCryptEncrypt(sym.h, in_ptr, static_cast<ULONG>(n), &info, nullptr, 0,
                        out_ptr, static_cast<ULONG>(n), &out_len, 0)
        : BCryptDecrypt(sym.h, in_ptr, static_cast<ULONG>(n), &info, nullptr, 0,
                        out_ptr, static_cast<ULONG>(n), &out_len, 0);
    require(status == 0 && static_cast<std::size_t>(out_len) == n);
    if (encrypt) std::memcpy(result.data() + n, tag.data(), tag_size);
    return result;
#endif
}

Secret hmac_sha256(const Secret& secret, std::string_view info) {
    Secret key{};
#if defined(KR_HAS_OPENSSL) || !defined(_WIN32)
    require(HMAC(EVP_sha256(), secret.data(), static_cast<int>(secret.size()),
                 reinterpret_cast<const unsigned char*>(info.data()), info.size(), key.data(),
                 nullptr) != nullptr);
#else
    struct AlgGuard {
        BCRYPT_ALG_HANDLE h = nullptr;
        ~AlgGuard() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
    } alg;
    struct HashGuard {
        BCRYPT_HASH_HANDLE h = nullptr;
        ~HashGuard() { if (h) BCryptDestroyHash(h); }
    } hash;
    require(BCryptOpenAlgorithmProvider(&alg.h, BCRYPT_SHA256_ALGORITHM, nullptr,
                                        BCRYPT_ALG_HANDLE_HMAC_FLAG) == 0);
    require(BCryptCreateHash(alg.h, &hash.h, nullptr, 0,
                             const_cast<PUCHAR>(secret.data()),
                             static_cast<ULONG>(secret.size()), 0) == 0);
    if (!info.empty()) {
        require(BCryptHashData(hash.h, reinterpret_cast<PUCHAR>(const_cast<char*>(info.data())),
                               static_cast<ULONG>(info.size()), 0) == 0);
    }
    require(BCryptFinishHash(hash.h, key.data(), static_cast<ULONG>(key.size()), 0) == 0);
#endif
    return key;
}

#ifdef _WIN32
void ensure_winsock() {
    static const bool ok = [] {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    require(ok);
}
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidSocket = INVALID_SOCKET;
inline bool valid_socket(NativeSocket s) { return s != INVALID_SOCKET; }
#else
inline void ensure_winsock() {}
using NativeSocket = int;
constexpr NativeSocket kInvalidSocket = -1;
inline bool valid_socket(NativeSocket s) { return s >= 0; }
#endif

sockaddr_in endpoint(const std::string& address, std::uint16_t port) {
    ensure_winsock();
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    require(allowed_address(address) && inet_pton(AF_INET, address.c_str(), &addr.sin_addr) == 1);
    return addr;
}

struct Socket {
    NativeSocket fd = kInvalidSocket;
    Socket() = default;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() {
        if (valid_socket(fd)) {
#ifdef _WIN32
            ::closesocket(fd);
#else
            ::close(fd);
#endif
        }
    }
    void init(NativeSocket socket) {
        require(valid_socket(socket));
        fd = socket;
#ifdef SO_NOSIGPIPE
        int yes = 1;
        require(setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes) == 0);
#endif
#ifdef _WIN32
        DWORD timeout = 5000;
        require(setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout) == 0);
#else
        timeval timeout{5, 0};
        require(setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) == 0);
#endif
    }
    void deadline(int seconds) {
#ifdef _WIN32
        DWORD timeout = static_cast<DWORD>(seconds) * 1000u;
        require(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout) == 0);
#else
        timeval timeout{seconds, 0};
        require(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0);
#endif
    }
    void write(std::string_view bytes) {
        while (!bytes.empty()) {
#ifdef _WIN32
            auto n = ::send(fd, bytes.data(), static_cast<int>(bytes.size()), 0);
            if (n == SOCKET_ERROR && WSAGetLastError() == WSAEINTR) continue;
            require(n > 0);
#else
#ifdef MSG_NOSIGNAL
            constexpr int flags = MSG_NOSIGNAL;
#else
            constexpr int flags = 0;
#endif
            auto n = ::send(fd, bytes.data(), bytes.size(), flags);
            if (n < 0 && errno == EINTR) continue;
            require(n > 0);
#endif
            bytes.remove_prefix(static_cast<std::size_t>(n));
        }
    }
    std::string read(std::size_t size) {
        require(size <= max_frame);
        std::string bytes(size, '\0');
        for (std::size_t i = 0; i < size;) {
#ifdef _WIN32
            auto n = ::recv(fd, bytes.data() + i, static_cast<int>(size - i), 0);
            if (n == SOCKET_ERROR && WSAGetLastError() == WSAEINTR) continue;
            require(n > 0);
#else
            auto n = ::recv(fd, bytes.data() + i, size - i, 0);
            if (n < 0 && errno == EINTR) continue;
            require(n > 0);
#endif
            i += static_cast<std::size_t>(n);
        }
        return bytes;
    }
};

// Both challenges enter both directional keys. A reconnect cannot reset a
// counter under an old key. The first encrypted exchange authenticates both ends.
struct Channel {
    Socket socket;
    std::unique_ptr<Frames> tx, rx;
    void handshake(const Secret& secret, bool server) {
        socket.deadline(5);
        auto salt = random_secret();
        std::string own(reinterpret_cast<const char*>(salt.data()), salt.size());
        socket.write(own);
        auto other = socket.read(own.size());
        auto derive = [&](bool from_server) {
            std::string info = from_server ? "KR host" : "KR peer";
            info += server ? own + other : other + own;
            return std::make_unique<Frames>(hmac_sha256(secret, info));
        };
        tx = derive(server);
        rx = derive(!server);
    }
    void send(std::string_view message) {
        auto frame = tx->seal(message);
        Writer header;
        header.number(frame.size());
        socket.write(header.data + frame);
    }
    std::string read() {
        auto size = socket.read(8);
        return rx->open(socket.read(Reader{size}.count(max_frame)));
    }
};

void strings(Writer& w, const std::vector<std::string>& values) {
    require(values.size() <= 128);
    w.number(values.size());
    for (auto& value : values) {
        require(!value.empty());
        w.text(value);
    }
}
std::vector<std::string> strings(Reader& r) {
    std::vector<std::string> out;
    for (auto n = r.count(128); n; --n) {
        out.push_back(r.text());
        require(!out.back().empty());
    }
    return out;
}

std::string presence_frame(const std::string& peer, const Presence& p) {
    Writer w{"P"};
    w.text(peer);
    w.points({p.cursor});
    strings(w, p.selection);
    return w.data;
}

Presence presence_value(Reader& r) {
    auto points = r.points();
    require(points.size() == 1);
    Presence p{points.front(), strings(r)};
    r.finish();
    return p;
}

bool valid_key(const Secret& key) { return key != Secret{}; }
} // namespace

Secret random_secret() {
    Secret result{};
#if defined(KR_HAS_OPENSSL) || !defined(_WIN32)
    require(RAND_priv_bytes(result.data(), static_cast<int>(result.size())) == 1);
#else
    require(BCryptGenRandom(nullptr, result.data(), static_cast<ULONG>(result.size()),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0);
#endif
    return result;
}
Frames::Frames(Secret key) : key_(key) { require(valid_key(key)); }
Frames::~Frames() { cleanse_memory(key_.data(), key_.size()); }
std::string Frames::seal(std::string_view bytes) {
    auto frame = crypt_frame(key_, sequence_, bytes, true);
    ++sequence_;
    return frame;
}
std::string Frames::open(std::string_view frame) {
    auto bytes = crypt_frame(key_, sequence_, frame, false);
    ++sequence_;
    return bytes;
}

bool allowed_address(const std::string& address) {
    in_addr ip{};
    if (address.find('\0') != std::string::npos || inet_pton(AF_INET, address.c_str(), &ip) != 1)
        return false;
    char canonical[INET_ADDRSTRLEN];
    if (!inet_ntop(AF_INET, &ip, canonical, sizeof canonical) || address != canonical) return false;
    auto a = ntohl(ip.s_addr);
    return address == "127.0.0.1" || (a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8;
}

bool LockTable::permits(const std::string& peer, const Edit& e) const {
    for (auto& [owner, l] : held_) {
        if (peer == owner) continue;
        if ((e.kind <= Kind::Pin || e.kind == Kind::Placement) && contains(l.components, e.id)) return false;
        for (auto& net : e.nets)
            if (contains(l.nets, net)) return false;
        for (auto& region : l.regions)
            if (touches(e, region)) return false;
    }
    return true;
}
bool LockTable::acquire(const std::string& peer, const Locks& request) {
    if (peer.empty() || (request.nets.empty() && request.components.empty() && request.regions.empty()))
        return false;
    for (const auto& region : request.regions) {
        if (!valid_region(region)) return false;
        Edit area{Kind::Pour, "region", "all", {}, {"area"}, region};
        for (auto& [owner, l] : held_)
            if (peer != owner)
                for (auto& p : l.regions)
                    if (touches(area, p)) return false;
    }
    for (const auto& [owner, l] : held_)
        if (peer != owner) {
            for (auto& net : request.nets)
                if (contains(l.nets, net)) return false;
            for (auto& part : request.components)
                if (contains(l.components, part)) return false;
        }
    auto merged = held_.contains(peer) ? held_.at(peer) : Locks{};
    auto add = [](auto& dst, const auto& src) {
        for (auto& item : src)
            if (!contains(dst, item)) dst.push_back(item);
    };
    add(merged.nets, request.nets);
    add(merged.components, request.components);
    add(merged.regions, request.regions);
    if (merged.nets.size() > 128 || merged.components.size() > 128 || merged.regions.size() > 32)
        return false;
    held_[peer] = std::move(merged);
    return true;
}

struct LanSession::State {
    Socket listener;
    Secret secret{};
    mutable std::mutex mutex;
    std::string base;
    ProjectReconciler project;
    LockTable locks;
    struct Seat {
        Channel* channel;
        Presence cursor;
    };
    std::map<std::string, Seat> seats;

    State(std::string_view genesis, unsigned workers)
        : base(input_sha256(genesis)), project(genesis, workers) {}
    ~State() { cleanse_memory(secret.data(), secret.size()); }

    // Every writer to a channel holds mutex. A failed recipient recovers
    // from history. It cannot roll back a transaction for the other seats.
    void broadcast(const std::string& event) {
        for (auto& [id, seat] : seats) {
            try {
                seat.channel->send(event);
            } catch (const std::runtime_error&) {
#ifdef _WIN32
                ::shutdown(seat.channel->socket.fd, SD_BOTH);
#else
                ::shutdown(seat.channel->socket.fd, SHUT_RDWR);
#endif
            }
        }
    }

    bool commit(const std::string& peer, const Revision& revision) {
        if (revision.id.peer_id != peer) return false;
        for (auto& edit : revision.edits)
            if (!locks.permits(peer, edit)) return false;
        auto candidate = project;
        auto status = candidate.receive(revision);
        if (status == collab::Receipt::Duplicate) return true;
        if (status != collab::Receipt::Accepted) return false;
        // A late concurrent edit can displace prior work. Test both sides of
        // the diff, including the old position of a moved or deleted object.
        auto allowed = [&](const Snapshot& a, const Snapshot& b) {
            for (auto& [key, f] : a.fields) {
                auto it = b.fields.find(key);
                if ((it == b.fields.end() || it->second != f) && !locks.permits(peer, f.edit)) return false;
            }
            return true;
        };
        if (!allowed(project.snapshot(), candidate.snapshot()) ||
            !allowed(candidate.snapshot(), project.snapshot()))
            return false;
        project = std::move(candidate);
        broadcast("E" + revision.encode());
        return true;
    }

    bool dispatch(const std::string& peer, std::string_view message) {
        require(!message.empty());
        Reader r{message.substr(1)};
        if (message == "S") return true;
        if (message == "U") {
            locks.release(peer);
            return true;
        }
        if (message.front() == 'L') {
            Locks request{strings(r), strings(r), {}};
            for (auto n = r.count(32); n; --n) request.regions.push_back(r.points());
            r.finish();
            return locks.acquire(peer, request);
        }
        if (message.front() == 'P') {
            require(r.text() == peer);
            seats.at(peer).cursor = presence_value(r);
            broadcast(std::string(message));
            return true;
        }
        require(message.front() == 'E');
        return commit(peer, Revision::decode(r.data));
    }
};

LanSession::LanSession(std::string_view genesis, unsigned workers)
    : state_(std::make_unique<State>(genesis, workers)) {}
LanSession::~LanSession() = default;

Snapshot LanSession::snapshot() const {
    std::lock_guard guard(state_->mutex);
    return state_->project.snapshot();
}
std::uint16_t LanSession::listen(const std::string& address, Secret key, std::uint16_t port) {
    auto addr = endpoint(address, port);
    auto& s = *state_;
    require(!valid_socket(s.listener.fd) && valid_key(key));
    s.listener.init(::socket(AF_INET, SOCK_STREAM, 0));
    auto fd = s.listener.fd;
    socklen_t length = sizeof addr;
    require(::bind(fd, reinterpret_cast<sockaddr*>(&addr), length) == 0 && ::listen(fd, 16) == 0 &&
            getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &length) == 0);
    s.secret = key;
    return ntohs(addr.sin_port);
}

bool LanSession::serve_one() {
    auto& s = *state_;
    if (!valid_socket(s.listener.fd)) return false;
    Channel channel;
    std::string peer;
    bool joined = false, clean = false;
    try {
        channel.socket.init(::accept(s.listener.fd, nullptr, nullptr));
        channel.handshake(s.secret, true);
        auto hello = channel.read();
        Reader r{hello};
        peer = r.text();
        require(!peer.empty() && peer.size() <= 1024 && r.text() == s.base);
        r.finish();
        {
            std::lock_guard guard(s.mutex);
            require(!s.seats.contains(peer) && s.seats.size() < CausalOpLog::max_peers);
            for (auto& rev : s.project.history()) channel.send("E" + rev.encode());
            for (auto& [id, seat] : s.seats) channel.send(presence_frame(id, seat.cursor));
            s.seats.emplace(peer, State::Seat{&channel, {}});
            joined = true;
            s.broadcast(presence_frame(peer, {}));
            channel.send("+");
        }
        channel.socket.deadline(0);
        while (true) {
            auto cmd = channel.read();
            if (cmd == "Q") {
                clean = true;
                break;
            }
            std::lock_guard guard(s.mutex);
            channel.send(s.dispatch(peer, cmd) ? "+" : "-");
        }
    } catch (const std::exception&) {
        // On EOF, authentication or protocol error, drop the stream and
        // its leases before allowing the same seat to reconnect.
        clean = false;
    }
    if (joined) {
        std::lock_guard guard(s.mutex);
        s.seats.erase(peer);
        s.locks.release(peer);
        s.broadcast("D" + peer);
        if (clean) {
            try {
                channel.send("+");
            } catch (const std::runtime_error&) {
                return false;
            }
        }
    }
    return clean;
}

struct LanPeer::Connection : Channel {};
LanPeer::LanPeer(std::string peer, std::string_view genesis, unsigned workers)
    : peer_(std::move(peer)), genesis_(genesis), workers_(workers), project_(genesis, workers) {}
LanPeer::~LanPeer() = default;
void LanPeer::connect(const std::string& address, std::uint16_t port, Secret key) {
    auto addr = endpoint(address, port);
    require(!connection_ && valid_key(key) && !peer_.empty() && peer_.size() <= 1024);
    auto next = std::make_unique<Connection>();
    next->socket.init(::socket(AF_INET, SOCK_STREAM, 0));
    require(::connect(next->socket.fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
    next->handshake(key, false);
    Writer hello;
    hello.text(peer_);
    hello.text(input_sha256(genesis_));
    auto previous = std::move(project_);
    project_ = ProjectReconciler(genesis_, workers_);
    connection_ = std::move(next);
    try {
        require(request(hello.data));
        // Refuse stale replacement hosts even if the board genesis matches.
        std::set<std::string> received;
        for (auto& r : project_.history()) received.insert(r.hash);
        for (auto& r : previous.history()) require(received.contains(r.hash));
        connection_->socket.deadline(0);
    } catch (...) {
        project_ = std::move(previous);
        peers_.clear();
        connection_.reset();
        throw;
    }
}
void LanPeer::disconnect() {
    require(request("Q"));
    connection_.reset();
    peers_.clear();
}
void LanPeer::apply(std::string_view message) {
    require(!message.empty());
    Reader r{message.substr(1)};
    if (message.front() == 'E') {
        auto result = project_.receive(Revision::decode(r.data));
        require(result == collab::Receipt::Accepted || result == collab::Receipt::Duplicate);
    } else if (message.front() == 'P') {
        auto peer = r.text();
        peers_[peer] = presence_value(r);
    } else {
        require(message.front() == 'D');
        peers_.erase(std::string(r.data));
    }
}
void LanPeer::next() {
    require(connection_ != nullptr);
    try {
        apply(connection_->read());
    } catch (...) {
        connection_.reset();
        peers_.clear();
        throw;
    }
}
bool LanPeer::request(std::string message) {
    require(connection_ != nullptr);
    try {
        connection_->send(message);
        for (;;) {
            auto event = connection_->read();
            if (event == "+" || event == "-") return event == "+";
            apply(event);
        }
    } catch (...) {
        connection_.reset();
        peers_.clear();
        throw;
    }
}
bool LanPeer::sync() { return request("S"); }
bool LanPeer::announce(const Presence& p) { return request(presence_frame(peer_, p)); }
bool LanPeer::acquire(const Locks& l) {
    Writer w{"L"};
    strings(w, l.nets);
    strings(w, l.components);
    w.number(l.regions.size());
    for (auto& p : l.regions) w.points(p);
    return request(w.data);
}
bool LanPeer::release() { return request("U"); }
bool LanPeer::publish(const Revision& rev) { return request("E" + rev.encode()); }

} // namespace kr::concurrent

namespace kr::concurrent {
struct Exchange::State {
    Socket listener;
    std::uint16_t port;
    std::jthread worker;
};

std::string Exchange::id(const Secret& key) {
    require(valid_key(key));
    const auto tag = hmac_sha256(key, "KR co-routing seat v1");
    return {reinterpret_cast<const char*>(tag.data()), tag.size()};
}

Exchange::Exchange(const std::string& address, Lookup lookup, Handle handle)
    : state_(std::make_unique<State>()) {
    auto local = endpoint(address, 0);
    state_->listener.init(::socket(AF_INET, SOCK_STREAM, 0));
    const auto fd = state_->listener.fd;
    socklen_t length = sizeof local;
    require(::bind(fd, reinterpret_cast<sockaddr*>(&local), length) == 0 &&
            ::listen(fd, 16) == 0 && getsockname(fd, reinterpret_cast<sockaddr*>(&local), &length) == 0);
    state_->port = ntohs(local.sin_port);
    state_->worker = std::jthread([fd, lookup, handle](std::stop_token stop) {
        while (!stop.stop_requested()) {
#ifdef _WIN32
            WSAPOLLFD wait{fd, POLLRDNORM, 0};
            if (WSAPoll(&wait, 1, 50) <= 0) continue;
#else
            pollfd wait{fd, POLLIN, 0};
            if (::poll(&wait, 1, 50) <= 0) continue;
#endif
            try {
                Channel channel;
                sockaddr_in remote{};
                socklen_t len = sizeof remote;
                channel.socket.init(::accept(fd, reinterpret_cast<sockaddr*>(&remote), &len));
                char ip[INET_ADDRSTRLEN];
                require(inet_ntop(AF_INET, &remote.sin_addr, ip, sizeof ip) && allowed_address(ip));
                channel.socket.deadline(2);
                const auto seat = channel.socket.read(32);
                channel.handshake(lookup(seat), true);
                const auto message = channel.read();
                channel.send(handle(seat, message));
            } catch (const std::exception&) {
                // Close this channel. Keep the listener available for the next seat.
            }
        }
    });
}
Exchange::~Exchange() = default;
std::uint16_t Exchange::port() const { return state_->port; }

std::string Exchange::request(const std::string& address, std::uint16_t port,
                              const Secret& key, std::string_view message) {
    auto remote = endpoint(address, port);
    const auto seat = id(key);
    require(port != 0);
    Channel channel;
    channel.socket.init(::socket(AF_INET, SOCK_STREAM, 0));
    require(::connect(channel.socket.fd, reinterpret_cast<sockaddr*>(&remote), sizeof remote) == 0);
    channel.socket.write(seat);
    channel.handshake(key, false);
    channel.send(message);
    return channel.read();
}
}  // namespace kr::concurrent
