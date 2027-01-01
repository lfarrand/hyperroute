// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_kv_offload_manager.hpp"
#include "kr/ai_kv_quant_planner.hpp"
#include "kr/ai_moe_offload_planner.hpp"
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/ai_tool_orchestrator.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <map>
#include <cstring>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <cfgmgr32.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#include <unistd.h>
#include <CommonCrypto/CommonCryptor.h>
#elif defined(__linux__)
#include <cerrno>
#include <dlfcn.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#ifdef KR_HAS_LLAMACPP
#include <llama.h>
#include <gguf.h>
#ifdef KR_HAS_LLAMACPP_MTMD
#include <mtmd-helper.h>
#endif
#endif
#ifdef KR_HAS_ONNXRUNTIME
#include <onnxruntime_c_api.h>
#endif

namespace {
bool chat_user = false; // fixed at process startup
using namespace kr::ai_worker_proto;
using kr::detail::JsonValue;

bool confine() {
#ifdef __APPLE__
    using Init = int (*)(const char*, std::uint64_t, char**);
    auto init = reinterpret_cast<Init>(dlsym(RTLD_DEFAULT, "sandbox_init"));
    return init && init("(version 1)(allow default)(deny network*)", 0, nullptr) == 0;
#elif defined(__linux__)
#if defined(__x86_64__)
    constexpr auto arch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    constexpr auto arch = AUDIT_ARCH_AARCH64;
#else
    constexpr auto arch = 0U;
#endif
    // Filter all threads, including any started by linked runtimes. Reject
    // alternate ABIs and asynchronous socket creation through io_uring.
#define KR_DENY(name)                                                                                             \
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_##name, 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)
    sock_filter rules[] = {BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
                           BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0),
                           BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
                           BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
                           BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000U, 0, 1),
                           BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
                           KR_DENY(socket),
                           KR_DENY(connect),
                           KR_DENY(bind),
                           KR_DENY(listen),
                           KR_DENY(accept),
                           KR_DENY(accept4),
                           KR_DENY(sendto),
                           KR_DENY(sendmsg),
                           KR_DENY(sendmmsg),
                           KR_DENY(io_uring_setup),
                           KR_DENY(io_uring_enter),
                           KR_DENY(pidfd_getfd),
                           BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};
#undef KR_DENY
    sock_fprog filter{static_cast<unsigned short>(std::size(rules)), rules};
    rlimit limit{};
    if (!arch || getrlimit(RLIMIT_NOFILE, &limit)) return false;
    limit.rlim_max = limit.rlim_cur = std::min<rlim_t>(limit.rlim_cur, 1024);
    return setrlimit(RLIMIT_NOFILE, &limit) == 0 && prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &filter) == 0;
#elif defined(_WIN32)
    // The launcher attaches the Job and capability-free AppContainer atomically.
    // A job alone limits resources but cannot deny network access.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    DWORD flags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    if (!QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &limits, sizeof(limits), nullptr) ||
        (limits.BasicLimitInformation.LimitFlags & flags) != flags ||
        limits.BasicLimitInformation.ActiveProcessLimit != 1 || !limits.ProcessMemoryLimit)
        return false;
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD container{}, size{};
    TOKEN_GROUPS capabilities{};
    bool ok = GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &size) && container &&
              GetTokenInformation(token, TokenCapabilities, &capabilities, sizeof(capabilities), &size) &&
              capabilities.GroupCount == 0;
    CloseHandle(token);
    return ok;
#else
    return false;
#endif
}

struct Failure {
    const char* code;
};
void require(bool ok, const char* code) {
    if (!ok) throw Failure{code};
}

Response reply(const Request& r, Event event) {
    Response out;
    out.event = event;
    out.id = r.id;
    return out;
}

void emit(const Response& out) {
    static std::mutex mutex;
    auto line = encode(out);
    std::lock_guard lock(mutex);
    std::cout << line << '\n' << std::flush;
}

void validate_prompt(const Request& r) { require(!r.prompt.empty(), "missing_input"); }

// The fixture accepts just a single JSON-escaped literal production. Full
// GBNF belongs to the native sampler. Never silently ignore a constraint.
std::string fixture_output(const Request& r) {
    validate_prompt(r);
    if (r.grammar.empty()) return "{\"board_sha256\":\"" + r.board_sha256 + "\"}";
    std::string_view rule = r.grammar;
    auto trim = [&] { rule.remove_prefix(std::min(rule.size(), rule.find_first_not_of(" \t\r\n"))); };
    trim();
    require(rule.starts_with("root"), "invalid_grammar");
    rule.remove_prefix(4);
    trim();
    require(rule.starts_with("::="), "invalid_grammar");
    rule.remove_prefix(3);
    JsonValue value;
    std::string error;
    require(kr::detail::StrictJsonParser(rule).parse(value, error) && value.kind == JsonValue::Kind::String &&
                value.str_val.find('\0') == std::string::npos,
            "invalid_grammar");
    return value.str_val;
}

void self_test(Response& result, bool fixture_mode) {
    Request probe;
    probe.op = Operation::infer_stream;
    probe.id = "smoke";
    probe.board_sha256 = kr::input_sha256("abc");
    bool has_runtime = false;
#ifdef KR_HAS_LLAMACPP
    has_runtime = true;
#endif
#ifdef KR_HAS_ONNXRUNTIME
    has_runtime = true;
#endif
    result.runtime_ok = !fixture_mode && has_runtime &&
                        probe.board_sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
                        decode_request(encode(probe)).id == probe.id;
}

#ifdef KR_HAS_LLAMACPP
void memory_reading(Response& out, ggml_backend_dev_t gpu) {
    if (!gpu) return;
    std::size_t available = 0, total = 0;
    ggml_backend_dev_memory(gpu, &available, &total);
    if (total && available <= total) {
        out.vram_total_bytes = total;
        out.vram_used_bytes = total - available;
    }
}
#endif

struct Stream {
    Response done;
    const std::atomic<bool>& cancel;
    std::string* capture = nullptr;
#ifdef KR_HAS_LLAMACPP
    ggml_backend_dev_t gpu = nullptr;
#endif
    void token(std::string text) {
        Response part;
        part.id = done.id;
        part.event = Event::token;
        part.generated_tokens = done.generated_tokens + 1;
#ifdef KR_HAS_LLAMACPP
        memory_reading(part, gpu);
#endif
        part.token = std::move(text);
        if (capture) {
            (void)encode(part); // Same UTF-8 validation as the wire.
            capture->append(part.token);
        } else emit(part);
        ++done.generated_tokens;
    }
};

// A board digest selects a slot, never the number of reusable tokens.
// Compare actual input tokens and replay at least the last to refresh logits.
template <class Tokens> struct Prefix {
    std::string board;
    Tokens tokens;
    std::size_t warm = 0;
    int reusable(const std::string& key, const Tokens& prompt) const {
        if (board != key) return 0;
        auto pair = std::mismatch(tokens.begin(), tokens.end(), prompt.begin(), prompt.end() - 1);
        return static_cast<int>(pair.first - tokens.begin());
    }
};

template <class T>
std::size_t select_slot(const std::vector<Prefix<T>>& slots, std::size_t& next, const std::string& board) {
    for (std::size_t i = 0; i < slots.size(); ++i)
        if (slots[i].board == board) return i;
    auto slot = next;
    next = (next + 1) % slots.size();
    return slot;
}

// Count every proposal (including an unused suffix), but advance the sampler
// and the output only through the first mismatch. An empty draft is greedy.
template <class Token, class Sample, class Emit>
bool verify(Stream& stream, const std::vector<Token>& draft, Sample sample, Emit output) {
    auto& stats = stream.done;
    stats.speculative_draft_tokens += static_cast<int>(draft.size());
    std::size_t i = 0;
    do {
        if (stream.cancel) return false;
        auto actual = sample(i);
        if (!output(actual)) return false; // EOG
        if (draft.empty() || actual != draft[i]) break;
        ++stats.speculative_accepted_tokens;
    } while (++i < draft.size());
    return true;
}

namespace kv = kr::ai_kv_offload;
namespace quant = kr::ai_kv_quant;
namespace moe = kr::ai_moe;
namespace fs = std::filesystem;

moe::Hardware hardware() {
    moe::Hardware host;
#ifdef _WIN32
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) host.ram_total_gb = memory.ullTotalPhys / 1e9;
#elif defined(__APPLE__) || defined(__linux__)
    const auto pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    if (pages > 0 && size > 0) host.ram_total_gb = static_cast<double>(pages) * size / 1e9;
#endif
    return host;
}

ModelPlan requested_plan(const Request& r) {
    ModelPlan plan;
    plan.kv_type = r.kv_type;
    if (r.flash_attn || r.kv_type != "f16") plan.flash_attn_mode = r.flash_attn.value_or(true) ? "on" : "off";
    plan.n_cpu_moe = std::max(0, r.n_cpu_moe);
    return plan;
}

void cache_size(ModelPlan& plan, const Request& r, quant::ModelAttentionSpec spec) {
    using enum quant::KvQuantType;
    auto type = r.kv_type == "q4_0" ? Q4_0 : r.kv_type == "q8_0" ? Q8_0 : FP16;
    if (spec.n_q_heads != spec.n_kv_heads) spec.attention_kind = quant::AttentionKind::GQA;
    auto size = quant::calculate_kv_cache(spec, r.context_size, r.kv_slots, type, type);
    if (size) {
        plan.kv_bytes = size->bytes;
        plan.fp16_bytes = size->fp16_bytes;
    }
}

// One ephemeral key per disk snapshot. Slot0Manager checks the ciphertext
// against its in-process SHA-256 before any decryption or backend call.
class DiskKey {
#ifdef _WIN32
    std::array<unsigned char, 32> key{};
    std::array<unsigned char, 16> iv{};
#else
    std::array<unsigned char, 32> key{};
    std::array<unsigned char, 24> nonce{};
#endif
  public:
    ~DiskKey() {
#ifdef _WIN32
        SecureZeroMemory(key.data(), key.size());
        SecureZeroMemory(iv.data(), iv.size());
#else
        volatile unsigned char* bytes = key.data();
        for (std::size_t i = 0; i < key.size(); ++i) bytes[i] = 0;
#endif
    }

