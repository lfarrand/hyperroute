// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_vendor_scoped_kernels.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {
using namespace kr::gpu::scoped;
using kr::exact::Point;
using kr::gpu::Flag;
using kr::gpu::ResultClass;
using Word = std::uint32_t;
using I = std::int64_t;
constexpr auto done = Completion::Completed;
constexpr auto cpu = Tier::CpuAuthoritative;
constexpr auto cuda = Tier::NvidiaCuda;
constexpr auto vkTier = Tier::VulkanSubgroup;
constexpr auto graph = Kernel::Adjacency;
constexpr auto stamp = Kernel::Raster;
constexpr auto filter = Kernel::Broadphase;

Probe device(Tier tier, Vendor vendor, unsigned lanes = 32) {
    Probe p{};
    p.tier = tier;
    p.vendor = vendor;
    p.lanes = lanes;
    p.sm = 80;
    p.id = "one";
    p.device.name[0] = 'X';
    p.device.driver[0] = '1';
    p.device.flags.int64 = p.device.flags.ray_traversal = p.device.flags.unified_memory = Flag::Yes;
    p.enabled = p.runtime = p.ballot = p.shuffle = p.arithmetic = p.vulkan12 = true;
    p.ray_api = p.solver_library = p.bytes_no_copy = true;
    p.evidence.fill(Evidence{true, 100, 10});
    return p;
}

Selection choose(const Probe& p, Kernel k = graph, std::string_view engine = {}) {
    return select(std::span(&p, 1), k, engine);
}

TEST_CASE("GV11 selects native capabilities independently of optional libraries", "[gpu][202]") {
    CHECK(result_class(graph) == ResultClass::Exact);
    CHECK(result_class(stamp) == ResultClass::Exact);
    CHECK(result_class(filter) == ResultClass::Filter);
    auto n = device(cuda, Vendor::Nvidia);
    for (unsigned sm : {80, 89, 90}) {
        n.sm = sm;
        auto s = choose(n, graph, "cuda");
        CHECK(s.tier == cuda);
        CHECK(s.traversal == Traversal::Optix);
        CHECK(s.solver == Solver::CuDss);
    }
    n.solver_library = n.ray_api = false;
    CHECK(choose(n).tier == cuda);
    CHECK(choose(n).solver == Solver::Cpu);
    CHECK(choose(n).traversal == Traversal::None);
    CHECK(choose(device(vkTier, Vendor::Nvidia)).tier == vkTier);
    for (unsigned lanes : {16, 32}) {
        auto i = device(Tier::IntelLevelZero, Vendor::Intel, lanes);
        CHECK(choose(i, stamp, "level-zero").tier == Tier::IntelLevelZero);
        i.tier = vkTier;
        auto s = choose(i, filter, "vulkan");
        CHECK(s.tier == vkTier);
        CHECK(s.traversal == Traversal::VulkanRayQuery);
        CHECK(s.solver == Solver::OneMklPardiso);
    }
    for (unsigned lanes : {32, 64}) {
        auto a = device(Tier::AmdHipVulkan, Vendor::Amd, lanes);
        auto s = choose(a, graph, "hip");
        CHECK(s.tier == Tier::AmdHipVulkan);
        CHECK(s.traversal == Traversal::HipRt);
        CHECK(s.solver == Solver::RocSolver);
        a.tier = vkTier;
        CHECK(choose(a).traversal == Traversal::VulkanRayQuery);
    }
    auto m = device(Tier::AppleMetal, Vendor::Apple);
    auto s = choose(m, stamp, "metal");
    CHECK(s.tier == Tier::AppleMetal);
    CHECK(s.bytes_no_copy);
    CHECK(s.solver == Solver::AccelerateSparse);
    CHECK(s.traversal == Traversal::MetalRayTracing);
    m.device.flags.unified_memory = Flag::Unknown;
    CHECK_FALSE(choose(m).bytes_no_copy);
}

