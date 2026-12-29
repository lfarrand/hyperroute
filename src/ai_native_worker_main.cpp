// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#elif defined(__linux__)
#include <cerrno>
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
#endif
#ifdef KR_HAS_ONNXRUNTIME
#include <onnxruntime_c_api.h>
#endif

namespace {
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

void self_test(Response& result) {
    Request probe;
    probe.op = Operation::infer_stream;
    probe.id = "smoke";
    probe.board_sha256 = kr::input_sha256("abc");
    result.runtime_ok = probe.board_sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
                        decode_request(encode(probe)).id == probe.id;
    try {
        fixture_output(probe);
    } catch (const Failure& failure) {
        result.missing_input_refused = std::string_view(failure.code) == "missing_input";
    }
    probe.prompt = "Return the board digest";
    JsonValue value;
    std::string error;
    auto json = fixture_output(probe);
    result.grounded_json = kr::detail::StrictJsonParser(json).parse(value, error) &&
                           value.obj_val.at("board_sha256").str_val == probe.board_sha256;
}

struct Stream {
    Response done;
    const std::atomic<bool>& cancel;
    void token(std::string text) {
        Response part;
        part.id = done.id;
        part.event = Event::token;
        part.token = std::move(text);
        emit(part);
        ++done.generated_tokens;
    }
};

// A board digest selects a slot, never the number of reusable tokens.
// Compare actual input tokens and replay at least the last to refresh logits.
template <class Tokens> struct Prefix {
    std::string board;
    Tokens tokens;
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

struct Fixture {
    std::vector<Prefix<std::string>> slots{1};
    std::size_t next = 0;
    int context = 4096;
    void run(const Request& r, Stream& stream) {
        auto output = fixture_output(r);
        require(r.prompt.size() + r.max_tokens <= static_cast<std::size_t>(context), "context_exceeded");
        auto& slot = slots[select_slot(slots, next, r.board_sha256)];
        stream.done.reused_tokens = slot.reusable(r.board_sha256, r.prompt);
        slot = {r.board_sha256, r.prompt};
        for (std::size_t i = 0;
             i < output.size() && stream.done.generated_tokens < r.max_tokens && !stream.cancel;) {
            auto start = i++;
            while (i < output.size() && (static_cast<unsigned char>(output[i]) & 192U) == 128)
                ++i;
            stream.token(output.substr(start, i - start));
        }
    }
};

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

using Weights = std::unique_ptr<llama_model, decltype(&llama_model_free)>;
Weights load_weights(const std::string& path, const std::string& digest, llama_model_params params) {
    auto file = pack_file(path, digest);
    Sha256 sha;
    std::vector<char> buf(1 << 20);
    using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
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
    File snapshot(std::tmpfile(), std::fclose);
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
#ifdef __linux__
    const auto fd_path = std::string("/proc/self/fd/") + std::to_string(fileno(raw));
    Weights weights(llama_model_load_from_file(fd_path.c_str(), params), llama_model_free);
#else
    Weights weights(llama_model_load_from_file_ptr(raw, params), llama_model_free);
#endif
    require(weights != nullptr, "model_load_failed");
    return weights;
}

struct Model {
    using Tokens = std::vector<llama_token>;
    std::string backend;
    ggml_backend_dev_t selected[2]{};
    Weights weights{nullptr, llama_model_free}, draft{nullptr, llama_model_free};
    std::unique_ptr<llama_context, decltype(&llama_free)> ctx{nullptr, llama_free};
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
        weights = load_weights(r.pack_path, r.sha256, params);
        if (!r.draft_model_path.empty()) draft = load_weights(r.draft_model_path, r.draft_sha256, params);
        auto cp = llama_context_default_params();
        cp.n_ctx = static_cast<std::uint32_t>(context * r.kv_slots);
        cp.n_seq_max = static_cast<std::uint32_t>(r.kv_slots);
        cp.offload_kqv = selected[0] != nullptr;
        cp.swa_full = true;
        cp.n_threads = cp.n_threads_batch = 1;
        ctx.reset(llama_init_from_model(weights.get(), cp));
        require(ctx && llama_get_memory(ctx.get()), "context_failed");
    }

    void run(const Request& r, Stream& stream) {
        const auto* vocab = llama_model_get_vocab(weights.get());
        Tokens prompt(static_cast<std::size_t>(context));
        int count = llama_tokenize(vocab, r.prompt.data(), static_cast<int>(r.prompt.size()), prompt.data(),
                                   context, true, false);
        require(count > 0 && count <= context - r.max_tokens, "context_exceeded");
        prompt.resize(static_cast<std::size_t>(count));
        std::unique_ptr<llama_sampler, decltype(&llama_sampler_free)> sampler(
            llama_sampler_chain_init(llama_sampler_chain_default_params()), llama_sampler_free);
        require(sampler != nullptr, "sampler_failed");
        if (!r.grammar.empty()) {
            auto* grammar = llama_sampler_init_grammar(vocab, r.grammar.c_str(), "root");
            require(grammar != nullptr, "invalid_grammar");
            llama_sampler_chain_add(sampler.get(), grammar);
        }
        auto* greedy = llama_sampler_init_greedy();
        require(greedy != nullptr, "sampler_failed");
        llama_sampler_chain_add(sampler.get(), greedy);

        auto index = select_slot(slots, next, r.board_sha256);
        auto seq = static_cast<llama_seq_id>(index);
        auto& slot = slots[index];
        auto memory = llama_get_memory(ctx.get());
        int reused = slot.reusable(r.board_sha256, prompt);
        slot = {}; // A failed or interrupted prefill must never authorize a later hit.
        if (llama_memory_seq_pos_min(memory, seq) > 0 || llama_memory_seq_pos_max(memory, seq) < reused - 1 ||
            !llama_memory_seq_rm(memory, seq, reused, -1)) {
            require(llama_memory_seq_rm(memory, seq, -1, -1), "kv_reset_failed");
            reused = 0;
        }
        stream.done.reused_tokens = reused;
        std::unique_ptr<llama_batch_ext, decltype(&llama_batch_ext_free)> batch(llama_batch_ext_init(ctx.get()),
                                                                                llama_batch_ext_free);
        require(batch != nullptr, "batch_failed");
        auto decode = [&](const llama_token* input, int length, int pos) {
            llama_batch_ext_clear(batch.get());
            for (int i = 0; i < length; ++i) {
                auto idx = llama_batch_ext_add_token(batch.get(), seq, input[i]);
                llama_pos at = pos + i;
                require(idx >= 0 && llama_batch_ext_set_pos(batch.get(), idx, &at) &&
                            llama_batch_ext_set_output_logits(batch.get(), idx, i == length - 1),
                        "batch_failed");
            }
            require(llama_process(ctx.get(), LLAMA_PROCESS_TYPE_DECODE, batch.get()) == 0, "decode_failed");
        };
        for (int pos = reused; pos < count;) {
            if (stream.cancel) return;
            int n = std::min({count - pos, 128, static_cast<int>(llama_n_batch(ctx.get()))});
            decode(prompt.data() + pos, n, pos);
            pos += n;
        }
        slot = {r.board_sha256, std::move(prompt)};
        // A single Unicode scalar can span several byte-fallback tokens.
        std::string pending;
        for (int i = 0; i < r.max_tokens && !stream.cancel; ++i) {
            auto token = llama_sampler_sample(sampler.get(), ctx.get(), -1);
            if (llama_vocab_is_eog(vocab, token)) break;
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
            if (i + 1 < r.max_tokens && !stream.cancel) decode(&token, 1, count + i);
        }
        require(pending.empty() || stream.cancel, "invalid_token");
    }
};
#endif

#ifdef KR_HAS_ONNXRUNTIME
// One [1,N] float input and one scalar float output. Keep every runtime
// allocation owned even when a later operation rejects the model schema.
template <class T> struct OrtOwner {
    void(ORT_API_CALL* release)(T*);
    T* ptr = nullptr;
    ~OrtOwner() {
        if (ptr) release(ptr);
    }
};
float score(const Request& r) {
    require(!r.features.empty(), "missing_input");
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
    call(api->CreateSessionFromArray(env.ptr, data.data(), data.size(), options.ptr, &session.ptr));
    std::size_t inputs = 0, outputs = 0;
    call(api->SessionGetInputCount(session.ptr, &inputs));
    call(api->SessionGetOutputCount(session.ptr, &outputs));
    require(inputs == 1 && outputs == 1, "invalid_tensor_schema");
    OrtAllocator* allocator = nullptr;
    call(api->GetAllocatorWithDefaultOptions(&allocator));
    auto free_name = [&](char* name) { allocator->Free(allocator, name); };
    char* name = nullptr;
    call(api->SessionGetInputName(session.ptr, 0, allocator, &name));
    std::unique_ptr<char, decltype(free_name)> input_name(name, free_name);
    call(api->SessionGetOutputName(session.ptr, 0, allocator, &name));
    std::unique_ptr<char, decltype(free_name)> output_name(name, free_name);
    auto features = r.features;
    std::int64_t shape[] = {1, static_cast<std::int64_t>(features.size())};
    OrtOwner<OrtMemoryInfo> memory{api->ReleaseMemoryInfo};
    OrtOwner<OrtValue> input{api->ReleaseValue}, output{api->ReleaseValue};
    call(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory.ptr));
    call(api->CreateTensorWithDataAsOrtValue(memory.ptr, features.data(), features.size() * sizeof(float), shape,
                                             2, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &input.ptr));
    const char* x = input_name.get();
    const char* y = output_name.get();
    const OrtValue* tensor = input.ptr;
    call(api->Run(session.ptr, nullptr, &x, &tensor, 1, &y, 1, &output.ptr));
    OrtOwner<OrtTensorTypeAndShapeInfo> info{api->ReleaseTensorTypeAndShapeInfo};
    call(api->GetTensorTypeAndShape(output.ptr, &info.ptr));
    ONNXTensorElementDataType type{};
    std::size_t count = 0;
    call(api->GetTensorElementType(info.ptr, &type));
    call(api->GetTensorShapeElementCount(info.ptr, &count));
    require(type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && count == 1, "invalid_tensor_schema");
    void* values = nullptr;
    call(api->GetTensorMutableData(output.ptr, &values));
    auto result = *static_cast<float*>(values);
    require(std::isfinite(result), "nonfinite_score");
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
    Engine(bool testing, bool enforced) : fixture(testing), sandbox(enforced) {}