    kv::Snapshot transform(std::span<const char> input, bool encrypt) {
        if (input.empty() || input.size() > UINT32_MAX - 16) return {};
        kv::Snapshot output(input.size() + 16);
#ifdef _WIN32
        if (encrypt) {
            if (BCryptGenRandom(nullptr, key.data(), static_cast<ULONG>(key.size()),
                                BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 ||
                BCryptGenRandom(nullptr, iv.data(), static_cast<ULONG>(iv.size()),
                                BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
                return {};
        }
        BCRYPT_ALG_HANDLE alg = nullptr;
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return {};
        struct AlgGuard {
            BCRYPT_ALG_HANDLE h;
            ~AlgGuard() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
        } alg_guard{alg};
        wchar_t mode[] = BCRYPT_CHAIN_MODE_CBC;
        if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(mode), sizeof(mode), 0) != 0)
            return {};
        BCRYPT_KEY_HANDLE hkey = nullptr;
        if (BCryptGenerateSymmetricKey(alg, &hkey, nullptr, 0, key.data(), static_cast<ULONG>(key.size()), 0) != 0)
            return {};
        struct KeyGuard {
            BCRYPT_KEY_HANDLE h;
            ~KeyGuard() { if (h) BCryptDestroyKey(h); }
        } key_guard{hkey};
        auto iv_copy = iv;
        ULONG out_len = 0;
        const NTSTATUS status = encrypt
            ? BCryptEncrypt(hkey,
                            const_cast<PUCHAR>(reinterpret_cast<const unsigned char*>(input.data())),
                            static_cast<ULONG>(input.size()), nullptr,
                            iv_copy.data(), static_cast<ULONG>(iv_copy.size()),
                            reinterpret_cast<PUCHAR>(output.data()), static_cast<ULONG>(output.size()),
                            &out_len, BCRYPT_BLOCK_PADDING)
            : BCryptDecrypt(hkey,
                            const_cast<PUCHAR>(reinterpret_cast<const unsigned char*>(input.data())),
                            static_cast<ULONG>(input.size()), nullptr,
                            iv_copy.data(), static_cast<ULONG>(iv_copy.size()),
                            reinterpret_cast<PUCHAR>(output.data()), static_cast<ULONG>(output.size()),
                            &out_len, BCRYPT_BLOCK_PADDING);
        if (status != 0) return {};
        output.resize(out_len);
#elif defined(__APPLE__)
        if (encrypt) {
            arc4random_buf(key.data(), key.size());
            arc4random_buf(nonce.data(), nonce.size());
        }
        std::size_t length = 0;
        if (CCCrypt(encrypt ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding,
                    key.data(), key.size(), nonce.data(), input.data(), input.size(), output.data(),
                    output.size(), &length) != kCCSuccess) return {};
        output.resize(length);
#elif defined(__linux__)
        // Optional system library. A missing backend must never write plaintext.
        static void* lib = dlopen("libsodium.so.23", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return {};
        using Transform = int (*)(unsigned char*, const unsigned char*, unsigned long long,
                                  const unsigned char*, const unsigned char*);
        auto init = reinterpret_cast<int (*)()>(dlsym(lib, "sodium_init"));
        auto random = reinterpret_cast<void (*)(void*, std::size_t)>(dlsym(lib, "randombytes_buf"));
        auto run = reinterpret_cast<Transform>(dlsym(lib, encrypt ? "crypto_secretbox_easy" : "crypto_secretbox_open_easy"));
        if (!init || !random || !run || init() < 0 || (!encrypt && input.size() <= 16)) return {};
        if (encrypt) {
            random(key.data(), key.size());
            random(nonce.data(), nonce.size());
        }
        if (run(reinterpret_cast<unsigned char*>(output.data()), reinterpret_cast<const unsigned char*>(input.data()),
                input.size(), nonce.data(), key.data())) return {};
        if (!encrypt) output.resize(input.size() - 16);
#else
        (void)encrypt;
        return {};
#endif
        return output;
    }
};

#ifdef _WIN32
fs::path local_app_data() {
    for (const wchar_t* name : {L"KR_APPCONTAINER_DIR", L"LOCALAPPDATA"}) {
        std::wstring value(32768, L'\0');
        const auto size = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
        if (size && size < value.size()) {
            value.resize(size);
            return fs::path(value);
        }
    }
    return {};
}
#endif

fs::path private_directory() {
#ifdef _WIN32
    static std::atomic<std::uint64_t> seq{0};
    const auto base = local_app_data();
    if (base.empty() || !base.is_absolute()) return {};
    auto root = base / "HyperRoute";
    if (!CreateDirectoryW(root.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
    auto path = root / ("kv-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++seq));
    if (!CreateDirectoryW(path.c_str(), nullptr)) return {};
    HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
        DWORD needed = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
        if (needed == 0) {
            flags = FILE_NAME_OPENED | VOLUME_NAME_DOS;
            needed = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
        }
        if (needed > 0) {
            std::wstring resolved(needed, L'\0');
            const DWORD written = GetFinalPathNameByHandleW(handle, resolved.data(), needed, flags);
            if (written > 0 && written < needed) {
                resolved.resize(written);
                if (resolved.starts_with(L"\\\\?\\")) resolved.erase(0, 4);
                CloseHandle(handle);
                return fs::path(std::move(resolved));
            }
        }
        CloseHandle(handle);
    }
    return path;
#else
    std::error_code ec;
    auto tmp = fs::temp_directory_path(ec);
    if (ec) return {};
    auto base = fs::canonical(tmp, ec);
    if (ec) return {};
    auto path = (base / "hr-kv-XXXXXX").string();
    return mkdtemp(path.data()) ? fs::path(path) : fs::path{};
#endif
}

// Ownership moves from the live decoder to this manager only while idle.
// A restore hands it back. Losing the board identity destroys the snapshot.
struct IdlePrefix {
    kv::KvPrefixKey key;
    fs::path directory;
    DiskKey cipher;
    bool attached = false, manager_loaded = false, last_crypto_failed = false;
    std::unique_ptr<kv::Slot0Manager> manager;

    ~IdlePrefix() {
        attached = false;
        manager.reset();
        std::error_code ec;
        if (!directory.empty()) fs::remove_all(directory, ec);
    }

    template<class DecoderState>
    void save(DecoderState& state, const Request& r, const std::string& digest, const ModelPlan& plan) {
        require(state.slots.front().board == r.board_sha256, "stale_board");
        require(state.slots.front().warm != 0, "prefix_not_warmed");
        const bool disk = r.storage != "ram";
        if (disk) {
            directory = private_directory();
            require(!directory.empty(), "kv_storage_unavailable");
        }
        key = {digest, r.board_sha256, kr::input_sha256(""), kr::input_sha256(""), plan.kv_type};
        kv::Backend backend;
        backend.prefill = [this](const auto&) {
            // Attach an already prewarmed sequence once. Never re-label a
            // failed checksum as a fresh prefill.
            if (manager_loaded) return false;
            manager_loaded = attached = true;
            return true;
        };
        last_crypto_failed = false;
        backend.save = [this, &state, disk]() -> kv::Snapshot {
            try {
                auto bytes = state.save_prefix();
                if (disk) {
                    auto enc = cipher.transform(bytes, true);
                    if (enc.empty()) last_crypto_failed = true;
                    return enc;
                }
                return bytes;
            } catch (...) { return {}; }
        };
        backend.free_gpu = [this, &state] {
            if (attached) state.free_contexts();
            attached = false;
        };
        backend.restore = [this, &state, disk](std::span<const char> bytes) {
            try {
                auto plain = disk ? cipher.transform(bytes, false) : kv::Snapshot{};
                if (disk) bytes = plain;
                if (!bytes.empty() && state.restore_prefix(bytes)) {
                    attached = true;
                    return true;
                }
            } catch (...) {}
            state.free_contexts();
            return false;
        };
        backend.gpu_bytes = [this, &state]() -> std::uint64_t {
            return attached ? state.prefix_bytes() : 0;
        };
        manager = std::make_unique<kv::Slot0Manager>(kv::Policy{UINT64_MAX, 0, directory}, std::move(backend));
        auto lease = manager->acquire_slot0(key, kv::Consumer::CopilotDrawer, 0);
        require(lease.id && manager->release(lease, 0), "kv_evict_failed_lease");
        const bool offloaded = disk ? manager->offload_to_disk() : manager->offload_to_ram();
        require(offloaded, last_crypto_failed ? "kv_evict_failed_crypto" : "kv_evict_failed");
    }

    void restore() {
        auto lease = manager->acquire_slot0(key, kv::Consumer::CopilotDrawer, 1);
        require(lease.id && (lease.result == kv::Acquisition::RestoredFromDisk ||
                             lease.result == kv::Acquisition::RestoredFromRam), "kv_restore_failed");
        manager->release(lease, 1);
        attached = false;
    }

    void describe(Response& out) const {
        const auto stats = manager->telemetry();
        out.snapshot_bytes = stats.ram_kv_bytes + stats.disk_kv_bytes;
        out.kv_residency = stats.disk_kv_bytes ? "nvme" : "ram";
    }
};

struct Fixture {
    std::vector<Prefix<std::string>> slots{1};
    std::size_t next = 0;
    int context = 4096;
    std::string draft;
    bool vision = false;

    std::size_t prefix_bytes() const { return slots.front().tokens.size(); }
    kv::Snapshot save_prefix() const {
        const auto& slot = slots.front();
        return {slot.tokens.begin(), slot.tokens.begin() + static_cast<std::ptrdiff_t>(slot.warm)};
    }
    void free_contexts() {
        for (auto& slot : slots) slot = {};
        next = 0;
    }
    bool restore_prefix(std::span<const char> bytes) {
        auto& slot = slots.front();
        slot.tokens.assign(bytes.begin(), bytes.end());
        slot.warm = slot.tokens.size();
        return true;
    }

    void run(const Request& r, Stream& stream) {
        if (r.op == Operation::prewarm_board) {
            require(!r.prefix_text.empty(), "missing_input");
            require(r.prefix_text.size() < static_cast<std::size_t>(context), "context_exceeded");
            std::string prefix;
            for (std::size_t i = 0; i < r.prefix_text.size(); i += 128) {
                if (stream.cancel) return;
                prefix.append(r.prefix_text, i, 128);
                std::this_thread::yield();
            }
            slots.front() = {r.board_sha256, std::move(prefix), r.prefix_text.size()};
            stream.done.prewarmed = true;
            return;
        }

        auto output = fixture_output(r);
        auto& slot = slots[select_slot(slots, next, r.board_sha256)];
        auto warm = slot.board == r.board_sha256 ? slot.warm : 0;
        if (chat_user && r.prefix_reuse) require(warm != 0, "prefix_not_warmed");
        auto input = slot.tokens.substr(0, warm) + r.prompt;
        require(input.size() + r.max_tokens <= static_cast<std::size_t>(context), "context_exceeded");
        stream.done.reused_tokens = chat_user ? static_cast<int>(warm) : slot.reusable(r.board_sha256, input);
        stream.done.prewarmed = warm != 0;
        if (chat_user) input.resize(warm);
        slot = {r.board_sha256, std::move(input), warm};

        std::vector<std::string_view> target;
        for (std::size_t i = 0; i < output.size() && target.size() < static_cast<std::size_t>(r.max_tokens);) {
            auto start = i++;
            while (i < output.size() && (static_cast<unsigned char>(output[i]) & 192U) == 128) ++i;
            target.push_back(std::string_view(output).substr(start, i - start));
        }
        stream.done.speculative_enabled = !draft.empty() && r.speculative_k > 0;
        // The fixture's draft history includes unverified tokens until rollback.
        std::vector<std::string_view> history;
        while (!stream.cancel && static_cast<std::size_t>(stream.done.generated_tokens) < target.size()) {
            auto begin = static_cast<std::size_t>(stream.done.generated_tokens);
            std::vector<std::string_view> proposals;
            if (stream.done.speculative_enabled) {
                auto count = std::min(target.size() - begin, static_cast<std::size_t>(r.speculative_k));
                for (std::size_t i = 0; i < count; ++i) {
                    bool miss = draft == "fixture-zero" || (draft == "fixture-partial" && i == 1);
                    auto predicted = target.at(history.size());
                    if (miss) predicted = predicted == "?" ? "!" : "?";
                    history.push_back(predicted);
                    proposals.push_back(predicted);
                }
            }
            verify(stream, proposals, [&](std::size_t i) { return target[begin + i]; },
                   [&](std::string_view token) {
                       if (stream.done.speculative_enabled)
                           history[static_cast<std::size_t>(stream.done.generated_tokens)] = token;
                       stream.token(std::string(token));
                       return true;
                   });
            if (stream.done.speculative_enabled)
                history.resize(static_cast<std::size_t>(stream.done.generated_tokens));
        }
    }
};

std::filesystem::path local_file(const std::string& path) {
    auto file = std::filesystem::path(std::u8string(path.begin(), path.end()));
    auto normalized = path;
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    require(!normalized.empty() && !normalized.starts_with("//") &&
                ("/" + normalized + "/").find("/../") == std::string::npos, "invalid_path");
    std::error_code ec;
    require(std::filesystem::is_regular_file(std::filesystem::symlink_status(file, ec)), "invalid_path");
    return file;
}

std::string bounded_file(const std::string& path, std::size_t limit) {
    std::ifstream in(local_file(path), std::ios::binary | std::ios::ate);
    auto n = static_cast<std::streamoff>(in.tellg());
    require(n > 0 && n <= static_cast<std::streamoff>(limit), "invalid_size");
    std::string data(static_cast<std::size_t>(n), '\0');
    in.seekg(0);
    require(static_cast<bool>(in.read(data.data(), n)), "read_failed");
    return data;
}

struct Image {
    std::string data;
    std::uint32_t width, height;
    bool png;
};

std::uint32_t png_word(std::string_view bytes, std::size_t offset) {
    std::uint32_t n = 0;
    for (std::size_t i = 0; i < 4; ++i)
        n = (n << 8) | static_cast<unsigned char>(bytes[offset + i]);
    return n;
}

// The runtime decoder can ignore PNG checksums. Check every chunk before
// handing it any bytes, including the dimensions used to bound allocation.
void check_png(std::string_view bytes) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < values.size(); ++i) {
            auto crc = i;
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0U);
            values[i] = crc;
        }
        return values;
    }();
    bool data = false;
    for (std::size_t offset = 8; offset < bytes.size();) {
        auto remaining = bytes.size() - offset;
        require(remaining >= 12, "invalid_image");
        auto length = png_word(bytes, offset);
        require(length <= remaining - 12, "invalid_image");
        auto type = bytes.substr(offset + 4, 4);
        require((type == "IHDR") == (offset == 8) &&
                    (type == "IEND") == (remaining == 12) && type != "acTL", "invalid_image");
        if (type == "IDAT" && length) data = true;
        std::uint32_t crc = 0xffffffffU;
        for (char c : bytes.substr(offset + 4, length + 4))
            crc = table[(crc ^ static_cast<unsigned char>(c)) & 255U] ^ (crc >> 8);
        require(~crc == png_word(bytes, offset + 8 + length), "invalid_image");
        offset += length + 12;
    }
    require(data, "invalid_image");
}

