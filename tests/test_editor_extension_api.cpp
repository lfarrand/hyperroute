// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <string>

#ifdef KR_EXTENSION_FIXTURE_MAIN
#include <windows.h>
#include <iostream>
#include <iterator>

// A real child. Even its success response is invalid unless isolation held.
int main() {
    HANDLE token = nullptr;
    DWORD isolated = 0, size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 1;
    const auto ok = GetTokenInformation(token, TokenIsAppContainer, &isolated, sizeof(isolated), &size);
    CloseHandle(token);
    if (!ok || !isolated || GetEnvironmentVariableW(L"PATH", nullptr, 0)) return 2;
    const std::string request(std::istreambuf_iterator<char>(std::cin), {});
    if (request.find("\"timeout\"") != request.npos) Sleep(10000);
    if (request.find("\"overflow\"") != request.npos) {
        std::cout << std::string(4096, 'x');
        return 0;
    }
    const std::string key = "\"baseline_sha256\":\"";
    const auto pos = request.find(key);
    if (pos == request.npos || request.find("\"R1\"") == request.npos) return 3;
    std::cout << "{\"schema_version\":1,\"baseline_sha256\":\"" << request.substr(pos + key.size(), 64)
              << R"(","operations":[{"op":"MoveRefdesText","ref":"R1","local_x_um":500,"local_y_um":0}]})"
              << std::flush;
    if (request.find("\"crash\"") != request.npos) TerminateProcess(GetCurrentProcess(), 7);
    return 0;
}
#else
#include "kr/editor_extension_api.hpp"
#include "kr/input_sha256.hpp"
#include "test_environment.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#if defined(__APPLE__) || defined(__linux__)
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <fstream>
#include <iterator>

namespace {
using namespace kr;
using Cap = ExtensionCapability;
namespace fs = std::filesystem;
constexpr auto label = R"({"op":"MoveRefdesText","ref":"R1","local_x_um":500,"local_y_um":0})";
constexpr auto move_part = R"({"op":"MovePart","ref":"R1","x_um":5500,"y_um":4000})";
constexpr auto track = R"({"op":"ResizeTrack","uuid":"track1","width_um":350})";
constexpr auto via = R"({"op":"AddVia","net":"SIG","x_um":9000,"y_um":6000,"diameter_um":700,"drill_um":300})";
constexpr auto grid = R"({"op":"AlignPartsGrid","refs":["R1","R2"],"grid_um":1000})";
constexpr auto field = R"({"op":"SetComponentProperty","ref":"R1","key":"Value","value":"4k7"})";

struct Editor {
    fs::path directory = krtest::create_test_directory(fs::temp_directory_path() / "kr-action");
    GuiDocument doc;
    std::string board = R"((kicad_pcb (version 20260206) (generator "editor")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net "SIG")
  (footprint "R" (layer "F.Cu") (at 4.2 4)
    (property "Reference" "R1" (at 0 1) (layer "F.SilkS"))
    (property "Value" "1k" (at 0 2) (layer "F.Fab"))
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "SIG")))
  (footprint "R" (layer "B.Cu") (at 7.6 4) (property "Reference" "R2"))
  (footprint "R" (locked yes) (layer "F.Cu") (at 8 8) (property "Reference" "R3"))
  (segment (start 2 2) (end 3 2) (width 0.25) (layer "F.Cu") (net "SIG") (uuid "track1"))
  (segment (locked yes) (start 2 3) (end 3 3) (width 0.25) (layer "F.Cu") (net "SIG") (uuid "fixed"))
)
)";
    std::string hash = input_sha256(board);
    ExtensionManifest manifest{"team.annotation", "1.0", 1, input_sha256("fixture"),
        {Cap::READ_SELECTION, Cap::PROPOSE_SILKSCREEN_EDIT}};
    ExtensionPolicy policy;

    Editor() {
        const auto path = directory / "demo.kicad_pcb";
        std::ofstream(path, std::ios::binary) << board;
        doc.open(path);
        policy.right_um = policy.bottom_um = 10000;
        approve();
    }
    ~Editor() {
        std::error_code ec;
        fs::remove_all(directory, ec);
        CHECK_FALSE(ec);
    }
    void approve() {
        policy.user_approved_policy = manifest.requested_capabilities;
        policy.manifest_sha256 = manifest.sha256();
    }
    void all() {
        manifest.requested_capabilities = {Cap::READ_SELECTION, Cap::READ_NETLIST, Cap::READ_BOARD_GEOMETRY,
            Cap::PROPOSE_COMPONENT_MOVE, Cap::PROPOSE_PROPERTY_EDIT, Cap::PROPOSE_COPPER_EDIT,
            Cap::PROPOSE_SILKSCREEN_EDIT};
        approve();
    }
    std::string reply(std::string ops) const {
        return "{\"schema_version\":1,\"baseline_sha256\":\"" + hash + "\",\"operations\":[" + ops + "]}";
    }
    ExtensionPreview send(EditorExtensionHost& host, const std::string& ops) {
        return host.propose_for_test("fixture", {"R1"}, [&](auto) { return reply(ops); });
    }
    void unchanged() const {
        CHECK(doc.snapshot().design->board == board);
        CHECK_FALSE(doc.preview());
        CHECK_FALSE(doc.can_undo());
    }
};