TEST_CASE("GV11 rejects missing evidence and incompatible adapters", "[gpu][202]") {
    CHECK(select({}, graph).tier == cpu);
    CHECK(choose(Probe{}).tier == cpu);
    const auto n = device(cuda, Vendor::Nvidia);
    CHECK(choose(n, graph, "hip").unavailable);
    CHECK(choose(n, graph, "auto").tier == cuda);
    CHECK(choose(n, graph, "cpu").tier == cpu);
    for (auto v : {device(cuda, Vendor::Amd), device(cuda, Vendor::Nvidia, 64),
                   device(Tier::AmdHipVulkan, Vendor::Amd, 16), device(Tier::AppleMetal, Vendor::Apple, 16),
                   device(Tier::IntelLevelZero, Vendor::Intel, 64), device(vkTier, Vendor::Unknown)}) {
        CHECK(choose(v).tier == cpu);
    }
    auto i = device(vkTier, Vendor::Intel);
    i.vulkan12 = false;
    CHECK(choose(i).tier == cpu);
    i.vulkan12 = true;
    i.arithmetic = false;
    CHECK(choose(i).tier == cpu);
    for (auto flag : {&Probe::runtime, &Probe::enabled, &Probe::ballot, &Probe::shuffle}) {
        auto p = n;
        p.*flag = false;
        CHECK(choose(p).tier == cpu);
    }
    auto p = n;
    p.sm = 79;
    CHECK(choose(p).tier == cpu);
    p = n;
    p.device.flags.int64 = Flag::Unknown;
    CHECK(choose(p).tier == cpu);
    p = n;
    p.device.driver[0] = 0;
    CHECK(choose(p).tier == cpu);
    p = n;
    p.evidence[0].passed = false;
    CHECK(choose(p).tier == cpu);
    CHECK(choose(p, filter).tier == cuda);
    p.evidence[0] = {true, 100, 2001};
    CHECK(choose(p).tier == cpu);
    p.evidence[0].dispatch_bound_ms = 2000;
    CHECK(choose(p).tier == cuda);
    p.device.flags.watchdog_ms = 500;
    CHECK(choose(p).tier == cpu);
    std::array adapters{n, device(vkTier, Vendor::Intel)};
    adapters[1].id = "two";
    adapters[1].evidence[0].calibration_ns = 10;
    CHECK(select(adapters, graph).id == "two");
    adapters[0].discrete = true;
    CHECK(select(adapters, graph).id == "one");
    std::reverse(adapters.begin(), adapters.end());
    CHECK(select(adapters, graph).id == "one");
    CHECK(select(adapters, graph, "vulkan").id == "two");
}

std::vector<Shape> wave() {
    std::vector<Shape> shapes;
    for (Word i = 0; i < 2051; ++i) {
        const I x = I(i % 257 / 11) * 11;
        shapes.push_back({{x, 0}, {x + 8, 0}, i % 71, 1u << (i % 3), 1, 1});
    }
    // One complete 128-hit record plus sparse records spanning several subgroups.
    for (Word i = 127; i < 256; ++i) shapes[i] = {{10, 0}, {16, 0}, i + 1000, 7, 1, 1};
    shapes[0] = {{INT64_MIN, 1}, {INT64_MIN + 5, 1}, 0, 3, 0, 2};
    shapes[1] = {{INT64_MIN + 7, 1}, {INT64_MIN + 8, 1}, 1, 2};
    shapes[2] = {{INT64_MAX, 1}, {INT64_MAX, 1}, 2, 3, UINT32_MAX, UINT32_MAX};
    shapes[3] = shapes[0];
    shapes[4] = shapes[1];
    shapes[4].layers = 4;
    return shapes;
}