Image read_image(const Request& r) {
    constexpr std::size_t limit = 16 * 1024 * 1024;
    require(r.image_path.empty() != r.rgba_hex.empty(), "invalid_image");
    Image image{{}, static_cast<std::uint32_t>(r.image_width), static_cast<std::uint32_t>(r.image_height), false};
    if (!r.image_path.empty()) {
        image.data = bounded_file(r.image_path, limit);
        if (!image.width && !image.height) {
            require(image.data.size() >= 45 && image.data.starts_with("\x89PNG\r\n\x1a\n") &&
                        png_word(image.data, 8) == 13 && image.data.compare(12, 4, "IHDR") == 0 &&
                        image.data.ends_with(std::string_view("\0\0\0\0IEND\xae\x42\x60\x82", 12)),
                    "invalid_image");
            image.png = true;
            image.width = png_word(image.data, 16);
            image.height = png_word(image.data, 20);
        }
    } else {
        require(r.rgba_hex.size() % 2 == 0, "invalid_image");
        for (std::size_t i = 0; i < r.rgba_hex.size(); i += 2) {
            unsigned value = 0;
            auto first = r.rgba_hex.data() + i;
            require(std::from_chars(first, first + 2, value, 16).ptr == first + 2, "invalid_image");
            image.data.push_back(static_cast<char>(value));
        }
    }
    require(image.width && image.height && image.width <= 4096 && image.height <= 4096 &&
                image.width * image.height <= limit / 4, "invalid_dimensions");
    if (image.png)
        check_png(image.data);
    else
        require(image.data.size() == image.width * image.height * 4, "invalid_image");
    return image;
}

#if defined(KR_HAS_LLAMACPP) || defined(KR_HAS_ONNXRUNTIME)
std::filesystem::path pack_file(const std::string& path, const std::string& digest) {
    require(!path.empty() && digest.size() == 64 &&
                digest.find_first_not_of("0123456789abcdef") == std::string::npos,
            "missing_digest_or_path");
    const auto file = std::filesystem::path(std::u8string(path.begin(), path.end()));
    std::error_code ec;
    require(std::filesystem::is_regular_file(file, ec), "model_not_found");
    return file;
}
#endif

