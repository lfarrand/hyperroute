// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_hrvault_memory.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <openssl/evp.h>

#include <cstdlib>
#include <fstream>
#include <memory>
#include <random>

namespace {
using namespace kr::ai_hrvault;
using S = VaultStatus;
namespace fs = std::filesystem;
constexpr auto password = "local test phrase";
const std::string sha(40, 'a');
const std::string digest(64, 'b');

struct Temp {
    fs::path dir = fs::temp_directory_path() / ("hrvault-" + std::to_string(std::random_device{}()));
    fs::path file = dir / "private.hrvault";

    Temp() { REQUIRE(fs::create_directory(dir)); }

    ~Temp() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    void git(std::string args) const {
        // Fixed test commands. Never interpolate project files or commit text.
        auto path = dir.string();
        REQUIRE(path.find_first_of("\"$%\x60!\n\r") == std::string::npos);
        std::string cmd = "git -C \"" + path +
                          "\" -c user.name=Test -c user.email=test@example.invalid "
                          "-c core.hooksPath=.no-hooks -c commit.gpgsign=false -c core.autocrlf=false " +
                          args;
        REQUIRE(std::system(cmd.c_str()) == 0);
    }
};

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

void write(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary);
    out << data;
    out.close();
    REQUIRE(out.good());
}

Source board(std::string_view id) {
    return {.kind = Kind::Project,
            .project_id = id,
            .file_path = "main.kicad_pcb",
            .commit_sha = sha,
            .snippet = "STM32HSE crystal layout",
            .tags = "tight-loop",
            .topology = "parallel resonator",
            .rails = "VDD33",
            .key_ics = "STM32F4",
            .footprints = "LQFP64"};
}

Source golden() {
    return {.kind = Kind::GoldenBlock,
            .project_id = "adapter",
            .file_path = "front.kicad_sch",
            .commit_sha = digest,
            .snippet = "Verified USB-C PD front end",
            .tags = "ESD clamp",
            .topology = "TVS to chassis",
            .verification = "Passed contact discharge at 8 kV"};
}

// Independent reader for checking the exact authenticated frame bytes,
// including any bytes that a search or scope implementation might ignore.
std::string plaintext(std::string file) {
    REQUIRE(file.size() >= 52);
    auto* raw = reinterpret_cast<unsigned char*>(file.data());
    std::array<unsigned char, 32> key{};
    REQUIRE(PKCS5_PBKDF2_HMAC(password, -1, raw + 8, 16, 600000, EVP_sha256(), 32, key.data()) == 1);
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                        EVP_CIPHER_CTX_free);
    REQUIRE(ctx);
    REQUIRE(EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.data(), raw + 24) == 1);
    int n = 0;
    REQUIRE(EVP_DecryptUpdate(ctx.get(), nullptr, &n, raw, 36) == 1);
    const int size = static_cast<int>(file.size() - 52);
    std::string result(size + 16, '\0');
    auto* dst = reinterpret_cast<unsigned char*>(result.data());
    REQUIRE(EVP_DecryptUpdate(ctx.get(), dst, &n, raw + 36, size) == 1);
    REQUIRE(n == size);
    REQUIRE(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, 16, raw + 36 + size) == 1);
    REQUIRE(EVP_DecryptFinal_ex(ctx.get(), dst + n, &n) == 1);
    result.resize(size);
    return result;
}

