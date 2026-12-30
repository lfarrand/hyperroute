// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_hrvault_memory.hpp"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
#include <fstream>
#include <memory>
#include <set>
#include <span>
#include <utility>

namespace kr::ai_hrvault {
namespace {
using View = std::string_view;
using Bytes = std::vector<unsigned char>;
using Status = VaultStatus;

// v1: magic/version | 16-byte salt | 12-byte IV | encrypted frames | GCM tag.
// The entire fixed header is AAD. No unauthenticated sizes or KDF parameters.
constexpr View magic = "HRVLT001";
constexpr std::size_t iv = magic.size() + 16, header = iv + 12, tag = 16;
constexpr std::size_t overhead = header + tag, max_body = 64 * 1024 * 1024;
constexpr std::size_t max_entries = 100000;
constexpr int iterations = 600000;

struct Plaintext {
    explicit Plaintext(std::size_t size) : bytes(size) {}

    ~Plaintext() { OPENSSL_cleanse(bytes.data(), bytes.size()); }

    Plaintext(const Plaintext&) = delete;
    Plaintext& operator=(const Plaintext&) = delete;
    Bytes bytes; // Fixed allocation. Never resize or copy a secret buffer.
};

Status read_file(const std::filesystem::path& file, Bytes& data) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return Status::IoError;
    const std::streamoff n = in.tellg();
    if (n < static_cast<std::streamoff>(overhead) || n > static_cast<std::streamoff>(overhead + max_body))
        return Status::Tampered;
    data.resize(static_cast<std::size_t>(n));
    if (!in.seekg(0).read(reinterpret_cast<char*>(data.data()), n)) return Status::IoError;
    return std::equal(magic.begin(), magic.end(), data.begin()) ? Status::Ok : Status::Tampered;
}

// Take the sibling exclusively BEFORE reading, so concurrent writers cannot
// reintroduce excluded records from a stale snapshot. Never unlink another
// writer's file. A crash may leave an encrypted .pending file for recovery.
struct Pending {
    std::filesystem::path path;
    std::FILE* stream = nullptr;
    Pending(const Pending&) = delete;
    Pending& operator=(const Pending&) = delete;

    explicit Pending(std::filesystem::path file) : path(file += ".pending") {
#ifdef _WIN32
        stream = _wfopen(path.c_str(), L"wbx");
#else
        const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) {
            stream = ::fdopen(fd, "wb");
            if (!stream) {
                ::close(fd);
                ::unlink(path.c_str());
            }
        }
#endif
        if (!stream) path.clear();
    }

    ~Pending() {
        if (stream) std::fclose(stream);
        if (!path.empty()) {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    }

    Status commit(const std::filesystem::path& dest, const Bytes& bytes) {
        bool ok = std::fwrite(bytes.data(), 1, bytes.size(), stream) == bytes.size();
        if (std::fclose(std::exchange(stream, nullptr)) != 0 || !ok) return Status::IoError;
        std::error_code ec;
        std::filesystem::rename(path, dest, ec);
        if (ec) return Status::IoError;
        path.clear();
        return Status::Ok;
    }
};

Status cipher(Bytes& envelope, Plaintext& plain, const unsigned char* key, bool encrypt) {
    auto* base = envelope.data();
    auto* payload = base + header;
    auto* mac = payload + plain.bytes.size();
    auto* input = encrypt ? plain.bytes.data() : payload;
    auto* output = encrypt ? payload : plain.bytes.data();
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                        EVP_CIPHER_CTX_free);
    int written = 0;
    if (!ctx || EVP_CipherInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key, base + iv, encrypt) != 1 ||
        EVP_CipherUpdate(ctx.get(), nullptr, &written, base, header) != 1 ||
        (!plain.bytes.empty() &&
         EVP_CipherUpdate(ctx.get(), output, &written, input, static_cast<int>(plain.bytes.size())) != 1) ||
        (!encrypt && EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, tag, mac) != 1))
        return Status::CryptoError;
    unsigned char tail[EVP_MAX_BLOCK_LENGTH];
    if (EVP_CipherFinal_ex(ctx.get(), tail, &written) != 1)
        return encrypt ? Status::CryptoError : Status::AuthFailed;
    if (encrypt && EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, tag, mac) != 1)
        return Status::CryptoError;
    return Status::Ok;
}

