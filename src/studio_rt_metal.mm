// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Compile with ARC. One BLAS per prototype, one TLAS per snapshot.
#include "kr/studio_post_stage.hpp"
#include "kr/studio_rt_pathtracer.hpp"
#include <bit>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

namespace kr {
namespace {
using namespace studio_math;
struct F4 {
    float x, y, z, w;
};
struct Material {
    F4 base, finish, nx, ny, nz, tint;
};
struct Camera {
    F4 eye, forward, right, down;
    unsigned width, height, first, spp, rig, stage, offset;
    float floor_z;
};
struct Pixel {
    F4 rgb, albedo, normal;
};
F4 pack(Vec3 v, double w = 0) { return {float(v.x), float(v.y), float(v.z), float(w)}; }
constexpr char source[] = R"MSL(
#include <metal_raytracing>
#include <metal_stdlib>
using namespace metal;
using namespace metal::raytracing;
struct Material {
    float4 base, finish, nx, ny, nz, tint;
};
struct Camera {
    float4 eye, forward, right, down;
    uint width, height, first, spp, rig, stage, offset;
    float floor_z;
};
struct Pixel {
    float4 rgb, albedo, normal;
};
float random01(thread uint &state) {
    state = state * 747796405u + 2891336453u;
    uint z = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float((z ^ (z >> 22u)) >> 8u) * (1.f / 16777216.f);
}
float line(float x, float w, float period, float ink) {
    float2 ends = float2(x - .5f * w, x + .5f * w) + .5f * ink;
    float2 cells = floor(ends / period);
    float2 integral = cells * ink + min(ends - cells * period, ink);
    return saturate((integral.y - integral.x) / w);
}
float3 table(float2 p, float w, uint stage) {
    if (stage == 3)
        return float3(.58f, .59f, .62f);
    if (stage == 2)
        return float3(.22f, .094f, .039f) * (1 + .16f * sin(3 * p.y + sin(.13f * p.x)) * exp(-w * w));
    if (stage == 1)
        return float3(.48f, .5f, .52f) * (.95f + .05f * sin(45 * p.y) * exp(-250 * w * w));
    float x = line(p.x, w, 5, .09f), y = line(p.y, w, 5, .09f);
    float major = max(line(p.x, w, 10, .14f), line(p.y, w, 10, .14f));
    float ticks = line(p.x, w, 1, .075f) * line(p.y, w, 10, 1.4f) +
                  line(p.y, w, 1, .075f) * line(p.x, w, 10, 1.4f);
    return float3(.023f, .045f, .05f) * (1 + 1.2f * (x + y - x * y) + 2.2f * major + .9f * ticks) /
           (1 + .000005f * dot(p, p));
}
kernel void studio_rt(instance_acceleration_structure scene [[buffer(0)]],
                      device const float4 *normals [[buffer(1)]],
                      device const Material *materials [[buffer(2)]],
                      constant Camera &c [[buffer(3)]], device Pixel *pixels [[buffer(4)]],
                      uint index [[thread_position_in_grid]]) {
    uint id = c.offset + index;
    float2 uv = float2(id % c.width, id / c.width) - .5f * float2(c.width, c.height);
    float3 sum = 0, albedo = 0, normal = 0;
    intersector<triangle_data, instancing> tracer;
    tracer.assume_geometry_type(geometry_type::triangle);
    tracer.force_opacity(forced_opacity::opaque);
    for (uint s = 0; s < c.spp; ++s) {
        uint rng = id ^ (0x9e3779b9u * (s + c.first + 1));
        float jx = random01(rng), jy = random01(rng);
        float2 xy = (uv + float2(jx, jy)) * c.right.w;
        float angle = 6.2831853f * random01(rng), radius = c.eye.w * sqrt(random01(rng));
        float3 shift = radius * (c.right.xyz * cos(angle) + c.down.xyz * sin(angle));
        float3 origin = c.eye.xyz + shift;
        float3 d =
            normalize((c.forward.xyz + xy.x * c.right.xyz + xy.y * c.down.xyz) * c.forward.w - shift);
        ray r(origin, d, .05f, 1.e9f);
        auto hit = tracer.intersect(r, scene, 255u);
        float3 n, base, pos, tint = 0;
        float metalness = 0, rough = .76f, coat = 0, ior = 1.5f, transmission = 0;
        if (hit.type == intersection_type::none) {
            if (abs(d.z) < 1.e-5f || (c.floor_z - origin.z) * d.z <= 0) {
                sum += .4f;
                continue;
            }
            float t = (c.floor_z - origin.z) / d.z;
            pos = origin + t * d;
            n = float3(0, 0, d.z < 0 ? 1.f : -1.f);
            base = table(pos.xy * .001f, max(.0001f, .001f * t * c.right.w / abs(d.z)), c.stage);
            if (c.stage == 1) {
                metalness = 1;
                rough = .33f;
            }
        } else {
            auto m = materials[hit.instance_id];
            uint k = as_type<uint>(m.tint.w) + 3 * hit.primitive_id;
            float2 b = hit.triangle_barycentric_coord;
            float3 localN = (1 - b.x - b.y) * normals[k].xyz + b.x * normals[k + 1].xyz +
                            b.y * normals[k + 2].xyz;
            float3 worldN = localN.x * m.nx.xyz + localN.y * m.ny.xyz + localN.z * m.nz.xyz;
            n = dot(worldN, worldN) > 1.e-15f ? normalize(worldN) : -d;
            if (dot(n, d) > 0)
                n = -n;
            base = m.base.xyz;
            metalness = m.base.w;
            rough = m.finish.x;
            coat = m.finish.y;
            ior = m.finish.z;
            transmission = m.finish.w;
            tint = m.tint.xyz;
            pos = origin + d * hit.distance;
        }
        albedo += base;
        normal += n;
        float3 light = c.rig == 1 ? float3(.6f, -.8f, .45f) : float3(-.55f, -.5f, 1);
        if (c.forward.z > 0)
            light.z = -light.z;
        float spread = c.rig == 2 ? 1.8f : .75f;
        // Low-discrepancy light samples retain their sequence across viewport batches.
        uint scramble = id + 0x925bb69fu;
        float lx = fract(random01(scramble) + float(s + c.first) * .754877666f);
        float ly = fract(random01(scramble) + float(s + c.first) * .569840296f);
        float3 l = normalize(light + spread * float3(lx - .5f, ly - .5f, 0));
        float nl = saturate(dot(n, l)), nv = max(.001f, dot(n, -d));
        float3 h = length(l - d) > 1.e-6f ? normalize(l - d) : n;
        float nh = saturate(dot(n, h)), vh = saturate(dot(-d, h));
        float shadow = 0;
        if (nl > 0) {
            ray shadowRay(pos + n * .8f, l, .1f, 1.e8f);
            shadow =
                tracer.intersect(shadowRay, scene, 255u).type == intersection_type::none ? 1.f : 0.f;
        }
        float f = (ior - 1) / (ior + 1);
        float3 f0 = mix(float3(f * f), base, metalness);
        float3 F = mix(f0, float3(1), powr(1 - vh, 5.f));
        float alpha = max(.008f, rough * rough), a2 = alpha * alpha;
        float q = nh * nh * (a2 - 1) + 1, D = a2 / (3.14159265f * q * q);
        float k = (rough + 1) * (rough + 1) * .125f;
        float visibility = .25f / ((nv * (1 - k) + k) * (nl * (1 - k) + k));
        float3 diffuse = (1 - metalness) * base * (1 - F);
        float3 spec = F * D * visibility + coat * .55f * powr(nh, 96.f);
        float3 env = diffuse * .32f + f0 * (.23f + .65f * abs(reflect(d, n).z)) + tint * .18f;
        sum += mix(env + (diffuse + 3.14f * spec) * nl * shadow,
                   base * (.5f + .5f * nv) + spec * nl * shadow, transmission);
    }
    pixels[index] = {float4(sum / c.spp, 1), float4(albedo / c.spp, 1), float4(normal / c.spp, 1)};
}
)MSL";
void ensure(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
id<MTLBuffer> upload(id<MTLDevice> d, const auto& data) {
    auto b = [d newBufferWithBytes:data.data()
                            length:data.size() * sizeof(data[0])
                           options:MTLResourceStorageModeShared];
    ensure(b != nil, "Metal buffer allocation failed");
    return b;
}
void complete(id<MTLCommandBuffer> cmd) {
    [cmd commit];
    [cmd waitUntilCompleted];
    if (cmd.status != MTLCommandBufferStatusCompleted) {
        const char* reason = cmd.error.localizedDescription.UTF8String;
        throw std::runtime_error(reason ? reason : "Metal command failed");
    }
}
id<MTLAccelerationStructure> build(id<MTLDevice> d, id<MTLCommandBuffer> cmd,
                                   MTLAccelerationStructureDescriptor* desc) {
    auto size = [d accelerationStructureSizesWithDescriptor:desc];
    auto accel = [d newAccelerationStructureWithSize:size.accelerationStructureSize];
    auto scratch = [d newBufferWithLength:std::max<NSUInteger>(size.buildScratchBufferSize, 1)
                                  options:MTLResourceStorageModePrivate];
    auto encoder = [cmd accelerationStructureCommandEncoder];
    ensure(accel && scratch && encoder, "Metal acceleration structure unavailable");
    [encoder buildAccelerationStructure:accel
                             descriptor:desc
                          scratchBuffer:scratch
                    scratchBufferOffset:0];
    [encoder endEncoding];
    return accel;
}
} // namespace
namespace studio_detail {
// The still renderer uses the same primitive order for the CPU and Metal.
id<MTLAccelerationStructure> studio_acceleration(id<MTLDevice> device, id<MTLCommandQueue> queue,
                                                 Bytes vertices) {
    try {
        auto geometry = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        geometry.vertexBuffer = upload(device, vertices);
        geometry.vertexStride = sizeof(F4);
        geometry.triangleCount = vertices.size() / (3 * sizeof(F4));
        geometry.opaque = YES;
        auto descriptor = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        descriptor.geometryDescriptors = @[ geometry ];
        auto cmd = [queue commandBuffer];
        auto result = build(device, cmd, descriptor);
        complete(cmd);
        return result;
    } catch (const std::runtime_error&) {
        return nil;
    }
}
} // namespace studio_detail

StudioAov studio_metal_rt(const StudioParts& parts, const Box3& box, const StudioBatch& job) {
    @autoreleasepool {
        auto& s = job.shot;
        auto& a = parts.assembly;
        auto lens = studio_lens(box, s);
        size_t count = size_t(s.width) * s.height;
        ensure(count <= 100000000 && s.spp > 0 && s.spp <= 4096 && !a.instances.empty() &&
                   a.instances.size() == parts.materials.size(),
               "Invalid Metal scene");
        auto cancelled = [&] { return job.cancelled && job.cancelled(); };
        if (cancelled()) return {};
        auto device = MTLCreateSystemDefaultDevice();
        ensure(device.supportsRaytracing, "Metal ray tracing unavailable");
        auto queue = [device newCommandQueue];
        auto options = [MTLCompileOptions new];
        if (@available(macOS 15.0, *)) options.mathMode = MTLMathModeSafe;
        NSError* error = nil;
        auto library = [device newLibraryWithSource:[NSString stringWithUTF8String:source]
                                            options:options
                                              error:&error];
        if (!library) {
            const char* reason = error.localizedDescription.UTF8String;
            throw std::runtime_error(reason ? reason : "Metal compilation failed");
        }
        auto pipeline =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"studio_rt"]
                                                  error:&error];
        ensure(queue && pipeline, "Metal pipeline unavailable");
        NSMutableArray<id<MTLAccelerationStructure>>* bottom = [NSMutableArray array];
        std::vector<F4> normals;
        std::vector<unsigned> offsets;
        auto cmd = [queue commandBuffer];
        for (auto& mesh : a.prototypes) {
            if (cancelled()) return {};
            ensure(!mesh.triangles.empty(), "Empty Metal prototype");
            offsets.push_back(unsigned(normals.size()));
            std::vector<F4> positions;
            for (auto& tri : mesh.triangles)
                for (auto index : tri) {
                    auto& v = mesh.vertices.at(index);
                    positions.push_back(pack(v.position_um));
                    normals.push_back(pack(v.normal));
                }
            auto geometry = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
            geometry.vertexBuffer = upload(device, positions);
            geometry.vertexStride = sizeof(F4);
            geometry.triangleCount = mesh.triangles.size();
            geometry.opaque = YES;
            auto descriptor = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
            descriptor.geometryDescriptors = @[ geometry ];
            [bottom addObject:build(device, cmd, descriptor)];
        }
        complete(cmd);
        std::vector<Material> materials;
        std::vector<MTLAccelerationStructureInstanceDescriptor> instances;
        for (size_t i = 0; i < a.instances.size(); ++i) {
            auto& inst = a.instances[i];
            auto& t = inst.transform;
            auto surface = parts.materials[i];
            if (surface.surface == StudioSurface::Mask) surface = s.mask;
            MTLAccelerationStructureInstanceDescriptor desc{};
            desc.mask = 255;
            desc.accelerationStructureIndex = unsigned(inst.prototype);
            for (int j = 0; j < 4; ++j)
                desc.transformationMatrix.columns[j] = MTLPackedFloat3(t[j], t[j + 4], t[j + 8]);
            instances.push_back(desc);
            auto [nx, ny, nz] = studio_normal_matrix(t);
            auto tint = pack(surface.subsurface_tint);
            tint.w = std::bit_cast<float>(offsets.at(inst.prototype));
            materials.push_back(
                {pack(surface.base_rgb, surface.metalness),
                 pack({surface.roughness, surface.clearcoat, surface.ior}, surface.transmission),
                 pack(nx), pack(ny), pack(nz), tint});
        }
        auto scene = [MTLInstanceAccelerationStructureDescriptor descriptor];
        scene.instancedAccelerationStructures = bottom;
        scene.instanceCount = instances.size();
        scene.instanceDescriptorBuffer = upload(device, instances);
        cmd = [queue commandBuffer];
        auto top = build(device, cmd, scene);
        complete(cmd);
        auto ns = upload(device, normals), ms = upload(device, materials);
        auto tile = std::min<size_t>(65536, count);
        auto result = [device newBufferWithLength:tile * sizeof(Pixel)
                                          options:MTLResourceStorageModeShared];
        ensure(result != nil, "Metal output unavailable");
        Camera camera{pack(lens.eye, lens.radius_um),
                      pack(lens.forward, lens.focus_um),
                      pack(lens.right, lens.pixel_slope),
                      pack(lens.down),
                      s.width,
                      s.height,
                      job.first_sample,
                      s.spp,
                      unsigned(s.rig),
                      unsigned(s.stage),
                      0,
                      float(lens.forward.z > 0 ? box.max.z + 150 : box.min.z - 150)};
        StudioAov image{s.width, s.height, {}, {}, {}};
        image.radiance.reserve(count);
        image.albedo.reserve(count);
        image.normal.reserve(count);
        for (size_t offset = 0; offset < count; offset += tile)
            @autoreleasepool {
                if (cancelled()) return {};
                camera.offset = unsigned(offset);
                auto n = std::min(count - offset, tile);
                auto work = [queue commandBuffer];
                auto encoder = [work computeCommandEncoder];
                ensure(encoder != nil, "Metal command encoder unavailable");
                [encoder setComputePipelineState:pipeline];
                [encoder setAccelerationStructure:top atBufferIndex:0];
                for (id<MTLAccelerationStructure> resource in bottom)
                    [encoder useResource:resource usage:MTLResourceUsageRead];
                [encoder setBuffer:ns offset:0 atIndex:1];
                [encoder setBuffer:ms offset:0 atIndex:2];
                [encoder setBytes:&camera length:sizeof(camera) atIndex:3];
                [encoder setBuffer:result offset:0 atIndex:4];
                [encoder dispatchThreads:MTLSizeMake(n, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(pipeline.threadExecutionWidth, 1, 1)];
                [encoder endEncoding];
                complete(work);
                auto pixels = static_cast<const Pixel*>(result.contents);
                auto unpack = [](F4 p) { return Vec3{p.x, p.y, p.z}; };
                for (size_t i = 0; i < n; ++i) {
                    image.radiance.push_back(unpack(pixels[i].rgb));
                    image.albedo.push_back(unpack(pixels[i].albedo));
                    image.normal.push_back(unpack(pixels[i].normal));
                }
            }
        ensure(image.valid(), "Non-finite Metal AOV");
        return image;
    }
}
} // namespace kr

