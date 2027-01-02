// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 1126: opt-in router validation for synchronous and asynchronous Vulkan ray queries.
// Default builds keep KR_PERSISTENT_RT=OFF and report the disabled/unavailable state explicitly
// via Catch2 SKIP rather than silently faking a GPU pass.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/version.hpp"

#ifdef KR_PERSISTENT_RT
#include <cstdio>
#include <filesystem>
#include <iostream>
#include "kr/input_sha256.hpp"
#include "persistent.hpp"
#endif

namespace {

using namespace kr;
using namespace krtest;

class ScopedEnv {
public:
    explicit ScopedEnv(const char* name) : name_(name), previous_(krtest::environment(name)) {}
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

    void set(const std::string& value) { assign(value); }
    void unset() { clear(); }

    ~ScopedEnv() {
        if (previous_) {
            assign(*previous_);
        } else {
            clear();
        }
    }

private:
    void assign(const std::string& value) {
#ifdef _WIN32
        _putenv_s(name_, value.c_str());
#else
        setenv(name_, value.c_str(), 1);
#endif
    }

    void clear() {
#ifdef _WIN32
        _putenv_s(name_, "");
#else
        unsetenv(name_);
#endif
    }

    const char* name_;
    std::optional<std::string> previous_;
};

std::uint64_t fnv1a(const std::string& s) {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    return h;
}

#ifdef KR_PERSISTENT_RT
std::string hex64(std::uint64_t v) {
    char buf[19];
    std::snprintf(buf, sizeof buf, "0x%016llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string raw_session(const Board& b, const RouteResult& r, const char* name) {
    std::ostringstream os;
    write_ses(os, b, r, name, std::string(name) + ".dsn");
    return os.str();
}
#endif

std::string normalized_session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "golden", "golden.dsn");
    std::string s = os.str();
    const std::string v = "(host_version \"" KR_VERSION "\")";
    const auto at = s.find(v);
    if (at != std::string::npos) s.replace(at, v.size(), "(host_version)");
    return s;
}

BoardSpec crossing_board() {
    BoardSpec s;
    s.w = 30000;
    s.h = 24000;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col)
            s.comps.push_back(
                {"THT2", "R" + std::to_string(row * 4 + col + 1), 4000.0 + col * 7000, 4000.0 + row * 8000});
    for (int k = 0; k < 4; ++k) {
        const std::string top = "R" + std::to_string(k + 1), bot = "R" + std::to_string(8 + 4 - k);
        const std::string mid = "R" + std::to_string(4 + ((k + 1) % 4) + 1);
        s.nets.push_back({"A" + std::to_string(k), {top + "-1", bot + "-2"}});
        s.nets.push_back({"B" + std::to_string(k), {top + "-2", mid + "-1", bot + "-1"}});
    }
    return s;
}

BoardSpec smd_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 4;
    for (int k = 0; k < 6; ++k) {
        s.comps.push_back({"SMD2", "U" + std::to_string(k + 1), 3000.0 + k * 3600, 3000});
        s.comps.push_back({"SMD2", "V" + std::to_string(k + 1), 3000.0 + k * 3600, 13000});
    }
    for (int k = 0; k < 6; ++k) {
        s.nets.push_back(
            {"S" + std::to_string(k), {"U" + std::to_string(k + 1) + "-1", "V" + std::to_string(6 - k) + "-2"}});
        s.nets.push_back(
            {"T" + std::to_string(k), {"U" + std::to_string(k + 1) + "-2", "V" + std::to_string(k + 1) + "-1"}});
    }
    s.classes = "    (class pwr S0 S5 (rule (width 600) (clearance 250)))\n";
    return s;
}

void verify_clearance_and_connectivity(const Board& b, const RouteResult& r, const RouterOptions& opt) {
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        if (r.nets[i].complete()) {
            INFO("net " << b.nets[i].name);
            CHECK(krtest::copper_connected(b, r, static_cast<int>(i)));
        }
    }
}

