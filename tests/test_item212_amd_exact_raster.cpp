// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/exact_raster_amd.hpp"
#include "kr/sexpr.hpp"
#include <catch2/catch_test_macros.hpp>

#include <climits>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <fstream>
#include <random>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::raster;
using namespace kr::raster::amd;

#ifdef KR_ENABLE_HIP_RASTER
constexpr auto expected = Fallback::None;
#else
constexpr auto expected = Fallback::Unavailable;
#endif

TEST_CASE("AMD raster validates inputs and reports CPU recovery", "[amd]") {
    const Shape circle = Shape::circle({2, 2}, 1);
    const Grid g{5, 5, {0, 0}, 1};
    Backend b;
    REQUIRE_THROWS_AS(b.static_build({INT_MAX, 2, {}, 1}, {}, 1), std::invalid_argument);
    REQUIRE_THROWS_AS(b.static_build({2, 2, {}, 0}, {}, 1), std::invalid_argument);
    REQUIRE_THROWS_AS(b.static_build(g, {}, -1), std::invalid_argument);
    REQUIRE_THROWS_AS(b.make_raster_grid(g, circle, Test::Clearance), std::invalid_argument);
    REQUIRE_THROWS_AS(b.make_raster_grid(g, circle), std::invalid_argument);
    REQUIRE_THROWS_AS(b.flood_fill_zone_raster(1, 1, {}), std::invalid_argument);
    REQUIRE_THROWS_AS(b.squared_edt(1, 1, {}), std::invalid_argument);

    Audit cpu;
    cpu.request_metal = false;
    const auto reference = mask(cpu, g, circle, Test::Clearance, 1);
    for (bool enabled : {false, true}) {
        Backend limited({enabled, 1});
        const auto reason = !enabled                     ? Fallback::Disabled
                            : expected == Fallback::None ? Fallback::Budget
                                                         : Fallback::Unavailable;
        REQUIRE(limited.static_build(g, {&circle, 1}, 1) == reference);
        REQUIRE(limited.last() == reason);
        REQUIRE(limited.make_raster_grid(g, circle, Test::Closed) == mask(cpu, g, circle, Test::Closed));
        REQUIRE(limited.last() == reason);
        REQUIRE(limited.flood_fill_zone_raster(5, 5, reference).ids == cpu_islands(5, 5, reference).ids);
        REQUIRE(limited.last() == reason);
        REQUIRE(limited.squared_edt(5, 5, reference) == edt(cpu, 5, 5, reference));
        REQUIRE(limited.last() == reason);
        REQUIRE(limited.reserved() == 0);
    }
    for (auto s : {Shape::circle({0.1, 2}, 1), Shape::circle({0, 0}, 0x1p30), Shape::circle({0x1p30, 1}, 2),
                   Shape::circle({1, 1}, 0.1), Shape::polygon({{0, 0}, {2, 2}}),
                   Shape::polygon({{0, 0}, {4, 0}, {4, 4}}, {{{1, 1}, {2, 1}, {2, 2}}})}) {
        REQUIRE(b.static_build(g, {&s, 1}, 1) == mask(cpu, g, s, Test::Clearance, 1));
        REQUIRE(b.last() == Fallback::Geometry);
    }
    auto nested = Shape::rect(0, 0, 5, 5);
    nested.holes.push_back(Shape::rect(1, 1, 4, 4));
    nested.holes[0].holes.push_back(Shape::rect(2, 2, 3, 3));
    REQUIRE(b.make_raster_grid(g, nested) == mask(cpu, g, nested, Test::Ring));
    REQUIRE(b.last() == Fallback::Geometry);
}

#ifdef KR_ENABLE_HIP_RASTER
TEST_CASE("HIP runtime without a visible device reports unavailability", "[.no-device]") {
    Backend b;
    const Mask seeds{0, 1, 0};
    const auto result = b.squared_edt(3, 1, seeds);
    REQUIRE(b.last() == Fallback::Unavailable);
    REQUIRE(result == Table<std::uint64_t>{1, 0, 1});
}
#endif