#ifdef KR_HAS_LLAMACPP
// Incremental SHA-256 from gpu_bga_escape.cpp. The one-shot digest in
// kr_worker_io copies the entire input, which can be several GiB for GGUF.
class Sha256 {
  public:
    void update(const void* data, std::size_t len) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < len; ++i) {
            buf_[buf_len_++] = bytes[i];
            if (buf_len_ == 64) {
                compress(buf_);
                total_bits_ += 512;
                buf_len_ = 0;
            }
        }
    }

    std::string hex() {
        total_bits_ += static_cast<std::uint64_t>(buf_len_) * 8u;
        buf_[buf_len_++] = 0x80u;
        if (buf_len_ > 56) {
            while (buf_len_ < 64)
                buf_[buf_len_++] = 0u;
            compress(buf_);
            buf_len_ = 0;
        }
        while (buf_len_ < 56)
            buf_[buf_len_++] = 0u;
        for (int i = 7; i >= 0; --i) {
            buf_[buf_len_++] = static_cast<std::uint8_t>((total_bits_ >> (8 * i)) & 0xFFu);
        }
        compress(buf_);

        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (std::uint32_t word : state_) {
            for (int shift = 28; shift >= 0; shift -= 4) {
                out.push_back(kHex[(word >> shift) & 0xFu]);
            }
        }
        return out;
    }

  private:
    static constexpr std::uint32_t rotr(std::uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

    void compress(const std::uint8_t block[64]) {
        static constexpr std::uint32_t kK[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
        };
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                   (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<std::uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + S1 + ch + kK[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::uint32_t state_[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    std::uint8_t buf_[64] = {};
    std::size_t buf_len_ = 0;
    std::uint64_t total_bits_ = 0;
};

struct Runtime {
    Runtime() { llama_backend_init(); }
    ~Runtime() { llama_backend_free(); }
};
std::string device_name(ggml_backend_dev_t dev) {
    std::string_view name = ggml_backend_dev_name(dev);
    if (name.starts_with("Metal") || name.starts_with("MTL")) return "metal";
    if (name.starts_with("CUDA")) return "cuda";
    if (name.starts_with("ROCm") || name.starts_with("HIP")) return "rocm";
    if (name.starts_with("Vulkan")) return "vulkan";
    if (name == "CPU") return "cpu";
    return {};
}
std::vector<std::string> devices() {
    static Runtime runtime;
    std::vector<std::string> names;
    for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        auto name = device_name(ggml_backend_dev_get(i));
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    return names;
}

moe::Hardware hardware_for(ggml_backend_dev_t gpu) {
    auto host = hardware();
    if (gpu) {
        std::size_t free = 0, total = 0;
        ggml_backend_dev_memory(gpu, &free, &total);
        host.vram_total_gb = total / 1e9;
        host.unified_memory = device_name(gpu) == "metal" ||
                              ggml_backend_dev_type(gpu) == GGML_BACKEND_DEVICE_TYPE_IGPU;
        host.vram_3d_reserve_gb = host.vram_total_gb * 0.2;
    }
    return host;
}

// Inspect only the verified snapshot. Omitted options keep the original load
// path. Sparse blocks need not be consecutive or start at layer zero.
struct ExpertPlacement {
    std::vector<std::string> patterns;
    std::vector<llama_model_tensor_buft_override> overrides;

    void prepare(std::FILE* file, const Request& r, ggml_backend_dev_t gpu, ModelPlan& plan) {
        std::unique_ptr<gguf_context, decltype(&gguf_free)> meta(
            gguf_init_from_file_ptr(file, {true, nullptr}), gguf_free);
        require(meta && std::fseek(file, 0, SEEK_SET) == 0, "model_metadata_failed");
        auto* g = meta.get();
        const auto arch = gguf_find_key(g, "general.architecture");
        require(arch >= 0 && gguf_get_kv_type(g, arch) == GGUF_TYPE_STRING, "model_metadata_failed");
        const auto prefix = std::string(gguf_get_val_str(g, arch)) + ".";
        auto field = [&](const char* key, std::uint32_t fallback = 0) {
            const auto i = gguf_find_key(g, (prefix + key).c_str());
            return i >= 0 && gguf_get_kv_type(g, i) == GGUF_TYPE_UINT32 ? gguf_get_val_u32(g, i) : fallback;
        };
        const auto layers = field("block_count"), heads = field("attention.head_count");
        const auto width = field("attention.key_length", heads ? field("embedding_length") / heads : 0);
        cache_size(plan, r, {layers, heads, field("attention.head_count_kv", heads), width});
        std::map<int, std::uint64_t> blocks;
        std::uint64_t shared = 0;
        double parameters = 0;
        for (std::int64_t i = 0; i < gguf_get_n_tensors(g); ++i) {
            std::string_view name = gguf_get_tensor_name(g, i);
            const auto bytes = gguf_get_tensor_size(g, i);
            const auto* ne = gguf_get_tensor_ne(g, i);
            parameters += static_cast<double>(ne[0]) * ne[1] * ne[2] * ne[3];
            if (name.starts_with("blk.") && name.find("_exps.") != name.npos) {
                int id = -1;
                const auto end = name.data() + name.size();
                auto parsed = std::from_chars(name.data() + 4, end, id);
                if (parsed.ec == std::errc{} && id >= 0 && std::string_view(parsed.ptr, end).starts_with(".ffn_")) {
                    blocks[id] += bytes;
                    continue;
                }
            }
            shared += bytes;
        }
        if (r.n_cpu_moe < 0 && !blocks.empty()) {
            const auto peak = std::max_element(blocks.begin(), blocks.end(),
                [](auto& a, auto& b) { return a.second < b.second; })->second;
            const auto experts = field("expert_count"), active = field("expert_used_count");
            require(experts && active && active <= experts && plan.kv_bytes, "moe_metadata_failed");
            const double total = parameters / 1e9;
            const double bits = 8.0 * (shared + peak * blocks.size()) / parameters;
            const moe::MoeModelSpec model{total, total * (static_cast<double>(active) / experts),
                static_cast<int>(layers), static_cast<int>(blocks.size()), static_cast<int>(experts),
                static_cast<int>(active), bits, shared, peak, plan.kv_bytes};
            const auto placement = moe::plan_moe_offload(model, hardware_for(gpu));
            require(placement.status == moe::Status::Ok, "moe_plan_unavailable");
            plan.n_cpu_moe = placement.n_cpu_moe;
        }
        require(static_cast<std::size_t>(plan.n_cpu_moe) <= blocks.size(), "invalid_moe_layer_count");
        if (!plan.n_cpu_moe) return;
        auto cpu = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU);
        require(cpu != nullptr, "cpu_unavailable");
        for (const auto& [id, bytes] : blocks) {
            if (patterns.size() == static_cast<std::size_t>(plan.n_cpu_moe)) break;
            patterns.push_back("^blk\\." + std::to_string(id) + "\\.ffn_.*_exps\\.");
            plan.cpu_expert_bytes += bytes;
        }
        for (const auto& pattern : patterns)
            overrides.push_back({pattern.c_str(), ggml_backend_dev_buffer_type(cpu)});
        overrides.push_back({nullptr, nullptr});
    }
};

using Weights = std::unique_ptr<llama_model, decltype(&llama_model_free)>;
// Keep the glibc attributes on fclose out of the template argument.
using File = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;
File verified_file(const std::string& path, const std::string& digest) {
    auto file = pack_file(path, digest);
    Sha256 sha;
    std::vector<char> buf(1 << 20);
#ifdef _WIN32
    // Hold a deny-write lease from the first byte through model load. The
    // AppContainer need only have read access to this single GGUF.
    File snapshot(_wfsopen(file.c_str(), L"rb", _SH_DENYWR), std::fclose);
    require(snapshot != nullptr, "model_not_found");
    while (auto n = std::fread(buf.data(), 1, buf.size(), snapshot.get()))
        sha.update(buf.data(), n);
    require(std::feof(snapshot.get()) && !std::ferror(snapshot.get()), "model_read_failed");
#else
    // Verify a private snapshot. The supplied path could be replaced or
    // edited while loading. Never reopen it or follow unverified split files.
    std::ifstream in(file, std::ios::binary);
    require(in.good(), "model_not_found");
    // Honour the host scratch volume even if tmpfile uses the system disk.
    auto temp = (fs::temp_directory_path() / "hr-model-XXXXXX").string();
    const int fd = mkstemp(temp.data());
    require(fd >= 0, "snapshot_failed");
    File snapshot(unlink(temp.c_str()) == 0 ? fdopen(fd, "w+b") : nullptr, std::fclose);
    if (!snapshot) close(fd);
    require(snapshot != nullptr, "snapshot_failed");
    while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount()) {
        auto count = static_cast<std::size_t>(in.gcount());
        require(std::fwrite(buf.data(), 1, count, snapshot.get()) == count, "snapshot_failed");
        sha.update(buf.data(), count);
    }
    require(in.eof() && !in.bad() && std::fflush(snapshot.get()) == 0, "snapshot_failed");
#endif
    require(sha.hex() == digest, "sha256_mismatch");
    auto* raw = snapshot.get();
    require(std::fseek(raw, 0, SEEK_SET) == 0, "snapshot_failed");
    return snapshot;
}

Weights load_weights(File snapshot, llama_model_params params) {
    auto* raw = snapshot.get();
#ifdef __linux__
    const auto fd_path = std::string("/proc/self/fd/") + std::to_string(fileno(raw));
    Weights weights(llama_model_load_from_file(fd_path.c_str(), params), llama_model_free);
#else
    Weights weights(llama_model_load_from_file_ptr(raw, params), llama_model_free);
#endif
    require(weights != nullptr, "model_load_failed");
    return weights;
}

using Context = std::unique_ptr<llama_context, decltype(&llama_free)>;
using Sampler = std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)>;
using Tokens = std::vector<llama_token>;

struct Decoder {
    Context ctx{nullptr, llama_free};
    std::unique_ptr<llama_batch_ext, decltype(&llama_batch_ext_free)> batch{nullptr, llama_batch_ext_free};

    void init(llama_model* model, llama_context_params cp) {
        ctx.reset(llama_init_from_model(model, cp));
        require(ctx && llama_get_memory(ctx.get()), "context_failed");
        batch.reset(llama_batch_ext_init(ctx.get()));
        require(batch != nullptr, "batch_failed");
    }

    bool trim(llama_seq_id seq, int keep) {
        auto memory = llama_get_memory(ctx.get());
        if (keep && (llama_memory_seq_pos_min(memory, seq) != 0 ||
                     llama_memory_seq_pos_max(memory, seq) < keep - 1)) return false;
        return llama_memory_seq_rm(memory, seq, keep ? keep : -1, -1);
    }

    void decode(llama_seq_id seq, const llama_token* input, int length, int pos, bool all = false) {
        llama_batch_ext_clear(batch.get());
        for (int i = 0; i < length; ++i) {
            auto idx = llama_batch_ext_add_token(batch.get(), seq, input[i]);
            llama_pos at = pos + i;
            require(idx >= 0 && llama_batch_ext_set_pos(batch.get(), idx, &at) &&
                        llama_batch_ext_set_output_logits(batch.get(), idx, all || i == length - 1),
                    "batch_failed");
        }
        require(llama_process(ctx.get(), LLAMA_PROCESS_TYPE_DECODE, batch.get()) == 0, "decode_failed");
    }
};

Sampler greedy_sampler(const llama_vocab* vocab, const std::string& grammar) {
    Sampler chain(llama_sampler_chain_init(llama_sampler_chain_default_params()), llama_sampler_free);
    require(chain != nullptr, "sampler_failed");
    if (!grammar.empty()) {
        auto* rule = llama_sampler_init_grammar(vocab, grammar.c_str(), "root");
        require(rule != nullptr, "invalid_grammar");
        llama_sampler_chain_add(chain.get(), rule);
    }
    auto* greedy = llama_sampler_init_greedy();
    require(greedy != nullptr, "sampler_failed");
    llama_sampler_chain_add(chain.get(), greedy);
    return chain;
}

struct TextOutput {
    const llama_vocab* vocab;
    Stream& stream;
    std::string pending;

    bool emit_token(llama_token token) {
        if (llama_vocab_is_eog(vocab, token)) return false;
        // A single Unicode scalar can span several byte-fallback tokens.
        char piece[8192];
        int n = llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, false);
        require(n >= 0, "token_too_large");
        pending.append(piece, static_cast<std::size_t>(n));
        require(pending.find('\0') == pending.npos, "invalid_token");
        try {
            stream.token(pending);
            pending.clear();
        } catch (const std::invalid_argument&) {
            require(pending.size() <= sizeof(piece) + 3, "invalid_token");
            ++stream.done.generated_tokens;
        }
        return true;
    }
};

struct Model {
    std::string backend;
    ggml_backend_dev_t selected[2]{};
    ModelPlan plan;
    ExpertPlacement placement;
    llama_context_params context_params{};
    Weights weights{nullptr, llama_model_free}, draft{nullptr, llama_model_free};
    Decoder target, proposer;
    std::vector<Prefix<Tokens>> slots;
    std::size_t next = 0;
    int context;