TEST_CASE("hrvault authenticates every bit and never returns stale records", "[hrvault]") {
    Temp t;
    Vault vault(t.file);
    CHECK(vault.scope().status == S::Closed);
    CHECK(vault.open(password) == S::IoError);
    CHECK(vault.create("") == S::InvalidInput);
    REQUIRE(vault.create(password, Vault::TestHeader{}) == S::Ok);
    Vault twin(t.dir / "twin");
    REQUIRE(twin.create(password, Vault::TestHeader{}) == S::Ok);
    CHECK(read(t.file) == read(t.dir / "twin"));
    CHECK(vault.create(password) == S::IoError);
    REQUIRE(vault.open(password) == S::Ok);
    REQUIRE(vault.opt_in("secret") == S::Ok);
    REQUIRE(vault.index(board("secret")) == S::Ok);
    const auto bytes = read(t.file);
    CHECK(bytes.starts_with("HRVLT001"));
    CHECK(bytes.find("secret") == std::string::npos);
    CHECK(bytes.find("STM32") == std::string::npos);
    CHECK(vault.open("") == S::AuthFailed);
    CHECK(vault.search("crystal").hits.empty());
    REQUIRE(vault.open("wrong key") == S::AuthFailed);
    CHECK(vault.search("crystal").hits.empty());
    CHECK(vault.scope().records == 0);
    CHECK(vault.wipe_vault() == S::AuthFailed);
    REQUIRE(vault.open(password) == S::Ok);
    REQUIRE(vault.search("crystal").hits.size() == 1);
    for (std::size_t bit = 0; bit < bytes.size() * 8; ++bit) {
        CAPTURE(bit);
        auto changed = bytes;
        changed[bit / 8] ^= static_cast<char>(1u << (bit % 8));
        write(t.file, changed);
        auto r = vault.search("crystal");
        REQUIRE((r.status == S::Tampered || r.status == S::AuthFailed));
        REQUIRE(r.hits.empty());
    }
    CHECK(vault.open(password) == S::AuthFailed);
    CHECK(vault.scope().projects == 0);
    for (auto bad : {bytes.substr(0, 30), bytes.substr(0, bytes.size() - 1), bytes + "x"}) {
        write(t.file, bad);
        CHECK(vault.open(password) == (bad.size() < 52 ? S::Tampered : S::AuthFailed));
        CHECK(vault.search("crystal").hits.empty());
    }
}

TEST_CASE("hrvault requires opt-in for each source and ranks deterministically", "[hrvault]") {
    Temp t;
    Vault v(t.file);
    REQUIRE(v.create(password) == S::Ok);
    CHECK(v.opt_in("") == S::InvalidInput);
    for (auto kind : {Kind::Project, Kind::GitFix, Kind::LabNote, Kind::GoldenBlock}) {
        Source s = board("sensor");
        s.kind = kind;
        CHECK(v.index(s) == S::OptInRequired);
    }
    REQUIRE(v.opt_in("sensor") == S::Ok);
    REQUIRE(v.opt_in("sensor") == S::Ok);
    CHECK(v.index(golden()) == S::OptInRequired);
    CHECK(v.exclude_project("Sensor") == S::OptInRequired);
    CHECK(v.scope().projects == 1);
    auto bad = board("sensor");
    bad.commit_sha = "bad";
    CHECK(v.index(bad) == S::InvalidInput);
    REQUIRE(v.index(board("sensor")) == S::Ok);
    Source note{.kind = Kind::LabNote,
                .project_id = "sensor",
                .file_path = "bringup.md",
                .snippet = "USB-C probe ringing"};
    REQUIRE(v.index(note) == S::Ok);
    REQUIRE(v.opt_in("adapter") == S::Ok);
    bad = golden();
    bad.verification = {};
    CHECK(v.index(bad) == S::InvalidInput);
    REQUIRE(v.index(golden()) == S::Ok);
    REQUIRE(v.open(password) == S::Ok);
    CHECK(v.scope().golden_blocks == 1);
    CHECK(v.scope().records == 3);
    auto hits = v.search("usb-c ESD clamp").hits;
    REQUIRE(hits.size() == 2);
    CHECK(hits[0].score > hits[1].score);
    CHECK(hits[0].kind == Kind::GoldenBlock);
    CHECK(hits[0].requires_explicit_preview_and_approval);
    CHECK(hits[0].file_path == golden().file_path);
    CHECK(hits[0].project_id == "adapter");
    CHECK(hits[0].commit_sha == digest);
    CHECK(hits[0].snippet == golden().snippet);
    CHECK(hits[0].verification == golden().verification);
    CHECK(hits[1].kind == Kind::LabNote);
    auto first = v.search("USB-C ESD clamp", 1);
    REQUIRE(first.hits.size() == 1);
    CHECK(first.hits.front().score == hits[0].score);
    CHECK(v.search("TVS").hits.size() == 1);
    CHECK(v.search("USB", 0).hits.empty());
    CHECK(v.search("!!!").hits.empty());
    CHECK(v.search("unrelated").hits.empty());
    note.file_path = "second.md";
    REQUIRE(v.index(note) == S::Ok);
    auto tied = v.search("ringing");
    REQUIRE(tied.hits.size() == 2);
    CHECK(tied.hits[0].score == tied.hits[1].score);
    CHECK(tied.hits[0].file_path == "bringup.md");
    for (auto term : {"VDD33", "STM32F4", "LQFP64", "tight", "STM32HSE crystal layout"}) {
        auto match = v.search(term);
        REQUIRE(match.hits.size() == 1);
        CHECK(match.hits[0].file_path == "main.kicad_pcb");
    }
}