bool require_gpu_hardware() {
    const auto flag = krtest::environment("KR_REQUIRE_RAY_QUERY_GPU");
    return flag.has_value() && !flag->empty() && *flag != "0";
}

}  // namespace

TEST_CASE("ray_query: CPU default keeps golden boards verified and unchanged", "[ray_query][item1126]") {
    ScopedEnv shader_env("HYPERROUTE_RT_SHADER");
    ScopedEnv async_env("HYPERROUTE_RT_ASYNC");
    shader_env.unset();
    async_env.unset();

    RouterOptions opt;
    opt.edge_clearance_um = 300;
    opt.threads = 2;

    const std::pair<BoardSpec, std::uint64_t> cases[] = {
        {crossing_board(), 0x654bfb51ba711c29ULL},
        {smd_board(), 0x26d319b74fa4269bULL},
    };
    for (const auto& [spec, expected_hash] : cases) {
        const Board b = read_dsn(make_dsn(spec));
#ifdef KR_PERSISTENT_RT
        kr::grid_router::reset_persistent_rt_summary();
#endif
        const RouteResult r = route_board(b, opt);
        verify_clearance_and_connectivity(b, r, opt);
        const std::string norm = normalized_session(b, r);
        CHECK(fnv1a(norm) == expected_hash);
#ifdef KR_PERSISTENT_RT
        const auto summary = kr::grid_router::persistent_rt_summary();
        CHECK(summary.rt_reports == 0);
        CHECK(summary.async_reports == 0);
        CHECK(summary.builds == 0);
#endif
    }
}