bool hex(View v, std::size_t size) {
    return v.size() == size && v.find_first_not_of("0123456789abcdefABCDEF") == View::npos;
}

bool revision(View sha) {
    return hex(sha, 40) || hex(sha, 64);
}

bool date(View v) {
    if (v.size() != 10 || v[4] != '-' || v[7] != '-') return false;
    auto number = [](View digits) {
        unsigned value = 0;
        auto end = digits.data() + digits.size();
        return std::from_chars(digits.data(), end, value).ptr == end ? value : 0u;
    };
    using namespace std::chrono;
    return year_month_day{year(static_cast<int>(number(v.substr(0, 4)))), month(number(v.substr(5, 2))),
                          day(number(v.substr(8)))}
               .ok() &&
           number(v.substr(0, 4)) != 0;
}

// Each frame begins with a kind byte followed by little-endian u32 lengths
// and exact bytes. Consent has only an ID. All other frames have 12 fields.
// Views point into one cleansed allocation or the caller's indexing input.
enum Field {
    Id,
    Path,
    Commit,
    Snippet,
    Tags,
    Topology,
    Rails,
    Chips,
    Footprints,
    Date,
    Reason,
    Proof,
    Fields
};

constexpr unsigned char consent = 255;

struct Entry {
    unsigned char kind;
    std::array<View, Fields> field;

    std::span<const View> values() const { return {field.data(), kind == consent ? 1u : unsigned(Fields)}; }
};

using Entries = std::vector<Entry>;

bool decode(const Bytes& plain, Entries& rows) {
    std::set<View> allowed;
    std::size_t pos = 0;
    while (pos < plain.size()) {
        Entry e{plain[pos++], {}};
        if (rows.size() >= max_entries ||
            (e.kind != consent && e.kind > static_cast<unsigned char>(Kind::GoldenBlock)))
            return false;
        for (std::size_t i = 0; i < e.values().size(); ++i) {
            if (plain.size() - pos < 4) return false;
            std::uint32_t n = 0;
            for (unsigned shift = 0; shift < 32; shift += 8)
                n |= std::uint32_t(plain[pos++]) << shift;
            if (n > plain.size() - pos) return false;
            e.field[i] = {reinterpret_cast<const char*>(plain.data() + pos), n};
            pos += n;
        }
        const View id = e.field[Id];
        if (id.empty() || !(e.kind == consent ? allowed.insert(id).second : allowed.contains(id)))
            return false;
        rows.push_back(e);
    }
    return true;
}

Status save(Pending& pending, const std::filesystem::path& path, Bytes& data, const Entries& rows,
            const unsigned char* key, bool fixed_iv = false) {
    if (rows.size() > max_entries) return Status::InvalidInput;
    std::size_t size = rows.size();
    for (const auto& row : rows) {
        for (View v : row.values()) {
            if (v.size() > max_body || size + 4 + v.size() > max_body) return Status::InvalidInput;
            size += 4 + v.size();
        }
    }
    Plaintext plain(size);
    auto out = plain.bytes.begin();
    for (const auto& row : rows) {
        *out++ = row.kind;
        for (View v : row.values()) {
            for (unsigned shift = 0; shift < 32; shift += 8)
                *out++ = static_cast<unsigned char>(v.size() >> shift);
            out = std::copy(v.begin(), v.end(), out);
        }
    }
    data.resize(overhead + size);
    if (!fixed_iv && RAND_bytes(data.data() + iv, 12) != 1) return Status::CryptoError;
    const auto status = cipher(data, plain, key, true);
    return status == Status::Ok ? pending.commit(path, data) : status;
}

bool opted_in(const Entries& rows, View id) {
    return std::any_of(rows.begin(), rows.end(),
                       [&](const Entry& e) { return e.kind == consent && e.field[Id] == id; });
}

