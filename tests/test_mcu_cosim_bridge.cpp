// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mcu_cosim_bridge.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <limits>

#ifndef _WIN32
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
using namespace kr::mcu_cosim;
const Identity id{"build-7", "R2", "MCU-48", "motor"};
const Pin drive{"U1", "PA2"}, reset{"U1", "RST"}, strap{"U1", "PB3"}, fault{"U2", "Q"};
constexpr auto input = Direction::Input, output = Direction::PushPull;

std::string firmware_image(bool wide = false, bool big = false) {
    std::string bytes(768, '\0');
    auto put = [&](unsigned pos, unsigned size, Count n) {
        for (unsigned i = 0; i < size; ++i) {
            bytes.at(pos + (big ? size - 1 - i : i)) = static_cast<char>(n & 255);
            n >>= 8;
        }
    };
    bytes.replace(0, 4, "\x7f" "ELF");
    bytes[4] = wide ? 2 : 1;
    bytes[5] = big ? 2 : 1;
    bytes[6] = 1;
    const unsigned h = wide ? 64 : 52, w = wide ? 8 : 4;
    const unsigned ph = wide ? 56 : 32, sh = wide ? 64 : 40;
    put(16, 2, 2);
    put(18, 2, 40);
    put(20, 4, 1);
    put(24 + w, w, h);
    put(24 + 2 * w, w, 192);
    put(h - 12, 2, h);
    put(h - 10, 2, ph);
    put(h - 8, 2, 2);
    put(h - 6, 2, sh);
    put(h - 4, 2, 6);
    put(h - 2, 2, 5);
    auto load = [&](unsigned offset, Count file, Count vma, Count lma, Count size, Count mem) {
        put(offset, 4, 1);
        put(offset + w, w, file);
        put(offset + 2 * w, w, vma);
        put(offset + 3 * w, w, lma);
        put(offset + 4 * w, w, size);
        put(offset + 5 * w, w, mem);
    };
    load(h, 640, 0x1000, 0x1000, 24, 24);
    load(h + ph, 664, 0x2000, 0x1018, 8, 32);
    auto section = [&](unsigned index, unsigned name, unsigned type, Count addr, Count offset, Count size) {
        const unsigned p = 192 + index * sh;
        put(p, 4, name);
        put(p + 4, 4, type);
        put(p + 8, w, addr ? 2 : 0);
        put(p + 8 + w, w, addr);
        put(p + 8 + 2 * w, w, offset);
        put(p + 8 + 3 * w, w, size);
    };
    section(1, 1, 1, 0x1000, 640, 16);
    section(2, 7, 1, 0x1010, 656, 8);
    section(3, 15, 1, 0x2000, 664, 8);
    section(4, 21, 8, 0x2008, 672, 24);
    constexpr char names[] = "\0.text\0.rodata\0.data\0.bss\0.shstrtab";
    bytes.replace(704, sizeof(names), names, sizeof(names));
    section(5, 26, 3, 0, 704, sizeof(names));
    return bytes;
}

Manifest manifest(const std::string& image) {
    return {id, kr::input_sha256(image), {{"Flash", 0x1000, 4096, 32, {}},
                                         {"SRAM", 0x2000, 4096, 32, {}}}};
}

TEST_CASE("ELF load and runtime storage share no double charge", "[mcu_cosim]") {
    for (bool wide : {false, true}) {
        for (bool big : {false, true}) {
            const auto image = firmware_image(wide, big);
            auto m = manifest(image);
            const auto exact = verify_elf(m, image);
            REQUIRE(exact.status == Status::Pass);
            REQUIRE(exact.regions.size() == 2);
            for (const auto& bank : exact.regions) {
                CHECK(bank.used_bytes == 32);
                CHECK(bank.headroom_bytes == 0);
                CHECK(bank.overflow_bytes == 0);
            }
            m.regions[1].limit_bytes.reset();
            const auto unknown = verify_elf(m, image);
            CHECK(unknown.status == Status::Unassessed);
            CHECK(unknown.regions[1].status == Status::Unassessed);
            CHECK_FALSE(unknown.regions[1].headroom_bytes);
            m.regions[0].limit_bytes = 31;
            const auto over = verify_elf(m, image);
            CHECK(over.status == Status::Fail);
            CHECK(over.regions[0].overflow_bytes == 1);
            m.regions[0].window_bytes = 8;
            CHECK(verify_elf(m, image).reason == "unmapped ELF address");
            m.regions[0].window_bytes = 4097;
            CHECK(verify_elf(m, image).reason == "overlapping memory windows");
        }
    }
    auto image = firmware_image();
    image[28] = image[44] = 0; // No program headers. Only VMAs are available.
    const auto sections = verify_elf(manifest(image), image);
    REQUIRE(sections.status == Status::Pass);
    CHECK(sections.regions[0].used_bytes == 24);
    CHECK(sections.regions[1].used_bytes == 32);
}

