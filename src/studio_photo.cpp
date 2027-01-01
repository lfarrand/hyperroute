// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/studio_rt_pathtracer.hpp"
#include <algorithm>
#include <bit>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace kr {
namespace {
studio::Float3 pack(Vec3 v) { return {float(v.x), float(v.y), float(v.z)}; }
Vec3 unpack(studio::Float3 v) { return {v.x, v.y, v.z}; }

// Use the OIDN 2 C interface. The host owns all four packed float buffers.
struct OidnLibrary {
#ifdef _WIN32
    HMODULE handle = LoadLibraryExW(L"OpenImageDenoise.dll", nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    ~OidnLibrary() { if (handle) FreeLibrary(handle); }
    auto symbol(const char* name) const { return GetProcAddress(handle, name); }
#else
#ifdef __APPLE__
    void* handle = dlopen("libOpenImageDenoise.2.dylib", RTLD_LOCAL | RTLD_NOW);
#else
    void* handle = dlopen("libOpenImageDenoise.so.2", RTLD_LOCAL | RTLD_NOW);
#endif
    ~OidnLibrary() { if (handle) dlclose(handle); }
    auto symbol(const char* name) const { return dlsym(handle, name); }
#endif
};
bool oidn(StudioAov& a, const StudioCancel& cancel) {
    OidnLibrary lib;
    if (!lib.handle) return false;
    using Handle = void*;
    using Plane = void (*)(Handle, const char*, void*, int, size_t, size_t, size_t, size_t, size_t);
    using Action = void (*)(Handle);
    auto create = std::bit_cast<Handle (*)(int)>(lib.symbol("oidnNewDevice"));
    auto commit = std::bit_cast<Action>(lib.symbol("oidnCommitDevice"));
    auto error = std::bit_cast<int (*)(Handle, const char**)>(lib.symbol("oidnGetDeviceError"));
    auto filter = std::bit_cast<Handle (*)(Handle, const char*)>(lib.symbol("oidnNewFilter"));
    auto bind = std::bit_cast<Plane>(lib.symbol("oidnSetSharedFilterImage"));
    auto flag = std::bit_cast<void (*)(Handle, const char*, bool)>(lib.symbol("oidnSetFilterBool"));
    auto prepare = std::bit_cast<Action>(lib.symbol("oidnCommitFilter"));
    auto execute = std::bit_cast<Action>(lib.symbol("oidnExecuteFilter"));
    auto release = std::bit_cast<Action>(lib.symbol("oidnReleaseFilter"));
    auto close = std::bit_cast<Action>(lib.symbol("oidnReleaseDevice"));
    if (!create || !commit || !error || !filter || !bind || !flag || !prepare || !execute || !release || !close)
        return false;
    std::unique_ptr<void, Action> device(create(1), close); // OIDN_DEVICE_TYPE_CPU
    if (!device) return false;
    commit(device.get());
    if (error(device.get(), nullptr)) return false;
    static_assert(sizeof(studio::Float3) == 3 * sizeof(float));
    std::vector<studio::Float3> colour, albedo, normal, output(a.radiance.size());
    std::unique_ptr<void, Action> rt(filter(device.get(), "RT"), release);
    if (!rt) return false;
    auto image = [&](const char* name, auto& data, std::span<const Vec3> source) {
        data.reserve(source.size());
        for (auto v : source) data.push_back(pack(v));
        bind(rt.get(), name, data.data(), 3, a.width, a.height, 0, 0, 0); // OIDN_FORMAT_FLOAT3
    };
    image("color", colour, a.radiance);
    image("albedo", albedo, a.albedo);
    image("normal", normal, a.normal);
    image("output", output, {});
    flag(rt.get(), "hdr", true);
    prepare(rt.get());
    if (error(device.get(), nullptr) || (cancel && cancel())) return false;
    execute(rt.get());
    if (error(device.get(), nullptr) || (cancel && cancel()) || !std::all_of(output.begin(), output.end(), [](auto v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        })) return false;
    std::transform(output.begin(), output.end(), a.radiance.begin(), unpack);
    return true;
}
} // namespace

StudioScene studio_scene(const KiCadPcb& pcb, const StudioModelRoots& roots, const StudioShot& shot) {
    studio::BakeOptions options;
    options.mask = shot.colour;
    options.finish = shot.finish;
    StudioScene scene{studio::bake(pcb, options), studio_load_parts(pcb, roots), {}};
    auto& b = scene.board;
    auto& parts = scene.parts.assembly;
    double z = b.thickness_um * .5 + 20;
    scene.bounds = {{b.bounds.x0, b.bounds.y0, -z}, {b.bounds.x1, b.bounds.y1, z}};
    for (auto& inst : parts.instances)
        for (auto& v : parts.prototypes.at(inst.prototype).vertices)
            scene.bounds.add(studio_math::point(inst.transform, v.position_um));
    return scene;
}

StudioAov studio_trace(const StudioScene& scene, const StudioBatch& job, bool& used_gpu) {
    auto& shot = job.shot;
    auto lens = studio_lens(scene.bounds, shot);
    auto s = studio::studio_setup(scene.board, shot.width, shot.height);
    s.camera.eye_um = pack(lens.eye);
    s.camera.target_um = pack(studio_math::mul(studio_math::add(scene.bounds.min, scene.bounds.max), .5));
    s.camera.down = pack(lens.down);
    s.camera.focal_length_mm = float(shot.focal_mm);
    s.camera.f_stop = float(shot.f_stop);
    s.camera.focus_distance_um = float(lens.focus_um);
    s.first_sample = job.first_sample;
    s.spp = shot.spp;
    s.cancelled = job.cancelled;
    s.stage = shot.stage;
    s.emblem = shot.emblem;
    s.threads = shot.threads;
    bool bottom = lens.forward.z > 0;
    s.floor_z = float(bottom ? scene.bounds.max.z + 150 : scene.bounds.min.z - 150);
    if (shot.rig == StudioRig::Overcast) {
        s.lights.clear();
        s.dome = 2.5f;
    } else if (shot.rig == StudioRig::Rim) {
        s.lights.erase(s.lights.begin());
        s.lights.front().radiance = {10, 11, 13};
        s.dome = .6f;
    }
    if (bottom)
        for (auto& light : s.lights) light.centre_um.z *= -1;
#ifdef __APPLE__
    s.gpu = s.metal = shot.accelerate;
#endif
    auto f = studio::render(scene.board, s, scene.parts);
    if (!f.error.empty()) {
        s.gpu = false;
        f = studio::render(scene.board, s, scene.parts);
    }
    used_gpu = f.used_gpu;
    if (job.cancelled && job.cancelled()) return {};
    StudioAov a{shot.width, shot.height, {}, {}, {}};
    auto copy = [](auto& dst, const auto& src) {
        dst.reserve(src.size());
        for (auto v : src) dst.push_back(unpack(v));
    };
    copy(a.radiance, f.rgb);
    copy(a.albedo, f.albedo);
    copy(a.normal, f.normal);
    if (!a.valid()) throw std::runtime_error("Invalid studio image");
    return a;
}

StudioFilter studio_filter(StudioAov& a, StudioFilter filter, const StudioCancel& cancel) {
    if (!a.valid()) throw std::invalid_argument("Invalid studio image");
    if (filter == StudioFilter::None || (cancel && cancel())) return StudioFilter::None;
    if (filter == StudioFilter::Oidn && oidn(a, cancel)) return StudioFilter::Oidn;
    if (cancel && cancel()) return StudioFilter::None;
    auto filtered = studio_denoise(a, 3, {}, cancel);
    if (filtered.empty()) return StudioFilter::None;
    a.radiance.swap(filtered);
    return StudioFilter::Local;
}
void studio_save(const StudioAov& a, const StudioShot& shot, const std::filesystem::path& path, const StudioCancel& cancel) {
    auto ext = path.extension().string();
    for (auto& c : ext) if (c >= 'A' && c <= 'Z') c = char(c + ('a' - 'A'));
    if (ext == ".exr") studio_exr(a, path, false, cancel);
    else if (ext == ".png") studio_png(a, path, shot.bits, shot.tone, 0, cancel);
    else throw std::invalid_argument("Select a PNG or EXR file");
}
} // namespace kr
