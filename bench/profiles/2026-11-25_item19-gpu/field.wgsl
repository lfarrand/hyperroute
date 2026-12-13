// SPDX-License-Identifier: AGPL-3.0-or-later
// One workgroup, at most 256 cells. Edge costs arrive rounded to CPU binary32.
struct Site { straight: u32, diagonal: u32, via: u32, goal: u32 }
@group(0) @binding(0) var<storage, read> dims: vec4<u32>;
@group(0) @binding(1) var<storage, read> site: array<Site>;
@group(0) @binding(2) var<storage, read_write> result: array<u32>;
var<workgroup> dist: array<u32, 256>;
const unreachable = 0x7f800000u;

fn relax(best: u32, previous: u32, edge: u32) -> u32 {
    if previous == unreachable || edge == unreachable { return best; }
    let candidate = bitcast<f32>(previous) + bitcast<f32>(edge);
    return min(best, bitcast<u32>(candidate)); // Nonnegative finite costs sort by bits.
}

@compute @workgroup_size(64)
fn main(@builtin(local_invocation_index) lane: u32) {
    let plane = dims.x * dims.y;
    let count = plane * dims.z;
    for (var u = lane; u < count; u += 64u) {
        dist[u] = select(unreachable, 0u, site[u].goal != 0u);
    }
    workgroupBarrier();
    // Positive edge costs imply that a shortest path uses at most count-1 edges.
    for (var round = 1u; round < count; round++) {
        var next: array<u32, 4>;
        for (var u = lane; u < count; u += 64u) {
            var best = dist[u];
            // The CPU admits a blocked source as an endpoint.
            if site[u].straight != unreachable || u == count-1u {
                let x = i32(u % dims.x);
                let y = i32((u % plane) / dims.x);
                if dims.w == 0u {
                    for (var dy = -1; dy <= 1; dy++) {
                        for (var dx = -1; dx <= 1; dx++) {
                            if dx == 0 && dy == 0 { continue; }
                            let vx = x + dx;
                            let vy = y + dy;
                            if vx < 0 || vy < 0 || vx >= i32(dims.x) || vy >= i32(dims.y) { continue; }
                            let v = (u / plane) * plane + u32(vy) * dims.x + u32(vx);
                            let edge = select(site[v].straight, site[v].diagonal, dx != 0 && dy != 0);
                            best = relax(best, dist[v], edge);
                        }
                    }
                }
                for (var l = 0u; l < dims.z; l++) {
                    let v = l * plane + u % plane;
                    if v != u { best = relax(best, dist[v], site[v].via); }
                }
            }
            next[u / 64u] = best;
        }
        workgroupBarrier();
        for (var u = lane; u < count; u += 64u) { dist[u] = next[u / 64u]; }
        workgroupBarrier();
    }
    for (var u = lane; u < count; u += 64u) { result[u] = dist[u]; }
}
