// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_npu.hpp"

#include <algorithm>
#include <fstream>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>
#else
#include <unistd.h>
#endif

namespace kr::ai {
namespace {
namespace fs = std::filesystem;

std::string lower_ascii(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

std::string pci_part(std::string_view id) {
    if (id.starts_with("0x")) id.remove_prefix(2);
    if (id.size() != 4 || id.find_first_not_of("0123456789abcdef") != id.npos) return {};
    return std::string(id);
}

bool identify(NpuDevice& d, const std::string& vendor, const std::string& device) {
    if (device.empty()) return false;
    d.pci_id = vendor + ":" + device;
    d.architecture = "unknown";
    if (vendor == "1022") {
        d.vendor = NpuVendor::AmdXdna;
        if (device == "1502") d.architecture = "xdna1";
        if (device == "17f0") d.architecture = "xdna2";
    } else if (vendor == "8086") {
        d.vendor = NpuVendor::IntelNpu;
        if (device == "7d1d" || device == "ad1d") d.architecture = "intel_npu_3720";
        if (device == "643e") d.architecture = "intel_npu_4000";
        if (device == "b03e" || device == "fd3e") d.architecture = "intel_npu_5000";
    } else return false;
    return true;
}

// Read only short text attributes. In particular, never open an accelerator node.
std::string attribute(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {};
    std::ifstream file(path);
    char line[256]{};
    if (!file.getline(line, sizeof(line))) return {};
    std::string value(line);
    if (value.ends_with('\r')) value.pop_back();
    for (unsigned char c : value)
        if (c < 32 || c > 126) return {};
    return value;
}

NpuStatus access_status(const fs::path& node) {
    std::error_code ec;
    const auto info = fs::symlink_status(node, ec);
    if (ec == std::errc::permission_denied) return NpuStatus::PermissionDenied;
    if (!fs::is_character_file(info) && !fs::is_regular_file(info)) return NpuStatus::DriverMissing;
    using enum fs::perms;
    const auto mode = info.permissions();
    if ((mode & (owner_read | group_read | others_read)) == none ||
        (mode & (owner_write | group_write | others_write)) == none) return NpuStatus::PermissionDenied;
#ifndef _WIN32
    if (::access(node.c_str(), R_OK | W_OK) != 0) return NpuStatus::PermissionDenied;
#endif
    return NpuStatus::Ready;
}

void sort_devices(std::vector<NpuDevice>& devices) {
    std::sort(devices.begin(), devices.end(), [](const auto& a, const auto& b) {
        return a.hardware_id < b.hardware_id;
    });
}

#ifdef _WIN32
// Setup class GUID, including on SDKs predating GUID_DEVCLASS_COMPUTEACCELERATOR.
constexpr GUID compute_class{0xf01a9d53, 0x3ff6, 0x48d2, {0x9f, 0x97, 0xc8, 0xa7, 0, 0x4b, 0xe1, 0x0c}};

struct DeviceSet {
    HDEVINFO handle = SetupDiGetClassDevsW(&compute_class, nullptr, nullptr, DIGCF_PRESENT);
    ~DeviceSet() {
        if (handle != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(handle);
    }
};

std::vector<ComputeAccelerator> compute_adapters() {
    DeviceSet devices;
    std::vector<ComputeAccelerator> result;
    if (devices.handle == INVALID_HANDLE_VALUE) return result;
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices.handle, i, &info); ++i) {
        char id[MAX_DEVICE_ID_LEN]{};
        if (!SetupDiGetDeviceInstanceIdA(devices.handle, &info, id, sizeof(id), nullptr)) continue;
        ULONG status = 0, problem = 0;
        const bool started = CM_Get_DevNode_Status(&status, &problem, info.DevInst, 0) == CR_SUCCESS &&
                             (status & DN_STARTED) && !(status & DN_HAS_PROBLEM);
        DEVPROPTYPE type{};
        wchar_t version[128]{};
        std::string driver;
        if (SetupDiGetDevicePropertyW(devices.handle, &info, &DEVPKEY_Device_DriverVersion, &type,
                                      reinterpret_cast<BYTE*>(version), sizeof(version), nullptr, 0) &&
            type == DEVPROP_TYPE_STRING) {
            for (wchar_t c : version) {
                if (!c || c > 127) break;
                driver += static_cast<char>(c);
            }
        }
        result.push_back({id, driver, started});
    }
    return result;
}
#endif
}  // namespace

std::vector<NpuDevice> windows_npus(std::span<const ComputeAccelerator> adapters) {
    std::vector<NpuDevice> devices;
    for (const auto& adapter : adapters) {
        NpuDevice d;
        d.hardware_id = lower_ascii(adapter.instance_id);
        const std::string_view id = d.hardware_id;
        // PCI\VEN_1022&DEV_1502 followed by optional subsystem and instance fields.
        if (id.size() < 21 || !id.starts_with("pci\\ven_") || id.substr(12, 5) != "&dev_" ||
            (id.size() > 21 && id[21] != '&' && id[21] != '\\')) continue;
        if (!identify(d, pci_part(id.substr(8, 4)), pci_part(id.substr(17, 4)))) continue;
        d.driver = "ComputeAccelerator";
        d.driver_version = adapter.driver_version;
        if (adapter.started) d.status = NpuStatus::Ready;
        devices.push_back(std::move(d));
    }
    sort_devices(devices);
    return devices;
}

std::vector<NpuDevice> linux_npus(const fs::path& sys_root, const fs::path& dev_root) {
    std::vector<NpuDevice> devices;
    std::error_code ec;
    for (fs::directory_iterator it(sys_root / "class/accel", ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (!name.starts_with("accel") || name.size() == 5 ||
            name.find_first_not_of("0123456789", 5) != name.npos) continue;
        const auto pci = it->path() / "device";
        NpuDevice d;
        if (!identify(d, pci_part(lower_ascii(attribute(pci / "vendor"))),
                      pci_part(lower_ascii(attribute(pci / "device"))))) continue;
        d.node = "accel/" + name;
        std::error_code link_error;
        const auto slot = fs::read_symlink(pci, link_error);
        d.hardware_id = link_error ? name : slot.filename().string();
        const auto link = fs::read_symlink(pci / "driver", link_error);
        d.driver = link_error ? attribute(pci / "driver") : link.filename().string();
        d.driver_version = attribute(pci / "driver_version");
        if (d.driver_version.empty()) d.driver_version = attribute(pci / "driver/module/version");
        if (d.driver_version.empty()) d.driver_version = attribute(pci / "driver/module/srcversion");
        d.firmware_version = attribute(pci / "fw_version");
        if (d.firmware_version.empty()) d.firmware_version = attribute(pci / "firmware_version");
        if (d.driver == (d.vendor == NpuVendor::AmdXdna ? "amdxdna" : "intel_vpu"))
            d.status = access_status(dev_root / d.node);
        devices.push_back(std::move(d));
    }
    sort_devices(devices);
    return devices;
}

std::vector<NpuDevice> discover_npus() {
#if defined(_WIN32)
    return windows_npus(compute_adapters());
#elif defined(__linux__)
    return linux_npus("/sys", "/dev");
#else
    return {};
#endif
}

}  // namespace kr::ai
