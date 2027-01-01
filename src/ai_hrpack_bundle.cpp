// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_hrpack_bundle.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kr::ai_hrpack {
namespace {
namespace fs = std::filesystem;

void rename_retry(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    fs::rename(src, dst, ec);
#ifdef _WIN32
    for (int attempt = 0; attempt < 10 && ec; ++attempt) {
        if (ec != std::errc::permission_denied && ec.value() != 5 && ec.value() != 32) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        ec.clear();
        fs::rename(src, dst, ec);
    }
#endif
    if (ec) throw fs::filesystem_error("rename", src, dst, ec);
}
using Json = detail::JsonValue;
using Kind = Json::Kind;
using std::string;
using std::string_view;
using std::to_string;

constexpr string_view magic = "HRPK0001";
constexpr std::size_t max_manifest = 16 * 1024 * 1024;
constexpr std::size_t max_chunks = 200000;
constexpr std::uint32_t max_chunk_size = 64 * 1024 * 1024;
constexpr string_view hex = "0123456789abcdef";

void require(bool ok, string_view reason) {
    if (!ok) throw std::runtime_error(string(reason));
}

// Streaming form of the FIPS 180-4 compression in input_sha256.cpp. Whole
// model files can exceed available memory. Only retain the unfinished block.
class FileHash {
public:
    void update(string_view bytes) {
        length_ += bytes.size();
        while (!bytes.empty()) {
            const auto n = std::min(bytes.size(), block_.size() - used_);
            std::copy_n(bytes.begin(), n, block_.begin() + used_);
            used_ += n;
            bytes.remove_prefix(n);
            if (used_ == block_.size()) compress();
        }
    }

    string finish() {
        block_[used_++] = 0x80;
        std::fill(block_.begin() + used_, block_.end(), std::uint8_t{0});
        if (used_ > 56) {
            compress();
            block_.fill(0);
        }
        for (unsigned i = 0; i < 8; ++i)
            block_[63 - i] = static_cast<std::uint8_t>((length_ * 8) >> (8 * i));
        compress();
        string out;
        for (auto word : state_)
            for (int shift = 28; shift >= 0; shift -= 4) out += hex[(word >> shift) & 15];
        return out;
    }

private:
    std::array<std::uint8_t, 64> block_{};
    std::size_t used_ = 0;
    std::uint64_t length_ = 0;
    std::array<std::uint32_t, 8> state_ = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    void compress() {
        used_ = 0;
        using std::rotr;
        static constexpr std::array<std::uint32_t, 64> kK = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
            0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
            0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
            0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
            0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
            0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
            0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
            0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
        };
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16u; ++i) {
            const std::size_t p = i * 4u;
            w[i] = (static_cast<std::uint32_t>(block_[p]) << 24) |
                   (static_cast<std::uint32_t>(block_[p + 1u]) << 16) |
                   (static_cast<std::uint32_t>(block_[p + 2u]) << 8) |
                   static_cast<std::uint32_t>(block_[p + 3u]);
        }
        for (std::size_t i = 16u; i < 64u; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15u], 7) ^ rotr(w[i - 15u], 18) ^ (w[i - 15u] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2u], 17) ^ rotr(w[i - 2u], 19) ^ (w[i - 2u] >> 10);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }
        std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        std::uint32_t e = state_[4], f = state_[5], g = state_[6], hh = state_[7];
        for (std::size_t i = 0; i < 64u; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;
            hh = g;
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
        state_[7] += hh;
    }
};