TEST_CASE("Class A wide wave, 64-bit endpoints, exact ties and single-edge faults", "[gpu][202]") {
    const auto shapes = wave();
    Pairs expected;
    for (Word u = 0; u < shapes.size(); ++u) {
        for (Word v = u + 1; v < shapes.size(); ++v) {
            const auto& a = shapes[u];
            const auto& b = shapes[v];
            if (a.net == b.net || !(a.layers & b.layers)) continue;
            // Independent oracle for these collinear segments.
            const auto& left = a.a.x <= b.a.x ? a : b;
            const I r = I(a.radius) + b.radius + std::max(a.clearance, b.clearance);
            if (a.a.y == b.a.y &&
                kr::exact::contact(left.a, left.b, std::max(a.a, b.a), r) != kr::exact::Contact::Apart)
                expected.push_back({u, v});
        }
    }
    REQUIRE(expected.size() > 10000);
    REQUIRE(std::count_if(expected.begin(), expected.end(), [](Pair p) { return p.u == 127 && p.v / 128 == 1; }) ==
            128);
    REQUIRE(expected.front() == Pair{0, 1});
    REQUIRE(adjacency(shapes) == expected);
    for (const auto& p :
         {device(cuda, Vendor::Nvidia), device(vkTier, Vendor::Intel, 16), device(vkTier, Vendor::Amd, 64)}) {
        const auto s = choose(p);
        CHECK(verify_pairs(s, graph, shapes, done, expected).used == p.tier);
        auto trace = expected;
        trace.pop_back();
        const auto dropped = verify_pairs(s, graph, shapes, done, trace);
        CHECK(dropped.used == cpu);
        CHECK(dropped.status == Status::Mismatch);
        CHECK(dropped.missed == 1);
        CHECK(dropped.value == expected);
        trace = expected;
        trace.push_back({0, 2});
        CHECK(verify_pairs(s, graph, shapes, done, trace).used == cpu);
        std::swap(trace[0], trace[1]);
        trace.pop_back();
        CHECK(verify_pairs(s, graph, shapes, done, trace).used == cpu);
    }
}

constexpr Grid grid{{-17, -20}, 2, 67, 49};
std::vector<Shape> copper() {
    std::vector<Shape> shapes{{{-14, -8}, {32, 27}, 0, 0x80000001, 2, 500, Kind::Box},
                              {{3, 4}, {3, 4}, 1, 2, 5},
                              {{-900000000, -900000000}, {900000000, 900000000}, 2, 4, 2},
                              {{-900000000, -900000000}, {900000000, 900000000}, 3, 8, UINT32_MAX}};
    for (Word i = 0; i < 271; ++i) {
        I x = i % 23 * 5, y = i / 23 * 6;
        shapes.push_back(
            {{x, y}, {x + 3, y - 4}, i, 1u << (4 + i % 27), i % 5, 0, i % 2 ? Kind::Segment : Kind::Box});
    }
    return shapes;
}

TEST_CASE("Class A exact dense multi-layer raster rejects even one changed bit", "[gpu][202]") {
    const auto shapes = copper();
    Raster expected;
    for (Word y = 0; y < grid.height; ++y) {
        for (Word x = 0; x < grid.width; ++x) {
            const Point p{grid.first.x + x * grid.pitch, grid.first.y + y * grid.pitch};
            Word mask = 0;
            for (const Shape& s : shapes) {
                Point a = s.a, b = s.b;
                if (s.kind == Kind::Box)
                    a = b = {std::clamp(p.x, s.a.x, s.b.x),
                             std::clamp(p.y, std::min(s.a.y, s.b.y), std::max(s.a.y, s.b.y))};
                if (kr::exact::contact(a, b, p, s.radius) != kr::exact::Contact::Apart) mask |= s.layers;
            }
            expected.push_back(mask);
        }
    }
    REQUIRE(raster(shapes, grid) == expected);
    const auto selected = choose(device(vkTier, Vendor::Intel), stamp);
    CHECK(verify_raster(selected, shapes, grid, done, expected).used == vkTier);
    auto corrupt = expected;
    corrupt.at(grid.width * grid.height - 1) ^= 1;
    const auto checked = verify_raster(selected, shapes, grid, done, corrupt);
    CHECK(checked.used == cpu);
    CHECK(checked.value == expected);
    CHECK(verify_raster(selected, shapes, grid, Completion::CompletionFailed, {}).status ==
          Status::CompletionFailed);
}

