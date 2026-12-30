// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_spice_intel_cuda_qual.hpp"

#include "kr/dru_rules.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/spice_sim.hpp"
#include "kr/pex_extract.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::gpu::qual {
namespace {
void require(bool ok, const std::string& error) {
    if (!ok) throw std::runtime_error(error);
}

struct Instance {
    VkInstance handle{};
    ~Instance() { vkDestroyInstance(handle, nullptr); }
};

FdtdOptions vulkan(const Device& device, bool separate) {
    FdtdOptions o;
    o.backend = FdtdBackend::vulkan;
    o.separate_cpml = separate;
    o.device_name = device.name;
    return o;
}
}  // namespace

IntelDevice probe_intel(std::string_view requested) {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;
    Instance instance;
    require(vkCreateInstance(&ci, nullptr, &instance.handle) == VK_SUCCESS, "Cannot create Vulkan instance");
    std::uint32_t count = 0;
    require(vkEnumeratePhysicalDevices(instance.handle, &count, nullptr) == VK_SUCCESS, "Vulkan device count");
    std::vector<VkPhysicalDevice> devices(count);
    require(vkEnumeratePhysicalDevices(instance.handle, &count, devices.data()) == VK_SUCCESS, "Vulkan enumeration");
    devices.resize(count);
    for (auto physical : devices) {
        VkPhysicalDeviceSubgroupProperties subgroup{};
        subgroup.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
        VkPhysicalDeviceProperties2 props{};
        props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props.pNext = &subgroup;
        vkGetPhysicalDeviceProperties2(physical, &props);
        const auto& p = props.properties;
        if (p.vendorID != 0x8086 || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ||
            p.apiVersion < VK_API_VERSION_1_2 || requested != p.deviceName) continue;
        VkPhysicalDevice8BitStorageFeatures storage{};
        storage.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
        VkPhysicalDeviceFeatures2 features{};
        features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features.pNext = &storage;
        vkGetPhysicalDeviceFeatures2(physical, &features);
        IntelDevice result;
        result.id = p.deviceID;
        result.driver = p.driverVersion;
        result.subgroup = subgroup.subgroupSize;
        result.storage8 = storage.storageBuffer8BitAccess == VK_TRUE;
        auto& d = result.device;
        std::snprintf(d.name, sizeof d.name, "%s", p.deviceName);
        std::snprintf(d.driver, sizeof d.driver, "%u", p.driverVersion);
        d.flags.int64 = flag(features.features.shaderInt64 == VK_TRUE);
        d.flags.float64 = flag(features.features.shaderFloat64 == VK_TRUE);
        d.flags.max_buffer_bytes = p.limits.maxStorageBufferRange;
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i)
            result.heaps.push_back(memory.memoryHeaps[i].size);
        return result;
    }
    throw std::runtime_error("No matching Intel Vulkan 1.2 GPU");
}

std::string_view check_spice(const Device& device, const SpiceWaveforms& wave) {
    if (device.flags.float64 == Flag::Yes) {
        require(wave.used == SpiceBackend::Vulkan && wave.device == device.name &&
                wave.refusal == SpiceRefusal::None && wave.direct_solves > 0, "Expected direct Vulkan FP64");
        return {};
    }
    require(device.flags.float64 == Flag::No && wave.used == SpiceBackend::Cpu &&
            wave.refusal == SpiceRefusal::NoFloat64 && wave.diagnostic == "Vulkan shaderFloat64 is unavailable",
            "Expected live SPICE FP64 refusal");
    return unsupported;
}

