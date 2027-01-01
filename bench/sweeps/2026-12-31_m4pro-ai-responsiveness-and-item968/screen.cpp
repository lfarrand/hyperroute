// SPDX-License-Identifier: AGPL-3.0-or-later
// Item 968. Standalone Metal screen against the llama.cpp revision in README.md.
#include <llama.h>
#include <pthread.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

using Clock = std::chrono::steady_clock;

static void check(bool ok) {
    if (!ok) throw std::runtime_error("invalid screen configuration or decode");
}

static std::vector<llama_token> tokenize(const llama_vocab *v, const std::string &text, bool bos) {
    std::vector<llama_token> tokens(512);
    int n = llama_tokenize(v, text.data(), text.size(), tokens.data(), tokens.size(), bos, false);
    check(n > 0);
    tokens.resize(n);
    return tokens;
}

static void decode(llama_context *ctx, const std::vector<llama_token> &tokens, int offset) {
    auto *batch = llama_batch_ext_init(ctx);
    check(batch);
    for (auto id : tokens) {
        const int i = llama_batch_ext_add_token(batch, 0, id);
        check(i >= 0 && llama_batch_ext_set_pos(batch, i, &offset));
        ++offset;
    }
    check(llama_batch_ext_set_output_logits(batch, tokens.size() - 1, true));
    check(llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch) == 0);
    llama_synchronize(ctx);
    llama_batch_ext_free(batch);
}

struct Arm { ggml_type kv; unsigned ubatch; };

int main(int argc, char **argv) try {
    check(argc == 3 && pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0);
    llama_backend_init();
    auto mp = llama_model_default_params();
    mp.n_gpu_layers = 999;
    auto *model = llama_model_load_from_file(argv[1], mp);
    check(model);
    auto *vocab = llama_model_get_vocab(model);
    std::string board = "Synthetic board. Nets:\n";
    for (int i = 1; i <= 8; ++i)
        board += "R" + std::to_string(i) + ".1 = VCC, pad 2 = GND\n";
    auto prefix = tokenize(vocab, board, true);
    auto suffix = tokenize(vocab, "Which net connects R3.1? Answer:", false);
    auto full = prefix;
    full.insert(full.end(), suffix.begin(), suffix.end());
    check(full.size() <= 512);
    std::array<Arm, 4> arms{{{GGML_TYPE_F16, 1}, {GGML_TYPE_F16, 512},
                             {GGML_TYPE_Q8_0, 512}, {GGML_TYPE_Q4_0, 512}}};
    const auto wall = std::chrono::system_clock::now();
    const auto start = Clock::now();
    for (int round = 0; round <= 3; ++round) {
        for (auto arm : arms) {
            auto cp = llama_context_default_params();
            cp.n_ctx = 1024;
            cp.n_batch = 512;
            cp.n_ubatch = arm.ubatch;
            cp.type_k = cp.type_v = arm.kv;
            cp.n_threads = cp.n_threads_batch = std::stoi(argv[2]);
            cp.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;
            auto *ctx = llama_init_from_model(model, cp);
            check(ctx && llama_n_ubatch(ctx) == arm.ubatch && llama_n_ctx(ctx) == cp.n_ctx);
            for (int trial = 0; trial < 2; ++trial) {
                bool cached = (trial + round) % 2;
                llama_memory_clear(llama_get_memory(ctx), true);
                if (cached) decode(ctx, prefix, 0);
                llama_synchronize(ctx);
                auto *sampler = llama_sampler_init_greedy();
                auto t0 = Clock::now();
                decode(ctx, cached ? suffix : full, cached ? prefix.size() : 0);
                auto t1 = Clock::now();
                auto id = llama_sampler_sample(sampler, ctx, -1);
                auto t2 = Clock::now();
                std::vector<llama_token> ids{id};
                for (int i = 0; i < 7 && !llama_vocab_is_eog(vocab, id); ++i) {
                    decode(ctx, {id}, full.size() + i);
                    id = llama_sampler_sample(sampler, ctx, -1);
                    ids.push_back(id);
                }
                llama_sampler_free(sampler);
                if (!round) continue;
                using Ns = std::chrono::nanoseconds;
                std::printf("%d %s %u %d %zu %zu %lld %lld", round, ggml_type_name(arm.kv),
                            arm.ubatch, cached, prefix.size(), suffix.size(),
                            std::chrono::duration_cast<Ns>(t1 - t0).count(),
                            std::chrono::duration_cast<Ns>(t2 - t0).count());
                for (auto token : ids) std::printf(" %d", token);
                std::puts("");
                std::fflush(stdout);
            }
            llama_free(ctx);
        }
        std::rotate(arms.begin(), arms.begin() + 1, arms.end());
    }
    double drift = std::chrono::duration<double>(std::chrono::system_clock::now() - wall -
                                                (Clock::now() - start)).count();
    std::fprintf(stderr, "clock drift %.6f s\n", drift);
    check(drift > -1 && drift < 1);
    llama_model_free(model);
    llama_backend_free();
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