const std::vector<Shape> batch{
    {{-20, 0}, {20, 0}, 0, 1, 1, 2},
    {{0, -10}, {0, 20}, 1, 1},                // interior crossing
    {{-4, 5}, {4, 9}, 2, 1, 2, 1, Kind::Box}, // tangent to 0, crossed by 1
    {{-2, 6}, {0, 7}, 3, 1, 0, 0, Kind::Box}, // inside 2
    {{20, 4}, {20, 4}, 4, 1, 0, 1},           // outside 0
    {{20, 4}, {20, 4}, 4, 2},                 // disjoint layer
    {{INT64_MIN, INT64_MIN}, {INT64_MAX, INT64_MAX}, 5, 4},
    {{INT64_MIN, INT64_MAX}, {INT64_MAX, INT64_MIN}, 6, 4},
    {{0, 0}, {1, 1}, 7, 8},
    {{1, 0}, {2, 1}, 8, 8}, // AABB false positive
    {{1, 0}, {2, 1}, 8, 8}, // same net
};
const Pairs truth{{0, 1}, {0, 2}, {1, 2}, {1, 3}, {2, 3}, {6, 7}};

TEST_CASE("Class B checks every candidate, rejects one miss and canonicalises traversal order", "[gpu][202]") {
    REQUIRE(exact_pairs(batch) == truth);
    auto trace = adjacency(batch);
    REQUIRE(trace.size() > truth.size());
    std::reverse(trace.begin(), trace.end());
    trace.push_back({1, 0});
    trace.push_back({4, 5});
    trace.push_back({9, 10});
    for (auto p : {device(cuda, Vendor::Nvidia), device(vkTier, Vendor::Intel),
                   device(Tier::AmdHipVulkan, Vendor::Amd), Probe{}}) {
        auto s = choose(p, filter);
        const auto verified = verify_pairs(s, filter, batch, done, trace);
        CHECK(verified.value == truth);
        CHECK(verified.used == s.tier);
        CHECK(verified.status == (s.tier == cpu ? Status::Cpu : Status::Verified));
        auto faulty = trace;
        std::erase(faulty, Pair{6, 7});
        const auto missed = verify_pairs(s, filter, batch, done, faulty);
        CHECK(missed.used == cpu);
        CHECK(missed.value == truth);
        if (s.tier != cpu) CHECK(missed.missed == 1);
    }
    auto s = choose(device(cuda, Vendor::Nvidia), filter);
    for (Pair bad : {Pair{2, 2}, Pair{0, UINT32_MAX}}) {
        trace.push_back(bad);
        CHECK(verify_pairs(s, filter, batch, done, trace).status == Status::InvalidTrace);
        trace.pop_back();
    }
    CHECK(verify_pairs(s, graph, batch, done, trace).status == Status::InvalidTrace);
    CHECK(verify_pairs(s, filter, batch, Completion::SubmissionFailed, {}).status == Status::SubmissionFailed);
    CHECK_THROWS_AS(verify_pairs(s, stamp, batch, done, {}), std::invalid_argument);
}

TEST_CASE("Class B exact projection, rounded box corners and large clearance", "[gpu][202]") {
    // Projection on the interior of a 3:4 diagonal. The distance is 5.
    std::array<Shape, 2> pair{{{{0, 0}, {30, 40}, 0, 1}, {{11, 23}, {11, 23}, 1, 1, 5}}};
    CHECK(exact_pairs(pair).size() == 1);
    pair[1].radius = 4;
    CHECK(exact_pairs(pair).empty());
    pair[0] = {{2, 2}, {-2, -2}, 0, 1, 0, 0, Kind::Box};
    pair[1] = {{5, 6}, {9, 9}, 1, 1, 2, 3, Kind::Box};
    CHECK(exact_pairs(pair).size() == 1);
    --pair[1].clearance;
    CHECK(exact_pairs(pair).empty());
    pair[0] = {{0, 0}, {0, 0}, 0, 1, UINT32_MAX, UINT32_MAX};
    const I gap = 3 * I(UINT32_MAX);
    pair[1] = {{gap, 0}, {gap, 1}, 1, 1, UINT32_MAX};
    CHECK(exact_pairs(pair).size() == 1);
    --pair[0].radius;
    CHECK(exact_pairs(pair).empty());
}