// Read atoms without retaining copies of the patch. Preserve escapes so
// a value can be found verbatim in the associated source hunk.
View atom(View& line) {
    auto start = line.find_first_not_of(" \t");
    if (start == View::npos) return {};
    line.remove_prefix(start);
    if (line.front() == '"') {
        line.remove_prefix(1);
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '\\')
                ++i;
            else if (line[i] == '"') {
                View result = line.substr(0, i);
                line.remove_prefix(i + 1);
                return result;
            }
        }
        return {};
    }
    auto value = line.substr(0, line.find_first_of(" \t()\r"));
    line.remove_prefix(value.size());
    return value;
}

template <class Emit> bool parse_patch(View patch, View path, Emit emit) {
    using F = EcoChange::Field;
    bool hunk = false, changed = false;
    while (!patch.empty()) {
        View line = patch.substr(0, patch.find('\n'));
        patch.remove_prefix(std::min(patch.size(), line.size() + 1));
        if (line.starts_with("diff --git ") && hunk) return false;
        if (line.starts_with("+++ ")) {
            if (hunk) return false;
            auto target = line.substr(4);
            target = target.substr(0, target.find_first_of("\t\r"));
            if (target.starts_with("b/")) target.remove_prefix(2);
            if (target != path && target != "/dev/null") return false;
        }
        if (line.starts_with("@@ -") && line.find(" +") != View::npos && line.find(" @@") != View::npos)
            hunk = true;
        if (!hunk || line.empty() || (line.front() != '+' && line.front() != '-')) continue;
        bool added = line.front() == '+';
        changed = true;
        while (!line.empty()) {
            auto p = line.find_first_of("(\"");
            if (p == View::npos) break;
            line.remove_prefix(p);
            if (line.front() == '"') {
                if (atom(line).empty()) break;
                continue;
            }
            line.remove_prefix(1);
            View name = atom(line), value = atom(line);
            if (name == "property" || name == "fp_text") {
                name = value;
                value = atom(line);
            }
            if (value.empty()) continue;
            if (name == "net" || name == "net_name" || name == "label") {
                View net = atom(line);
                emit(F::Net, added, net.empty() ? value : net);
            } else if (name == "Reference" || name == "reference" || name == "footprint" || name == "lib_id")
                emit(F::Component, added, value);
            else if (name == "Value" || name == "value")
                emit(F::Value, added, value);
            else if (name == "clearance")
                emit(F::Clearance, added, value);
        }
    }
    return changed;
}

bool valid(const Source& s) {
    if (s.file_path.empty() || s.snippet.empty() || (!s.commit_sha.empty() && !revision(s.commit_sha)))
        return false;
    switch (s.kind) {
    case Kind::Project:
    case Kind::LabNote:
        return true;
    case Kind::GoldenBlock:
        return !s.verification.empty();
    case Kind::GitFix:
        return !s.commit_sha.empty() && date(s.author_date.substr(0, 10)) &&
               (s.author_date.size() == 10 || (s.author_date.size() >= 19 && s.author_date[10] == 'T')) &&
               !s.rationale.empty() && parse_patch(s.snippet, s.file_path, [](auto, bool, View) {});
    }
    return false;
}

// Construct all owning copies directly in the caller's result. Reserve first
// so vector growth cannot leave moved-from inline strings in old allocations.
void preview(const Entry& row, double score, Preview& hit) {
    const auto& f = row.field;
    hit.kind = static_cast<Kind>(row.kind);
    hit.score = score;
    hit.project_id = f[Id];
    hit.file_path = f[Path];
    hit.commit_sha = f[Commit];
    hit.snippet = f[Snippet];
    hit.tags = f[Tags];
    hit.topology = f[Topology];
    hit.rails = f[Rails];
    hit.key_ics = f[Chips];
    hit.footprints = f[Footprints];
    hit.author_date = f[Date];
    hit.rationale = f[Reason];
    hit.verification = f[Proof];
    if (hit.kind == Kind::GitFix) {
        std::size_t count = 0;
        parse_patch(f[Snippet], f[Path], [&](auto, bool, View) { ++count; });
        hit.changes.reserve(count);
        parse_patch(f[Snippet], f[Path], [&](auto field, bool added, View value) {
            auto& change = hit.changes.emplace_back();
            change.field = field;
            change.added = added;
            change.value = value;
        });
    }
}