TEST_CASE("hrvault indexes a local Rev A to Rev B patch with exact provenance", "[hrvault]") {
    Temp t;
    t.git("init -q");
    auto pcb = t.dir / "buck.kicad_pcb";
    write(pcb, "(kicad_pcb\n  (net 1 \"SW\")\n  (property \"Reference\" \"R1\")\n"
               "  (property \"Value\" \"10k\")\n  (clearance 0.1)\n)\n");
    t.git("add buck.kicad_pcb");
    t.git("commit -qm RevA");
    write(pcb, "(kicad_pcb\n  (net 1 \"SW_DAMP\")\n  (property \"Reference\" \"R3\")\n"
               "  (property \"Value\" \"22k\")\n  (clearance 0.3)\n)\n");
    t.git("commit -qam \"Buck ringing from parasitic loop inductance\"");
    auto git_output = [&](std::string args) {
        auto target = (t.dir / "output").string();
        t.git(args + " > \"" + target + "\"");
        return read(target);
    };
    auto patch = git_output("diff --no-color --no-ext-diff HEAD~1 HEAD -- buck.kicad_pcb");
    auto metadata = git_output("log -1 --format=%H%n%aI%n%s");
    auto next = [&]() {
        auto line = metadata.substr(0, metadata.find('\n'));
        metadata.erase(0, line.size() + 1);
        return line;
    };
    auto commit = next(), when = next(), why = next();
    Source fix{.kind = Kind::GitFix,
               .project_id = "power",
               .file_path = "buck.kicad_pcb",
               .commit_sha = commit,
               .snippet = patch,
               .author_date = when,
               .rationale = why};
    Vault vault(t.file);
    REQUIRE(vault.create(password) == S::Ok);
    CHECK(vault.index(fix) == S::OptInRequired);
    REQUIRE(vault.opt_in("power") == S::Ok);
    for (auto invalid : {"no hunk", "@@ hunk\n context", "@@ -1 +1 @@\n+change\ndiff --git a/x b/x"}) {
        auto bad = fix;
        bad.snippet = invalid;
        CHECK(vault.index(bad) == S::InvalidInput);
    }
    auto mismatch = fix;
    mismatch.file_path = "unrelated.kicad_pcb";
    CHECK(vault.index(mismatch) == S::InvalidInput);
    REQUIRE(vault.index(fix) == S::Ok);
    REQUIRE(vault.open(password) == S::Ok);
    CHECK(vault.scope().lessons == 1);
    auto hits = vault.search("Rev A buck ringing fix").hits;
    REQUIRE(hits.size() == 1);
    auto& h = hits.front();
    CHECK(h.project_id == "power");
    CHECK(h.file_path == "buck.kicad_pcb");
    CHECK(h.commit_sha == commit);
    CHECK(h.snippet == patch);
    CHECK(h.author_date == when);
    CHECK(h.rationale == why);
    CHECK(h.requires_explicit_preview_and_approval);
    using F = EcoChange::Field;
    std::vector<EcoChange> expected{{F::Net, false, "SW"},     {F::Component, false, "R1"},
                                    {F::Value, false, "10k"},  {F::Clearance, false, "0.1"},
                                    {F::Net, true, "SW_DAMP"}, {F::Component, true, "R3"},
                                    {F::Value, true, "22k"},   {F::Clearance, true, "0.3"}};
    CHECK(h.changes == expected);
    fix.snippet =
        "@@ -1 +1 @@\n-(net 1)\n+(footprint \"QFN\" (property \"Value\" \"A\\\"B\") (net 2 \"OUT\"))";
    REQUIRE(vault.index(fix) == S::Ok);
    auto nested = vault.search("QFN");
    REQUIRE(nested.hits.size() == 1);
    expected = {
        {F::Net, false, "1"}, {F::Component, true, "QFN"}, {F::Value, true, "A\\\"B"}, {F::Net, true, "OUT"}};
    CHECK(nested.hits.front().changes == expected);
    REQUIRE(vault.exclude_project("power") == S::Ok);
    CHECK(vault.search("SW_DAMP ringing R3").hits.empty());
    CHECK(plaintext(read(t.file)).empty());
}