TEST_CASE("ray_query: synchronous and asynchronous Vulkan ray queries match CPU session", "[ray_query][item1126]") {
#ifndef KR_PERSISTENT_RT
    const char* msg =
        "Experimental Vulkan ray-query backend is disabled (KR_PERSISTENT_RT=OFF; CPU default). "
        "Configure with -DKR_PERSISTENT_RT=ON to run synchronous and asynchronous GPU ray-query checks.";
    if (require_gpu_hardware()) {
        FAIL(msg);
    }
    SKIP(msg);
#else
    const auto probe = probe_persistent_rt_device();
    if (!probe.available) {
        const std::string msg = "Unavailable Vulkan ray-query hardware: " + probe.reason;
        if (require_gpu_hardware()) {
            FAIL(msg);
        }
        SKIP(msg);
    }

    std::string shader_path;
    if (const auto env_shader = krtest::environment("HYPERROUTE_RT_SHADER");
        env_shader.has_value() && !env_shader->empty()) {
        shader_path = *env_shader;
    } else {
#ifdef KR_PERSISTENT_RT_SHADER
        shader_path = KR_PERSISTENT_RT_SHADER;
#endif
    }
    INFO("shader_path=" << shader_path);
    REQUIRE_FALSE(shader_path.empty());
    REQUIRE(std::filesystem::is_regular_file(shader_path));

    ScopedEnv shader_env("HYPERROUTE_RT_SHADER");
    ScopedEnv async_env("HYPERROUTE_RT_ASYNC");

    struct BoardCase {
        const char* name;
        BoardSpec spec;
        std::uint64_t golden_hash;
    };
    const BoardCase boards[] = {
        {"crossing", crossing_board(), 0x654bfb51ba711c29ULL},
        {"smd-4-layer", smd_board(), 0x26d319b74fa4269bULL},
    };

    for (const auto& bc : boards) {
        const Board b = read_dsn(make_dsn(bc.spec));
        for (int threads : {2, 4}) {
            CAPTURE(bc.name, threads);
            RouterOptions opt;
            opt.edge_clearance_um = 300;
            opt.threads = threads;

            // 1. CPU reference (default path, no ray-query environment variables).
            shader_env.unset();
            async_env.unset();
            kr::grid_router::reset_persistent_rt_summary();
            const RouteResult cpu = route_board(b, opt);
            const auto cpu_rt = kr::grid_router::persistent_rt_summary();
            verify_clearance_and_connectivity(b, cpu, opt);
            REQUIRE(cpu_rt.rt_reports == 0);
            REQUIRE(cpu_rt.async_reports == 0);
            const std::string cpu_ses = raw_session(b, cpu, bc.name);
            const std::string cpu_sha = kr::input_sha256(cpu_ses);
            const std::uint64_t cpu_fnv = fnv1a(normalized_session(b, cpu));
            CHECK(cpu_fnv == bc.golden_hash);

            // 2. Synchronous Vulkan ray-query path.
            shader_env.set(shader_path);
            async_env.unset();
            kr::grid_router::reset_persistent_rt_summary();
            const RouteResult sync = route_board(b, opt);
            const auto sync_rt = kr::grid_router::persistent_rt_summary();
            verify_clearance_and_connectivity(b, sync, opt);
            const std::string sync_ses = raw_session(b, sync, bc.name);
            const std::string sync_sha = kr::input_sha256(sync_ses);
            CHECK(sync_ses == cpu_ses);
            CHECK(sync_sha == cpu_sha);
            CHECK(sync.connections_routed == cpu.connections_routed);
            CHECK(sync.connections == cpu.connections);
            CHECK(sync.expansions == cpu.expansions);
            CHECK(sync.searches == cpu.searches);
            CHECK(sync_rt.rt_reports >= 1);
            CHECK(sync_rt.async_reports == 0);
            CHECK(sync_rt.builds >= 1);
            CHECK(sync_rt.batches >= 1);
            CHECK(sync_rt.probes >= 1);
            CHECK(sync_rt.device_name == probe.device_name);

            // 3. Asynchronous Vulkan ray-query path.
            shader_env.set(shader_path);
            async_env.set("1");
            kr::grid_router::reset_persistent_rt_summary();
            const RouteResult async = route_board(b, opt);
            const auto async_rt = kr::grid_router::persistent_rt_summary();
            verify_clearance_and_connectivity(b, async, opt);
            const std::string async_ses = raw_session(b, async, bc.name);
            const std::string async_sha = kr::input_sha256(async_ses);
            CHECK(async_ses == cpu_ses);
            CHECK(async_sha == cpu_sha);
            CHECK(async.connections_routed == cpu.connections_routed);
            CHECK(async.connections == cpu.connections);
            CHECK(async.expansions == cpu.expansions);
            CHECK(async.searches == cpu.searches);
            CHECK(async_rt.rt_reports >= 1);
            CHECK(async_rt.async_reports == async_rt.rt_reports);
            CHECK(async_rt.builds >= 1);
            CHECK(async_rt.queued >= 1);
            CHECK(async_rt.conflicts == 0);
            CHECK(async_rt.failed == 0);
            CHECK(async_rt.device_name == probe.device_name);

            std::cout << "item1126 ray_query device=\"" << probe.device_name << "\" api=" << probe.api_version
                      << " board=" << bc.name << " threads=" << threads << " routed=" << cpu.connections_routed << "/"
                      << cpu.connections << " expansions=" << cpu.expansions << " ses_bytes=" << cpu_ses.size()
                      << " cpu_sha256=" << cpu_sha << " sync_sha256=" << sync_sha << " async_sha256=" << async_sha
                      << " fnv1a=" << hex64(cpu_fnv) << " sync(reports=" << sync_rt.rt_reports
                      << ",builds=" << sync_rt.builds << ",batches=" << sync_rt.batches << ",probes=" << sync_rt.probes
                      << ",free=" << sync_rt.free_edges << ")"
                      << " async(reports=" << async_rt.async_reports << ",builds=" << async_rt.builds
                      << ",batches=" << async_rt.batches << ",probes=" << async_rt.probes
                      << ",free=" << async_rt.free_edges << ",queued=" << async_rt.queued
                      << ",dropped=" << async_rt.dropped << ",late=" << async_rt.late
                      << ",conflicts=" << async_rt.conflicts << ",failed=" << async_rt.failed << ")\n";
        }
    }
#endif
}