char fold(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c;
}

bool same(View a, View b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return fold(x) == fold(y); });
}

template <class Emit> void tokens(View text, Emit emit) {
    auto word = [](char c) {
        return (c >= '0' && c <= '9') || (fold(c) >= 'a' && fold(c) <= 'z') ||
               static_cast<unsigned char>(c) >= 128;
    };
    for (std::size_t i = 0; i < text.size();) {
        if (!word(text[i])) {
            ++i;
            continue;
        }
        auto start = i++;
        while (i < text.size() && word(text[i]))
            ++i;
        emit(text.substr(start, i - start));
    }
}

// BM25 with extra weight on explicit tags and topology. Store only numeric
// counts for this query. Resolve ties by persisted order before making copies.
void rank(const Entries& rows, View problem, std::size_t limit, std::vector<Preview>& hits) {
    std::vector<View> terms;
    tokens(problem, [&](View word) {
        if (terms.size() < 32 &&
            std::none_of(terms.begin(), terms.end(), [&](View old) { return same(old, word); }))
            terms.push_back(word);
    });
    if (terms.empty() || !limit) return;

    struct Match {
        const Entry* row;
        std::array<std::uint32_t, 32> tf{};
        double length = 0, score = 0;
    };

    std::vector<Match> docs;
    std::array<double, 32> df{};
    double total = 0;
    for (const auto& e : rows) {
        if (e.kind == consent) continue;
        auto& m = docs.emplace_back(Match{&e});
        for (auto field : {Snippet, Tags, Topology, Rails, Chips, Footprints, Reason, Proof}) {
            tokens(e.field[field], [&](View token) {
                ++m.length;
                for (std::size_t i = 0; i < terms.size(); ++i) {
                    if (same(token, terms[i])) {
                        if (!m.tf[i]) ++df[i];
                        m.tf[i] += field == Tags || field == Topology ? 4 : 1;
                    }
                }
            });
        }
        total += m.length;
    }
    if (!total) return;
    std::array<double, 32> idf{};
    for (std::size_t i = 0; i < terms.size(); ++i)
        idf[i] = std::log((docs.size() + 1.0) / (df[i] + 0.5));
    for (auto& m : docs) {
        double norm = 1.2 * (0.25 + 0.75 * m.length * docs.size() / total);
        for (std::size_t i = 0; i < terms.size(); ++i) {
            m.score += idf[i] * 2.2 * m.tf[i] / (m.tf[i] + norm);
        }
        m.score = std::round(m.score * 1e9) / 1e9;
    }
    std::stable_sort(docs.begin(), docs.end(),
                     [](const Match& a, const Match& b) { return a.score > b.score; });
    hits.reserve(std::min(limit, docs.size()));
    for (auto& m : docs) {
        if (!m.score || hits.size() >= limit) break;
        preview(*m.row, m.score, hits.emplace_back());
    }
}
} // namespace

Vault::Vault(std::filesystem::path file) : file_(std::move(file)) {}

Vault::~Vault() {
    OPENSSL_cleanse(key_.data(), key_.size());
}

VaultStatus Vault::create(View password, std::optional<TestHeader> fixture) {
    return unlock(password, true, fixture);
}

VaultStatus Vault::open(View password) {
    return unlock(password, false, {});
}