TEST_CASE("ELF rejects malformed fields, truncation and stale manifests", "[mcu_cosim]") {
    auto image = firmware_image();
    auto invalid = manifest(image);
    invalid.regions[0].window_bytes = 0;
    CHECK(verify_elf(invalid, image).reason == "invalid memory window");
    invalid.regions.clear();
    CHECK(verify_elf(invalid, image).status == Status::Unassessed);
    invalid.identity.build_id.clear();
    CHECK(verify_memory(invalid).status == Status::Fail);
    auto stale = manifest(image);
    image[642] = 7;
    CHECK(verify_elf(stale, image).reason == "firmware digest mismatch");
    for (unsigned n : {0u, 15u, 51u, 115u, 431u, 663u, 730u}) {
        const auto cut = image.substr(0, n);
        CHECK(verify_elf(manifest(cut), cut).status == Status::Fail);
    }
    for (unsigned pos : {0u, 4u, 5u, 6u, 16u, 20u, 40u, 42u, 44u, 46u, 48u, 50u,
                         59u, 68u, 232u, 251u, 396u}) {
        CAPTURE(pos);
        auto bad = image;
        bad[pos] = static_cast<char>(255);
        CHECK(verify_elf(manifest(bad), bad).status == Status::Fail);
    }
    auto wrap = firmware_image();
    wrap.replace(60, 4, 4, static_cast<char>(255));
    CHECK(verify_elf(manifest(wrap), wrap).reason == "invalid or unsupported ELF");
    auto large = firmware_image(true);
    large.replace(64 + 16, 8, 8, static_cast<char>(255));
    CHECK(verify_elf(manifest(large), large).status == Status::Fail);
}

TEST_CASE("Manifest-only budget keeps unknown limits and usage distinct from zero", "[mcu_cosim]") {
    std::string error;
    const std::string prefix = R"({"build_id":"b","device_mpn":"part","board_revision":"r",)"
                               R"("variant_id":"v","firmware_sha256":")" + std::string(64, 'a') +
                               R"(","regions":[)";
    auto m = parse_manifest(prefix + R"({"name":"CCM","used_bytes":0,"limit_bytes":0},)"
                            R"({"name":"DTCM","limit_bytes":8},{"name":"EEPROM","used_bytes":9}]})", error);
    REQUIRE(m);
    CHECK(error.empty());
    auto r = verify_memory(*m);
    CHECK(r.status == Status::Unassessed);
    CHECK(r.regions[0].status == Status::Pass);
    CHECK(r.regions[1].status == Status::Unassessed);
    CHECK(r.regions[2].status == Status::Unassessed);
    m->regions[2].limit_bytes = 8;
    CHECK(verify_memory(*m).regions[2].overflow_bytes == 1);
    m->regions[2].name = "CCM";
    CHECK(verify_memory(*m).status == Status::Fail);
    CHECK_FALSE(parse_manifest(prefix + R"({"name":"bad","used_bytes":-1}]})", error));
    CHECK_FALSE(parse_manifest("{}", error));
    CHECK_FALSE(parse_manifest("[", error));
}

Board board() {
    return {id, {{drive, "ENABLE", true, false, false, false, "PWM1"},
                 {strap, "BOOT", true, true, false, false, "GPIO"},
                 {reset, "RESET", true, true, false, false, "GPIO"},
                 {fault, "TRIP", true, true, false, false, "GPIO"}},
            {"run"}, {{"run", drive, output, true}}, {}, {}};
}
Firmware assignments() { return {id, {{drive, output, "PWM1"}, {strap, input, "GPIO"}}}; }
Trace recording() { return {id, {{12, "run", drive, output, true}}}; }

