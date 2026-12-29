// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_worker_protocol.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::ai {
namespace {

using Value = detail::JsonValue;
constexpr std::string_view version = "HRA1";
constexpr std::size_t header = 4 + 2 + 8 + 64 + 64;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid offline worker frame or model");
}

void append(std::string& out, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) out += static_cast<char>((value >> (8 * i)) & 255);
}

std::uint64_t number(std::string_view bytes) {
    std::uint64_t value = 0;
    for (auto i = bytes.rbegin(); i != bytes.rend(); ++i)
        value = (value << 8) | static_cast<unsigned char>(*i);
    return value;
}

void check(const Frame& f) {
    require(f.sequence && digest(f.scope.project) && digest(f.scope.revision));
    require(f.kind == Kind::request || f.kind == Kind::reply);
    const bool request = f.kind == Kind::request;
    if (f.grant == Grant::load) {
        require(f.sequence == 1);
        if (request) {
            require(f.body.size() > 4);
            const auto length = number(std::string_view(f.body).substr(0, 4));
            require(length && length <= max_artifact && f.body.size() > 4 + length &&
                    f.body.size() - 4 - length <= max_artifact);
        } else {
            require(f.body == "ready");
        }
        return;
    }
    require(f.sequence > 1 && (f.grant == Grant::selection || f.grant == Grant::selection_example ||
                               f.grant == Grant::divider || f.grant == Grant::divider_example));
    if (request) {
        require(f.body.empty());
    } else if (f.body != "unknown") {
        const bool example = f.grant == Grant::selection_example || f.grant == Grant::divider_example;
        const bool divider = f.grant == Grant::divider || f.grant == Grant::divider_example;
        require(f.body == (example ? "review selected pins" : "inspect selected pins") ||
                (divider && f.body == (example ? "compare the upper resistor" : "check the upper resistor")));
    }
}

std::vector<Value> read_list(std::string_view bytes, const char* field, std::size_t limit) {
    Value root;
    std::string error;
    require(detail::StrictJsonParser(bytes).parse(root, error) && root.obj_val.size() == 3);
    const auto& schema = root.obj_val.at("version");
    const auto& license = root.obj_val.at("license").str_val;
    require(schema.is_int && schema.int_val == 1);
    require(license == "AGPL-3.0-or-later" || license == "MIT" ||
            license == "Apache-2.0" || license == "CC0-1.0");
    auto& list = root.obj_val.at(field).arr_val;
    require(!list.empty() && list.size() <= limit);
    return std::move(list);
}

}  // namespace

bool digest(std::string_view text) {
    return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == text.npos;
}

std::string pack_model(std::string_view model, std::string_view tokenizer) {
    require(!model.empty() && model.size() <= max_artifact &&
            !tokenizer.empty() && tokenizer.size() <= max_artifact);
    std::string out;
    append(out, model.size(), 4);
    out += model;
    out += tokenizer;
    return out;
}

std::string encode(const Frame& f) {
    check(f);
    std::string out(version);
    out += static_cast<char>(f.kind);
    out += static_cast<char>(f.grant);
    append(out, f.sequence, 8);
    out += f.scope.project;
    out += f.scope.revision;
    out += f.body;
    return out;
}

Frame decode(std::string_view bytes) {
    require(bytes.size() >= header && bytes.size() <= header + 4 + 2 * max_artifact &&
            bytes.starts_with(version));
    Frame f{static_cast<Kind>(bytes[4]), static_cast<Grant>(bytes[5]), number(bytes.substr(6, 8)),
            {std::string(bytes.substr(14, 64)), std::string(bytes.substr(78, 64))},
            std::string(bytes.substr(header))};
    check(f);
    return f;
}

bool matches(const Frame& request, const Frame& reply) {
    return request.kind == Kind::request && reply.kind == Kind::reply &&
           request.grant == reply.grant && request.sequence == reply.sequence && request.scope == reply.scope;
}

// The bounded item 587 control. A greater count wins. A lower word index breaks a tie.
struct Session::Model {
    using Context = std::pair<std::string, std::string>;
    std::vector<std::string> words;
    std::map<Context, std::pair<long long, int>> next;

    explicit Model(std::string_view data) {
        const auto length = static_cast<std::size_t>(number(data.substr(0, 4)));
        std::set<std::string> seen;
        for (const auto& token : read_list(data.substr(4 + length), "words", 1024)) {
            const auto& word = token.str_val;
            require(!word.empty() && word.size() <= 32 && seen.insert(word).second &&
                    word.find_first_not_of("abcdefghijklmnopqrstuvwxyz.") == word.npos);
            words.push_back(word);
        }
        for (const auto& row : read_list(data.substr(4, length), "trigrams", 4096)) {
            const auto& a = row.arr_val;
            require(a.size() == 4 && a[3].is_int && a[3].int_val > 0 && a[3].int_val <= (1LL << 31));
            std::array<int, 3> index{};
            for (std::size_t i = 0; i < index.size(); ++i) {
                require(a[i].is_int && a[i].int_val >= 0 && a[i].int_val < static_cast<long long>(words.size()));
                index[i] = static_cast<int>(a[i].int_val);
            }
            auto& best = next[{words[index[0]], words[index[1]]}];
            best = std::max(best, std::pair{a[3].int_val, -index[2]});
        }
    }

    std::string predict(Grant grant) const {
        Context context{grant == Grant::divider || grant == Grant::divider_example ? "divider" : "selection",
                        grant == Grant::selection_example || grant == Grant::divider_example ? "example" : "alone"};
        std::string text;
        for (int step = 0; step < 16; ++step) {
            const auto it = next.find(context);
            if (it == next.end()) break;
            const auto& word = words[-it->second.second];
            if (word == ".") return text;
            if (!text.empty()) text += ' ';
            text += word;
            context = {context.second, word};
        }
        return "unknown";
    }
};

Session::Session() = default;
Session::~Session() = default;

Frame Session::accept(const Frame& request) {
    check(request);
    require(request.kind == Kind::request && request.sequence - 1 == last_);
    if (!model_) {
        scope_ = request.scope;
        model_ = std::make_unique<Model>(request.body);
    }
    require(scope_ == request.scope);
    last_ = request.sequence;
    return {Kind::reply, request.grant, last_, scope_,
            last_ == 1 ? "ready" : model_->predict(request.grant)};
}

}  // namespace kr::ai