VaultStatus Vault::unlock(View password, bool create_new, std::optional<TestHeader> fixture) {
    OPENSSL_cleanse(key_.data(), key_.size());
    state_ = Status::Closed;
    if (password.empty() || password.size() > max_body)
        return state_ = create_new ? Status::InvalidInput : Status::AuthFailed;
    Bytes data(overhead);
    std::optional<Pending> pending;
    if (create_new) {
        pending.emplace(file_);
        std::error_code ec;
        if (!pending->stream || std::filesystem::exists(file_, ec) || ec) return state_ = Status::IoError;
        std::copy(magic.begin(), magic.end(), data.begin());
        if (fixture)
            std::copy(fixture->begin(), fixture->end(), data.begin() + magic.size());
        else if (RAND_bytes(data.data() + magic.size(), salt_.size()) != 1)
            return state_ = Status::CryptoError;
    } else {
        state_ = read_file(file_, data);
        if (state_ != Status::Ok) return state_;
    }
    std::copy_n(data.data() + magic.size(), salt_.size(), salt_.data());
    if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt_.data(), salt_.size(),
                          iterations, EVP_sha256(), key_.size(), key_.data()) != 1)
        state_ = Status::CryptoError;
    else if (create_new)
        state_ = save(*pending, file_, data, {}, key_.data(), fixture.has_value());
    else {
        Plaintext plain(data.size() - overhead);
        state_ = cipher(data, plain, key_.data(), false);
        Entries rows;
        if (state_ == Status::Ok && !decode(plain.bytes, rows)) state_ = Status::Tampered;
    }
    if (state_ != Status::Ok) OPENSSL_cleanse(key_.data(), key_.size());
    return state_;
}

template <class Action> VaultStatus Vault::access(bool write, Action action) const {
    if (state_ != Status::Ok) return state_;
    std::optional<Pending> pending;
    if (write && !pending.emplace(file_).stream) return Status::IoError;
    Bytes data;
    if (auto status = read_file(file_, data); status != Status::Ok) return status;
    if (!std::equal(salt_.begin(), salt_.end(), data.begin() + magic.size())) return Status::Tampered;
    Plaintext plain(data.size() - overhead);
    if (auto status = cipher(data, plain, key_.data(), false); status != Status::Ok) return status;
    Entries rows;
    if (!decode(plain.bytes, rows)) return Status::Tampered;
    auto status = action(rows);
    if (!write || status != Status::Ok) return status;
    return save(*pending, file_, data, rows, key_.data());
}

VaultStatus Vault::opt_in(View id) {
    if (id.empty()) return Status::InvalidInput;
    return access(true, [&](Entries& rows) {
        if (!opted_in(rows, id)) rows.push_back({consent, {id}});
        return Status::Ok;
    });
}

VaultStatus Vault::index(const Source& s) {
    return access(true, [&](Entries& rows) {
        if (!opted_in(rows, s.project_id)) return Status::OptInRequired;
        if (!valid(s)) return Status::InvalidInput;
        rows.push_back({static_cast<unsigned char>(s.kind),
                        {s.project_id, s.file_path, s.commit_sha, s.snippet, s.tags, s.topology, s.rails,
                         s.key_ics, s.footprints, s.author_date, s.rationale, s.verification}});
        return Status::Ok;
    });
}

VaultStatus Vault::exclude_project(View id) {
    return access(true, [&](Entries& rows) {
        if (!opted_in(rows, id)) return Status::OptInRequired;
        std::erase_if(rows, [&](const Entry& row) { return row.field[Id] == id; });
        return Status::Ok;
    });
}

VaultStatus Vault::wipe_vault() {
    return access(true, [](Entries& rows) {
        rows.clear();
        return Status::Ok;
    });
}

VaultScope Vault::scope() const {
    VaultScope s;
    s.status = access(false, [&](const Entries& rows) {
        for (const Entry& row : rows) {
            s.projects += row.kind == consent;
            s.lessons += row.kind == static_cast<unsigned char>(Kind::GitFix);
            s.golden_blocks += row.kind == static_cast<unsigned char>(Kind::GoldenBlock);
        }
        s.records = rows.size() - s.projects;
        return Status::Ok;
    });
    return s;
}

SearchResult Vault::search(View problem, std::size_t limit) const {
    SearchResult result;
    result.status = access(false, [&](const Entries& rows) {
        rank(rows, problem, limit, result.hits);
        return Status::Ok;
    });
    return result;
}