TEST_CASE("Mux rejects rail drive, input drive, alternate functions and floating inputs", "[mcu_cosim]") {
    auto b = board();
    auto fw = assignments();
    CHECK(verify_pins(b, fw, recording()).mux == Status::Pass);
    b.pins[0].input_only = true;
    CHECK(verify_pins(b, fw, recording()).mux == Status::Fail);
    b.pins[0].input_only = false;
    b.pins[0].rail = true;
    b.pins[1].floating = true;
    fw.assignments[0].function = "UART_TX";
    auto r = verify_pins(b, fw, recording());
    REQUIRE(r.conflicts.size() == 3);
    CHECK(r.conflicts[0].expected == "power or ground");
    CHECK(r.conflicts[1].expected == "PWM1");
    CHECK(r.conflicts[2].observed == "floating");
    fw.assignments[1].required = false;
    CHECK(verify_pins(b, fw, recording()).conflicts.size() == 2);
}

TEST_CASE("A fitted variant owns its own trace even when pin names match", "[mcu_cosim]") {
    auto b = board();
    auto fw = assignments();
    auto trace = recording();
    CHECK(verify_pins(b, fw, trace).trace == Status::Pass);
    for (auto field : {&Identity::build_id, &Identity::board_revision, &Identity::device_mpn, &Identity::variant_id}) {
        auto wrong = trace;
        wrong.identity.*field = "other";
        auto refused = verify_pins(b, fw, wrong);
        CHECK(refused.trace == Status::Fail);
        CHECK_FALSE(refused.first_divergence);
        CHECK(refused.observed.empty());
    }
    b.identity.variant_id = "sensor";
    trace.identity = b.identity;
    CHECK(verify_pins(b, fw, trace).mux == Status::Fail);
    fw.identity = b.identity;
    b.pins[0].net_name = "SENSE";
    b.pins[0].input_only = true;
    b.expectations[0].direction = input;
    b.pins[1].fitted = false;
    trace.samples.push_back({14, "run", strap, input, true});
    auto r = verify_pins(b, fw, trace);
    REQUIRE(r.first_divergence);
    const auto& d = *r.first_divergence;
    CHECK(d.variant_id == "sensor");
    CHECK(d.pin.device_ref == "U1");
    CHECK(d.pin.resolved_pin == "PA2");
    CHECK(d.net_name == "SENSE");
    CHECK(d.timestamp_us == 12);
    CHECK(d.mode == "run");
    CHECK(d.expected == "input only");
    CHECK(d.observed == "push-pull");
    CHECK(r.failed == std::vector<std::string>{"run"});
    REQUIRE(r.conflicts.size() == 2);
    CHECK(r.conflicts.back().observed == "absent");
    trace.samples.erase(trace.samples.begin());
    CHECK(verify_pins(b, fw, trace).first_divergence->observed == "absent");
}

TEST_CASE("Mode coverage distinguishes missing, incomplete and failed evidence", "[mcu_cosim]") {
    auto b = board();
    auto trace = recording();
    b.required_modes.push_back("sleep");
    auto r = verify_pins(b, assignments(), trace);
    CHECK(r.trace == Status::Unassessed);
    CHECK(r.missing == std::vector<std::string>{"sleep"});
    CHECK(r.observed == std::vector<std::string>{"run"});
    trace.samples.push_back({14, "sleep", drive, output, false});
    r = verify_pins(b, assignments(), trace);
    CHECK(r.unverified == std::vector<std::string>{"sleep"});
    b.expectations.push_back({"sleep", drive, input, false});
    r = verify_pins(b, assignments(), trace);
    CHECK(r.trace == Status::Fail);
    CHECK(r.failed == std::vector<std::string>{"sleep"});
    CHECK(r.first_divergence->expected == "input low");
    trace.samples.back().direction = input;
    CHECK(verify_pins(b, assignments(), trace).trace == Status::Pass);
    trace.samples.back().timestamp_us = 11;
    r = verify_pins(b, assignments(), trace);
    CHECK(r.trace == Status::Fail);
    CHECK(r.reason == "non-monotonic trace");
}