    explicit Model(const Request& r)
        : backend(r.backend), slots(static_cast<std::size_t>(r.kv_slots)), context(r.context_size) {
        auto names = devices();
        if (backend == "auto") {
            auto gpu = std::find_if(names.begin(), names.end(), [](auto& n) { return n != "cpu"; });
            backend = gpu == names.end() ? "cpu" : *gpu;
        }
        require(std::find(names.begin(), names.end(), backend) != names.end(), "backend_unavailable");
        auto params = llama_model_default_params();
        if (backend != "cpu") {
            for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
                auto dev = ggml_backend_dev_get(i);
                if (device_name(dev) == backend) {
                    selected[0] = dev;
                    break;
                }
            }
        }
        require(backend == "cpu" || selected[0], "backend_unavailable");
        params.devices = selected;
        params.n_gpu_layers = selected[0] ? 999 : 0;
        plan = requested_plan(r);
        auto file = verified_file(r.pack_path, r.sha256);
        if (r.n_cpu_moe != 0) placement.prepare(file.get(), r, selected[0], plan);
        if (!placement.overrides.empty()) params.tensor_buft_overrides = placement.overrides.data();
        weights = load_weights(std::move(file), params);
        params.tensor_buft_overrides = nullptr;
        if (!r.draft_model_path.empty()) draft = load_weights(verified_file(r.draft_model_path, r.draft_sha256), params);
        const auto heads = static_cast<std::uint32_t>(llama_model_n_head(weights.get()));
        if (heads && !plan.kv_bytes) {
            cache_size(plan, r, {static_cast<std::uint32_t>(llama_model_n_layer(weights.get())), heads,
                       static_cast<std::uint32_t>(llama_model_n_head_kv(weights.get())),
                       static_cast<std::uint32_t>(llama_model_n_embd(weights.get())) / heads});
        }
        auto cp = llama_context_default_params();
        cp.n_ctx = static_cast<std::uint32_t>(context * r.kv_slots);
        cp.n_seq_max = static_cast<std::uint32_t>(r.kv_slots);
        cp.offload_kqv = selected[0] != nullptr;
        cp.swa_full = true;
        cp.type_k = cp.type_v = r.kv_type == "q8_0" ? GGML_TYPE_Q8_0 :
                                r.kv_type == "q4_0" ? GGML_TYPE_Q4_0 : GGML_TYPE_F16;
        if (plan.flash_attn_mode != "auto")
            cp.flash_attn_type = plan.flash_attn_mode == "on" ? LLAMA_FLASH_ATTN_TYPE_ENABLED :
                                                               LLAMA_FLASH_ATTN_TYPE_DISABLED;
        cp.n_threads = cp.n_threads_batch = 1;
        if (draft) {
            auto* a = llama_model_get_vocab(weights.get());
            auto* b = llama_model_get_vocab(draft.get());
            require(llama_vocab_n_tokens(a) == llama_vocab_n_tokens(b) &&
                        llama_vocab_type(a) == llama_vocab_type(b) && llama_vocab_bos(a) == llama_vocab_bos(b),
                    "incompatible_draft");
            for (llama_token i = 0; i < llama_vocab_n_tokens(a); ++i) {
                require(llama_vocab_is_eog(a, i) == llama_vocab_is_eog(b, i) &&
                            llama_vocab_get_attr(a, i) == llama_vocab_get_attr(b, i) &&
                            std::string_view(llama_vocab_get_text(a, i)) == llama_vocab_get_text(b, i),
                        "incompatible_draft");
            }
            for (auto* model : {weights.get(), draft.get()})
                require(!llama_model_is_recurrent(model) && !llama_model_is_hybrid(model), "rollback_unavailable");
        }
        context_params = cp;
        init_contexts();
    }

    void init_contexts() {
        auto cp = context_params;
        if (draft) proposer.init(draft.get(), cp);
        // Keep the target's physical math shape invariant across proposal lengths.
        // Multi-row kernels can round close logits differently from greedy decode.
        if (chat_user) {
            require(!draft && cp.n_seq_max == 1, "incompatible_draft");
            cp.n_batch = cp.n_ubatch = 512;
        } else {
            cp.n_ubatch = 1;
        }
        target.init(weights.get(), cp);
    }

    std::size_t target_size = 0;

    std::size_t prefix_bytes() const {
        return target.ctx ? llama_state_seq_get_size(target.ctx.get(), 0) +
                            (draft ? llama_state_seq_get_size(proposer.ctx.get(), 0) : 0) : 0;
    }

    kv::Snapshot save_prefix() {
        auto& slot = slots.front();
        const int keep = static_cast<int>(slot.warm);
        slot.tokens.resize(slot.warm);
        if (!target.trim(0, keep) || (draft && !proposer.trim(0, keep))) return {};
        target_size = llama_state_seq_get_size(target.ctx.get(), 0);
        const auto extra = draft ? llama_state_seq_get_size(proposer.ctx.get(), 0) : 0;
        if (!target_size || (draft && !extra) || extra > SIZE_MAX - target_size) return {};
        kv::Snapshot bytes(target_size + extra);
        auto* data = reinterpret_cast<std::uint8_t*>(bytes.data());
        if (llama_state_seq_get_data(target.ctx.get(), data, target_size, 0) != target_size ||
            (draft && llama_state_seq_get_data(proposer.ctx.get(), data + target_size, extra, 0) != extra))
            return {};
        return bytes;
    }

    void free_contexts() {
        target.batch.reset();
        target.ctx.reset();
        proposer.batch.reset();
        proposer.ctx.reset();
        // Other sequences share the allocation. Never claim a hit after free.
        for (std::size_t i = 1; i < slots.size(); ++i) slots[i] = {};
        next = 0;
    }

    bool restore_prefix(std::span<const char> bytes) {
        if (!target_size || bytes.size() < target_size) return false;
        init_contexts();
        const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
        const auto extra = bytes.size() - target_size;
        return llama_state_seq_set_data(target.ctx.get(), data, target_size, 0) == target_size &&
               (!draft || (extra && llama_state_seq_set_data(proposer.ctx.get(), data + target_size, extra, 0) == extra));
    }

    void clear(std::size_t index) {
        slots[index] = {};
        auto seq = static_cast<llama_seq_id>(index);
        require(target.trim(seq, 0) && (!draft || proposer.trim(seq, 0)), "kv_reset_failed");
    }

    void run(const Request& r, Stream& stream) {
        const auto* vocab = llama_model_get_vocab(weights.get());
        bool warming = r.op == Operation::prewarm_board;
        auto index = warming ? 0 : select_slot(slots, next, r.board_sha256);
        auto seq = static_cast<llama_seq_id>(index);
        auto& slot = slots[index];
        auto warm = slot.board == r.board_sha256 ? slot.warm : 0;
        const auto& text = warming ? r.prefix_text : r.prompt;
        require(!text.empty(), "missing_input");
        Tokens prompt(static_cast<std::size_t>(context));
        int size = 0;
        auto append = [&](std::string_view part, bool special) {
            int n = llama_tokenize(vocab, part.data(), static_cast<int>(part.size()),
                                   prompt.data() + size, context - size, !warm && !size, special);
            require(n > 0 && n <= context - size, "context_exceeded");
            size += n;
        };
        if (chat_user) {
            if (r.prefix_reuse) require(warm != 0, "prefix_not_warmed");
            chat_parts(text, warming, warm != 0, append);
        } else {
            append(text, false);
        }
        require(size > 0 && size + static_cast<int>(warm) <= context - (warming ? 1 : r.max_tokens),
                "context_exceeded");
        prompt.resize(static_cast<std::size_t>(size));
        prompt.insert(prompt.begin(), slot.tokens.begin(), slot.tokens.begin() + static_cast<int>(warm));
        auto sampler = greedy_sampler(vocab, r.grammar);
        // Never retain any untrusted question as part of a chat prefix.
        int reused = chat_user ? static_cast<int>(warm) : warming ? 0 : slot.reusable(r.board_sha256, prompt);
        slot = {};
        if (!target.trim(seq, reused) || (draft && !proposer.trim(seq, reused))) {
            clear(index);
            reused = 0;
        }
        stream.done.reused_tokens = reused;
        stream.done.prewarmed = warm && reused >= static_cast<int>(warm);
        // Raw mode keeps the last token pending for speculation. Chat samples
        // the final prefill row directly to preserve one-shot scoring parity.
        int pos = static_cast<int>(prompt.size()) - (warming || chat_user ? 0 : 1);
        for (int i = reused; i < pos;) {
            if (stream.cancel) return;
            int n = std::min({pos - i, chat_user ? 512 : 128, static_cast<int>(llama_n_batch(target.ctx.get()))});
            target.decode(seq, prompt.data() + i, n, i);
            if (draft) proposer.decode(seq, prompt.data() + i, n, i);
            i += n;
        }
        if (warming) {
            slot = {r.board_sha256, std::move(prompt), static_cast<std::size_t>(pos)};
            stream.done.prewarmed = true;
            return;
        }

        llama_token pending = prompt.back();
        if (chat_user) prompt.resize(warm);
        slot = {r.board_sha256, std::move(prompt), warm};
        TextOutput output{vocab, stream, {}};
        auto& done = stream.done;
        done.speculative_enabled = draft && r.speculative_k > 0;
        Sampler guess(done.speculative_enabled ? llama_sampler_init_greedy() : nullptr, llama_sampler_free);
        require(!done.speculative_enabled || guess, "sampler_failed");
        while (done.generated_tokens < r.max_tokens && !stream.cancel) {
            Tokens inputs{pending}, proposals;
            if (guess) {
                int k = std::min(r.speculative_k, r.max_tokens - done.generated_tokens);
                for (int i = 0; i < k; ++i) {
                    if (stream.cancel) return;
                    proposer.decode(seq, &inputs.back(), 1, pos + i);
                    auto token = llama_sampler_sample(guess.get(), proposer.ctx.get(), -1);
                    proposals.push_back(token);
                    if (llama_vocab_is_eog(vocab, token)) break;
                    if (i + 1 < k) inputs.push_back(token);
                }
            }
            const bool prefilled = chat_user && done.generated_tokens == 0;
            if (!prefilled)
                target.decode(seq, inputs.data(), static_cast<int>(inputs.size()), pos, true);
            int before = done.generated_tokens;
            bool more = verify(stream, proposals, [&](std::size_t i) {
                return llama_sampler_sample(sampler.get(), target.ctx.get(), prefilled ? -1 : static_cast<int>(i));
            }, [&](llama_token actual) {
                pending = actual;
                return output.emit_token(actual);
            });
            int used = done.generated_tokens - before;
            if (!prefilled) pos += used;
            // Keep the inputs that produced committed outputs. The correction
            // itself is pending in both contexts for the next round.
            if (guess && used < static_cast<int>(inputs.size()))
                require(target.trim(seq, pos) && proposer.trim(seq, pos), "rollback_failed");
            if (!more) break;
        }
        require(output.pending.empty() || stream.cancel, "invalid_token");
    }