TEST_CASE("AMD exact stamps preserve contacts, winding, holes and high product words", "[amd]") {
    Backend b({true, SIZE_MAX, true});
    Audit cpu;
    cpu.request_metal = false;
    auto check = [&](Grid g, Shape s, Test t, double margin = 0) {
        auto result = t == Test::Clearance ? b.static_build(g, {&s, 1}, margin) : b.make_raster_grid(g, s, t);
        REQUIRE(b.last() == expected);
        REQUIRE(result == mask(cpu, g, s, t, margin));
    };
    const Grid g{43, 29, {-2.5, -1.5}, 0.5};
    auto zone = Shape::polygon({{0, 0}, {17, 0}, {17, 12}, {10, 12}, {10, 8}, {0, 12}},
                               {{{1, 1}, {1, 4}, {5, 4}, {5, 1}}, {{11, 4}, {15, 6}, {11, 8}}});
    check(g, zone, Test::Ring);
    std::reverse(zone.pts.begin(), zone.pts.end());
    check(g, zone, Test::Ring);
    check(g, Shape::rect(0, 0, 17, 12), Test::Closed);
    for (auto s : {Shape::circle({0, 0}, 2), Shape::capsule({0, 0}, {0, 0}, 1),
                   Shape::capsule({0, 0}, {10, 10}, 1), Shape::polygon({{0, 0}, {17, 0}, {0, 0.25}}),
                   Shape::polygon({{0, 0}, {10, 0}, {8, 6}, {6, 8}, {0, 10}})}) {
        for (double d : {0., 0.5, 1., 2.}) check(g, s, Test::Clearance, d);
    }
    check({23, 17, {0, 0}, 40000000}, Shape::capsule({-900000000, 300000000}, {920000000, 800000000}, 50000000),
          Test::Clearance, 25000000);
    check({23, 17, {0x1p44, -0x1p44}, 0.5}, Shape::circle({0x1p44 + 4, 4 - 0x1p44}, 2.5), Test::Clearance, 1.5);
    REQUIRE(b.static_build(g, {}, 1) == Mask(g.nx * g.ny));
    REQUIRE(b.last() == expected);
}

TEST_CASE("AMD canonical four-neighbour IDs and squared EDT survive poisoned workspace reuse", "[amd]") {
    Backend b({true, SIZE_MAX, true});
    Audit cpu;
    cpu.request_metal = false;
    std::mt19937 random(212);
    auto compare = [&](int nx, int ny, const Mask& m) {
        const auto ref = cpu_islands(nx, ny, m);
        const auto islands = b.flood_fill_zone_raster(nx, ny, m);
        REQUIRE(b.last() == expected);
        islands.check(ref.ids, ref.sizes, ref.main, ref.count);
        const auto d = b.squared_edt(nx, ny, m);
        REQUIRE(b.last() == expected);
        REQUIRE(d == edt(cpu, nx, ny, m));
    };
    compare(3, 3, {1, 1, 0, 0, 0, 1, 1, 0, 1});
    for (int k = 0; k < 64; ++k) {
        int nx = 1 + random() % 47, ny = 1 + random() % 41;
        Mask m(nx * ny);
        for (auto& v : m) v = random() % 64 < unsigned(k) ? 255 : 0;
        compare(nx, ny, m);
    }
    Mask checker(63 * 61);
    for (std::size_t i = 0; i < checker.size(); ++i) checker[i] = i % 2;
    compare(63, 61, checker);
    Mask line(70001);
    line.front() = 1;
    compare(70001, 1, line);
    compare(1, 70001, line);
    compare(33, 31, Mask(33 * 31, 1));
    const auto capacity = b.reserved();
    compare(33, 31, Mask(33 * 31));
    REQUIRE(b.reserved() == capacity);
}

struct Layer {
    Grid grid;
    std::vector<Shape> obstacles;
    double clearance;
    Shape zone;
    Mask seeds;
};