TEST_CASE_METHOD(Editor, "Editor action reviews the selected annotation before a single undo", "[item696]") {
    EditorExtensionHost host(doc, manifest, policy);
    auto preview = host.propose_for_test("fixture", {"R1"}, [&](auto request) {
        CHECK(request == "{\"schema_version\":1,\"baseline_sha256\":\"" + hash + "\",\"selection\":[\"R1\"]}");
        return reply(label);
    });
    unchanged();
    REQUIRE(preview.proposal.operations.size() == 1);
    CHECK(std::get<MoveRefdesText>(preview.proposal.operations.front()).ref == "R1");
    CHECK(preview.board.find("(at 0.500 0.000)") != std::string::npos);
    const auto reviewed = input_sha256(preview.board);
    CHECK_THROWS(host.apply(hash));
    unchanged();
    CHECK(host.apply(reviewed) == reviewed);
    CHECK(doc.snapshot().design->board == preview.board);
    CHECK_THROWS(host.apply(reviewed));
    CHECK(host.undo() == hash);
    unchanged();
    CHECK(host.redo() == reviewed);
    CHECK(doc.snapshot().design->board == preview.board);
    REQUIRE(host.audit().size() == 4);
    CHECK(host.audit().back().after_sha256 == reviewed);
    CHECK(host.audit()[2].action == "undo");
    CHECK(host.undo() == hash);
    CHECK(send(host, label).board == preview.board);
}

TEST_CASE_METHOD(Editor, "Editor action validates the whole typed batch and replays its exact bytes", "[item696]") {
    all();
    bool verified = false;
    EditorExtensionHost host(doc, manifest, policy, [&](const auto& base, const auto& after) {
        CHECK(base.board == board);
        CHECK(after.footprints.at(0).position_um.x == 5500);
        CHECK(after.footprints.at(0).rotation_deg == 90);
        CHECK(after.footprints.at(0).value == "4k7");
        CHECK(after.footprints.at(1).position_um.x == 8000);
        CHECK(after.segments.at(0).width_um == 350);
        CHECK(after.vias.at(0).net_name == "SIG");
        verified = true;
        return true;
    });
    auto preview = host.propose_for_test("fixture", {"R1"}, [&](auto request) {
        detail::JsonValue data;
        std::string error;
        REQUIRE(detail::StrictJsonParser(request).parse(data, error));
        CHECK(data.obj_val.at("pins").arr_val.size() == 1);
        CHECK(data.obj_val.at("tracks").arr_val.size() == 2);
        return reply(std::string(move_part) + "," + label + "," + field + "," + via + "," + track +
            R"(,{"op":"RotatePart","ref":"R1","angle_deg":90},{"op":"AlignPartsGrid","refs":["R2"],"grid_um":1000})");
    });
    REQUIRE(verified);
    unchanged();
    CHECK(host.apply(preview.result_sha256) == input_sha256(preview.board));
    CHECK(host.undo() == hash);
    unchanged();
    CHECK(host.redo() == input_sha256(preview.board));
    CHECK(doc.snapshot().design->board == preview.board);
}