#ifdef KR_HAS_LLAMACPP_MTMD
    std::unique_ptr<mtmd_context, decltype(&mtmd_free)> projector{nullptr, mtmd_free};

    void load_vision(const Request& r) {
        projector.reset();
        local_file(r.mmproj_path);
        auto snapshot = verified_file(r.mmproj_path, r.expected_sha256);
#ifdef _WIN32
        // verified_file holds the deny-write lease through initialization.
        auto path = r.mmproj_path;
#elif defined(__APPLE__)
        auto path = "/dev/fd/" + std::to_string(fileno(snapshot.get()));
#else
        auto path = "/proc/self/fd/" + std::to_string(fileno(snapshot.get()));
#endif
        auto params = mtmd_context_params_default();
        params.use_gpu = selected[0] != nullptr;
        params.device = selected[0];
        params.n_threads = 1;
        params.image_max_tokens = context;
        decltype(projector) loaded(mtmd_init_from_file(path.c_str(), weights.get(), params), mtmd_free);
        require(loaded && mtmd_support_vision(loaded.get()), "vision_unavailable");
        projector = std::move(loaded);
    }

    void vision(const Request& r, Stream& stream) {
        require(projector != nullptr, "vision_unavailable");
        auto image = read_image(r);
        std::unique_ptr<mtmd_bitmap, decltype(&mtmd_bitmap_free)> bitmap{nullptr, mtmd_bitmap_free};
        auto* bytes = reinterpret_cast<const unsigned char*>(image.data.data());
        if (image.png) {
            auto result = mtmd_helper_bitmap_init_from_buf(projector.get(), bytes, image.data.size(), false,
                                                           mtmd_helper_init_opt_default());
            bitmap.reset(result.bitmap);
        } else {
            std::vector<unsigned char> rgb;
            rgb.reserve(image.data.size() / 4 * 3);
            for (std::size_t i = 0; i < image.data.size(); i += 4)
                rgb.insert(rgb.end(), bytes + i, bytes + i + 3);
            bitmap.reset(mtmd_bitmap_init(image.width, image.height, rgb.data()));
        }
        require(bitmap && mtmd_bitmap_get_nx(bitmap.get()) == image.width &&
                    mtmd_bitmap_get_ny(bitmap.get()) == image.height, "invalid_image");
        std::string text = "\nBoard " + r.board_sha256 + "\nROI (mm)";
        for (float bound : r.roi_bounds_mm) text += " " + std::to_string(bound);
        text += "\n" + r.geometry_context + "\n" + r.prompt;
        mtmd_input_text question{text.data(), text.size(), false, false};
        mtmd_input_part media{nullptr, bitmap.get()}, query{&question, nullptr};
        const mtmd_input_part* parts[] = {&media, &query};
        std::unique_ptr<mtmd_input_chunks, decltype(&mtmd_input_chunks_free)> chunks(
            mtmd_input_chunks_init(), mtmd_input_chunks_free);
        require(chunks && !mtmd_tokenize_from_parts(projector.get(), chunks.get(), parts, 2, true),
                "vision_tokenize_failed");
        require(r.max_tokens < context &&
                    mtmd_helper_get_n_tokens(chunks.get()) <= static_cast<std::size_t>(context - r.max_tokens),
                "context_exceeded");
        if (stream.cancel) return;
        // Embeddings never enter a text slot, including on decode failure.
        Decoder decoder;
        auto cp = llama_context_default_params();
        cp.n_ctx = static_cast<std::uint32_t>(context);
        cp.offload_kqv = selected[0] != nullptr;
        cp.n_threads = cp.n_threads_batch = 1;
        decoder.init(weights.get(), cp);
        auto* vocab = llama_model_get_vocab(weights.get());
        auto sampler = greedy_sampler(vocab, r.grammar);
        llama_pos pos = 0;
        require(!mtmd_helper_eval_chunks(projector.get(), decoder.ctx.get(), chunks.get(), 0, 0,
                                         static_cast<int>(llama_n_batch(decoder.ctx.get())), true, &pos),
                "vision_decode_failed");
        TextOutput output{vocab, stream, {}};
        for (int i = 0; i < r.max_tokens && !stream.cancel; ++i) {
            auto token = llama_sampler_sample(sampler.get(), decoder.ctx.get(), -1);
            if (!output.emit_token(token)) break;
            if (i + 1 < r.max_tokens) decoder.decode(0, &token, 1, pos++);
        }
        require(output.pending.empty() || stream.cancel, "invalid_token");
    }
#endif
};
#endif

#ifdef _WIN32
// Ask Configuration Manager for *present ComputeAccelerators* only. A display
// adapter, a package on disk or a DirectML provider alone proves nothing.
bool xdna2_present() {
    static const auto dll = LoadLibraryExW(L"cfgmgr32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return false;
    auto size = reinterpret_cast<decltype(&CM_Get_Device_ID_List_SizeA)>(
        GetProcAddress(dll, "CM_Get_Device_ID_List_SizeA"));
    auto list = reinterpret_cast<decltype(&CM_Get_Device_ID_ListA)>(GetProcAddress(dll, "CM_Get_Device_ID_ListA"));
    constexpr auto accelerators = "{f01a9d53-3ff6-48d2-9f97-c8a7004be10c}";
    constexpr auto flags = CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT;
    ULONG n = 0;
    if (!size || !list || size(&n, accelerators, flags) != CR_SUCCESS || !n || n > max_line) return false;
    std::vector<char> ids(n + 1);
    if (list(accelerators, ids.data(), n, flags) != CR_SUCCESS) return false;
    for (const char* id = ids.data(); *id; id += std::strlen(id) + 1)
        if (is_xdna2(id)) return true;
    return false;
}
#endif

NpuInfo probe_npu(bool sandbox, bool strict_fp32) {
#ifdef _WIN32
    auto info = npu_policy(xdna2_present(), strict_fp32);
    if (!info.detected || strict_fp32) return info;
    if (!sandbox) {
        info.fallback_reason = "sandbox_unavailable";
        return info;
    }
#if defined(KR_HAS_ONNXRUNTIME) && ORT_API_VERSION >= 22
    try {
        const auto dll = discover_vitisai(LR"(C:\Program Files\WindowsApps)", vitisai_override());
        if (dll.empty()) {
            info.fallback_reason = "vitisai_ep_not_found";
            return info;
        }
        auto root = local_app_data();
        if (!root.is_absolute() || root.native().find(L' ') != std::wstring::npos)
            root = LR"(C:\ProgramData)";
        auto staged = stage_vitisai(dll, root / "HyperRoute" / "vitisai_ep").u8string();
        info.staged_path.assign(staged.begin(), staged.end());
    } catch (const std::exception&) {
        info.fallback_reason = "vitisai_staging_failed";
    }
#else
    info.fallback_reason = "ort_plugin_api_unavailable";
#endif
    return info;
#else
    (void)sandbox;
    return npu_policy(false, strict_fp32);
#endif
}

#ifdef KR_HAS_ONNXRUNTIME
// One [1,N] float input (legacy) or named multi-input float tensors, and one
// float output tensor (scalar or vector logits). Keep every runtime allocation
// owned even when a later operation rejects the model schema.
template <class T> struct OrtOwner {
    void(ORT_API_CALL* release)(T*) = nullptr;
    T* ptr = nullptr;
    explicit OrtOwner(void(ORT_API_CALL* rel)(T*)) noexcept : release(rel) {}
    OrtOwner(const OrtOwner&) = delete;
    OrtOwner& operator=(const OrtOwner&) = delete;
    OrtOwner(OrtOwner&& other) noexcept
        : release(other.release), ptr(std::exchange(other.ptr, nullptr)) {}
    OrtOwner& operator=(OrtOwner&& other) noexcept {
        if (this != &other) {
            if (ptr && release) release(ptr);
            release = other.release;
            ptr = std::exchange(other.ptr, nullptr);
        }
        return *this;
    }
    ~OrtOwner() {
        if (ptr && release) release(ptr);
    }
};
#if defined(_WIN32) && ORT_API_VERSION >= 22
void bind_npu(const OrtApi* api, OrtEnv* env, OrtSessionOptions* options, NpuInfo& info) {
    if (info.staged_path.empty() || !info.fallback_reason.empty()) return;
    constexpr auto provider = "VitisAIExecutionProvider";
    auto failed = [&](OrtStatus* status, const char* reason) {
        if (!status) return false;
        api->ReleaseStatus(status);
        info.fallback_reason = reason;
        return true;
    };
    auto path = fs::path(std::u8string(info.staged_path.begin(), info.staged_path.end()));
    if (failed(api->RegisterExecutionProviderLibrary(env, provider, path.c_str()), "vitisai_registration_failed"))
        return;
    const OrtEpDevice* const* devices = nullptr;
    std::size_t count = 0;
    if (failed(api->GetEpDevices(env, &devices, &count), "ort_device_enumeration_failed")) return;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* name = api->EpDevice_EpName(devices[i]);
        auto* hardware = api->EpDevice_Device(devices[i]);
        if (!name || std::string_view(name) != provider || !hardware ||
            api->HardwareDevice_Type(hardware) != OrtHardwareDeviceType_NPU) continue;
        if (options && failed(api->SessionOptionsAppendExecutionProvider_V2(options, env, devices + i, 1,
                                                                           nullptr, nullptr, 0),
                              "vitisai_session_failed")) return;
        info.ep = provider;
        return;
    }
    info.fallback_reason = "vitisai_npu_unavailable";
}

void check_registration(NpuInfo& info) {
    if (info.staged_path.empty()) return;
    auto* api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (!api) {
        info.fallback_reason = "ort_plugin_api_unavailable";
        return;
    }
    OrtOwner<OrtEnv> env{api->ReleaseEnv};
    if (auto* status = api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "worker", &env.ptr)) {
        api->ReleaseStatus(status);
        info.fallback_reason = "ort_environment_failed";
        return;
    }
    bind_npu(api, env.ptr, nullptr, info);
}
#endif