// Read the actual copper outlines and every straight track on each side.
// The fixture is in mm, Y down. Convert its decimal coordinates to integer nm.
std::vector<Layer> board() {
#ifdef KR_SOURCE_DIR
    const auto fixture = std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures/protection_switch/usb_c.kicad_pcb";
#else
    const auto fixture = std::filesystem::path("tests/fixtures/protection_switch/usb_c.kicad_pcb");
#endif
    std::ifstream file(fixture);
    REQUIRE(file.good());
    std::ostringstream text;
    text << file.rdbuf();
    const auto pcb = parse_sexpr(text.str());
    auto nm = [](std::string mm) {
        // This fixture has positive fixed-point mm with at most six decimals.
        const auto dot = mm.find('.');
        std::size_t decimals = 0;
        if (dot != std::string::npos) {
            decimals = mm.size() - dot - 1;
            mm.erase(dot, 1);
        }
        if (decimals > 6 || mm.empty() || mm.find_first_not_of("0123456789") != std::string::npos)
            throw std::invalid_argument("expected decimal mm");
        mm.append(6 - decimals, '0');
        return double(std::stoll(mm));
    };
    auto point = [&](const SNode* p) { return Vec2{nm(p->atom_at(1)), -nm(p->atom_at(2))}; };
    std::vector<Layer> layers;
    for (const auto* z : pcb.find_all("zone")) {
        std::vector<Vec2> ring;
        for (const auto* xy : z->find("polygon")->find("pts")->find_all("xy")) ring.push_back(point(xy));
        const Grid g{153, 113, {99500000, -127500000}, 250000};
        Layer layer{g,
                    {},
                    nm(z->find("connect_pads")->find("clearance")->atom_at(1)),
                    Shape::polygon(ring),
                    Mask(g.nx * g.ny)};
        for (const auto* s : pcb.find_all("segment")) {
            if (s->find("layer")->atom_at(1) != z->find("layer")->atom_at(1)) continue;
            const auto a = point(s->find("start"));
            layer.obstacles.push_back(
                Shape::capsule(a, point(s->find("end")), nm(s->find("width")->atom_at(1)) / 2));
            const int x = int(std::round((a.x - g.first.x) / g.pitch)),
                      y = int(std::round((a.y - g.first.y) / g.pitch));
            REQUIRE((x >= 0 && x < g.nx && y >= 0 && y < g.ny));
            layer.seeds[y * g.nx + x] = 1;
        }
        layers.push_back(std::move(layer));
    }
    REQUIRE(layers.size() == 2);
    REQUIRE(layers[0].obstacles.size() + layers[1].obstacles.size() == 217);
    return layers;
}

TEST_CASE("AMD raster against both USB-C protection switch copper layers", "[amd]") {
    Backend b({true, SIZE_MAX, true});
    Audit cpu;
    cpu.request_metal = false;
    for (const auto& l : board()) {
        const auto g = l.grid;
        Mask occ(g.nx * g.ny);
        for (const auto& s : l.obstacles) {
            const auto stamp = mask(cpu, g, s, Test::Clearance, l.clearance);
            for (std::size_t i = 0; i < occ.size(); ++i) occ[i] |= stamp[i];
        }
        REQUIRE(b.static_build(g, l.obstacles, l.clearance) == occ);
        REQUIRE(b.last() == expected);
        auto zone = mask(cpu, g, l.zone, Test::Ring);
        REQUIRE(b.make_raster_grid(g, l.zone) == zone);
        REQUIRE(b.last() == expected);
        for (std::size_t i = 0; i < occ.size(); ++i) zone[i] &= !occ[i];
        const auto ref = cpu_islands(g.nx, g.ny, zone);
        b.flood_fill_zone_raster(g.nx, g.ny, zone).check(ref.ids, ref.sizes, ref.main, ref.count);
        REQUIRE(b.last() == expected);
        REQUIRE(b.squared_edt(g.nx, g.ny, l.seeds) == edt(cpu, g.nx, g.ny, l.seeds));
        REQUIRE(b.last() == expected);
    }
}
}  // namespace

#ifdef KR_RASTER_SWEEP
// Offline experiment only. Extract these shaders at build time (see the sweep README).
// clang-format off
#if 0
// BEGIN vert
#version 450
layout(push_constant) uniform Push { vec4 box; ivec4 bounds; ivec4 grid; } p;
void main() {
    vec2 xy = vec2((gl_VertexIndex & 1) == 0 ? p.box.x : p.box.z,
                   (gl_VertexIndex & 2) == 0 ? p.box.y : p.box.w);
    gl_Position = vec4(2.0 * xy / vec2(p.grid.xy) - 1.0, 0.0, 1.0);
}
// END vert
// BEGIN frag
#version 450
layout(push_constant) uniform Push { vec4 box; ivec4 bounds; ivec4 grid; } p;
layout(set=0,binding=0,std430) buffer Cells { uint value[]; } cells;
void main() {
    ivec2 q = ivec2(gl_FragCoord.xy);
    if (p.grid.z == 1 && (any(lessThan(q,p.bounds.xy)) || any(greaterThanEqual(q,p.bounds.zw)))) return;
    atomicOr(cells.value[q.y*p.grid.x+q.x], 1u);
}
// END frag
#endif
// clang-format on

#define __HIP_PLATFORM_AMD__
#include <hip/hip_runtime_api.h>
#include <vulkan/vulkan.hpp>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <sys/resource.h>
#include <chrono>
#include <iomanip>
#include <memory>
#include <array>