TEST_CASE("hrvault exclusion rewrites only survivors and wipe leaves no payload", "[hrvault]") {
    Temp t;
    Vault v(t.file), reader(t.file), control(t.dir / "control");
    REQUIRE(v.create(password) == S::Ok);
    REQUIRE(v.opt_in("secret-sensor") == S::Ok);
    REQUIRE(v.index(board("secret-sensor")) == S::Ok);
    REQUIRE(v.opt_in("adapter") == S::Ok);
    REQUIRE(v.index(golden()) == S::Ok);
    REQUIRE(reader.open(password) == S::Ok);
#ifndef _WIN32
    CHECK((fs::status(t.file).permissions() & (fs::perms::group_all | fs::perms::others_all)) ==
          fs::perms::none);
#endif
    const auto before = read(t.file);
    auto pending = fs::path(t.file.string() + ".pending");
    write(pending, "busy");
    CHECK(v.exclude_project("secret-sensor") == S::IoError);
    CHECK(read(pending) == "busy");
    CHECK(read(t.file) == before);
    fs::remove(pending);
    REQUIRE(v.exclude_project("secret-sensor") == S::Ok);
    CHECK_FALSE(fs::exists(pending));
    CHECK(v.scope().projects == 1);
    CHECK(v.scope().records == 1);
    CHECK(v.index(board("secret-sensor")) == S::OptInRequired);
    CHECK(reader.search("crystal tight VDD33 LQFP64").hits.empty());
    CHECK(reader.search("ESD").hits.size() == 1);
    const auto after = read(t.file);
    CHECK(before.substr(24, 12) != after.substr(24, 12));
    REQUIRE(control.create(password) == S::Ok);
    REQUIRE(control.opt_in("adapter") == S::Ok);
    REQUIRE(control.index(golden()) == S::Ok);
    auto frames = plaintext(after);
    CHECK(frames == plaintext(read(t.dir / "control")));
    for (std::string term :
         std::vector<std::string>{"secret-sensor", sha, "VDD33", "tight-loop", "STM32HSE"}) {
        CHECK(after.find(term) == std::string::npos);
        CHECK(frames.find(term) == std::string::npos);
    }
    REQUIRE(v.wipe_vault() == S::Ok);
    REQUIRE(v.open(password) == S::Ok);
    CHECK(v.scope().projects == 0);
    CHECK(v.scope().records == 0);
    CHECK(v.scope().golden_blocks == 0);
    CHECK(v.index(golden()) == S::OptInRequired);
    CHECK(reader.search("ESD").hits.empty());
    CHECK(read(t.file).size() == 52);
    CHECK(plaintext(read(t.file)).empty());
    CHECK_FALSE(fs::exists(pending));
}