TEST_CASE("Reset needs a stable strap and alone permits latch clearance", "[mcu_cosim]") {
    auto b = board();
    b.bootstrap = Bootstrap{reset, strap, false, true, 4, 10};
    b.active_high_latch = Latch{fault, reset, false};
    Trace trace{id, {{0, "boot", reset, input, false}, {6, "boot", strap, input, true},
                     {10, "boot", reset, input, true}, {12, "run", drive, output, true},
                     {16, "fault", fault, input, true}, {18, "fault", fault, input, false}}};
    auto r = verify_pins(b, assignments(), trace);
    REQUIRE(r.first_divergence);
    CHECK(r.first_divergence->timestamp_us == 18);
    CHECK(r.first_divergence->expected == "latched until reset");
    trace.samples.insert(trace.samples.end() - 1, {17, "boot", reset, input, false});
    trace.samples.push_back({20, "boot", reset, input, true});
    CHECK(verify_pins(b, assignments(), trace).trace == Status::Pass);
    trace.samples[1].timestamp_us = 7;
    CHECK(verify_pins(b, assignments(), trace).first_divergence->timestamp_us == 10);
    trace.samples[2].timestamp_us = 11;
    CHECK(verify_pins(b, assignments(), trace).first_divergence->observed == "11 us");
}

TEST_CASE("Ambiguous wiring and incomplete safety evidence cannot pass", "[mcu_cosim]") {
    auto b = board();
    auto t = recording();
    b.active_high_latch = Latch{fault, reset, false};
    CHECK(verify_pins(b, assignments(), t).trace == Status::Unassessed);
    b.active_high_latch->reset = fault;
    CHECK(verify_pins(b, assignments(), t).trace == Status::Fail);
    b.active_high_latch.reset();
    b.bootstrap = Bootstrap{reset, strap, false, true, 2, 8};
    CHECK(verify_pins(b, assignments(), t).trace == Status::Unassessed);
    t.samples.push_back({14, "boot", reset, input, true});
    auto r = verify_pins(b, assignments(), t);
    REQUIRE(r.first_divergence);
    CHECK(r.first_divergence->observed == "release without assertion");
    t.samples.back().high = false;
    t.samples.push_back({23, "boot", reset, input, false});
    CHECK(verify_pins(b, assignments(), t).trace == Status::Fail);
    b.expectations.push_back(b.expectations.front());
    CHECK(verify_pins(b, assignments(), t).reason == "empty or duplicate mode expectation");
    b.pins.push_back(b.pins.front());
    CHECK(verify_pins(b, assignments(), t).reason == "ambiguous fitted interface");
    t.samples.resize(max_samples + 1);
    CHECK(verify_pins(b, assignments(), t).reason == "trace exceeds sample bound");
}

Plant stimulus() {
    return [](Count now, const Registers& last) {
        return Registers{last.gpio, now && last.pwm != 1 ? 0u : 3u, last.pwm, last.dac};
    };
}

Emulator thermal(Count threshold) {
    return [threshold, energy = Count{0}](const Step& step) mutable {
        const Count current = step.registers.adc;
        energy += current * current * 10;
        Reply reply{step, energy >= threshold, {}};
        reply.output.registers.pwm = 1;
        return reply;
    };
}