TEST_CASE_METHOD(Editor, "Manifest and image pins precede execution and grants only narrow", "[item696]") {
    auto changed = manifest;
    changed.version = "1.1";
    CHECK_THROWS(EditorExtensionHost(doc, changed, policy));
    changed = manifest;
    changed.requested_capabilities.insert(Cap::PROPOSE_COPPER_EDIT);
    CHECK_THROWS(EditorExtensionHost(doc, changed, policy));
    changed.requested_capabilities.insert(static_cast<Cap>(99));
    CHECK_THROWS(changed.sha256());
    changed = manifest;
    changed.schema_version = 2;
    CHECK_THROWS(changed.sha256());
    policy.user_approved_policy = {Cap::PROPOSE_SILKSCREEN_EDIT, Cap::PROPOSE_COPPER_EDIT};
    EditorExtensionHost host(doc, manifest, policy);
    bool called = false;
    CHECK_THROWS(host.propose_for_test("changed", {}, [&](auto) { called = true; return reply(label); }));
    CHECK_FALSE(called);
    CHECK_THROWS(host.propose_for_test("fixture", {"R1"}, [&](auto request) {
        CHECK(request.find("selection") == request.npos);
        return reply(track);
    }));
    CHECK_THROWS(send(host, move_part));
    CHECK_THROWS(send(host, std::string(label) + "," + track));
    CHECK_THROWS(send(host, R"({"op":"WriteFile","path":"out"})"));
    CHECK_THROWS(send(host, R"({"op":"WaiveRule"})"));
    policy.user_approved_policy.clear();
    EditorExtensionHost denied(doc, manifest, policy);
    CHECK_THROWS(send(denied, label));
    unchanged();
}

TEST_CASE_METHOD(Editor, "Editor action rejects stale revisions, failed verification and competing previews", "[item696]") {
    EditorExtensionHost host(doc, manifest, policy);
    auto stale = reply(label);
    stale.replace(stale.find(hash), hash.size(), input_sha256("other"));
    CHECK_THROWS(host.propose_for_test("fixture", {}, [&](auto) { return stale; }));
    EditorExtensionHost veto(doc, manifest, policy, [](const auto&, const auto&) { return false; });
    CHECK_THROWS(send(veto, label));
    CHECK_THROWS(veto.apply(hash));
    unchanged();
    auto reviewed = send(host, label);
    GuiCommand other;
    other.base_revision = doc.revision();
    other.edits.upsert_properties.push_back({"Revision", "B"});
    doc.stage(other);
    CHECK_THROWS(host.apply(reviewed.result_sha256));
    REQUIRE(doc.preview());
    doc.accept();
    const auto edited = doc.snapshot().design->board;
    CHECK_THROWS(host.apply(reviewed.result_sha256));
    CHECK(doc.snapshot().design->board == edited);
    CHECK_THROWS(host.propose_for_test("fixture", {}, [&](auto) {
        auto current = input_sha256(edited);
        auto response = reply(label);
        response.replace(response.find(hash), hash.size(), current);
        doc.undo();
        return response;
    }));
    unchanged();
    CHECK_THROWS(host.apply(reviewed.result_sha256));
    CHECK_THROWS(host.undo());
}