namespace {
using Json = nlohmann::json;
enum class Mode { Raw, Filter, Snap };
struct Push {
    float box[4];
    int bounds[4], grid[4];
};
static_assert(sizeof(Push) == 48);

vk::UniqueShaderModule shader(vk::Device device, const char* path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto bytes = std::streamoff(file.tellg());
    if (bytes <= 0 || bytes % 4) throw std::runtime_error("missing or malformed SPIR-V");
    std::vector<std::uint32_t> code(bytes / 4);
    if (!file.seekg(0).read(reinterpret_cast<char*>(code.data()), bytes)) throw std::runtime_error("shader read");
    return device.createShaderModuleUnique(vk::ShaderModuleCreateInfo({}, code));
}

// Headless Vulkan 1.3. Draw two triangles per rectangle, no colour attachment.
// Read back through a cached staging buffer to avoid per-cell PCIe reads.
class Conservative {
    vk::UniqueInstance instance;
    vk::UniqueDevice device;
    vk::Queue queue;
    vk::UniqueDeviceMemory memory, readback;
    vk::UniqueBuffer buffer, staging;
    vk::UniqueDescriptorSetLayout descriptor;
    vk::UniqueDescriptorPool pool;
    vk::DescriptorSet set;
    vk::UniquePipelineLayout layout;
    vk::UniquePipeline pipeline;
    vk::UniqueCommandPool commands;
    vk::UniqueCommandBuffer cmd;
    const std::uint32_t* mapped = nullptr;
    std::size_t capacity;

public:
    Json properties;
    explicit Conservative(std::size_t cells) : capacity(cells) {
        vk::ApplicationInfo app("item212", 1, nullptr, 0, VK_API_VERSION_1_3);
        instance = vk::createInstanceUnique(vk::InstanceCreateInfo({}, &app));
        vk::PhysicalDevice gpu;
        for (const auto& candidate : instance->enumeratePhysicalDevices()) {
            const auto p = candidate.getProperties();
            if (p.vendorID == 0x1002 && std::string(p.deviceName.data()).find("7900 XTX") != std::string::npos)
                gpu = candidate;
        }
        if (!gpu) throw std::runtime_error("RX 7900 XTX not found");
        const char* ext = VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME;
        bool supported = false;
        for (const auto& e : gpu.enumerateDeviceExtensionProperties())
            if (std::string(e.extensionName.data()) == ext) supported = true;
        if (!supported) throw std::runtime_error(ext);
        using Props = vk::PhysicalDeviceConservativeRasterizationPropertiesEXT;
        auto chain =
            gpu.getProperties2<vk::PhysicalDeviceProperties2, Props, vk::PhysicalDeviceDriverProperties>();
        const auto& p = chain.get<Props>();
        properties = {{"device", gpu.getProperties().deviceName.data()},
                      {"driver", chain.get<vk::PhysicalDeviceDriverProperties>().driverInfo.data()},
                      {"extension", ext},
                      {"mode", "VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT"},
                      {"extraPrimitiveOverestimationSize", 0},
                      {"primitiveOverestimationSize", p.primitiveOverestimationSize},
                      {"maxExtraPrimitiveOverestimationSize", p.maxExtraPrimitiveOverestimationSize},
                      {"conservativePointAndLineRasterization", bool(p.conservativePointAndLineRasterization)},
                      {"degenerateTrianglesRasterized", bool(p.degenerateTrianglesRasterized)},
                      {"primitiveUnderestimation", bool(p.primitiveUnderestimation)}};
        const auto families = gpu.getQueueFamilyProperties();
        unsigned family = 0;
        while (family < families.size() && !(families[family].queueFlags & vk::QueueFlagBits::eGraphics)) ++family;
        if (family == families.size()) throw std::runtime_error("no graphics queue");
        float priority = 1;
        vk::DeviceQueueCreateInfo q({}, family, 1, &priority);
        vk::PhysicalDeviceFeatures features;
        features.fragmentStoresAndAtomics = true;
        vk::PhysicalDeviceDynamicRenderingFeatures dynamic(true);
        vk::DeviceCreateInfo info({}, 1, &q, 0, nullptr, 1, &ext, &features, &dynamic);
        device = gpu.createDeviceUnique(info);
        queue = device->getQueue(family, 0);
        const auto bytes = cells * sizeof(std::uint32_t);
        const auto types = gpu.getMemoryProperties();
        auto allocate = [&](vk::UniqueBuffer& target, vk::UniqueDeviceMemory& allocation,
                            vk::BufferUsageFlags usage, vk::MemoryPropertyFlags flags) {
            target = device->createBufferUnique(vk::BufferCreateInfo({}, bytes, usage));
            const auto req = device->getBufferMemoryRequirements(*target);
            unsigned type = 0;
            while (type < types.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
                                                    (types.memoryTypes[type].propertyFlags & flags) != flags))
                ++type;
            if (type == types.memoryTypeCount) throw std::runtime_error("no compatible memory type");
            allocation = device->allocateMemoryUnique({req.size, type});
            device->bindBufferMemory(*target, *allocation, 0);
            return req.size;
        };
        using Usage = vk::BufferUsageFlagBits;
        using Memory = vk::MemoryPropertyFlagBits;
        properties["ssbo_allocation_bytes"] =
            allocate(buffer, memory, Usage::eStorageBuffer | Usage::eTransferDst | Usage::eTransferSrc,
                     Memory::eDeviceLocal);
        properties["staging_bytes"] = allocate(staging, readback, Usage::eTransferDst,
                                               Memory::eHostVisible | Memory::eHostCoherent | Memory::eHostCached);