std::vector<float> score(const Request& r, NpuInfo& info) {
    const bool multi = !r.tensors.empty();
    require(multi ? r.features.empty() : !r.features.empty(), "missing_input");
    std::ifstream file(pack_file(r.pack_path, r.sha256), std::ios::binary);
    file.seekg(0, std::ios::end);
    auto size = static_cast<std::streamoff>(file.tellg());
    require(size > 0 && size <= 256 * 1024 * 1024, "invalid_model_size");
    std::string data(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    require(file.read(data.data(), size) && kr::input_sha256(data) == r.sha256, "sha256_mismatch");
    auto* api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    require(api != nullptr, "backend_unavailable");
    auto call = [&](OrtStatus* status) {
        if (status) {
            api->ReleaseStatus(status);
            throw Failure{"onnx_failed"};
        }
    };
    OrtOwner<OrtEnv> env{api->ReleaseEnv};
    OrtOwner<OrtSessionOptions> options{api->ReleaseSessionOptions};
    OrtOwner<OrtSession> session{api->ReleaseSession};
    call(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "worker", &env.ptr));
    call(api->CreateSessionOptions(&options.ptr));
    call(api->SetIntraOpNumThreads(options.ptr, 1));
    call(api->SetInterOpNumThreads(options.ptr, 1));
    call(api->SetDeterministicCompute(options.ptr, true));
    // Legacy FP32 models stay on CPU. Only the trusted host can attest
    // that the digest names the validated INT8 QDQ graph.
    if (!r.int8_qdq && !r.strict_fp32) {
        info.precision_mode = "FP32_CPU";
        info.fallback_reason = "int8_qdq_model_required";
    }
#if defined(_WIN32) && ORT_API_VERSION >= 22
    bind_npu(api, env.ptr, options.ptr, info);
#endif
    call(api->CreateSessionFromArray(env.ptr, data.data(), data.size(), options.ptr, &session.ptr));
    std::size_t inputs = 0, outputs = 0;
    call(api->SessionGetInputCount(session.ptr, &inputs));
    call(api->SessionGetOutputCount(session.ptr, &outputs));
    require(outputs == 1 && inputs == (multi ? r.tensors.size() : std::size_t{1}), "invalid_tensor_schema");
    OrtAllocator* allocator = nullptr;
    call(api->GetAllocatorWithDefaultOptions(&allocator));
    auto free_name = [&](char* name) { allocator->Free(allocator, name); };
    using OwnedName = std::unique_ptr<char, decltype(free_name)>;
    char* raw_out = nullptr;
    call(api->SessionGetOutputName(session.ptr, 0, allocator, &raw_out));
    OwnedName output_name(raw_out, free_name);
    OrtOwner<OrtMemoryInfo> memory{api->ReleaseMemoryInfo};
    OrtOwner<OrtValue> output{api->ReleaseValue};
    call(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory.ptr));

    std::vector<OwnedName> owned_names;
    std::vector<const char*> input_names;
    std::vector<std::vector<float>> buffers;
    std::vector<std::vector<std::int64_t>> shapes;
    std::vector<OrtOwner<OrtValue>> input_values;
    std::vector<const OrtValue*> input_ptrs;
    owned_names.reserve(inputs);
    input_names.reserve(inputs);
    buffers.reserve(inputs);
    shapes.reserve(inputs);
    input_values.reserve(inputs);
    input_ptrs.reserve(inputs);

    if (multi) {
        std::map<std::string, const NamedTensor*> by_name;
        for (const auto& t : r.tensors) {
            require(by_name.emplace(t.name, &t).second, "invalid_tensor_schema");
        }
        for (std::size_t i = 0; i < inputs; ++i) {
            char* raw_in = nullptr;
            call(api->SessionGetInputName(session.ptr, i, allocator, &raw_in));
            owned_names.emplace_back(raw_in, free_name);
            auto it = by_name.find(owned_names.back().get());
            require(it != by_name.end(), "invalid_tensor_schema");
            buffers.push_back(it->second->data);
            shapes.push_back(it->second->shape);
            OrtOwner<OrtValue> val{api->ReleaseValue};
            call(api->CreateTensorWithDataAsOrtValue(
                memory.ptr, buffers.back().data(), buffers.back().size() * sizeof(float),
                shapes.back().data(), shapes.back().size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &val.ptr));
            input_names.push_back(owned_names.back().get());
            input_ptrs.push_back(val.ptr);
            input_values.push_back(std::move(val));
        }
    } else {
        char* raw_in = nullptr;
        call(api->SessionGetInputName(session.ptr, 0, allocator, &raw_in));
        owned_names.emplace_back(raw_in, free_name);
        buffers.push_back(r.features);
        shapes.push_back({1, static_cast<std::int64_t>(buffers.back().size())});
        OrtOwner<OrtValue> val{api->ReleaseValue};
        call(api->CreateTensorWithDataAsOrtValue(
            memory.ptr, buffers.back().data(), buffers.back().size() * sizeof(float),
            shapes.back().data(), shapes.back().size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &val.ptr));
        input_names.push_back(owned_names.back().get());
        input_ptrs.push_back(val.ptr);
        input_values.push_back(std::move(val));
    }

    const char* y = output_name.get();
    call(api->Run(session.ptr, nullptr, input_names.data(), input_ptrs.data(), inputs, &y, 1, &output.ptr));
    OrtOwner<OrtTensorTypeAndShapeInfo> shape_info{api->ReleaseTensorTypeAndShapeInfo};
    call(api->GetTensorTypeAndShape(output.ptr, &shape_info.ptr));
    ONNXTensorElementDataType type{};
    std::size_t count = 0;
    call(api->GetTensorElementType(shape_info.ptr, &type));
    call(api->GetTensorShapeElementCount(shape_info.ptr, &count));
    require(type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT &&
                (multi ? (count >= 1 && count <= 65536) : count == 1),
            "invalid_tensor_schema");
    void* values = nullptr;
    call(api->GetTensorMutableData(output.ptr, &values));
    const auto* floats = static_cast<const float*>(values);
    std::vector<float> result(floats, floats + count);
    for (float v : result) require(std::isfinite(v), "nonfinite_score");
    return result;
}
#endif

struct Engine {
    bool fixture;
    bool sandbox;
    Fixture fake;
#ifdef KR_HAS_LLAMACPP
    std::unique_ptr<Model> model;
#endif
    ModelPlan plan;
    std::string digest = kr::input_sha256("fixture");
    std::unique_ptr<IdlePrefix> idle;

    void resume(const Request& r) {
        const bool explicit_restore = r.op == Operation::restore_kv;
        if (explicit_restore) require(idle != nullptr, "kv_not_evicted");
        if (idle) {
            auto saved = std::move(idle);
            const bool matching = r.board_sha256 == saved->key.board_sha256;
            if (matching && (explicit_restore || r.op == Operation::infer_stream)) {
                saved->restore();
                if (fixture) fake.slots.front().board = r.board_sha256;
                return;
            }
#ifdef KR_HAS_LLAMACPP
            if (model) model->slots.front() = {};
#endif
            if (explicit_restore) throw Failure{"stale_board"};
        }
#ifdef KR_HAS_LLAMACPP
        if (model && (!model->target.ctx || !model->target.batch)) {
            model->slots.front() = {};
            try {
                model->init_contexts();
            } catch (...) {
                model->free_contexts();
                throw;
            }
        }
#endif
    }

    void evict(const Request& r, Response& out) {
        require(!idle, "kv_already_evicted");
        auto saved = std::make_unique<IdlePrefix>();
        if (fixture) saved->save(fake, r, digest, plan);
#ifdef KR_HAS_LLAMACPP
        else if (model) saved->save(*model, r, digest, plan);
#endif
        else throw Failure{"model_not_loaded"};
        idle = std::move(saved);
        idle->describe(out);
    }

