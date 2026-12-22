// SPDX-License-Identifier: AGPL-3.0-or-later
// Print the Metal capabilities that select a GPU variant. Build: swiftc -O metal_probe.swift -o metal_probe
import Metal

let d = MTLCreateSystemDefaultDevice()!
print("name", d.name)
print("architecture", d.architecture.name)
print("hasUnifiedMemory", d.hasUnifiedMemory)
print("maxBufferLength_GiB", Double(d.maxBufferLength) / 1073741824.0)
print("recommendedMaxWorkingSetSize_GiB", Double(d.recommendedMaxWorkingSetSize) / 1073741824.0)
print("maxThreadsPerThreadgroup", d.maxThreadsPerThreadgroup.width, d.maxThreadsPerThreadgroup.height,
      d.maxThreadsPerThreadgroup.depth)
print("supportsRaytracing", d.supportsRaytracing)
print("supportsFunctionPointers", d.supportsFunctionPointers)
print("supportsRaytracingFromRender", d.supportsRaytracingFromRender)
print("rasterOrderGroups", d.areRasterOrderGroupsSupported)
print("programmableSamplePositions", d.areProgrammableSamplePositionsSupported)
print("sparseTileSizeInBytes", d.sparseTileSizeInBytes)
print("metal3", d.supportsFamily(.metal3), "apple9", d.supportsFamily(.apple9))
if #available(macOS 26.0, *) { print("metal4", d.supportsFamily(.metal4)) }