        constexpr auto frag = vk::ShaderStageFlagBits::eFragment;
        constexpr auto vert = vk::ShaderStageFlagBits::eVertex;
        constexpr auto storage = vk::DescriptorType::eStorageBuffer;
        vk::DescriptorSetLayoutBinding binding(0, storage, 1, frag);
        descriptor = device->createDescriptorSetLayoutUnique(vk::DescriptorSetLayoutCreateInfo({}, 1, &binding));
        vk::DescriptorPoolSize size(storage, 1);
        pool = device->createDescriptorPoolUnique(vk::DescriptorPoolCreateInfo({}, 1, 1, &size));
        set = device->allocateDescriptorSets({*pool, 1, &*descriptor}).front();
        vk::DescriptorBufferInfo ssbo(*buffer, 0, bytes);
        vk::WriteDescriptorSet write(set, 0, 0, 1, storage, nullptr, &ssbo);
        device->updateDescriptorSets(write, {});
        vk::PushConstantRange range(vert | frag, 0, sizeof(Push));
        layout = device->createPipelineLayoutUnique(vk::PipelineLayoutCreateInfo({}, 1, &*descriptor, 1, &range));
        auto vs = shader(*device, "out/raster.vert.spv"), fs = shader(*device, "out/raster.frag.spv");
        const vk::PipelineShaderStageCreateInfo stages[] = {{{}, vert, *vs, "main"}, {{}, frag, *fs, "main"}};
        vk::PipelineVertexInputStateCreateInfo input;
        vk::PipelineInputAssemblyStateCreateInfo assembly({}, vk::PrimitiveTopology::eTriangleStrip);
        vk::PipelineViewportStateCreateInfo viewport({}, 1, nullptr, 1, nullptr);
        vk::PipelineRasterizationConservativeStateCreateInfoEXT over(
            {}, vk::ConservativeRasterizationModeEXT::eOverestimate, 0);
        vk::PipelineRasterizationStateCreateInfo raster;
        raster.setPNext(&over).setLineWidth(1);
        vk::PipelineMultisampleStateCreateInfo samples;
        vk::PipelineColorBlendStateCreateInfo blend;
        const vk::DynamicState states[] = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
        vk::PipelineDynamicStateCreateInfo state({}, 2, states);
        vk::PipelineRenderingCreateInfo rendering;
        vk::GraphicsPipelineCreateInfo pi({}, 2, stages, &input, &assembly, nullptr, &viewport, &raster, &samples,
                                          nullptr, &blend, &state, *layout);
        pi.pNext = &rendering;
        pipeline = device->createGraphicsPipelineUnique({}, pi).value;
        commands = device->createCommandPoolUnique({vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family});
        cmd = std::move(
            device->allocateCommandBuffersUnique({*commands, vk::CommandBufferLevel::ePrimary, 1}).front());
        mapped = static_cast<const std::uint32_t*>(device->mapMemory(*readback, 0, bytes));
    }

    ~Conservative() { device->unmapMemory(*readback); }