    Response handle(const Request& r) {
        auto out = reply(r, Event::capabilities);
        out.sandbox_enforced = sandbox;
        out.fixture = fixture;
        out.locality = sandbox ? "100% LOCAL · ZERO NETWORK" : "sandbox_unavailable";
        if (r.op == Operation::probe_capabilities) {
#ifdef KR_HAS_LLAMACPP
            out.llamacpp = true;
            out.devices = devices();
#endif
#ifdef KR_HAS_ONNXRUNTIME
            out.onnxruntime = true;
            if (!out.llamacpp) out.devices.emplace_back("cpu");
#endif
        } else if (r.op == Operation::self_test) {
            out.event = Event::self_test;
            self_test(out);
        } else if (r.op == Operation::load_model) {
            out.event = Event::loaded;
            if (fixture && r.pack_path == "fixture") {
                fake = Fixture{};
                fake.slots.resize(static_cast<std::size_t>(r.kv_slots));
                fake.context = r.context_size;
                out.backend = "fixture";
            } else {
#ifdef KR_HAS_LLAMACPP
                require(sandbox && !fixture, "backend_unavailable");
                auto loaded = std::make_unique<Model>(r);
                out.backend = loaded->backend;
                model = std::move(loaded);
#else
                throw Failure{"backend_unavailable"};
#endif
            }
        } else if (r.op == Operation::onnx_score) {
#ifdef KR_HAS_ONNXRUNTIME
            require(sandbox && !fixture, "backend_unavailable");
            out.event = Event::score;
            out.score = score(r);
#else
            throw Failure{"backend_unavailable"};
#endif
        }
        return out;
    }
    void run(const Request& r, Stream& stream) {
        validate_prompt(r);
        if (fixture) return fake.run(r, stream);
#ifdef KR_HAS_LLAMACPP
        require(model != nullptr, "model_not_loaded");
        model->run(r, stream);
#else
        throw Failure{"backend_unavailable"};
#endif
    }
};