TEST_CASE_METHOD(Editor, "Locked objects and nets, geometry and property guards reject entire batches", "[item696]") {
    all();
    EditorExtensionHost host(doc, manifest, policy);
    for (const auto* bad : {
        R"({"op":"MovePart","ref":"R3","x_um":2000,"y_um":2000})",
        R"({"op":"MovePart","ref":"R1","x_um":-1,"y_um":0})",
        R"({"op":"MovePart","ref":"R1","x_um":200,"y_um":200})",
        R"({"op":"MoveRefdesText","ref":"R1","local_x_um":10000,"local_y_um":0})",
        R"({"op":"RotatePart","ref":"R1","angle_deg":500})",
        R"({"op":"ResizeTrack","uuid":"fixed","width_um":400})",
        R"({"op":"ResizeTrack","uuid":"track1","width_um":5000})",
        R"({"op":"SetComponentProperty","ref":"R1","key":"Clearance","value":"0"})",
        R"({"op":"AlignPartsGrid","refs":["R1","R3"],"grid_um":500})",
        R"({"op":"AddVia","net":"SIG","x_um":1000,"y_um":2000,"diameter_um":200,"drill_um":300})"}) {
        CAPTURE(bad);
        CHECK_THROWS(send(host, std::string(field) + "," + bad));
        unchanged();
    }
    policy.locked_nets.insert("SIG");
    EditorExtensionHost locked(doc, manifest, policy);
    for (auto op : {track, via, move_part, grid}) CHECK_THROWS(send(locked, op));
    unchanged();
}

TEST_CASE_METHOD(Editor, "Editor protocol enforces strict schema, byte, operation and expansion bounds", "[item696]") {
    all();
    policy.max_operations = 1;
    policy.max_steps = 2;
    policy.max_payload_bytes = 1024;
    EditorExtensionHost host(doc, manifest, policy);
    CHECK_THROWS(send(host, grid));
    CHECK_THROWS(send(host, std::string(field) + "," + label));
    for (auto bad : {std::string("{"), reply(label) + "{}", std::string(1025, ' '),
                     reply(R"({"op":"MovePart","ref":"R1","x_um":1.0,"y_um":0})"),
                     reply(R"({"op":"RotatePart","ref":"R1","angle_deg":50,"waiver":true})"),
                     reply(R"({"op":"RotatePart","ref":"R1","angle_deg":5,"angle_deg":10})"),
                     reply(R"({"op":"ResizeTrack","uuid":"track1","width_um":9223372036854775808})")}) {
        CAPTURE(bad);
        CHECK_THROWS(host.propose_for_test("fixture", {}, [&](auto) { return bad; }));
    }
    policy.max_payload_bytes = 64;
    EditorExtensionHost tiny(doc, manifest, policy);
    bool called = false;
    CHECK_THROWS(tiny.propose_for_test("fixture", {}, [&](auto) { called = true; return reply(label); }));
    CHECK_FALSE(called);
    policy.max_steps = 0;
    CHECK_THROWS(EditorExtensionHost(doc, manifest, policy));
    unchanged();
}

#if defined(__APPLE__) || defined(__linux__)
fs::path script(const fs::path& directory, const std::string& image) {
    const auto exe = fs::canonical(directory) / "editor action";
    std::ofstream(exe, std::ios::binary) << image;
    fs::permissions(exe, fs::perms::owner_read | fs::perms::owner_exec);
    return exe;
}

// Use only shell builtins. An action cannot spawn another process.
const std::string fixture = R"SH(#!/bin/sh
case "$PWD" in /tmp/kr-action-??????|/private/tmp/kr-action-??????) ;; *) exit 2 ;; esac
[ -z "${HOME-}${HTTP_PROXY-}${LD_PRELOAD-}${DYLD_INSERT_LIBRARIES-}" ] || exit 3
IFS= read -r request || :
case "$request" in
    *timeout*) while :; do :; done ;;
    *overflow*) printf '%2048s' x ;;
    *combined*) printf x >&2 ;;
    *diagnostics*) printf '%2048s' x >&2 ;;
    *closed*) exec 1>&- 2>&-; while :; do :; done ;;
    *R1*) ;;
    *) exit 4 ;;
esac
hash=${request#*\"baseline_sha256\":\"}
hash=${hash%%\"*}
printf '{"schema_version":1,"baseline_sha256":"%s","operations":[{"op":"MoveRefdesText","ref":"R1","local_x_um":500,"local_y_um":0}]}' "$hash"
case "$request" in *crash*) exit 7 ;; esac
)SH";