    void describe(Response& out) const {
        auto host = hardware();
#ifdef KR_HAS_LLAMACPP
        for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
            auto device = ggml_backend_dev_get(i);
            auto name = device_name(device);
            if (!name.empty() && name != "cpu") {
                host = hardware_for(device);
                break;
            }
        }
#endif
        constexpr std::array tiers{"MicroOnnx", "Fast4B", "Pro8B", "ProMoe30B_A3B"};
        out.recommended_tier = tiers.at(static_cast<std::size_t>(moe::recommend_4tier_pack(host).primary));
        out.kv_quant_supported = out.moe_offload_supported = out.llamacpp;
        out.plan = plan;
        if (idle) idle->describe(out);
    }

    Engine(bool testing, bool enforced) : fixture(testing), sandbox(enforced) {}

    Response handle(const Request& r) {
        require(fixture || r.kv_type != "q4_0", "unsafe_cache_precision");
        auto out = reply(r, Event::capabilities);
        out.chat_user = chat_user;
        out.sandbox_enforced = sandbox;
        out.fixture = fixture;
        out.locality = sandbox ? "100% LOCAL · ZERO NETWORK" : "sandbox_unavailable";
        if (r.op == Operation::probe_capabilities) {
#ifdef KR_HAS_LLAMACPP
            out.llamacpp = true;
#ifdef KR_HAS_LLAMACPP_MTMD
            out.mtmd = true;
#endif
            out.devices = devices();
            for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
                auto gpu = ggml_backend_dev_get(i);
                if (device_name(gpu) == "vulkan" || device_name(gpu) == "metal") {
                    memory_reading(out, gpu);
                    break;
                }
            }
#endif
#ifdef KR_HAS_ONNXRUNTIME
            out.onnxruntime = true;
            if (!out.llamacpp) out.devices.emplace_back("cpu");
#endif
            describe(out);
            out.npu = probe_npu(sandbox && !fixture, r.strict_fp32);
#if defined(_WIN32) && defined(KR_HAS_ONNXRUNTIME) && ORT_API_VERSION >= 22
            check_registration(out.npu);
#endif
        } else if (r.op == Operation::evict_kv || r.op == Operation::restore_kv) {
            out.event = Event::done;
            if (r.op == Operation::evict_kv) evict(r, out);
            else {
                resume(r);
                out.kv_residency = "resident";
                out.prewarmed = true;
            }
        } else if (r.op == Operation::self_test) {
            out.event = Event::self_test;
            self_test(out, fixture);
#ifdef KR_HAS_LLAMACPP
            out.model_loaded = model != nullptr;
            if (out.runtime_ok && out.model_loaded && sandbox && chat_user) {
                // Independent greedy generations. Never force either answer via grammar.
                auto probe = [&](std::string_view pin, std::string_view expected) {
                    Request q;
                    q.id = "readiness";
                    q.op = Operation::infer_stream;
                    q.board_sha256 = kr::input_sha256("U8.2=VREF7");
                    q.max_tokens = 32;
                    q.prompt = "Only fact: U8 pin 2 is on VREF7. Which net is U8 pin " +
                               std::string(pin) + " on? Reply only with JSON {\"net\":\"name\"} "
                               "or {\"net\":null} if the fact is absent.";
                    const std::atomic<bool> never_cancel{false};
                    std::string generated;
                    Stream capture{reply(q, Event::done), never_cancel, &generated};
                    run(q, capture);
                    return probe_answer(generated, expected);
                };
                out.grounded_json = probe("2", "VREF7");
                out.missing_input_refused = probe("3", "");
            }
#endif
        } else if (r.op == Operation::load_model) {
            out.event = Event::loaded;
            require(!chat_user || (r.kv_slots == 1 && r.draft_model_path.empty()), "incompatible_draft");
            if (fixture && r.pack_path == "fixture") {
                require(r.draft_model_path.empty() || r.draft_model_path == "fixture" ||
                        r.draft_model_path == "fixture-partial" || r.draft_model_path == "fixture-zero",
                        "incompatible_draft");
                idle.reset();
                plan = requested_plan(r);
                cache_size(plan, r, {4, 4, 2, 64});
                fake = Fixture{};
                fake.draft = r.draft_model_path;
                fake.slots.resize(static_cast<std::size_t>(r.kv_slots));
                fake.context = r.context_size;
                out.backend = "fixture";
            } else {
#ifdef KR_HAS_LLAMACPP
                require(sandbox && !fixture, "backend_unavailable");
                auto loaded = std::make_unique<Model>(r);
                out.backend = loaded->backend;
                idle.reset();
                digest = r.sha256;
                plan = loaded->plan;
                model = std::move(loaded);
#else
                throw Failure{"backend_unavailable"};
#endif
            }
        } else if (r.op == Operation::load_vision) {
            out.event = Event::loaded;
            if (fixture) {
                fake.vision = false;
                auto data = bounded_file(r.mmproj_path, 1024 * 1024);
                require(kr::input_sha256(data) == r.expected_sha256, "sha256_mismatch");
                fake.vision = true;
                out.backend = "fixture";
            } else {
#if defined(KR_HAS_LLAMACPP) && defined(KR_HAS_LLAMACPP_MTMD)
                require(sandbox && model, "vision_unavailable");
                model->load_vision(r);
                out.backend = model->backend;
#else
                throw Failure{"vision_unavailable"};
#endif
            }
        } else if (r.op == Operation::onnx_score) {
#ifdef KR_HAS_ONNXRUNTIME
            require(sandbox && !fixture, "backend_unavailable");
            out.event = Event::score;
            out.npu = probe_npu(sandbox && r.int8_qdq, r.strict_fp32);
            auto run_score = [&]() {
                auto values = score(r, out.npu);
                out.score = values.front();
                if (values.size() > 1 || !r.tensors.empty()) out.scores = std::move(values);
            };
            try {
                run_score();
            } catch (const Failure& failure) {
                if (out.npu.ep.empty() || std::string_view(failure.code) != "onnx_failed") throw;
                out.npu.ep.clear();
                out.npu.fallback_reason = "vitisai_execution_failed";
                run_score();
            }
#else
            throw Failure{"backend_unavailable"};
#endif
        }
        out.plan = plan;
        return out;
    }
    void invalidate(const Request& r) {
        const bool replace = r.op == Operation::prewarm_board;
        auto stale = [&](const auto& slot, std::size_t i) {
            if (chat_user && !r.prefix_reuse) return true;
            return replace ? (i == 0 || slot.board == r.board_sha256)
                           : (slot.warm && slot.board != r.board_sha256);
        };
        if (fixture) {
            for (std::size_t i = 0; i < fake.slots.size(); ++i)
                if (stale(fake.slots[i], i)) fake.slots[i] = {};
        }
#ifdef KR_HAS_LLAMACPP
        else if (model) {
            for (std::size_t i = 0; i < model->slots.size(); ++i)
                if (model->target.ctx && stale(model->slots[i], i)) model->clear(i);
        }
#endif
    }

    void engineering(const Request& r, Stream& stream) {
        require(sandbox, "sandbox_unavailable");
        std::size_t step = 0;
        auto answer = kr::ai::run_engineering(r, [&](std::string_view prompt, std::string_view grammar) {
            if (stream.cancel) return std::string{};
            if (!r.replay.empty()) return r.replay.at(step++);
            if (fixture) throw Failure{"replay_required"};
            Request turn;
            turn.id = r.id;
            turn.op = Operation::infer_stream;
            turn.board_sha256 = r.board_sha256;
            turn.prompt = prompt;
            turn.grammar = grammar;
            turn.speculative_k = 0;
            // Keep all generated bytes private until the loop verifies the final frame.
            std::string generated;
            Stream capture{reply(turn, Event::done), stream.cancel, &generated};
            run(turn, capture);
            stream.done.generated_tokens += capture.done.generated_tokens;
            return generated;
        });
        if (stream.cancel) return;
        require(answer.abstained || step == r.replay.size(), "extra_replay_frames");
        auto report = answer.json();
        require(report.size() <= max_line / 3, "answer_too_large");
        stream.done.engineering_answer = std::move(report);
        stream.done.snapshot_sha256 = r.board_sha256;
    }

    void run(const Request& r, Stream& stream) {
        if (r.op == Operation::engineering) return engineering(r, stream);
        require(!r.prefix_reuse || chat_user, "unsupported_prefix");
        resume(r);
        invalidate(r);
        if (r.op != Operation::prewarm_board) validate_prompt(r);
        if (r.op == Operation::infer_vision) {
            if (fixture && fake.vision) {
                auto image = read_image(r);
                // Test mode only validates raw pixels. It cannot describe them.
                require(!image.png, "vision_unavailable");
                return;
            }
#if defined(KR_HAS_LLAMACPP) && defined(KR_HAS_LLAMACPP_MTMD)
            if (model) return model->vision(r, stream);
#endif
            throw Failure{"vision_unavailable"};
        }
        if (fixture) return fake.run(r, stream);
#ifdef KR_HAS_LLAMACPP
        require(model != nullptr, "model_not_loaded");
        stream.gpu = model->selected[0];
        model->run(r, stream);
#else
        throw Failure{"backend_unavailable"};
#endif
    }
};

class Session {
    Engine engine;
    std::mutex state;
    std::string active, warming_board;
    std::optional<Request> waiting;
    std::atomic<bool> cancel{false};
    std::thread thread;

    void infer(const Request& r) {
        Stream stream{reply(r, Event::done), cancel};
        auto start = std::chrono::steady_clock::now();
        try {
            engine.run(r, stream);
        } catch (const Failure& f) {
            stream.done.event = Event::error;
            stream.done.error = f.code;
        } catch (const std::exception&) {
            stream.done.event = Event::error;
            stream.done.error = "inference_failed";
        }
        std::unique_lock lock(state);
        auto& done = stream.done;
        if (r.op == Operation::prewarm_board && (cancel || done.event == Event::error)) {
            try {
                engine.invalidate(r);
            } catch (const Failure& f) {
                done.event = Event::error;
                done.error = f.code;
            }
            done.prewarm_cancelled = cancel;
            done.prewarmed = false;
        }
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (seconds > 0 && r.op != Operation::engineering) done.tokens_per_sec = done.generated_tokens / seconds;
        if (done.speculative_draft_tokens)
            done.speculative_acceptance_rate = static_cast<double>(done.speculative_accepted_tokens) /
                                               done.speculative_draft_tokens;
        warming_board.clear();
        done.cancelled = cancel;
        if (done.cancelled) done.engineering_answer.clear();
        done.kv_cache_hit = done.reused_tokens > 0;
        active.clear();
        emit(done);
        if (waiting) {
            if (done.cancelled || done.event == Event::error) {
                cancel_waiting();
            } else {
                auto question = std::move(*waiting);
                waiting.reset();
                active = question.id;
                lock.unlock();
                infer(question); // Only a text question can wait, never another prewarm.
            }
        }
    }

    void cancel_waiting() {
        auto out = reply(*waiting, Event::done);
        out.cancelled = true;
        waiting.reset();
        emit(out);
    }

  public:
    Session(bool fixture, bool sandbox) : engine(fixture, sandbox) {}
    void stop() {
        cancel = true;
        if (thread.joinable()) thread.join();
    }
    ~Session() { stop(); }

    bool dispatch(const Request& r) {
        if (r.op == Operation::shutdown) {
            stop();
            emit(reply(r, Event::shutdown));
            return false;
        }
        std::unique_lock lock(state);
        if (r.op == Operation::cancel) {
            if (waiting && r.id == waiting->id) {
                cancel_waiting();
                return true;
            }
            require(active == r.id, "not_active");
            cancel = true;
            return true; // Single terminal done event for the cancelled request.
        }
        const bool inference = r.op == Operation::engineering || r.op == Operation::infer_stream ||
                               r.op == Operation::infer_vision || r.op == Operation::prewarm_board;
        if (!warming_board.empty() && inference) {
            // Keep reading cancellation requests while a matching question waits.
            if (r.op == Operation::infer_stream && warming_board == r.board_sha256) {
                require(!waiting && active != r.id, "busy");
                waiting = r;
                return true;
            }
            // Never let a superseded prefix publish after the new job starts.
            cancel = true;
            lock.unlock();
            thread.join();
            lock.lock();
        }
        require(active.empty(), "busy");
        if (thread.joinable()) thread.join();
        if (inference) {
            cancel = false;
            thread = std::thread(&Session::infer, this, r);
            if (r.op == Operation::prewarm_board) warming_board = r.board_sha256;
            active = r.id;
        } else {
            emit(engine.handle(r));
        }
        return true;
    }
};
} // namespace

int main(int argc, char** argv) {
    constexpr auto usage = "Usage: hyperroute-ai-worker [--sandbox|--sandbox=off] [--fixture-mode] [--chat-user]\n"
                           "Send one JSON request per line on stdin. Replies are JSON lines on stdout.\n"
                           "Example: {\"protocol_version\":1,\"id\":\"1\",\"op\":\"probe_capabilities\"}\n";
    bool fixture = false, sandbox = true;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--chat-user")
            chat_user = true;
        else if (arg == "--fixture-mode")
            fixture = true;
        else if (arg == "--sandbox")
            sandbox = true;
        else if (arg == "--sandbox=off")
            sandbox = false;
        else if (arg == "-h" || arg == "--help") {
            std::cout << usage;
            return 0;
        } else {
            std::cerr << usage;
            return 2;
        }
    }
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Session session(fixture, sandbox && confine());
    std::string line;
    for (;;) {
        line.clear();
        bool overflow = false;
        char c;
        while (std::cin.get(c) && c != '\n') {
            if (line.size() < max_line)
                line += c;
            else
                overflow = true;
        }
        if (std::cin.bad()) return 1;
        if (!std::cin && line.empty()) break;
        Request r;
        bool unknown_operation = false;
        try {
            require(!overflow, "frame_too_large");
            r = decode_request(line, &r.id, &unknown_operation);
            if (!session.dispatch(r)) break;
        } catch (const Failure& f) {
            auto out = reply(r, Event::error);
            out.error = f.code;
            emit(out);
        } catch (const std::exception&) {
            auto out = reply(r, Event::error);
            out.error = unknown_operation ? "unknown_operation" : "invalid_request";
            emit(out);
        }
    }
    return 0;
}