TEST_CASE("Closed-loop I squared t trips use virtual time and check the held latch", "[mcu_cosim]") {
    Scenario scenario{id, 10, 6, 20, {}};
    const auto a = simulate(scenario, stimulus(), thermal(270));
    const auto b = simulate(scenario, stimulus(), thermal(270));
    REQUIRE(a.status == Status::Pass);
    CHECK(a.trip_time_us == 20);
    CHECK(a.steps_run == 6);
    CHECK(b.trip_time_us == a.trip_time_us);
    CHECK(b.steps_run == a.steps_run);
    CHECK(simulate(scenario, stimulus(), thermal(271)).status == Status::Fail);
    scenario.max_trip_time_us = 19;
    const auto late = simulate(scenario, stimulus(), thermal(270));
    CHECK(late.status == Status::Fail);
    CHECK(late.trip_time_us == 20);
    scenario.steps = 2;
    CHECK(simulate(scenario, stimulus(), thermal(270)).status == Status::Unassessed);
    auto clear = [](const Step& step) { return Reply{step, step.step_index == 0, {}}; };
    CHECK(simulate(scenario, stimulus(), clear).status == Status::Fail);
    auto stale = [](const Step& step) { return Reply{{step.step_index, 42, {}}, true, {}}; };
    CHECK(simulate(scenario, stimulus(), stale).status == Status::Fail);
    scenario.period_us = std::numeric_limits<Count>::max();
    scenario.steps = 3;
    CHECK(simulate(scenario, stimulus(), thermal(1)).status == Status::Unassessed);
}

TEST_CASE("Missing adapters and unsupported peripherals cannot pass", "[mcu_cosim]") {
    Scenario scenario{id, 10, 4, 20, {}};
    const auto adapter = isolated_emulator(std::filesystem::absolute("absent-732-adapter.exe"));
    CHECK(simulate(scenario, stimulus(), adapter).status == Status::Unavailable);
    std::stop_source cancel;
    cancel.request_stop();
    CHECK_FALSE(isolated_emulator("cancelled.exe", cancel.get_token()));
    auto broken = [](const Step&) { return std::optional<Reply>{}; };
    CHECK(simulate(scenario, stimulus(), broken).status == Status::Unavailable);
    auto partial = [](const Step& step) { return Reply{step, true, "ADC"}; };
    CHECK(simulate(scenario, stimulus(), partial).status == Status::Unassessed);
    scenario.unmodeled_peripherals = {"watchdog"};
    CHECK(simulate(scenario, stimulus(), thermal(1)).status == Status::Unassessed);
}

#ifndef _WIN32
class LocalAdapter {
    std::filesystem::path directory;

public:
    std::filesystem::path path;

    explicit LocalAdapter(std::string_view body) {
        auto name = (std::filesystem::temp_directory_path() / "kr-mcu-XXXXXX").string();
        REQUIRE(mkdtemp(name.data()) != nullptr);
        directory = name;
        path = directory / "test adapter";
        std::ofstream file(path);
        file << "#!/bin/sh\n" << body << '\n';
        file.close();
        REQUIRE(file.good());
        std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    }

    ~LocalAdapter() {
        std::error_code error;
        std::filesystem::remove(path, error);
        std::filesystem::remove(directory, error);
    }
};

TEST_CASE("POSIX adapter closes the loop and exits on EOF", "[mcu_cosim]") {
    LocalAdapter script(R"(
        [ "$LC_ALL" = C ] && [ "$PATH" = /usr/bin:/bin ] || exit 11
        [ -z "$HOME$http_proxy$HTTPS_PROXY$LD_PRELOAD$DYLD_INSERT_LIBRARIES" ] || exit 12
        energy=0
        while read -r index time gpio adc pwm dac; do
            energy=$((energy + adc * adc * 10))
            latch=0
            if [ "$energy" -ge 270 ]; then latch=1; fi
            printf '%s %s %s %s 1 %s %s -\n' "$index" "$time" "$gpio" "$adc" "$dac" "$latch"
        done
    )");
    const auto adapter = isolated_emulator(script.path);
    REQUIRE(adapter);
    auto result = simulate({id, 10, 6, 20, {}}, stimulus(), adapter);
    REQUIRE(result.status == Status::Pass);
    CHECK(result.steps_run == 6);
    CHECK(result.trip_time_us == 20);
    CHECK_FALSE(adapter(Step{}));
    CHECK_FALSE(isolated_emulator(script.path.filename()));
    CHECK_FALSE(isolated_emulator(script.path.string() + std::string(1, '\0') + "suffix"));
    std::filesystem::permissions(script.path, std::filesystem::perms::owner_read);
    CHECK_FALSE(isolated_emulator(script.path));
}