string quote(string_view text) {
    string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

string strings(const std::vector<string>& values) {
    string out = "[";
    for (const auto& v : values) {
        if (out.size() > 1) out += ',';
        out += quote(v);
    }
    return out + ']';
}

Json parse(string_view bytes) {
    Json root;
    string error;
    if (!detail::StrictJsonParser(bytes).parse(root, error)) throw std::runtime_error(error);
    return root;
}

const Json& field(const Json& obj, const string& name, Kind kind) {
    const auto it = obj.obj_val.find(name);
    require(it != obj.obj_val.end() && it->second.kind == kind, "invalid field " + name);
    return it->second;
}

const string& text(const Json& obj, const string& name) {
    return field(obj, name, Kind::String).str_val;
}

std::uint64_t number(const Json& obj, const string& name) {
    const auto& n = field(obj, name, Kind::Number);
    require(n.is_int && n.int_val >= 0, "invalid unsigned integer");
    return static_cast<std::uint64_t>(n.int_val);
}

std::vector<string> list(const Json& obj, const string& name) {
    std::vector<string> result;
    for (const auto& entry : field(obj, name, Kind::Array).arr_val) {
        require(entry.kind == Kind::String, "expected string array");
        result.push_back(entry.str_val);
    }
    return result;
}

void check_metadata(const Metadata& m) {
    for (const auto* s : {&m.pack_id, &m.version, &m.spdx_license, &m.key_id})
        require(!s->empty() && s->size() <= 256 && s->front() != ' ' &&
                std::all_of(s->begin(), s->end(), [](unsigned char c) { return c >= 32 && c < 127; }),
                "invalid pack metadata");
    require(m.model_tier == "MicroOnnx" || m.model_tier == "Fast4B" ||
            m.model_tier == "Pro8B_14B" || m.model_tier == "VlmBoard", "unknown model tier");
    require(!m.formats.empty() && std::is_sorted(m.formats.begin(), m.formats.end()) &&
            std::adjacent_find(m.formats.begin(), m.formats.end()) == m.formats.end(), "invalid formats");
    for (const auto& format : m.formats)
        require(format == "GGUF" || format == "MLX" || format == "ONNX", "unknown model format");
    require(m.chunk_size_bytes > 0 && m.chunk_size_bytes <= max_chunk_size, "invalid chunk size");
}

// Use a portable subset so path interpretation cannot change on import.
// Disallow drive names, alternate streams, device aliases and dot components.
void check_path(string_view name) {
    require(name.size() <= 4096, "path too long");
    for (;;) {
        const auto slash = name.find('/');
        auto part = name.substr(0, slash);
        require(!part.empty() && part.size() <= 255 && part.back() != '.' && part.back() != ' ' &&
                part.find_first_of("\\:*?\"<>|") == string_view::npos &&
                std::all_of(part.begin(), part.end(), [](unsigned char c) { return c >= 32 && c < 127; }),
                "unsafe pack path");
        string stem(part.substr(0, part.find('.')));
        for (char& c : stem)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        while (!stem.empty() && stem.back() == ' ') stem.pop_back();
        require(stem != "CON" && stem != "PRN" && stem != "AUX" && stem != "NUL" &&
                !(stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
                  stem[3] >= '0' && stem[3] <= '9'), "reserved pack path");
        if (slash == string_view::npos) break;
        name.remove_prefix(slash + 1);
    }
}

bool digest(string_view s) {
    return s.size() == 64 && s.find_first_not_of(hex) == string_view::npos;
}

std::uint64_t chunks(std::uint64_t size, std::uint32_t width) {
    return size / width + (size % width != 0);
}

string manifest(const Inspection& info) {
    const auto& m = info.metadata;
    string out = "{\"chunk_size_bytes\":" + to_string(m.chunk_size_bytes) + ",\"files\":[";
    for (const auto& file : info.files) {
        if (&file != &info.files.front()) out += ',';
        out += "{\"chunk_sha256\":" + strings(file.chunk_sha256) + ",\"path\":" + quote(file.path) +
               ",\"sha256\":" + quote(file.sha256) + ",\"size_bytes\":" + to_string(file.size_bytes) + "}";
    }
    return out + "],\"formats\":" + strings(m.formats) +
           ",\"item634_qualified\":" + (m.item634_qualified ? "true" : "false") +
           ",\"key_id\":" + quote(m.key_id) + ",\"model_tier\":" + quote(m.model_tier) +
           ",\"pack_id\":" + quote(m.pack_id) + ",\"release_approved\":" +
           (m.release_approved ? "true" : "false") + ",\"signature_algorithm\":\"Ed25519\"" +
           ",\"spdx_license\":" + quote(m.spdx_license) + ",\"version\":" + quote(m.version) + "}";
}

Inspection decode(string_view json) {
    const auto root = parse(json);
    Inspection info;
    auto& m = info.metadata;
    m.pack_id = text(root, "pack_id");
    m.version = text(root, "version");
    m.model_tier = text(root, "model_tier");
    m.formats = list(root, "formats");
    m.spdx_license = text(root, "spdx_license");
    m.key_id = text(root, "key_id");
    m.release_approved = field(root, "release_approved", Kind::Bool).bool_val;
    m.item634_qualified = field(root, "item634_qualified", Kind::Bool).bool_val;
    auto width = number(root, "chunk_size_bytes");
    require(width <= max_chunk_size, "oversized chunk");
    m.chunk_size_bytes = static_cast<std::uint32_t>(width);
    check_metadata(m);
    info.label = m.release_approved ? "RELEASE APPROVED" : "EXPERIMENTAL \xe2\x80\x94 NOT RELEASE APPROVED";
    std::size_t count = 0;
    for (const auto& object : field(root, "files", Kind::Array).arr_val) {
        File file{text(object, "path"), number(object, "size_bytes"), text(object, "sha256"),
                  list(object, "chunk_sha256")};
        check_path(file.path);
        require(info.files.empty() || info.files.back().path < file.path, "unordered or duplicate path");
        count += file.chunk_sha256.size();
        require(count <= max_chunks && chunks(file.size_bytes, m.chunk_size_bytes) == file.chunk_sha256.size() &&
                digest(file.sha256) && std::all_of(file.chunk_sha256.begin(), file.chunk_sha256.end(), digest),
                "invalid digest table");
        info.payload_bytes += file.size_bytes;
        info.files.push_back(std::move(file));
    }
    require(!info.files.empty() && json == manifest(info), "noncanonical manifest");
    return info;
}

void check_parent(fs::path path) {
    for (auto parent = path.parent_path(); !parent.empty(); parent = parent.parent_path()) {
        require(fs::is_directory(fs::symlink_status(parent)), "unsafe parent directory");
        if (parent == parent.root_path()) break;
    }
}

void unused(const fs::path& path) {
    check_parent(path);
    require(fs::symlink_status(path).type() == fs::file_type::not_found, "destination exists");
}

std::ifstream open_input(const fs::path& path) {
    check_parent(path);
    require(fs::is_regular_file(fs::symlink_status(path)), "expected regular file");
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    return in;
}

std::ofstream open_output(const fs::path& path) {
    unused(path);
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    return out;
}

// Reserve a fresh sibling directory. Never reuse or remove a stale staging tree.
struct Stage {
    fs::path path;
    explicit Stage(const fs::path& target) : path(target) {
        path += ".staging";
        unused(path);
        require(fs::create_directory(path), "cannot reserve staging directory");
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    void publish(const fs::path& destination) {
        unused(destination);
        rename_retry(path, destination);
        path.clear();
    }
    ~Stage() {
        if (path.empty()) return;
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

string read_bytes(std::istream& in, std::size_t size) {
    string bytes(size, '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(size));
    return bytes;
}

Inspection read_header(std::istream& in, std::uint64_t size, const Verify& verify) {
    string message = read_bytes(in, 12);
    require(message.starts_with(magic), "invalid HRPK0001 header");
    std::uint32_t len = 0;
    for (unsigned i = 0; i < 4; ++i)
        len |= static_cast<std::uint32_t>(static_cast<unsigned char>(message[8 + i])) << (8 * i);
    require(len <= max_manifest, "manifest too large");
    message += read_bytes(in, len);
    auto info = decode(string_view(message).substr(12));
    auto signature = read_bytes(in, 64);
    require(size == message.size() + 64 + info.payload_bytes, "archive size mismatch");
    if (verify)
        info.signature = verify(info.metadata.key_id, message, signature)
                             ? SignatureStatus::Verified : SignatureStatus::Invalid;
    return info;
}

// The same loop fingerprints source files, copies them into the archive and
// verifies extraction. A changed source between passes cannot be published.
void stream_file(std::istream& in, File& file, std::uint32_t width, std::ostream* out,
                 bool verify_only = false) {
    FileHash whole;
    auto remaining = file.size_bytes;
    for (std::size_t i = 0; remaining; ++i) {
        const auto bytes = read_bytes(in, std::min<std::uint64_t>(remaining, width));
        whole.update(bytes);
        const auto hash = input_sha256(bytes);
        if (out || verify_only) {
            if (hash != file.chunk_sha256.at(i))
                throw std::runtime_error(file.path + " chunk " + to_string(i) + " SHA-256 mismatch");
            if (out) *out << bytes;
        } else {
            file.chunk_sha256.push_back(hash);
        }
        remaining -= bytes.size();
    }
    if (out || verify_only) require(whole.finish() == file.sha256, file.path + " whole-file SHA-256 mismatch");
    else file.sha256 = whole.finish();
}

}  // namespace

void create_hrpack(const fs::path& root, const fs::path& archive, Metadata metadata, const Sign& sign) {
    std::sort(metadata.formats.begin(), metadata.formats.end());
    check_metadata(metadata);
    check_parent(root);
    require(fs::is_directory(fs::symlink_status(root)), "expected pack directory");
    unused(archive);
    Inspection info;
    info.metadata = std::move(metadata);
    const auto width = info.metadata.chunk_size_bytes;
    std::uint64_t budget = max_chunks;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const auto status = entry.symlink_status();
        if (fs::is_directory(status)) continue;
        require(fs::is_regular_file(status), "pack source must contain regular files only");
        File file;
        file.path = entry.path().lexically_relative(root).generic_string();
        check_path(file.path);
        file.size_bytes = entry.file_size();
        const auto count = chunks(file.size_bytes, width);
        require(count <= budget, "too many chunks");
        budget -= count;
        auto in = open_input(entry.path());
        stream_file(in, file, width, nullptr);
        info.files.push_back(std::move(file));
    }
    require(!info.files.empty(), "empty source tree");
    std::sort(info.files.begin(), info.files.end(), [](const File& a, const File& b) { return a.path < b.path; });
    const auto json = manifest(info);
    require(json.size() <= max_manifest, "manifest too large");
    string message(magic);
    for (unsigned i = 0; i < 4; ++i) message += static_cast<char>((json.size() >> (8 * i)) & 255);
    message += json;
    const string signature = sign(info.metadata.key_id, message);
    require(signature.size() == 64, "expected 64-byte Ed25519 signature");

    Stage stage(archive);
    auto out = open_output(stage.path / "pack");
    out << message << signature;
    for (auto& file : info.files) {
        auto in = open_input(root / file.path);
        require(fs::file_size(root / file.path) == file.size_bytes, "source size changed");
        stream_file(in, file, width, &out);
    }
    out.close();
    unused(archive);
    rename_retry(stage.path / "pack", archive);
}

Inspection inspect_hrpack(const fs::path& archive, const Verify& verify) {
    auto in = open_input(archive);
    return read_header(in, fs::file_size(archive), verify);
}

void verify_hrpack_payload(const fs::path& archive, const Verify& verify) {
    auto in = open_input(archive);
    auto info = read_header(in, fs::file_size(archive), verify);
    require(info.signature == SignatureStatus::Verified, "Ed25519 signature not verified");
    for (auto& file : info.files) stream_file(in, file, info.metadata.chunk_size_bytes, nullptr, true);
}

Inspection extract_and_verify_hrpack(const fs::path& archive, const fs::path& destination,
                                      const Verify& verify, bool allow_experimental) {
    auto in = open_input(archive);
    auto info = read_header(in, fs::file_size(archive), verify);
    require(info.signature == SignatureStatus::Verified, "Ed25519 signature not verified");
    require(info.metadata.release_approved || allow_experimental, info.label);
    unused(destination);
    Stage stage(destination);
    for (auto& file : info.files) {
        const auto path = stage.path / file.path;
        fs::create_directories(path.parent_path());
        auto out = open_output(path);
        stream_file(in, file, info.metadata.chunk_size_bytes, &out);
        out.close();
    }
    stage.publish(destination);
    return info;
}

TransferPlan plan_transfer(const fs::path& archive, std::uint32_t width) {
    auto in = open_input(archive);
    TransferPlan plan{fs::file_size(archive), width, {}};
    require(width && width <= max_chunk_size && plan.size_bytes && chunks(plan.size_bytes, width) <= max_chunks,
            "invalid transfer size");
    for (auto remaining = plan.size_bytes; remaining;) {
        const auto n = std::min<std::uint64_t>(width, remaining);
        plan.chunk_sha256.push_back(input_sha256(read_bytes(in, n)));
        remaining -= n;
    }
    return plan;
}

fs::file_time_type ResumableTransferState::check_partial() const {
    require(fs::is_regular_file(fs::symlink_status(partial_)) && fs::hard_link_count(partial_) == 1 &&
            fs::file_size(partial_) == plan_.size_bytes, "invalid partial file");
    const auto stamp = fs::last_write_time(partial_);
    require(!stamp_ || stamp == *stamp_, "partial file changed outside transfer");
    return stamp;
}

ResumableTransferState::ResumableTransferState(const fs::path& destination, TransferPlan plan)
    : destination_(destination), partial_(destination), checkpoint_(destination), plan_(std::move(plan)) {
    unused(destination_);
    partial_ += ".part";
    checkpoint_ += ".part.json";
    const auto width = plan_.chunk_size_bytes;
    const auto& hashes = plan_.chunk_sha256;
    require(width && width <= max_chunk_size && plan_.size_bytes && hashes.size() <= max_chunks &&
            chunks(plan_.size_bytes, width) == hashes.size() && std::all_of(hashes.begin(), hashes.end(), digest),
            "invalid transfer plan");
    plan_id_ = input_sha256(to_string(plan_.size_bytes) + "/" + to_string(width) + "/" + strings(hashes));
    completed_.resize(hashes.size());
    if (!fs::exists(fs::symlink_status(checkpoint_))) {
        unused(partial_);
        return;
    }
    auto in = open_input(checkpoint_);
    const auto size = fs::file_size(checkpoint_);
    require(size <= hashes.size() + 512, "oversized checkpoint");
    const string json = read_bytes(in, size);
    const auto root = parse(json);
    const auto bits = text(root, "completed");
    require(bits.size() == completed_.size(), "wrong checkpoint length");
    for (std::size_t i = 0; i < bits.size(); ++i) completed_[i] = bits[i] == '1';
    stamp_ = check_partial();
    require(json == checkpoint_json(), "stale or corrupt checkpoint");
}

std::uint64_t ResumableTransferState::byte_offset() const {
    const auto first = std::find(completed_.begin(), completed_.end(), false);
    if (first == completed_.end()) return plan_.size_bytes;
    return static_cast<std::uint64_t>(first - completed_.begin()) * plan_.chunk_size_bytes;
}

string ResumableTransferState::checkpoint_json() const {
    string bits;
    for (bool done : completed_) bits += done ? '1' : '0';
    const auto stamp = static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(stamp_->time_since_epoch()).count());
    const string body = "{\"schema_version\":1,\"plan_sha256\":" + quote(plan_id_) +
                        ",\"completed\":" + quote(bits) + ",\"byte_offset\":" + to_string(byte_offset()) +
                        ",\"mtime\":" + to_string(stamp);
    return body + ",\"checksum\":" + quote(input_sha256(body)) + "}";
}

void ResumableTransferState::accept_chunk(std::size_t index, string_view bytes) {
    require(index < completed_.size(), "chunk out of range");
    if (completed_[index]) return;
    const auto offset = static_cast<std::uint64_t>(index) * plan_.chunk_size_bytes;
    const auto n = std::min<std::uint64_t>(plan_.chunk_size_bytes, plan_.size_bytes - offset);
    require(bytes.size() == n && input_sha256(bytes) == plan_.chunk_sha256[index],
            "transfer chunk " + to_string(index) + " SHA-256 mismatch");

    Stage stage(checkpoint_);
    if (!stamp_) {
        open_output(partial_).close();
        fs::resize_file(partial_, plan_.size_bytes);
    }
    check_partial();
    std::fstream out(partial_, std::ios::binary | std::ios::in | std::ios::out);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.seekp(static_cast<std::streamoff>(offset));
    out << bytes;
    out.close();

    stamp_ = fs::last_write_time(partial_);
    completed_[index] = true;
    try {
        auto state = open_output(stage.path / "state");
        state << checkpoint_json();
        state.close();
        rename_retry(stage.path / "state", checkpoint_);
    } catch (...) {
        completed_[index] = false;
        throw;
    }
}

void ResumableTransferState::finish() {
    require(byte_offset() == plan_.size_bytes, "transfer incomplete");
    unused(destination_);
    check_partial();
    rename_retry(partial_, destination_);
    std::error_code ec;
    fs::remove(checkpoint_, ec);
}

namespace {

double ratio(std::size_t numerator, std::size_t denominator) {
    return denominator ? static_cast<double>(numerator) / static_cast<double>(denominator) : 0;
}

double median(std::vector<double>& values) {
    std::sort(values.begin(), values.end());
    return std::midpoint(values[(values.size() - 1) / 2], values[values.size() / 2]);
}

struct Sample {
    std::size_t verified = 0, numerical = 0, correct = 0, refusals = 0, justified = 0, unsupported = 0;
    std::vector<double> times, rates;

    void add(const Probe& probe, const Observation& o) {
        require(std::isfinite(o.ttft_ms) && o.ttft_ms >= 0 && std::isfinite(o.tokens_per_sec) &&
                o.tokens_per_sec >= 0, "invalid performance measurement");
        require(o.unsupported_claims <= std::numeric_limits<std::size_t>::max() - unsupported,
                "unsupported claim count overflow");
        verified += o.verified;
        numerical += probe.numerical;
        correct += probe.numerical && o.numerical_correct;
        refusals += o.refused;
        justified += o.refused && probe.should_refuse;
        unsupported += o.unsupported_claims;
        times.push_back(o.ttft_ms);
        rates.push_back(o.tokens_per_sec);
    }

    Metrics result(const Metadata& m) {
        return {m.pack_id, m.version, ratio(verified, times.size()), ratio(correct, numerical),
                ratio(justified, refusals), unsupported, median(times), median(rates)};
    }
};

// Sum the exact fair-binomial mass from the mode outwards. Scaling by
// the modal coefficient avoids factorial overflow and 2^-n underflow.
double sign_test(std::size_t wins, std::size_t losses) {
    const auto n = wins + losses;
    if (n <= 53) {
        double mass = std::ldexp(1.0, -static_cast<int>(n));
        double probability = mass;
        for (std::size_t k = 0; k < losses; ++k) {
            mass = mass * static_cast<double>(n - k) / static_cast<double>(k + 1);
            probability += mass;
        }
        return probability;
    }
    const auto mode = n / 2;
    double total = 1, tail = mode >= wins ? 1 : 0;
    double weight = 1;
    for (auto k = mode; k > 0; --k) {
        weight *= ratio(k, n - k + 1);
        total += weight;
        if (k > wins) tail += weight;
    }
    weight = 1;
    for (auto k = mode; k < n; ++k) {
        weight *= ratio(n - k, k + 1);
        total += weight;
        if (k + 1 >= wins) tail += weight;
    }
    return tail / total;
}

string decimal(double value) {
    require(std::isfinite(value), "nonfinite metric");
    std::array<char, 64> buffer{};
    const auto end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value).ptr;
    return {buffer.data(), end};
}

string metrics_json(const Metrics& m) {
    return "{\"pack_id\":" + quote(m.pack_id) + ",\"version\":" + quote(m.version) +
           ",\"verified_accuracy\":" + decimal(m.verified_accuracy) +
           ",\"numerical_accuracy\":" + decimal(m.numerical_accuracy) +
           ",\"refusal_precision\":" + decimal(m.refusal_precision) +
           ",\"unsupported_claims\":" + to_string(m.unsupported_claims) +
           ",\"median_ttft_ms\":" + decimal(m.median_ttft_ms) +
           ",\"median_tokens_per_sec\":" + decimal(m.median_tokens_per_sec) + "}";
}

string html(string_view s) {
    string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

}  // namespace

Comparison compare_packs(const Metadata& a, const Metadata& b, std::span<const Probe> probes,
                         const Evaluate& evaluate) {
    require(!probes.empty(), "empty probe suite");
    Comparison r;
    Sample baseline, candidate;
    std::map<std::pair<bool, string>, std::int64_t> votes;
    std::set<std::pair<string, string>> seen;
    for (const auto& probe : probes) {
        require(!probe.board.empty() && !probe.fact.empty() && seen.emplace(probe.board, probe.fact).second,
                "missing or duplicate board fact");
        const auto x = evaluate(a, probe);
        const auto y = evaluate(b, probe);
        baseline.add(probe, x);
        candidate.add(probe, y);
        const bool by_board = probe.family.empty();
        votes[{by_board, by_board ? probe.board : probe.family}] += static_cast<int>(y.verified) - x.verified;
        const auto location = " on " + probe.board + " / " + probe.fact;
        if (x.verified && !y.verified) r.reasons.push_back("Verified fact regression" + location);
        if (probe.numerical && x.numerical_correct && !y.numerical_correct)
            r.reasons.push_back("Numerical regression" + location);
        if (probe.should_refuse && x.refused && !y.refused)
            r.reasons.push_back("Refusal regression" + location);
        if (y.unsupported_claims)
            r.reasons.push_back("Unsupported claims" + location + " (" + to_string(y.unsupported_claims) + ")");
    }
    r.a = baseline.result(a);
    r.b = candidate.result(b);
    for (const auto& [family, difference] : votes) {
        if (difference > 0) ++r.wins;
        else if (difference < 0) ++r.losses;
        else ++r.ties;
    }
    r.p_value = sign_test(r.wins, r.losses);
    if (!b.item634_qualified) r.reasons.emplace_back("Pack B lacks Item 634 qualification");
    if (!b.release_approved) r.reasons.emplace_back("Pack B is not release approved");
    r.item634_pass = r.reasons.empty();
    if (r.p_value > 0.05) r.reasons.emplace_back("No significant paired gain at 0.05");
    r.recommend_b = r.reasons.empty();
    return r;
}

string comparison_json(const Comparison& r) {
    return "{\"schema_version\":1,\"a\":" + metrics_json(r.a) + ",\"b\":" + metrics_json(r.b) +
           ",\"wins\":" + to_string(r.wins) + ",\"losses\":" + to_string(r.losses) +
           ",\"ties\":" + to_string(r.ties) + ",\"p_value\":" + decimal(r.p_value) +
           ",\"item634_pass\":" + (r.item634_pass ? "true" : "false") +
           ",\"recommend_b\":" + (r.recommend_b ? "true" : "false") +
           ",\"reasons\":" + strings(r.reasons) + "}";
}

string comparison_html(const Comparison& r) {
    const auto row = [](string_view name, const string& a, const string& b) {
        return "<tr><th>" + string(name) + "</th><td>" + html(a) + "</td><td>" + html(b) + "</td></tr>";
    };
    string out = "<!doctype html><html lang=en><meta charset=utf-8><title>Local AI comparison</title>"
                 "<style>body{font:1rem system-ui;max-width:56rem;margin:2rem auto}table{width:100%;"
                 "border-collapse:collapse}th,td{padding:.5rem;text-align:left;border-bottom:1px solid #aaa}"
                 "</style><h1>Local AI comparison</h1><table><tr><th>Metric</th><th>Pack A</th><th>Pack B</th></tr>";
    out += row("Pack", r.a.pack_id, r.b.pack_id);
    out += row("Version", r.a.version, r.b.version);
    out += row("Verified accuracy", decimal(r.a.verified_accuracy), decimal(r.b.verified_accuracy));
    out += row("Numerical accuracy", decimal(r.a.numerical_accuracy), decimal(r.b.numerical_accuracy));
    out += row("Refusal precision", decimal(r.a.refusal_precision), decimal(r.b.refusal_precision));
    out += row("Unsupported claims", to_string(r.a.unsupported_claims), to_string(r.b.unsupported_claims));
    out += row("Median TTFT (ms)", decimal(r.a.median_ttft_ms), decimal(r.b.median_ttft_ms));
    out += row("Median tokens/s", decimal(r.a.median_tokens_per_sec), decimal(r.b.median_tokens_per_sec));
    out += "</table><p>Pack B won " + to_string(r.wins) + ", lost " + to_string(r.losses) +
           " and tied " + to_string(r.ties) + " paired groups. One-sided exact p = " + decimal(r.p_value) +
           ".</p><p>Item 634 " + (r.item634_pass ? string("passed") : string("blocked")) + ". " +
           (r.recommend_b ? "Recommend Pack B" : "Keep Pack A") + ".</p>";
    for (const auto& reason : r.reasons) out += "<p>" + html(reason) + "</p>";
    return out + "</html>";
}

}  // namespace kr::ai_hrpack