namespace kr::studio {
Frame metal_frame(const Settings& s, std::span<const Triangle> faces, studio_detail::Bytes parameters,
                  studio_detail::Bytes normals, studio_detail::Bytes texels) {
    static constexpr char board_source[] = R"MSL(
#include <metal_raytracing>
#include <metal_stdlib>
using namespace metal;
using namespace metal::raytracing;
#define KR_SHADER
#define KR_METAL_SHADER
#define V float3
#define vec4 float4
#define reverseBits reverse_bits
#define REF(T) thread T&
struct Hit { float t; uint id; float u, v; };
)MSL"
#include "studio_kernel.inc"
R"MSL(
struct Pixel { float4 rgb, albedo, normal; };
kernel void board_rt(primitive_acceleration_structure scene [[buffer(0)]],
                     device const float4* normals [[buffer(1)]],
                     device const uint* texels [[buffer(2)]],
                     constant Params& p [[buffer(3)]], device Pixel* pixels [[buffer(4)]],
                     constant uint2& batch [[buffer(5)]], uint index [[thread_position_in_grid]]) {
    Kernel kernelData{p, normals, texels, scene};
    float3 rgb = 0, albedo = 0, normal = 0;
    for (uint pass = 0; pass < batch.y; ++pass)
        rgb += kernelData.path(index + batch.x, uint(p.stage.w) + pass, albedo, normal);
    float len = length(normal);
    pixels[index] = {float4(rgb / batch.y, 0), float4(albedo / batch.y, 0),
                     float4(len > 0 ? normal / len : float3(0), 0)};
}
)MSL";
    @autoreleasepool {
        auto device = MTLCreateSystemDefaultDevice();
        ensure(device.supportsRaytracing, "Metal ray tracing unavailable");
        auto queue = [device newCommandQueue];
        auto options = [MTLCompileOptions new];
        if (@available(macOS 15.0, *)) options.mathMode = MTLMathModeSafe;
        NSError* error = nil;
        auto library = [device newLibraryWithSource:[NSString stringWithUTF8String:board_source]
                                            options:options error:&error];
        if (!library) {
            auto reason = error.localizedDescription.UTF8String;
            throw std::runtime_error(reason ? reason : "Metal compilation failed");
        }
        auto pipeline = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"board_rt"]
                                                             error:&error];
        ensure(queue && pipeline, "Metal pipeline unavailable");
        std::vector<F4> vertices;
        vertices.reserve(faces.size() * 3);
        for (auto& face : faces)
            for (auto v : {face.a, face.b, face.c}) vertices.push_back({v.x, v.y, v.z, 0});
        auto scene = studio_detail::studio_acceleration(device, queue, std::as_bytes(std::span(vertices)));
        ensure(scene != nil, "Metal board geometry unavailable");
        auto ns = upload(device, normals), ts = upload(device, texels);
        const unsigned count = s.width * s.height;
        const unsigned tile = std::min(count, std::clamp(2097152u / s.spp, 1u, 65536u));
        auto output = [device newBufferWithLength:tile * sizeof(Pixel) options:MTLResourceStorageModeShared];
        ensure(output != nil, "Metal output unavailable");
        Frame frame;
        frame.used_gpu = true;
        frame.device = device.name.UTF8String;
        frame.rgb.reserve(count);
        frame.albedo.reserve(count);
        frame.normal.reserve(count);
        for (unsigned offset = 0; offset < count; offset += tile) {
            @autoreleasepool {
                if (s.cancelled && s.cancelled()) return {};
                unsigned batch[] = {offset, s.spp};
                auto work = [queue commandBuffer];
                auto encoder = [work computeCommandEncoder];
                ensure(encoder != nil, "Metal encoder unavailable");
                [encoder setComputePipelineState:pipeline];
                [encoder setAccelerationStructure:scene atBufferIndex:0];
                [encoder setBuffer:ns offset:0 atIndex:1];
                [encoder setBuffer:ts offset:0 atIndex:2];
                [encoder setBytes:parameters.data() length:parameters.size() atIndex:3];
                [encoder setBuffer:output offset:0 atIndex:4];
                [encoder setBytes:batch length:sizeof(batch) atIndex:5];
                auto n = std::min(tile, count - offset);
                [encoder dispatchThreads:MTLSizeMake(n, 1, 1)
                    threadsPerThreadgroup:MTLSizeMake(pipeline.threadExecutionWidth, 1, 1)];
                [encoder endEncoding];
                complete(work);
                auto pixels = static_cast<const Pixel*>(output.contents);
                auto unpack = [](F4 v) { return Float3{v.x, v.y, v.z}; };
                for (unsigned i = 0; i < n; ++i) {
                    frame.rgb.push_back(unpack(pixels[i].rgb));
                    frame.albedo.push_back(unpack(pixels[i].albedo));
                    frame.normal.push_back(unpack(pixels[i].normal));
                }
            }
        }
        return frame;
    }
}
} // namespace kr::studio