    Mask render(const Layer& l, bool zone, Mode mode) {
        const auto [w, h, first, pitch] = l.grid;
        const auto n = std::size_t(w) * h;
        if (n > capacity || first.x != 0 || first.y != 0 || pitch != 1 || l.clearance != 0.5)
            throw std::invalid_argument("expected aligned unit rectangle workload");
        cmd->reset();
        cmd->begin({vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
        cmd->fillBuffer(*buffer, 0, n * 4, 0);
        using Stage = vk::PipelineStageFlagBits;
        using Access = vk::AccessFlagBits;
        cmd->pipelineBarrier(Stage::eTransfer, Stage::eFragmentShader, {},
                             vk::MemoryBarrier(Access::eTransferWrite, Access::eShaderRead | Access::eShaderWrite),
                             {}, {});
        const vk::Rect2D area({0, 0}, {unsigned(w), unsigned(h)});
        cmd->beginRendering(vk::RenderingInfo({}, area, 1));
        cmd->bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
        cmd->bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *layout, 0, set, {});
        cmd->setViewport(0, vk::Viewport(0, 0, float(w), float(h), 0, 1));
        cmd->setScissor(0, area);
        auto draw = [&](const Shape& shape) {
            const auto b = shape.bbox();
            // Cell (x,y) is the Vulkan sample centre (x+0.5,y+0.5).
            // Half-cell clearance includes endpoint centres, ring excludes far edges.
            const int x0 = int(b.x0), y0 = int(b.y0), x1 = int(b.x1) + !zone, y1 = int(b.y1) + !zone;
            const float offset = zone ? 0.5f : 0.f;
            Push data{
                {x0 + offset, y0 + offset, x1 + offset, y1 + offset}, {x0, y0, x1, y1}, {w, h, int(mode), 0}};
            if (mode == Mode::Snap) {
                data.box[0] = x0 + 0.25f;
                data.box[1] = y0 + 0.25f;
                data.box[2] = x1 - 0.25f;
                data.box[3] = y1 - 0.25f;
            }
            cmd->pushConstants(*layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0,
                               sizeof(data), &data);
            cmd->draw(4, 1, 0, 0);
        };
        if (zone)
            draw(l.zone);
        else
            for (const auto& shape : l.obstacles) draw(shape);
        cmd->endRendering();
        cmd->pipelineBarrier(
            Stage::eTransfer | Stage::eFragmentShader, Stage::eTransfer, {},
            vk::MemoryBarrier(Access::eTransferWrite | Access::eShaderWrite, Access::eTransferRead), {}, {});
        cmd->copyBuffer(*buffer, *staging, vk::BufferCopy(0, 0, n * 4));
        cmd->pipelineBarrier(Stage::eTransfer, Stage::eHost, {},
                             vk::MemoryBarrier(Access::eTransferWrite, Access::eHostRead), {}, {});
        cmd->end();
        queue.submit(vk::SubmitInfo(0, nullptr, nullptr, 1, &*cmd));
        queue.waitIdle();
        return Mask(mapped, mapped + n);
    }
};
}  // namespace
namespace {
struct Digest {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), EVP_MD_CTX_free};
    Digest() { REQUIRE(EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) == 1); }
    template <class T> void append(const T& v) {
        REQUIRE(EVP_DigestUpdate(ctx.get(), v.data(), v.size() * sizeof(typename T::value_type)) == 1);
    }
    void append(const Islands& v) {
        append(v.ids);
        append(v.sizes);
        append(std::array<int, 2>{v.main, v.count});
    }
    std::string finish() {
        unsigned char bytes[32];
        REQUIRE(EVP_DigestFinal_ex(ctx.get(), bytes, nullptr) == 1);
        std::ostringstream text;
        for (auto b : bytes) text << std::hex << std::setw(2) << std::setfill('0') << unsigned(b);
        return text.str();
    }
};

std::vector<Layer> dense(int w, int h, int count) {
    std::vector<Layer> layers;
    for (int i = 0; i < count; ++i) {
        const int dx = i % 5, dy = i % 3;
        Layer l{{w, h, {}, 1},
                {Shape::rect(0, 0, w / 4 + dx, h / 2), Shape::rect(w / 3 + dx, 0, w / 2 + dx, h - 1),
                 Shape::rect(2 * w / 3, h / 3 + dy, w - 1, h - 1),
                 Shape::rect(w / 2, h / 2 + dy, w - 1, 2 * h / 3 + dy)},
                0.5,
                Shape::rect(1 + dx, 1 + dy, w - 2, h - 2),
                Mask(w * h)};
        // Sparse clearance sites keep the CPU reference's O(cells * seeds) tractable.
        for (int j = 0; j < 64; ++j) l.seeds[((j * 37 + i) % h) * w + (j * 71 + 3 * i) % w] = 1;
        layers.push_back(std::move(l));
    }
    return layers;
}