TEST_CASE("Class A can translate a tile to either end of the signed range", "[gpu][202]") {
    const Grid translated{{INT64_MIN, INT64_MAX - 2}, 1, 3, 3};
    std::array shapes{Shape{translated.first, {INT64_MIN + 2, INT64_MAX}, 0, 0x80000000}};
    REQUIRE(describe(vkTier, stamp, shapes, translated));
    CHECK(raster(shapes, translated) == Raster{0x80000000, 0, 0, 0, 0x80000000, 0, 0, 0, 0x80000000});
}

TEST_CASE("Launch bounds, wire format, empty work and malformed readback", "[gpu][202]") {
    CHECK_FALSE(describe(cpu, graph, batch));
    CHECK_FALSE(describe(vkTier, graph, {}));
    CHECK_FALSE(describe(vkTier, stamp, batch, grid));
    CHECK_FALSE(describe(cuda, stamp, batch, {}));
    CHECK_FALSE(describe(cuda, graph, std::vector<Shape>(66000)));
    CHECK(raster({}, {}).empty());
    CHECK_THROWS_AS(raster({}, {{}, 0, 1, 1}), std::invalid_argument);
    CHECK_THROWS_AS(raster({}, {{INT64_MAX, 0}, 1, 2, 1}), std::overflow_error);
    auto invalid = batch;
    invalid[0].kind = static_cast<Kind>(77);
    CHECK_THROWS_AS(adjacency(invalid), std::invalid_argument);
    const auto launch = describe(cuda, graph, wave());
    REQUIRE(launch);
    CHECK(launch->entry == "kr_adjacency");
    CHECK(launch->groups == 2051 * 17);
    CHECK(launch->words == launch->groups * 129);
    CHECK(describe(cuda, filter, batch)->entry == "kr_broadphase");
    const auto tile = describe(cuda, stamp, copper(), grid);
    REQUIRE(tile);
    CHECK(tile->entry == "kr_raster");
    CHECK(tile->words == grid.width * grid.height);
    CHECK(tile->groups == (tile->words + 31) / 32);
    CHECK(describe(vkTier, stamp, copper(), grid)->entry == "main");
    std::vector<Word> records(129 * 3);
    records[0] = 2;
    records[1] = 1;
    records[2] = 2;
    REQUIRE(unpack(records, 3) == Pairs{{0, 1}, {0, 2}});
    for (Word bad : {0u, 1u, 3u}) {
        records[2] = bad;
        CHECK_FALSE(unpack(records, 3));
    }
    records[0] = 129;
    CHECK_FALSE(unpack(records, 3));
    CHECK_FALSE(unpack(records, 4));
    CHECK(unpack({}, 0)->empty());
}

TEST_CASE("Vulkan subgroup source and offline SPIR-V gate", "[gpu][202]") {
    namespace fs = std::filesystem;
    const auto path = fs::path(__FILE__).parent_path().parent_path() / describe(vkTier, graph, batch)->source;
    std::ifstream file(path);
    REQUIRE(file.good());
    std::string source(std::istreambuf_iterator<char>{file}, {});
    CHECK(source.find("subgroupBallot(") != std::string::npos);
    CHECK(source.find("subgroupExclusiveAdd(") != std::string::npos);
#if defined(__unix__) || defined(__APPLE__)
    if (std::system("command -v glslangValidator >/dev/null && command -v spirv-val >/dev/null") != 0)
        SKIP("offline SPIR-V tools unavailable");
    // Run from the repository root so the shell receives only a fixed command.
    if (!fs::exists("src/gpu_vendor_scoped_kernels_subgroup.comp")) SKIP("run offline gate from source root");
    REQUIRE(std::system(R"(set -eu
        d=$(mktemp -d)
        trap 'rm -f "$d/k.spv" "$d/log"; rmdir "$d"' EXIT
        glslangValidator --quiet -V --target-env vulkan1.2 src/gpu_vendor_scoped_kernels_subgroup.comp -o "$d/k.spv" >"$d/log" 2>&1
        spirv-val --target-env vulkan1.2 "$d/k.spv" >>"$d/log" 2>&1
        test ! -s "$d/log" || { cat "$d/log"; exit 1; })") == 0);
#endif
}
} // namespace

