// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace kr::ai {

enum class NpuVendor { AmdXdna, IntelNpu, AppleAne };
enum class NpuProvider { None, OnnxVitisAi, OnnxOpenVinoNpu, OnnxDirectMlNpu, OnnxQnn, CoreMlAne };
enum class NpuStatus { Ready, DriverMissing, PermissionDenied, RuntimeUnavailable, UnsupportedModel, ParityFailed };

struct NpuDevice {
    NpuVendor vendor = NpuVendor::AmdXdna;
    std::string hardware_id, pci_id, architecture;
    std::string driver, driver_version, firmware_version;
    NpuStatus status = NpuStatus::DriverMissing;
    std::string node{};  // Linux accelerator node, relative to the device root
    bool operator==(const NpuDevice&) const = default;
};

// One approved provider binding per Runtime. Hardware discovery alone grants no access.
// The host must enforce offline execution and cancel work at the workload deadline.
struct NpuBackend {
    NpuDevice device;
    NpuProvider provider = NpuProvider::None;
    std::string provider_version;
    bool offline = false;
    bool supports_onnx_llm = false;
    bool operator==(const NpuBackend&) const = default;
};

struct ComputeAccelerator {
    std::string instance_id, driver_version;
    bool started = false;
};

std::vector<NpuDevice> windows_npus(std::span<const ComputeAccelerator> adapters);
std::vector<NpuDevice> linux_npus(const std::filesystem::path& sys_root, const std::filesystem::path& dev_root);
std::vector<NpuDevice> discover_npus();
std::string npu_inventory_json(std::span<const NpuDevice> devices);

}  // namespace kr::ai