struct Samples {
    std::vector<double> ms;
    template <class F> auto measure(F run) {
        const auto begin = std::chrono::steady_clock::now();
        auto result = run();
        const auto end = std::chrono::steady_clock::now();
        ms.push_back(std::chrono::duration<double, std::milli>(end - begin).count());
        return result;
    }
    Json summary() const {
        auto sorted = ms;
        std::sort(sorted.begin(), sorted.end());
        REQUIRE(sorted.size() == 5);
        return {{"ms", ms},
                {"min", sorted.front()},
                {"median", sorted[2]},
                {"max", sorted.back()},
                {"range_ms", {sorted.front(), sorted.back()}},
                {"spread_ms", sorted.back() - sorted.front()}};
    }
    std::string verdict(const Samples& cpu) const {
        const auto [lo, hi] = std::minmax_element(ms.begin(), ms.end());
        const auto [a, b] = std::minmax_element(cpu.ms.begin(), cpu.ms.end());
        return *hi < *a ? "device lower" : *lo > *b ? "CPU lower" : "overlap";
    }
};

struct Differences {
    std::size_t same = 0, extra = 0, missed = 0;
    void add(const Mask& actual, const Mask& ref) {
        REQUIRE(actual.size() == ref.size());
        for (std::size_t i = 0; i < ref.size(); ++i) {
            if (actual[i] == ref[i])
                ++same;
            else if (actual[i])
                ++extra;
            else
                ++missed;
        }
    }
    Json counts() const { return {{"agree", same}, {"extra", extra}, {"missed", missed}}; }
};

struct Outputs {
    std::vector<Mask> occupied, zone;
    std::vector<Islands> islands;
    std::vector<Table<std::uint64_t>> distance;
    std::string hash() const {
        Digest digest;
        for (std::size_t i = 0; i < zone.size(); ++i) {
            digest.append(occupied[i]);
            digest.append(zone[i]);
            digest.append(islands[i]);
            digest.append(distance[i]);
        }
        return digest.finish();
    }
};

struct Sweep {
    Conservative vk{384 * 256};
    Backend cpu{{false}}, hip, dirty{{true, SIZE_MAX, true}};
    std::size_t peak = 0;
    void sample() {
        const char* path = std::getenv("KR_VRAM_USED");
        if (!path) throw std::runtime_error("set KR_VRAM_USED to RX 7900 XTX mem_info_vram_used");
        std::size_t bytes;
        if (!(std::ifstream(path) >> bytes)) throw std::runtime_error("cannot read VRAM counter");
        peak = std::max(peak, bytes);
    }

    using Timings = std::array<Samples, 4>;
    Outputs run(Backend& b, const std::vector<Layer>& layers, Timings& t) {
        // Check every backend selection outside the timed region.
        std::vector<Fallback> statuses;
        statuses.reserve(4 * layers.size());
        auto phase = [&](auto& samples, auto fn) {
            return samples.measure([&] {
                std::vector<decltype(fn(layers.front(), 0))> values;
                values.reserve(layers.size());
                for (const auto& layer : layers) {
                    values.push_back(fn(layer, values.size()));
                    statuses.push_back(b.last());
                }
                return values;
            });
        };
        Outputs o;
        o.occupied =
            phase(t[0], [&](const Layer& l, auto) { return b.static_build(l.grid, l.obstacles, l.clearance); });
        o.zone = phase(t[1], [&](const Layer& l, auto) { return b.make_raster_grid(l.grid, l.zone); });
        auto surviving = o.zone;
        for (std::size_t i = 0; i < layers.size(); ++i)
            for (std::size_t j = 0; j < surviving[i].size(); ++j) surviving[i][j] &= !o.occupied[i][j];
        o.islands = phase(t[2], [&](const Layer& l, auto i) {
            return b.flood_fill_zone_raster(l.grid.nx, l.grid.ny, surviving[i]);
        });
        o.distance =
            phase(t[3], [&](const Layer& l, auto) { return b.squared_edt(l.grid.nx, l.grid.ny, l.seeds); });
        for (auto s : statuses) REQUIRE(s == (&b == &cpu ? Fallback::Disabled : Fallback::None));
        sample();
        return o;
    }