LocalAiTrustCard verified() {
    return {"Model \"A\"\n\\",
            "small",
            digest,
            Signature::VerifiedPublisher,
            Sandbox::Seatbelt,
            0,
            {S::Ok, 3, 4, 5, 10},
            Regression::Passed,
            "2026-12-30",
            sha};
}

TEST_CASE("local AI trust badge requires independent affirmative evidence", "[hrvault]") {
    using B = TrustBadgeState;
    auto c = verified();
    for (auto sig : {Signature::VerifiedPublisher, Signature::UnsignedLocal, Signature::SignatureInvalid,
                     Signature::Tampered})
        for (auto os :
             {Sandbox::AppContainer, Sandbox::Seatbelt, Sandbox::SeccompBwrap, Sandbox::Unsandboxed})
            for (auto calls : {std::optional<std::uint64_t>{}, std::optional<std::uint64_t>{0},
                               std::optional<std::uint64_t>{8}})
                for (auto status : {S::Ok, S::Tampered, S::AuthFailed, S::Closed, S::IoError})
                    for (auto check : {Regression::Passed, Regression::Missing, Regression::Failed}) {
                        c.signature = sig;
                        c.sandbox = os;
                        c.verified_network_calls = calls;
                        c.vault.status = status;
                        c.item634 = check;
                        bool green = sig == Signature::VerifiedPublisher && os != Sandbox::Unsandboxed &&
                                     calls == 0 && status == S::Ok && check == Regression::Passed;
                        CHECK((c.badge() == B::VerifiedGreen) == green);
                        CHECK(c.network_violation() == (calls == 8));
                        if (sig == Signature::Tampered || sig == Signature::SignatureInvalid ||
                            os == Sandbox::Unsandboxed || calls == 8 || status == S::Tampered ||
                            status == S::AuthFailed || check == Regression::Failed)
                            CHECK(c.badge() == B::BlockedRed);
                    }
    c = verified();
    c.sha256[1] = 'x';
    CHECK(c.badge() == B::BlockedRed);
    c.sha256 = sha;
    CHECK(c.badge() == B::BlockedRed);
    c = verified();
    c.check_sha.clear();
    CHECK(c.badge() == B::CautionAmber);
    c = verified();
    for (auto date : {"", "2026-02-29", "0000-01-01", "202X-01-01"}) {
        c.check_date = date;
        CHECK(c.badge() == B::CautionAmber);
    }
    c = verified();
    c.tier.clear();
    CHECK(c.badge() == B::CautionAmber);
}

TEST_CASE("trust card reports model, confinement, scope, actions and qualification", "[hrvault]") {
    auto c = verified();
    auto report = c.json();
    CHECK(report == c.json());
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(report).parse(root, error));
    auto& fields = root.obj_val;
    CHECK(fields.at("model_name").str_val == c.model_name);
    CHECK(fields.at("sha256").str_val == digest);
    CHECK(fields.at("verified_network_calls").int_val == 0);
    CHECK(fields.at("vault").obj_val.at("projects").int_val == 3);
    CHECK(fields.at("vault").obj_val.at("lessons").int_val == 4);
    CHECK(fields.at("vault").obj_val.at("golden_blocks").int_val == 5);
    CHECK(fields.at("item634").obj_val.at("sha").str_val == sha);
    for (auto token :
         {"VerifiedGreen", "small", "VerifiedPublisher", "Seatbelt", "exclude_project(project_id)",
          "wipe_vault()", "Passed", "2026-12-30", digest.c_str(), sha.c_str()}) {
        CHECK(report.find(token) != std::string::npos);
        CHECK(c.plain_english().find(token) != std::string::npos);
    }
    c.verified_network_calls = 9;
    CHECK(c.json().find("\"network_violation\":true") != std::string::npos);
    CHECK(c.plain_english().find("violation") != std::string::npos);
    c.verified_network_calls.reset();
    CHECK(c.json().find("\"verified_network_calls\":null") != std::string::npos);
    CHECK(c.plain_english().find("unknown") != std::string::npos);
}
} // namespace
