// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Narrow C ABI for ctypes. The Python client owns the native object.
#include "kr/ai_worker_client.hpp"

#include <cstring>

#ifdef _WIN32
#define KR_EXPORT extern "C" __declspec(dllexport)
#else
#define KR_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {
using namespace kr::ai;
using Milliseconds = std::chrono::milliseconds;

std::filesystem::path path(const char* text) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(text)));
}
}  // namespace

KR_EXPORT Client* kr_ai_create() noexcept {
    try {
        return new Client;
    } catch (...) {
        return nullptr;
    }
}

KR_EXPORT void kr_ai_destroy(Client* client) noexcept { delete client; }
KR_EXPORT void kr_ai_close(Client* client) noexcept { client->close(); }
KR_EXPORT std::uint64_t kr_ai_pid(Client* client) noexcept { return client->process_id(); }

KR_EXPORT bool kr_ai_open(Client* client, const char* root, const char* project, const char* revision,
                          bool consent, const char* binary, const char* binary_hash,
                          const char* model, const char* model_hash,
                          const char* tokenizer, const char* tokenizer_hash, int timeout) noexcept {
    try {
        return client->open({path(root), {project, revision}, consent},
                            {{path(binary), binary_hash}, {path(model), model_hash},
                             {path(tokenizer), tokenizer_hash}}, Milliseconds(timeout));
    } catch (...) {
        client->close();
        return false;
    }
}

KR_EXPORT bool kr_ai_predict(Client* client, const char* root, const char* project, const char* revision,
                             bool consent, char grant, int timeout, char* result) noexcept {
    try {
        const auto reply = client->predict({path(root), {project, revision}, consent},
                                            static_cast<Grant>(grant), Milliseconds(timeout));
        if (!reply || reply->size() >= 64) return false;
        std::memcpy(result, reply->c_str(), reply->size() + 1);
        return true;
    } catch (...) {
        return false;
    }
}