    Json measure(const std::vector<Layer>& layers, bool aligned) {
        const auto& g = layers.front().grid;
        const auto cells = std::size_t(g.nx) * g.ny * layers.size();
        Json result{{"nx", g.nx}, {"ny", g.ny}, {"layers", layers.size()}, {"cells", cells}};
        const char* names[] = {"static_build", "make_raster_grid", "flood_fill_zone_raster", "squared_edt"};
        const char* modes[] = {"raw", "integer_filter", "quarter_inset"};
        Timings a, b, discard;
        Samples vkTimes[2][3];
        peak = 0;
        for (int round = -1; round < 5; ++round) {
            CAPTURE(round);
            Outputs ref, live;
            std::vector<Mask> rendered[2][3];
            auto devices = [&] {
                live = run(hip, layers, round < 0 ? discard : b);
                if (!aligned) return;
                for (int z = 0; z < 2; ++z)
                    for (int m = 0; m < 3; ++m) {
                        Samples warm;
                        rendered[z][m] = (round < 0 ? warm : vkTimes[z][m]).measure([&] {
                            std::vector<Mask> masks;
                            masks.reserve(layers.size());
                            for (const auto& layer : layers) masks.push_back(vk.render(layer, z, Mode(m)));
                            return masks;
                        });
                        sample();
                    }
            };
            const bool deviceFirst = round == 1 || round == 3;
            if (deviceFirst) devices();
            ref = run(cpu, layers, round < 0 ? discard : a);
            if (!deviceFirst) devices();
            for (std::size_t i = 0; i < layers.size(); ++i) {
                REQUIRE(live.occupied[i] == ref.occupied[i]);
                REQUIRE(live.zone[i] == ref.zone[i]);
                const auto& r = ref.islands[i];
                live.islands[i].check(r.ids, r.sizes, r.main, r.count);
                REQUIRE(live.distance[i] == ref.distance[i]);
            }
            const auto hash = live.hash();
            REQUIRE(hash == ref.hash());
            if (round >= 0) {
                if (round) REQUIRE(hash == result["hip_sha256"][0].get<std::string>());
                result["hip_sha256"].push_back(hash);
            }
            if (aligned)
                for (int z = 0; z < 2; ++z)
                    for (int m = 0; m < 3; ++m) {
                        Differences d;
                        for (std::size_t i = 0; i < layers.size(); ++i)
                            d.add(rendered[z][m][i], z ? ref.zone[i] : ref.occupied[i]);
                        REQUIRE(d.same + d.extra + d.missed == cells);
                        auto& counts = result["phases"][names[z]]["vulkan"][modes[m]]["cells"];
                        if (round < 0)
                            counts = d.counts();
                        else
                            REQUIRE(counts == d.counts());
                        if (m == 1) REQUIRE(d.same == cells);
                    }
        }
        // Prime the same allocation, then re-run all phases with 0xa5 poison.
        run(dirty, layers, discard);
        const auto capacity = dirty.reserved();
        REQUIRE(capacity > 0);
        result["poisoned_sha256"] = run(dirty, layers, discard).hash();
        REQUIRE(capacity == dirty.reserved());
        REQUIRE(result["poisoned_sha256"] == result["hip_sha256"][0]);
        for (int i = 0; i < 4; ++i) {
            auto& phase = result["phases"][names[i]];
            phase["hip_mismatches"] = 0;
            phase["cpu"] = a[i].summary();
            phase["hip"] = b[i].summary();
            phase["hip"]["range_verdict"] = b[i].verdict(a[i]);
            if (aligned && i < 2)
                for (int m = 0; m < 3; ++m) {
                    auto& row = phase["vulkan"][modes[m]];
                    row["timing"] = vkTimes[i][m].summary();
                    row["range_verdict"] = vkTimes[i][m].verdict(a[i]);
                }
        }
        struct rusage usage{};
        REQUIRE(getrusage(RUSAGE_SELF, &usage) == 0);
        result["process_peak_rss_kib"] = usage.ru_maxrss;
        result["device_peak_sampled_vram_bytes"] = peak;
        result["hip_workspace_bytes"] = hip.reserved();
        return result;
    }
};

TEST_CASE("RX 7900 XTX exact raster phase sweep and Vulkan conservative coverage", "[amd][sweep]") {
    hipDeviceProp_t device{};
    int index;
    REQUIRE(hipGetDevice(&index) == hipSuccess);
    REQUIRE(hipGetDeviceProperties(&device, index) == hipSuccess);
    REQUIRE(std::string(device.gcnArchName).starts_with("gfx1100"));
    REQUIRE(std::string(device.name).find("7900 XTX") != std::string::npos);
    Sweep sweep;
    Json report{{"host", "Linux ub-5"},
                {"device", device.name},
                {"arch", device.gcnArchName},
                {"vulkan", sweep.vk.properties},
                {"warmups", 1},
                {"order", {"AB", "BA", "AB", "BA", "AB"}},
                {"scope", "phase wall time including transfers and synchronization, no StudyPC speed claim"}};
    auto& cases = report["cases"];
    cases["small"] = sweep.measure(dense(48, 32, 1), true);
    cases["medium"] = sweep.measure(dense(192, 128, 4), true);
    cases["large"] = sweep.measure(dense(384, 256, 12), true);
    cases["usb_c"] = sweep.measure(board(), false);
    std::ofstream output("out/results.json");
    output << report.dump(2) << '\n';
    output.close();
    REQUIRE(output.good());
}
}  // namespace
#endif