Ladder ladder(const Device& device, unsigned nodes) {
    require(nodes == 14000 || nodes == 35000, "Expected an Item 405 ladder");
    PexResult p;
    p.ok = true;
    std::ostringstream deck;
    deck.imbue(std::locale::classic());
    for (unsigned i = 1; i <= nodes; ++i) {
        auto a = std::to_string(i), b = std::to_string(i - 1);
        p.resistors.push_back({"", a, "0", "", 1000});
        p.capacitors.push_back({"", a, "0", 1e-12});
        if (i > 1) {
            p.resistors.push_back({"", a, b, "", 800});
            p.capacitors.push_back({"", a, b, 0.25e-12, true});
        }
    }
    SpiceTransient request;
    request.backend = SpiceBackend::Vulkan;
    request.vulkan_device = device.name;
    request.pcg_iterations = 0;
    request.step_s = 1e-12;
    request.drives = {{"1", {0.0005, 0.001, 0.001, 0}}};
    request.probes = {"1", "2"};
    auto wave = simulate_pex_transient(p, request);
    const auto reason = check_spice(device, wave);
    if (reason.empty()) return {wave, {wave.volts, reason}};

    // The native refusal contains CPU LDL^T replay. Independently stamp
    // the identical fixed-step network for the requested sparse LU fallback.
    deck.precision(17);
    unsigned id = 0;
    for (const auto& r : p.resistors)
        deck << 'R' << ++id << ' ' << r.node_a << ' ' << r.node_b << ' ' << r.r_ohm << '\n';
    for (const auto& c : p.capacitors)
        deck << 'C' << ++id << ' ' << c.node_a << ' ' << c.node_b << ' ' << c.c_f << '\n';
    deck << "I1 0 1 pulse(0 1m 0 2p 1p 1p 5p)\n.tran 1p 4p\n.probe 1 2";
    const auto lu = simulate_transient_record(deck.str());
    require(lu.solver == "sparse-lu" && lu.time_s.size() == 5, "Expected four sparse LU steps");
    Voltages volts;
    for (auto node : {"1", "2"}) {
        const auto& samples = lu.volts.at(node);
        require(samples.size() == 5, "Incomplete sparse LU trace");
        volts.emplace_back(samples.begin() + 1, samples.end());
    }
    return {std::move(wave), {std::move(volts), reason}};
}

std::string_view check_field(const Device& device, const FdtdProfile& profile, bool dispatched) {
    require(profile.backend == FdtdBackend::vulkan && profile.precision == "binary64", "Expected binary64 Vulkan");
    if (device.flags.float64 == Flag::Yes) {
        require(dispatched && profile.device.flags.float64 == Flag::Yes &&
                std::string_view(profile.device.name) == device.name && profile.downloaded > 0,
                "Expected live FP64 fields");
        return {};
    }
    const auto& reasons = profile.refusals;
    require(device.flags.float64 == Flag::No && !dispatched && !profile.uploaded && !profile.downloaded &&
            std::find(reasons.begin(), reasons.end(), std::string(device.name) + ": needs float64") != reasons.end(),
            "Expected live field FP64 refusal");
    return unsupported;
}

// run_fdtd deliberately never substitutes a backend. Only the qualification
// caller replays on scalar CPU after checking the actual named refusal.
Qualified<FdtdResult> field(const Device& device, const FieldMesh& mesh, const FdtdRequest& r, bool separate) {
    FdtdProfile profile;
    auto result = run_fdtd(mesh, r, vulkan(device, separate), profile);
    const auto reason = check_field(device, profile, result.has_value());
    return {result ? std::move(*result) : solve_fdtd_cpu(mesh, r), reason};
}

Qualified<FdtdReflection> port(const Device& device, const FieldMesh& mesh, const FdtdRequest& r,
                           const FdtdPort& feed, bool separate) {
    FdtdProfile profile;
    auto result = run_fdtd_port(mesh, r, feed, vulkan(device, separate), profile);
    const auto reason = check_field(device, profile, result.has_value());
    return {result ? std::move(*result) : solve_fdtd_port(mesh, r, feed), reason};
}

Placement place_and_route(const Device& device, const std::string& board, std::string_view floorplan) {
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.gpu_placer = true;
    options.max_rounds = options.threads = options.router_options.threads = 1;
    options.placer_options.seed = 1;
    options.design_rules = load_kicad_design_rules(board);
    options.raw_dru_text = load_companion_dru_text(board);
    std::string error;
    if (!floorplan.empty() && !parse_floorplan_json(floorplan, options.floorplan, &error))
        throw std::invalid_argument(error);
    auto result = run_place_route_verify_loop(read_kicad_pcb_file(board), options);
    require(result.error.empty() && result.gpu_placement && result.rounds.size() == 1,
            "Grid placement failed: " + result.error);
    const auto& grid = *result.gpu_placement;
    // place_board_gpu only calls its scorer after CPU legalization, outline,
    // pad, pairwise courtyard, fixed-pose and hard-rule checks on that start.
    require(grid.variant == "vulkan-grid-lse" && grid.fallback_reason.empty() && grid.device == device.name &&
            grid.driver == device.driver && grid.starts == 8 && grid.scored == 8, "Expected eight legal Intel starts");
    const auto& round = result.rounds.front();
    require(round.placement_legal && !round.placement_violations && !round.verifier_violations &&
            !round.connections_off_board && round.connections_routed == round.connections &&
            !result.floorplan_rules.hard_rule_broken() && !result.final_pcb_text.empty(), "Unverified route");
    return {std::move(result.final_pcb_text), format_place_route_loop_json(result)};
}
}  // namespace kr::gpu::qual