TEST_CASE("POSIX adapter rejects broken frames and failed exits", "[mcu_cosim]") {
    const Scenario scenario{id, 10, 1, 0, {}};
    for (const auto* body : {
             "exit 3",
             "read -r request; printf 'truncated'",
             "read -r request; echo malformed",
             "read -r request; printf '0 0 0 0 0 0 1 -\\000\\n'",
             "read -r request; echo '0 0 0 0 0 0 1 -'; exec /bin/sleep 30 >&- 2>&-",
             "read -r request; echo '0 0 0 0 0 0 2 -'",
             "read -r request; echo '0 0 0 0 0 0 1-'",
             "read -r request; echo '0 0 0 0 0 0 1 - extra'",
             "read -r request; printf '%0256d\\n' 0",
             "read -r request; echo '0 0 0 0 0 0 1 -'; exit 9",
             "read -r request; echo '0 0 0 0 0 0 1 -'; read -r eof; echo junk"}) {
        CAPTURE(body);
        LocalAdapter script(body);
        const auto adapter = isolated_emulator(script.path);
        REQUIRE(adapter);
        CHECK(simulate(scenario, stimulus(), adapter).status == Status::Unavailable);
        CHECK_FALSE(adapter(Step{}));
    }
    LocalAdapter partial("read -r request; echo '0 0 0 0 0 0 0 ADC'");
    CHECK(simulate(scenario, stimulus(), isolated_emulator(partial.path)).status == Status::Unassessed);
}

TEST_CASE("POSIX adapter bounds stalled exchanges and reaps the child", "[mcu_cosim]") {
    // Report the PID, then wait for more input without completing the next frame.
    LocalAdapter script(R"(
        read -r request
        echo "0 0 $$ 0 0 0 1 -"
        read -r request
        printf '1 10'
        read -r next
    )");
    for (bool interrupt : {false, true}) {
        std::stop_source cancel;
        const auto adapter = isolated_emulator(script.path, cancel.get_token());
        REQUIRE(adapter);
        const auto reply = adapter(Step{});
        REQUIRE(reply);
        const auto child = static_cast<pid_t>(reply->output.registers.gpio);
        REQUIRE(child > 0);
        CHECK(getpgid(child) == child);
        if (interrupt) cancel.request_stop();
        CHECK_FALSE(adapter({1, 10, {}}));
        const auto waited = waitpid(child, nullptr, WNOHANG);
        const auto wait_error = errno;
        CHECK(waited == -1);
        CHECK(wait_error == ECHILD);
    }
}
#endif

TEST_CASE("Scorecard v1 preserves gated evidence and escapes arbitrary labels", "[mcu_cosim]") {
    const auto image = firmware_image();
    Scorecard card{verify_elf(manifest(image), image), verify_pins(board(), assignments(), recording()),
                   simulate({id, 10, 6, 20, {}}, stimulus(), thermal(270))};
    REQUIRE(card.overall() == Status::Pass);
    card.memory.regions[0].name = "<script>&\"\n";
    const auto json = to_json(card);
    const auto page = to_html(card);
    CHECK(json == to_json(card));
    CHECK(page == to_html(card));
    kr::detail::JsonValue value;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(value, error));
    CHECK(value.obj_val.at("schema_version").int_val == 1);
    CHECK(value.obj_val.at("overall").str_val == "Pass");
    CHECK(value.obj_val.at("cosim").obj_val.at("trip_time_us").int_val == 20);
    CHECK(page.find("<script>") == page.npos);
    CHECK(page.find("&lt;script&gt;&amp;") != page.npos);
    CHECK(page.find("build-7") != page.npos);
    card.simulation.status = Status::Unavailable;
    CHECK(card.overall() == Status::Unavailable);
    CHECK(to_json(card).find("\"overall\":\"Unavailable\"") != json.npos);
    card.simulation.status = Status::Unassessed;
    CHECK(card.overall() == Status::Unassessed);
    card.simulation.identity.variant_id = "other";
    CHECK(card.overall() == Status::Fail);
    card.simulation.identity = id;
    auto bad = board();
    bad.pins[0].rail = true;
    card.pins = verify_pins(bad, assignments(), recording());
    CHECK(card.overall() == Status::Fail);
    CHECK(to_json(card).find("\"timestamp_us\":12") != json.npos);
    CHECK(to_html(card).find("U1.PA2") != page.npos);
}
}  // namespace
