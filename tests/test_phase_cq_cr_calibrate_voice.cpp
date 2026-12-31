// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_voice_lab_companion.hpp"
#include "kr/hw_auto_calibrator.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace kr::hw;
using namespace kr::ai_voice;
using namespace std::chrono_literals;
using Bytes = std::vector<std::uint8_t>;

struct Scratch {
    fs::path root;
    Scratch() {
        auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() / ("kr-cq-cr-" + std::to_string(nonce));
        REQUIRE(fs::create_directory(root));
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

HostFingerprint fixture() {
    return {"os",
            "arch",
            "cpu",
            "simd",
            kr::input_sha256("build"),
            {{"HIP", "device", "driver", "pci"}, {"Metal", "gpu", "version", "uuid"}}};
}

struct Timer {
    std::uint64_t tick = 0;
    std::uint64_t next = 100;
    std::uint64_t read() {
        tick += next;
        next = 100;
        return tick;
    }
};

TEST_CASE("CQ calibration gates every tier and every measured sample", "[cq][837]") {
    std::vector<Backend> bad;
    auto calls = std::make_shared<std::array<int, 4>>();
    for (auto kind : classes) {
        bad.push_back({"fault", kind, [kind, calls](Tier t) {
                           ++(*calls)[static_cast<int>(kind) - 'A'];
                           auto out = reference(kind, t);
                           if (t == Tier::Large) {
                               if (kind == ResultClass::Analysis)
                                   out.values[0] += 2e-12;
                               else if (kind == ResultClass::Filter)
                                   *std::find(out.cells.begin(), out.cells.end(), 1) = 0;
                               else
                                   ++out.cells[0];
                           }
                           return out;
                       }});
    }
    bad.push_back({"nan", ResultClass::Analysis, [](Tier t) {
                       auto out = reference(ResultClass::Analysis, t);
                       out.values[0] = std::numeric_limits<double>::quiet_NaN();
                       return out;
                   }});
    bad.push_back({"invalid", ResultClass::Filter, [](Tier t) {
                       auto out = reference(ResultClass::Filter, t);
                       out.cells[0] = 2;
                       return out;
                   }});
    bad.push_back({"broken", ResultClass::Advice, {}});
    bad.push_back({"short", ResultClass::Advice, [](Tier) { return Output{}; }});
    bad.push_back({"late", ResultClass::Exact, [i = 0](Tier t) mutable {
                       auto out = reference(ResultClass::Exact, t);
                       if (++i == 12) ++out.cells[1];
                       return out;
                   }});
    auto p = calibrate(fixture(), bad);
    REQUIRE_FALSE(p.timed_out);
    REQUIRE(*calls == std::array{3, 3, 3, 3});
    REQUIRE(p.trials.size() == 13);
    for (auto& row : p.trials) {
        if (row.backend == "cpu") {
            REQUIRE(row.admitted);
            continue;
        }
        CHECK_FALSE(row.admitted);
        CHECK_FALSE(row.reason.empty());
        if (row.backend == "fault") {
            const std::array reasons{"cell_mismatch", "missed_pair", "tie_break_mismatch", "binary64_residual"};
            CHECK(row.reason == reasons[static_cast<int>(row.kind) - 'A']);
        }
    }
    for (auto kind : classes)
        for (auto tier : tiers) CHECK(p.choice(kind, tier).backend == "cpu");
    Scratch s;
    REQUIRE(save_profile(s.root / "cache", p));
    REQUIRE(load_profile(s.root / "cache", fixture()).state == CacheState::Hit);
}

TEST_CASE("CQ conservative filter, tie order, medians and identical replay", "[cq][837]") {
    auto timer = std::make_shared<Timer>();
    std::vector<Backend> runners;
    for (auto kind : classes) {
        for (auto tier : tiers) {
            auto id = "runner-" + std::to_string(static_cast<int>(tier));
            runners.push_back({id, kind, [=, i = 0](Tier t) mutable {
                                   auto out = reference(kind, t);
                                   if (kind == ResultClass::Filter) out.cells[0] = 1;
                                   if (kind == ResultClass::Analysis) out.values[1] += 9e-13;
                                   if (t == tier) timer->next = std::array{1, 90, 500, 20}.at(i++);
                                   return out;
                               }});
        }
    }
    runners.push_back({"tie", ResultClass::Exact, [timer](Tier t) {
                           timer->next = 90;
                           return reference(ResultClass::Exact, t);
                       }});
    auto p = calibrate(fixture(), runners, [timer] { return timer->read(); });
    REQUIRE_FALSE(p.timed_out);
    REQUIRE(p.trials.size() == 17);
    for (const auto& trial : p.trials) CHECK(trial.admitted);
    for (auto tier : tiers) {
        for (auto kind : classes) {
            auto row = p.choice(kind, tier);
            CHECK(row.backend == "runner-" + std::to_string(static_cast<int>(tier)));
            CHECK(row.median_ns == 90);
            CHECK(row.parity_sha256.size() == 64);
        }
        auto cpu = canonical_output_sha256({}, {}, tier);
        CHECK(canonical_output_sha256(p, runners, tier) == cpu);
        auto failing = runners;
        for (auto& b : failing) b.run = [](Tier) { return Output{}; };
        CHECK(canonical_output_sha256(p, failing, tier) == cpu);
        for (auto& b : failing) b.run = {};
        CHECK(canonical_output_sha256(p, failing, tier) == cpu);
    }
    CHECK(report_json(p) == "{\"hw_calibration\":" + profile_json(p) + "}");
    Scratch s;
    const auto path = s.root / "hw.json";
    REQUIRE(save_profile(path, p));
    auto cache = load_profile(path, fixture());
    REQUIRE(cache.profile);
    CHECK(profile_json(*cache.profile) == profile_json(p));
}

TEST_CASE("CQ budget, monotonic clock, and duplicate identity fail closed", "[cq][837]") {
    const auto host = fixture();
    auto timer = std::make_shared<Timer>();
    auto p = calibrate(host,
                       {{"slow", ResultClass::Advice,
                         [timer](Tier t) {
                             timer->next = 10'000'000'000ULL;
                             return reference(ResultClass::Advice, t);
                         }}},
                       [timer] { return timer->read(); });
    REQUIRE(p.timed_out);
    REQUIRE(p.trials.empty());
    for (auto kind : classes)
        for (auto t : tiers) CHECK(p.choice(kind, t).backend == "cpu");
    CHECK_FALSE(save_profile({}, p));
    CHECK(calibrate(host, {}, [i = 100]() mutable { return --i; }).timed_out);
    CHECK_THROWS_AS(calibrate(host, {{"cpu", ResultClass::Exact, {}}}), std::invalid_argument);
    CHECK_THROWS_AS(calibrate(host, {{"bad-name!", ResultClass::Exact, {}}}), std::invalid_argument);
}

TEST_CASE("CQ only canonical profiles for this exact host may be reused", "[cq][837]") {
    Scratch s;
    const auto path = s.root / "cache";
    auto h = fixture();
    CHECK(load_profile(path, h).state == CacheState::Missing);
    auto p = calibrate(h, {});
    REQUIRE_FALSE(p.timed_out);
    REQUIRE(save_profile(path, p));
    std::reverse(h.devices.begin(), h.devices.end());
    REQUIRE(load_profile(path, h).state == CacheState::Hit);
    for (int change = 0; change < 6; ++change) {
        auto other = h;
        if (change == 0) other.devices.front().driver += "2";
        if (change == 1) other.version_digest = kr::input_sha256("next");
        if (change == 2) other.devices.pop_back();
        if (change == 3) other.devices.back().id += "1";
        if (change == 4) other.simd += " more";
        if (change == 5) other.os += "2";
        auto cache = load_profile(path, other);
        CHECK(cache.state == CacheState::Stale);
        CHECK_FALSE(cache.profile);
    }
    auto stale = [&](const std::string& bytes) {
        std::ofstream(path, std::ios::binary) << bytes;
        CHECK(load_profile(path, h).state == CacheState::Stale);
    };
    stale("");
    stale("garbage");
    stale(profile_json(p) + " ");
    auto version = profile_json(p);
    version.replace(version.find(":1,"), 3, ":2,");
    stale(version);
    auto corrupt = p;
    corrupt.selected[0][0].backend = "unverified";
    stale(profile_json(corrupt));
    corrupt = p;
    corrupt.selected[1][2].parity_sha256[0] = 'z';
    stale(profile_json(corrupt));
    corrupt = p;
    corrupt.trials.push_back(corrupt.trials.front());
    stale(profile_json(corrupt));
    corrupt = p;
    corrupt.trials.clear();
    stale(profile_json(corrupt));
    auto bytes = profile_json(p);
    bytes.erase(bytes.find("[{") + 1, bytes.find("],\"trials") - bytes.find("[{") - 1);
    stale(bytes);
    CHECK_FALSE(save_profile({}, p));
    CHECK_FALSE(save_profile(s.root / "missing" / "path", p));
    CHECK_FALSE(save_profile(s.root, p));
    std::ofstream(path.string() + ".tmp") << "held";
    CHECK_FALSE(save_profile(path, p));
}

TEST_CASE("CQ live local inventory, first run, hit and forced calibration", "[cq][837][live]") {
    Scratch s;
    auto host = probe_host();
    CHECK(host.sha256().size() == 64);
    CHECK(host.version_digest != probe_host("alternative-build").version_digest);
    std::cout << "CPU " << host.cpu << " " << host.arch << " " << host.os << '\n';
    bool hip = false, vk = false;
    for (const auto& d : host.devices) {
        std::cout << d.api << " " << d.name << " " << d.driver << '\n';
        if (d.name.find("7900 XTX") != std::string::npos) {
            hip |= d.api == "HIP";
            vk |= d.api == "Vulkan";
        }
    }
    if (std::getenv("KR_EXPECT_RX7900")) {
        REQUIRE_FALSE(host.simd.empty());
        REQUIRE(hip);
        REQUIRE(vk);
    }
    const auto path = s.root / "profile.json";
    auto start = std::chrono::steady_clock::now();
    auto run = first_run(path);
    auto elapsed = std::chrono::steady_clock::now() - start;
    std::cout << "Calibration " << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()
              << " ms " << report_json(run.profile) << '\n';
    CHECK(elapsed < 10s);
    REQUIRE_FALSE(run.profile.timed_out);
    REQUIRE(run.persisted);
    CHECK(run.cache == CacheState::Missing);
    CHECK(run.profile.fingerprint == host.sha256());
    auto native = native_backends(host);
    CHECK(run.profile.trials.size() == 4 + native.size());
    if (std::getenv("KR_EXPECT_HIP_KERNELS")) {
        REQUIRE(native.size() >= 4);
        for (const auto& row : run.profile.trials) REQUIRE(row.admitted);
        // Exercise real accelerated replay even when tiny boards favor the CPU.
        auto timer = std::make_shared<Timer>();
        auto prefer_device = native;
        for (auto& b : prefer_device) {
            b.run = [timer, run = b.run](Tier tier) {
                auto out = run(tier);
                timer->next = 1;
                return out;
            };
        }
        auto accelerated = calibrate(host, prefer_device, [timer] { return timer->read(); });
        REQUIRE_FALSE(accelerated.timed_out);
        for (auto tier : tiers) {
            for (auto kind : classes) CHECK(accelerated.choice(kind, tier).backend != "cpu");
            CHECK(canonical_output_sha256(accelerated, native, tier) == canonical_output_sha256({}, {}, tier));
        }
        REQUIRE(save_profile(path, accelerated));
        CHECK(first_run(path).cache == CacheState::Hit);
        REQUIRE(save_profile(path, run.profile));
    }
    for (auto tier : tiers)
        CHECK(canonical_output_sha256(run.profile, native, tier) == canonical_output_sha256({}, {}, tier));
    auto hit = first_run(path);
    CHECK(hit.cache == CacheState::Hit);
    CHECK(profile_json(hit.profile) == profile_json(run.profile));
    auto forced = first_run(path, true);
    CHECK(forced.persisted);
    CHECK(forced.cache == CacheState::Forced);
    auto absent = forced.profile;
    absent.trials.push_back({"offline", ResultClass::Exact, true, {}});
    absent.selected[0][0].backend = "offline";
    REQUIRE(save_profile(path, absent));
    CHECK(first_run(path).cache == CacheState::Stale);
}

TEST_CASE("CQ wall watchdog covers a blocked driver", "[.slow][837]") {
    auto start = std::chrono::steady_clock::now();
    auto result = calibrate(fixture(), {{"stalled", ResultClass::Exact, [](Tier) {
                                             std::this_thread::sleep_for(10100ms);
                                             return Output{};
                                         }}});
    REQUIRE(result.timed_out);
    CHECK(std::chrono::steady_clock::now() - start <= 10s);
    std::this_thread::sleep_for(200ms);
}

ProbeSnapshot bench() {
    return {{{"U4", "12", "3V3", "F.Cu", 1300, -500},
             {"TP7", "1", "3V3", "B.Cu", 250, 480},
             {"L2", "2", "3V3", "F.Cu", 580, 500},
             {"C1", "1", "GND", "B.Cu", 0, 0}},
            {{"3V3", Quantity::Resistance, 95, 105},
             {"3V3", Quantity::Voltage, 3.2, 3.4},
             {"3V3", Quantity::Current, 0, 2}}};
}

Bytes audio() {
    return {'R', 'I', 'F', 'F', 42,  0,   0, 0,   'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16,
            0,   0,   0,   1,   0,   1,   0, 128, 62,  0,   0,   0,   125, 0,   0,   2,   0,
            16,  0,   'd', 'a', 't', 'a', 6, 0,   0,   0,   0,   128, 0,   0,   255, 127};
}

TEST_CASE("CR bounded PCM16 RIFF reader validates every length and format field", "[cr][841]") {
    auto wav = audio();
    auto samples = read_wav(wav);
    REQUIRE(samples);
    CHECK(*samples == std::vector<std::int16_t>{-32768, 0, 32767});
    for (std::size_t i = 0; i < wav.size(); ++i) {
        auto truncated = wav;
        auto prefix = std::span(truncated).first(i);
        if (i > 8) truncated.at(4) = static_cast<std::uint8_t>(i - 8);
        CHECK_FALSE(read_wav(prefix));
    }
    for (auto offset : {0, 4, 8, 12, 16, 20, 22, 24, 28, 32, 34, 36, 40, 43}) {
        auto invalid = wav;
        ++invalid[offset];
        CHECK_FALSE(read_wav(invalid));
    }
    auto extra = wav;
    extra.insert(extra.begin() + 12, {'J', 'U', 'N', 'K', 1, 0, 0, 0, 7, 0});
    extra[4] += 10;
    CHECK(read_wav(extra) == samples);
    extra = wav;
    extra.insert(extra.end(), wav.begin() + 36, wav.end());
    extra[4] += 14;
    CHECK_FALSE(read_wav(extra));
    extra = wav;
    extra.push_back(0);
    ++extra[4];
    CHECK_FALSE(read_wav(extra));
    extra = wav;
    extra[40] = 5;
    CHECK_FALSE(read_wav(extra));
    CHECK_FALSE(read_wav(Bytes(1000000)));
}

TEST_CASE("CR missing or rejected weights cannot produce any transcript", "[cr][841]") {
    Scratch s;
    bool attempted = false;
    auto reject = [&](std::span<const std::uint8_t>) -> Decoder {
        attempted = true;
        return {};
    };
    Companion absent({}, reject);
    CHECK_FALSE(attempted);
    Companion invalid(Bytes{1}, reject);
    CHECK(attempted);
    Companion throws(Bytes{1}, [](auto) -> Decoder { throw std::runtime_error("invalid model"); });
    Companion broken(Bytes{1}, [](auto) -> Decoder {
        return [](Pcm) -> std::optional<std::string> { throw std::runtime_error("decoder failed"); };
    });
    for (auto* c : {&absent, &invalid, &throws, &broken}) {
        REQUIRE(c->state() == MicState::Off);
        c->opt_in(Trigger::PushToTalk);
        c->press(Trigger::PushToTalk, true);
        auto reply = c->wav(audio(), bench(), s.root, 0);
        CHECK(reply.status == VoiceStatus::Unavailable);
        CHECK(reply.reason == "whisper_model_absent");
        CHECK_FALSE(reply.command);
    }
    CHECK(fs::is_empty(s.root));
}

TEST_CASE("CR microphone opt-in, exact WAV to probe and chained note", "[cr][841]") {
    Scratch s;
    auto board = bench();
    int calls = 0;
    std::string command = "Highlight U4 pin 12";
    Companion c(Bytes{1, 2}, [&](auto bytes) -> Decoder {
        REQUIRE(bytes.size() == 2);
        return [&](Pcm samples) {
            ++calls;
            CHECK(samples.size() == 3);
            CHECK(samples.front() == -32768);
            return command;
        };
    });
    auto send = [&] { return c.wav(audio(), board, s.root, 123456789); };
    CHECK_FALSE(c.indicator());
    c.press(Trigger::FootPedal, true);
    CHECK(c.state() == MicState::Off);
    CHECK(send().status == VoiceStatus::Off);
    c.opt_in(Trigger::FootPedal);
    c.press(Trigger::PushToTalk, true);
    CHECK(c.state() == MicState::Armed);
    CHECK_FALSE(c.indicator());
    CHECK(send().status == VoiceStatus::Off);
    c.press(Trigger::FootPedal, true);
    REQUIRE(c.indicator());
    CHECK(c.wav({}, board, s.root, 0).status == VoiceStatus::InvalidAudio);
    CHECK(c.pcm({}, board, s.root, 0).status == VoiceStatus::InvalidAudio);
    CHECK(c.pcm(std::vector<std::int16_t>(480001), board, s.root, 0).status == VoiceStatus::InvalidAudio);
    CHECK(calls == 0);
    auto highlight = send();
    CHECK(highlight.status == VoiceStatus::Ready);
    CHECK(highlight.command == VoiceCommand::HighlightPin);
    CHECK(highlight.pad == board.pads[0]);
    CHECK(highlight.zoom == Rect{300, -1500, 2300, 500});
    command = "HIGHLIGHT, you four PIN twelve.";
    CHECK(send().pad == highlight.pad);
    command = "Highlight U 4 pin twelve";
    CHECK(send().zoom == highlight.zoom);
    command = "What connects to test point seven?";
    const auto connected = send();
    CHECK(connected.command == VoiceCommand::QueryConnectivity);
    CHECK(connected.net == "3V3");
    CHECK(connected.connected == std::vector<std::string>{"L2.2", "TP7.1", "U4.12"});
    command = "WHAT CONNECTS TO TP7?";
    CHECK(send().connected == connected.connected);
    command = "Show expected resistance on 3V3";
    CHECK(send().expected == board.expected[0]);
    command = "Show expected voltage on 3.3V";
    CHECK(send().expected == board.expected[1]);
    command = "Show expected current on three point three volts.";
    CHECK(send().expected == board.expected[2]);
    CHECK(fs::is_empty(s.root));
    command = "Log bring-up note: L2 hits 78 C at 2 A";
    const auto first = send();
    REQUIRE(first.entry);
    CHECK(first.command == VoiceCommand::LogBringUpNote);
    CHECK(first.entry->note == "L2 hits 78 C at 2 A");
    CHECK(first.entry->unix_ms == 123456789);
    CHECK(first.entry->previous_sha256 == std::string(64, '0'));
    command = R"(Log bringup note "L2" at 2 A \ hot)";
    auto second = send();
    REQUIRE(second.entry);
    CHECK(second.entry->previous_sha256 == first.entry->sha256);
    const auto entries = read_log(s.root);
    REQUIRE(entries);
    CHECK(*entries == std::vector<Entry>{*first.entry, *second.entry});
    CHECK(calls == 10);
    c.press(Trigger::FootPedal, false);
    CHECK_FALSE(c.indicator());
    c.off();
    CHECK(c.state() == MicState::Off);
    CHECK(send().status == VoiceStatus::Off);
    const auto file = s.root / ".hrvault" / "bring-up.jsonl";
    REQUIRE(fs::is_regular_file(file));
    CHECK(std::distance(fs::recursive_directory_iterator(s.root), fs::recursive_directory_iterator{}) == 2);
    std::fstream edit(file, std::ios::binary | std::ios::in | std::ios::out);
    std::string line;
    std::getline(edit, line);
    edit.seekp(line.find("78 C"));
    edit << "99";
    edit.close();
    CHECK_FALSE(read_log(s.root));
    CHECK(resolve(command, board, s.root, 1).result == VoiceCommandResult::LogFailed);
}

TEST_CASE("CR closed command grammar prevents mutation and ambiguous resolution", "[cr][841]") {
    Scratch s;
    auto board = bench();
    auto run = [&](std::string_view text) { return resolve(text, board, s.root, 100); };
    for (auto text : {"Delete trace U4",
                      "Apply ghost fix",
                      "Reroute 3V3",
                      "Move C12",
                      "Approve waiver",
                      "change schematic",
                      "swap footprint",
                      "override BOM",
                      "edit copper",
                      "relax rules",
                      "auto-fix",
                      "Add a via",
                      "Save",
                      "Rip-up all",
                      "what connects to TP7 then remove L2",
                      "Log bring up note: delete U4",
                      "Log bring-up note: reroute 3V3",
                      "Highlight U4 pin 12 and widen",
                      "log bring-up note",
                      "show expected power on GND",
                      "show expected current on 3V3 then go",
                      "unknown",
                      "",
                      "a\nb"}) {
        CAPTURE(text);
        const auto r = run(text);
        CHECK(r.result == VoiceCommandResult::RefusedMutationForbidden);
        CHECK(r.reason.find("manual click confirmation") != std::string::npos);
        CHECK_FALSE(r.entry);
    }
    CHECK(board.pads == bench().pads);
    CHECK(fs::is_empty(s.root));
    CHECK(run("highlight U4 pin 13").result == VoiceCommandResult::NotFound);
    CHECK(run("what connects to TP8").result == VoiceCommandResult::NotFound);
    CHECK(run("show expected current on GND").result == VoiceCommandResult::NotFound);
    CHECK(run("show expected current on -3.3V").result == VoiceCommandResult::RefusedMutationForbidden);
    auto negative = run("Log bring-up note: -3.3V at TP7");
    REQUIRE(negative.entry);
    CHECK(negative.entry->note == "-3.3V at TP7");
    board.pads.push_back(board.pads.front());
    CHECK(run("highlight U4 pin 12").result == VoiceCommandResult::NotFound);
    board.expected.push_back(board.expected[0]);
    CHECK(run("show expected resistance on 3V3").result == VoiceCommandResult::NotFound);
    board.expected[1].low = 5;
    CHECK(run("show expected voltage on 3V3").result == VoiceCommandResult::NotFound);
}

TEST_CASE("CR malformed journal, truncated line and linked targets fail closed", "[cr][841]") {
    Scratch s;
    const auto file = s.root / ".hrvault" / "bring-up.jsonl";
    auto log = [&](std::int64_t time) {
        return resolve("log bring up note: L2 hot", bench(), s.root, time).result;
    };
    REQUIRE(read_log(s.root)->empty());
    CHECK(log(-1) == VoiceCommandResult::LogFailed);
    REQUIRE(log(0) == VoiceCommandResult::Resolved);
    fs::resize_file(file, fs::file_size(file) - 1);
    CHECK_FALSE(read_log(s.root));
    std::ofstream(file) << "invalid\n";
    CHECK_FALSE(read_log(s.root));
    CHECK(log(1) == VoiceCommandResult::LogFailed);
    fs::remove(file);
    const auto board = s.root / "board";
    std::ofstream(board) << "protected";
    fs::create_hard_link(board, file);
    CHECK(log(1) == VoiceCommandResult::LogFailed);
#ifndef _WIN32
    fs::remove(file);
    fs::create_symlink(board, file);
    CHECK(log(1) == VoiceCommandResult::LogFailed);
#endif
    CHECK(fs::file_size(board) == 9);
    fs::remove(file);
    fs::create_directory(file);
    CHECK(log(1) == VoiceCommandResult::LogFailed);
    CHECK_FALSE(read_log({}));
}
} // namespace