class Session {
    Engine engine;
    std::mutex state;
    std::string active;
    std::atomic<bool> cancel{false};
    std::thread thread;

    void infer(const Request& r) {
        Stream stream{reply(r, Event::done), cancel};
        try {
            engine.run(r, stream);
        } catch (const Failure& f) {
            stream.done.event = Event::error;
            stream.done.error = f.code;
        } catch (const std::exception&) {
            stream.done.event = Event::error;
            stream.done.error = "inference_failed";
        }
        std::lock_guard lock(state);
        stream.done.cancelled = cancel;
        stream.done.kv_cache_hit = stream.done.reused_tokens > 0;
        active.clear();
        emit(stream.done);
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
        std::lock_guard lock(state);
        if (r.op == Operation::cancel) {
            require(active == r.id, "not_active");
            cancel = true;
            return true; // Single terminal done event for the cancelled request.
        }
        require(active.empty(), "busy");
        if (thread.joinable()) thread.join();
        if (r.op == Operation::infer_stream) {
            cancel = false;
            thread = std::thread(&Session::infer, this, r);
            active = r.id;
        } else {
            emit(engine.handle(r));
        }
        return true;
    }
};
} // namespace

int main(int argc, char** argv) {
    constexpr auto usage = "Usage: hyperroute-ai-worker [--sandbox|--sandbox=off] [--fixture-mode]\n"
                           "Send one JSON request per line on stdin. Replies are JSON lines on stdout.\n"
                           "Example: {\"protocol_version\":1,\"id\":\"1\",\"op\":\"probe_capabilities\"}\n";
    bool fixture = false, sandbox = true;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--fixture-mode")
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