TEST_CASE_METHOD(Editor, "Local action cannot open outside files and leaves no process or directory", "[item696]") {
    const std::string image = R"SH(#!/bin/sh
IFS= read -r request || :
if IFS= read -r line < /etc/hosts; then exit 5; fi
if printf x > scratch; then exit 6; fi
hash=${request#*\"baseline_sha256\":\"}
hash=${hash%%\"*}
printf '{"schema_version":1,"baseline_sha256":"%s","operations":[{"op":"SetComponentProperty","ref":"R1","key":"Value","value":"%s:%s"}]}' "$hash" "$$" "$PWD"
)SH";
    const auto exe = script(directory, image);
    manifest.entrypoint_sha256 = input_sha256(image);
    manifest.requested_capabilities.insert(Cap::PROPOSE_PROPERTY_EDIT);
    approve();
    EditorExtensionHost host(doc, manifest, policy);
    // A GUI can start without stdin. Restore the test runner's descriptor
    // before inspecting the result, including when propose throws.
    struct WithoutInput {
        int saved = dup(STDIN_FILENO);
        WithoutInput() {
            if (saved >= 0) close(STDIN_FILENO);
        }
        ~WithoutInput() {
            if (saved >= 0) {
                dup2(saved, STDIN_FILENO);
                close(saved);
            }
        }
    };
    const auto preview = [&] {
        WithoutInput no_input;
        return host.propose(exe, {"R1"});
    }();
    const auto& value = std::get<SetComponentProperty>(preview.proposal.operations.at(0)).value;
    const auto split = value.find(':');
    REQUIRE(split != std::string::npos);
    const auto pid = std::stoi(value.substr(0, split));
    REQUIRE(pid > 0);
    int status{};
    const auto child = waitpid(pid, &status, WNOHANG);
    const int error = errno;
    CHECK(child == -1);
    CHECK(error == ECHILD);
    CHECK_FALSE(fs::exists(value.substr(split + 1)));
    unchanged();
}

TEST_CASE_METHOD(Editor, "Local actions reject ambiguous paths and unsafe images", "[item696]") {
    const auto exe = script(directory, fixture);
    manifest.entrypoint_sha256 = input_sha256(fixture);
    approve();
    EditorExtensionHost host(doc, manifest, policy);
    const auto preview = host.propose(exe, {"R1"});
    CHECK_THROWS(host.propose("action", {"R1"}));
    CHECK_THROWS(host.apply(preview.result_sha256));
    CHECK_THROWS(host.propose(exe.parent_path() / "missing", {"R1"}));
    CHECK_THROWS(host.propose(exe.parent_path(), {"R1"}));
    CHECK_THROWS(host.propose(exe.parent_path() / ".." / exe.parent_path().filename() / exe.filename(), {"R1"}));
    CHECK_THROWS(host.propose(exe.string() + std::string("\0extra", 6), {"R1"}));
    const auto link = exe.parent_path() / "alias";
    fs::create_symlink(exe, link);
    CHECK_THROWS(host.propose(link, {"R1"}));
    fs::permissions(exe, fs::perms::owner_read);
    CHECK_THROWS(host.propose(exe, {"R1"}));
    fs::permissions(exe, fs::perms::owner_exec | fs::perms::group_write, fs::perm_options::add);
    CHECK_THROWS(host.propose(exe, {"R1"}));
    fs::permissions(exe, fs::perms::group_write, fs::perm_options::remove);
    fs::create_hard_link(exe, exe.parent_path() / "second");
    CHECK_THROWS(host.propose(exe, {"R1"}));
    unchanged();
}

TEST_CASE_METHOD(Editor, "Local actions limit both pipes and wait for actual exit after EOF", "[item696]") {
    const auto exe = script(directory, fixture);
    manifest.entrypoint_sha256 = input_sha256(fixture);
    approve();
    policy.max_payload_bytes = reply(label).size();
    EditorExtensionHost exact(doc, manifest, policy);
    CHECK(exact.propose(exe, {"R1"}).proposal.baseline_sha256 == hash);
    CHECK_THROWS_WITH(exact.propose(exe, {"combined"}), "Extension output limit exceeded");
    CHECK_THROWS_WITH(exact.propose(exe, {"diagnostics"}), "Extension output limit exceeded");
    --policy.max_payload_bytes;
    EditorExtensionHost short_cap(doc, manifest, policy);
    CHECK_THROWS_WITH(short_cap.propose(exe, {"R1"}), "Extension output limit exceeded");
    policy.timeout = std::chrono::milliseconds(250);
    EditorExtensionHost timeout(doc, manifest, policy);
    CHECK_THROWS_WITH(timeout.propose(exe, {"closed"}), "Extension timed out");
    unchanged();
}

TEST_CASE_METHOD(Editor, "A full input pipe cannot block diagnostics or early exit", "[item696]") {
    EditorExtensionHost::Selection large{"R1"};
    for (int i = 0; i < 2000; ++i) large.insert(std::to_string(i) + std::string(200, 'a'));
    policy.max_payload_bytes = 1024 * 1024;
    std::string image = "#!/bin/sh\nprintf '%131072s' x >&2\n";
    SECTION("drain before reading") {
        image += fixture;
        const auto exe = script(directory, image);
        manifest.entrypoint_sha256 = input_sha256(image);
        approve();
        EditorExtensionHost host(doc, manifest, policy);
        CHECK(host.propose(exe, large).proposal.baseline_sha256 == hash);
    }
    SECTION("exit before reading") {
        image += "exit 7\n";
        const auto exe = script(directory, image);
        manifest.entrypoint_sha256 = input_sha256(image);
        approve();
        EditorExtensionHost host(doc, manifest, policy);
        CHECK_THROWS_WITH(host.propose(exe, large), "Extension exited unsuccessfully");
    }
    unchanged();
}
#endif

#if defined(KR_EXTENSION_FIXTURE) || defined(__APPLE__) || defined(__linux__)
TEST_CASE_METHOD(Editor, "Isolated stdio action pins the image and discards crashes and timeouts", "[item696]") {
#ifdef KR_EXTENSION_FIXTURE
    const fs::path exe = KR_EXTENSION_FIXTURE;
#else
    const auto exe = script(directory, fixture);
#endif
    std::ifstream file(exe, std::ios::binary);
    REQUIRE(file.good());
    std::string image(std::istreambuf_iterator<char>(file), {});
    policy.max_payload_bytes = 1024;
    EditorExtensionHost wrong(doc, manifest, policy);
    CHECK_THROWS_WITH(wrong.propose(exe, {"R1"}), "Entrypoint digest mismatch");
    manifest.entrypoint_sha256 = input_sha256(image);
    approve();
    EditorExtensionHost host(doc, manifest, policy);
    auto preview = host.propose(exe, {"R1"});
    unchanged();
    CHECK(host.apply(preview.result_sha256) == input_sha256(preview.board));
    CHECK(host.undo() == hash);
    CHECK(host.propose(exe, {"R1"}).board == preview.board);
    CHECK_THROWS_WITH(host.propose(exe, {"R1", "crash"}), "Extension exited unsuccessfully");
    CHECK_THROWS(host.apply(preview.result_sha256));
    CHECK(host.audit().back().action == "reject");
    CHECK_THROWS_WITH(host.propose(exe, {"overflow"}), "Extension output limit exceeded");
    policy.timeout = std::chrono::milliseconds(150);
    EditorExtensionHost bounded(doc, manifest, policy);
    CHECK_THROWS_WITH(bounded.propose(exe, {"timeout"}), "Extension timed out");
    unchanged();
}
#else
TEST_CASE_METHOD(Editor, "Unavailable isolation disables editor helpers", "[item696]") {
    EditorExtensionHost host(doc, manifest, policy);
    CHECK_THROWS(host.propose("action", {"R1"}));
    unchanged();
}
#endif
}  // namespace
#endif