namespace {
template <class E, std::size_t N> std::string label(E value, const char* const (&names)[N]) {
    auto i = static_cast<std::size_t>(value);
    return i < N ? names[i] : "Unknown";
}

std::string label(Signature x) {
    return label(x, {"VerifiedPublisher", "UnsignedLocal", "SignatureInvalid", "Tampered"});
}

std::string label(Sandbox x) {
    return label(x, {"AppContainer", "Seatbelt", "SeccompBwrap", "Unsandboxed"});
}

std::string label(Regression x) {
    return label(x, {"Missing", "Passed", "Failed"});
}

std::string label(TrustBadgeState x) {
    return label(x, {"VerifiedGreen", "CautionAmber", "BlockedRed"});
}

std::string label(Status x) {
    return label(x, {"Ok", "Closed", "OptInRequired", "InvalidInput", "IoError", "CryptoError", "Tampered",
                     "AuthFailed"});
}

std::string quote(View text) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += digits[c >> 4];
            out += digits[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}
} // namespace

bool LocalAiTrustCard::network_violation() const {
    return verified_network_calls.value_or(0) > 0;
}

TrustBadgeState LocalAiTrustCard::badge() const {
    if ((signature != Signature::VerifiedPublisher && signature != Signature::UnsignedLocal) ||
        (sandbox != Sandbox::AppContainer && sandbox != Sandbox::Seatbelt &&
         sandbox != Sandbox::SeccompBwrap) ||
        network_violation() || vault.status == Status::Tampered || vault.status == Status::AuthFailed ||
        item634 == Regression::Failed || !hex(sha256, 64))
        return TrustBadgeState::BlockedRed;
    if (signature != Signature::VerifiedPublisher || !verified_network_calls || vault.status != Status::Ok ||
        item634 != Regression::Passed || !date(check_date) || !revision(check_sha) || model_name.empty() ||
        tier.empty())
        return TrustBadgeState::CautionAmber;
    return TrustBadgeState::VerifiedGreen;
}

std::string LocalAiTrustCard::plain_english() const {
    using std::to_string;
    return "Local AI trust badge " + label(badge()) + "\nModel " + quote(model_name) + ", tier " +
           quote(tier) + "\nSHA-256 " + quote(sha256) + "\nEd25519 " + label(signature) + ", OS sandbox " +
           label(sandbox) + "\nVerified network calls " +
           (verified_network_calls ? to_string(*verified_network_calls) : "unknown") +
           (network_violation() ? " (offline policy violation)" : "") + "\n.hrvault " + label(vault.status) +
           ", " + to_string(vault.projects) + " opted-in projects, " + to_string(vault.records) +
           " records, " + to_string(vault.lessons) + " Rev A to B lessons, " +
           to_string(vault.golden_blocks) + " golden blocks\nExclude project " + std::string(exclude_action) +
           " or wipe vault " + std::string(wipe_action) + "\nItem 634 zero-regression check " +
           label(item634) + ", date " + quote(check_date) + ", SHA " + quote(check_sha);
}

std::string LocalAiTrustCard::json() const {
    using std::to_string;
    return "{\"badge\":" + quote(label(badge())) + ",\"model_name\":" + quote(model_name) +
           ",\"tier\":" + quote(tier) + ",\"sha256\":" + quote(sha256) +
           ",\"ed25519\":" + quote(label(signature)) + ",\"sandbox\":" + quote(label(sandbox)) +
           ",\"verified_network_calls\":" +
           (verified_network_calls ? to_string(*verified_network_calls) : "null") +
           ",\"network_violation\":" + (network_violation() ? "true" : "false") +
           ",\"vault\":{\"status\":" + quote(label(vault.status)) +
           ",\"projects\":" + to_string(vault.projects) + ",\"records\":" + to_string(vault.records) +
           ",\"lessons\":" + to_string(vault.lessons) +
           ",\"golden_blocks\":" + to_string(vault.golden_blocks) + ",\"exclude\":" + quote(exclude_action) +
           ",\"wipe\":" + quote(wipe_action) + "},\"item634\":{\"status\":" + quote(label(item634)) +
           ",\"date\":" + quote(check_date) + ",\"sha\":" + quote(check_sha) + "}}";
}

} // namespace kr::ai_hrvault
