// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace kr::ai {

inline constexpr std::size_t max_artifact = 128 * 1024;
inline constexpr std::size_t memory_limit = 256 * 1024 * 1024;

struct Scope {
    std::string project, revision;  // Lowercase SHA-256. The host assigns the project ID.
    bool operator==(const Scope&) const = default;
};

enum class Kind : char { request = 'Q', reply = 'R' };
// Each grant selects one fixed operation. No text from the board enters the model.
enum class Grant : char { load = 'L', selection = 'S', selection_example = 'E',
                          divider = 'D', divider_example = 'X' };

struct Frame {
    Kind kind;
    Grant grant;
    std::uint64_t sequence;
    Scope scope;
    std::string body;
    bool operator==(const Frame&) const = default;
};

bool digest(std::string_view text);
std::string encode(const Frame& frame);
Frame decode(std::string_view bytes);
std::string pack_model(std::string_view model, std::string_view tokenizer);
bool matches(const Frame& request, const Frame& reply);

// A protocol error ends the process. Never resynchronise on untrusted bytes.
class Session {
public:
    Session();
    ~Session();
    Frame accept(const Frame& request);

private:
    struct Model;
    std::unique_ptr<Model> model_;
    Scope scope_;
    std::uint64_t last_ = 0;
};

}  // namespace kr::ai