// Optional device check. Build with -DKR_TEST_VENDOR_VULKAN -lvulkan and
// set KR_VENDOR_SPV to the validated Vulkan 1.2 binary. The normal CPU
// tests do not need a loader, SDK, device or driver.
#ifdef KR_TEST_VENDOR_VULKAN
#include <vulkan/vulkan.hpp>
#include <cstring>

namespace {
struct Storage {
    vk::UniqueDeviceMemory memory;
    vk::UniqueBuffer buffer;

    Storage(vk::Device device, vk::PhysicalDevice gpu, std::size_t bytes) {
        buffer = device.createBufferUnique({{}, bytes, vk::BufferUsageFlagBits::eStorageBuffer});
        const auto req = device.getBufferMemoryRequirements(*buffer);
        const auto types = gpu.getMemoryProperties();
        const auto flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
        for (Word i = 0; i < types.memoryTypeCount; ++i) {
            if ((req.memoryTypeBits & (1u << i)) && (types.memoryTypes[i].propertyFlags & flags) == flags) {
                memory = device.allocateMemoryUnique({req.size, i});
                device.bindBufferMemory(*buffer, *memory, 0);
                return;
            }
        }
        FAIL("No coherent, host-visible storage");
    }
};

TEST_CASE("Class A/B on a Vulkan compute device", "[gpu][202][vulkan]") {
    const char* path = std::getenv("KR_VENDOR_SPV");
    REQUIRE(path);
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    REQUIRE(stream.good());
    const std::size_t bytes = stream.tellg();
    REQUIRE(bytes % 4 == 0);
    std::vector<Word> code(bytes / 4);
    stream.seekg(0);
    REQUIRE(stream.read(reinterpret_cast<char*>(code.data()), bytes).good());

    vk::ApplicationInfo app;
    app.apiVersion = VK_API_VERSION_1_2;
    const auto instance = vk::createInstanceUnique({{}, &app});
    const auto devices = instance->enumeratePhysicalDevices();
    REQUIRE_FALSE(devices.empty());
    const auto gpu = devices.front();
    auto props = gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceSubgroupProperties>();
    const auto& subgroup = props.get<vk::PhysicalDeviceSubgroupProperties>();
    const auto required = vk::SubgroupFeatureFlagBits::eBasic | vk::SubgroupFeatureFlagBits::eBallot |
                          vk::SubgroupFeatureFlagBits::eArithmetic;
    REQUIRE((subgroup.supportedOperations & required) == required);
    REQUIRE(bool(subgroup.supportedStages & vk::ShaderStageFlagBits::eCompute));
    REQUIRE(gpu.getFeatures().shaderInt64);
    REQUIRE(gpu.getProperties().apiVersion >= VK_API_VERSION_1_2);
    const auto queues = gpu.getQueueFamilyProperties();
    Word family = 0;
    while (family < queues.size() && !(queues[family].queueFlags & vk::QueueFlagBits::eCompute)) ++family;
    REQUIRE(family < queues.size());
    float priority = 1;
    const vk::DeviceQueueCreateInfo qinfo({}, family, 1, &priority);
    vk::PhysicalDeviceFeatures features;
    features.shaderInt64 = true;
    const auto device = gpu.createDeviceUnique(vk::DeviceCreateInfo({}, 1, &qinfo).setPEnabledFeatures(&features));
    const auto queue = device->getQueue(family, 0);
    constexpr auto type = vk::DescriptorType::eStorageBuffer;
    constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
    constexpr auto bind = vk::PipelineBindPoint::eCompute;
    const vk::DescriptorSetLayoutBinding bindings[] = {{0, type, 1, compute}, {1, type, 1, compute}};
    const auto layout = device->createDescriptorSetLayoutUnique({{}, 2, bindings});
    const vk::PushConstantRange range(compute, 0, sizeof(Params));
    const auto pipelineLayout = device->createPipelineLayoutUnique({{}, 1, &*layout, 1, &range});
    const auto shader = device->createShaderModuleUnique({{}, bytes, code.data()});
    const vk::PipelineShaderStageCreateInfo stage({}, compute, *shader, "main");
    const auto pipeline = device->createComputePipelineUnique({}, {{}, stage, *pipelineLayout}).value;
    const vk::DescriptorPoolSize size(type, 2);
    const auto pool = device->createDescriptorPoolUnique({{}, 1, 1, &size});
    const auto set = device->allocateDescriptorSets({*pool, 1, &*layout}).front();
    const auto commands = device->createCommandPoolUnique({{}, family});
    const auto dispatch = [&](Kernel k, const std::vector<Shape>& shapes, Grid area = {}) {
        CAPTURE(k, subgroup.subgroupSize);
        const auto launch = describe(vkTier, k, shapes, area);
        REQUIRE(launch);
        const auto inBytes = shapes.size() * sizeof(Shape);
        const auto outBytes = launch->words * sizeof(Word);
        Storage in(*device, gpu, inBytes), out(*device, gpu, outBytes);
        std::memcpy(device->mapMemory(*in.memory, 0, inBytes), shapes.data(), inBytes);
        device->unmapMemory(*in.memory);
        const vk::DescriptorBufferInfo a(*in.buffer, 0, inBytes), b(*out.buffer, 0, outBytes);
        const vk::WriteDescriptorSet writes[] = {{set, 0, 0, 1, type, nullptr, &a},
                                                 {set, 1, 0, 1, type, nullptr, &b}};
        device->updateDescriptorSets(writes, {});
        const auto cmd = device->allocateCommandBuffers({*commands, vk::CommandBufferLevel::ePrimary, 1}).front();
        cmd.begin(vk::CommandBufferBeginInfo{});
        cmd.bindPipeline(bind, *pipeline);
        cmd.bindDescriptorSets(bind, *pipelineLayout, 0, set, {});
        cmd.pushConstants(*pipelineLayout, compute, 0, sizeof(Params), &launch->params);
        cmd.dispatch(launch->groups, 1, 1);
        const vk::MemoryBarrier barrier(vk::AccessFlagBits::eShaderWrite, vk::AccessFlagBits::eHostRead);
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eHost, {},
                            barrier, {}, {});
        cmd.end();
        queue.submit(vk::SubmitInfo({}, nullptr, nullptr, 1, &cmd), {});
        queue.waitIdle();
        Raster output(launch->words);
        std::memcpy(output.data(), device->mapMemory(*out.memory, 0, outBytes), outBytes);
        device->unmapMemory(*out.memory);
        if (k == stamp) {
            CHECK(output == raster(shapes, area));
        } else {
            const auto pairs = unpack(output, Word(shapes.size()));
            REQUIRE(pairs);
            if (k == graph)
                CHECK(*pairs == adjacency(shapes));
            else {
                CHECK(std::includes(pairs->begin(), pairs->end(), truth.begin(), truth.end()));
                CHECK(std::binary_search(pairs->begin(), pairs->end(), Pair{0, 4})); // conservative sum
            }
        }
    };
    dispatch(graph, wave());
    dispatch(stamp, copper(), grid);
    dispatch(filter, batch);
    dispatch(stamp, {{{INT64_MIN, INT64_MAX - 2}, {INT64_MIN + 2, INT64_MAX}, 0, 0x80000000}},
             {{INT64_MIN, INT64_MAX - 2}, 1, 3, 3});
}
} // namespace
#endif
