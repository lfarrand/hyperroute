// SPDX-License-Identifier: AGPL-3.0-or-later
// One workgroup owns a window. Only the lowest (f, node) may settle next.
struct Params {
    nx: u32, ny: u32, layers: u32, via_only: u32,
    xmin: u32, ymin: u32, xmax: u32, ymax: u32,
    budget: u32, cap_on_source: u32,
}
struct Site { straight: u32, diagonal: u32, via: u32, flags: u32 }
@group(0) @binding(0) var<storage, read> p: Params;
@group(0) @binding(1) var<storage, read> sites: array<Site>;
@group(0) @binding(2) var<storage, read_write> lookup: array<u32>;
// Header: expansions, active, exhausted, stop node, stop f. Then (node, f) pairs.
@group(0) @binding(3) var<storage, read_write> trace: array<u32>;

const inf = 0x7f800000u;
const none = 0xffffffffu;
var<workgroup> dist: array<u32, 256>;
var<workgroup> priority: array<u32, 256>;
var<workgroup> settled: array<u32, 256>;
var<workgroup> h: array<f32, 256>;
var<workgroup> scaled: array<u32, 256>;
var<workgroup> min_f: atomic<u32>;
var<workgroup> min_id: atomic<u32>;
var<workgroup> selected: u32;
var<workgroup> stop_f: u32;

fn axis_gap(v: u32, lo: u32, hi: u32) -> u32 {
    return max(lo, v) - min(hi, v);
}

@compute @workgroup_size(64)
fn main(@builtin(local_invocation_index) lane: u32) {
    let plane = p.nx * p.ny;
    let n = plane * p.layers;
    // Stage the multiplication so octile uses the CPU's two roundings.
    for (var u = lane; u < n; u += 64u) {
        let dx = axis_gap(u % p.nx, p.xmin, p.xmax);
        let dy = axis_gap((u % plane) / p.nx, p.ymin, p.ymax);
        h[u] = f32(min(dx, dy)) * 1.4142135623730951f;
    }
    workgroupBarrier();
    for (var u = (lane + 1u) % 64u; u < n; u += 64u) {
        let dx = axis_gap(u % p.nx, p.xmin, p.xmax);
        let dy = axis_gap((u % plane) / p.nx, p.ymin, p.ymax);
        h[u] += f32(max(dx, dy) - min(dx, dy));
        let goal = (sites[u].flags & 1u) != 0u;
        dist[u] = select(inf, 0u, goal);
        priority[u] = select(inf, bitcast<u32>(h[u]), goal);
        settled[u] = 0u;
    }
    var cap = inf;
    var reached = false;
    var expansions = 0u; // These three private values are used only by lane zero.
    loop {
        if lane == 0u {
            atomicStore(&min_f, inf);
            atomicStore(&min_id, none);
        }
        workgroupBarrier();
        var key = inf;
        var id = none;
        for (var u = lane; u < n; u += 64u) {
            if priority[u] < key { key = priority[u]; id = u; }
        }
        atomicMin(&min_f, key);
        workgroupBarrier();
        let f = atomicLoad(&min_f);
        if key == f { atomicMin(&min_id, id); }
        workgroupBarrier();
        if lane == 0u {
            let v = atomicLoad(&min_id);
            selected = v;
            if v == none || f >= cap || expansions >= p.budget {
                selected = none;
                stop_f = f;
                trace[0] = expansions;
                trace[1] = u32(reached || v != none);
                trace[2] = u32(v == none);
                trace[3] = v;
                trace[4] = f;
            } else {
                // A trace overflow fails the host's count check, even after a reopen.
                let offset = 5u + 2u * expansions;
                if offset + 1u < arrayLength(&trace) {
                    trace[offset] = v;
                    trace[offset + 1u] = f;
                }
                expansions++;
                priority[v] = inf;
                settled[v] = 1u;
                if !reached && (sites[v].flags & 2u) != 0u {
                    reached = true;
                    if p.cap_on_source != 0u { cap = bitcast<u32>(bitcast<f32>(f) + 16.0f); }
                }
            }
        }
        let v = workgroupUniformLoad(&selected);
        if v == none { break; }

        let vx = i32(v % p.nx);
        let vy = i32((v % plane) / p.nx);
        let dv = bitcast<f32>(dist[v]);
        for (var u = lane; u < n; u += 64u) {
            if u == v || (sites[u].straight == inf && (sites[u].flags & 2u) == 0u) { continue; }
            let dx = abs(i32(u % p.nx) - vx);
            let dy = abs(i32((u % plane) / p.nx) - vy);
            var edge = inf;
            if u / plane != v / plane {
                if dx == 0 && dy == 0 { edge = sites[v].via; }
            } else if p.via_only == 0u && dx <= 1 && dy <= 1 {
                edge = select(sites[v].straight, sites[v].diagonal, dx != 0 && dy != 0);
            }
            if edge == inf { continue; }
            let candidate = dv + bitcast<f32>(edge);
            if bitcast<u32>(candidate) < dist[u] {
                dist[u] = bitcast<u32>(candidate);
                priority[u] = bitcast<u32>(candidate + h[u]);
                settled[u] = 0u;
            }
        }
        workgroupBarrier();
    }
    // Unsettled cells at a cutoff use stop_f - h, including never-seen cells.
    for (var u = lane; u < n; u += 64u) {
        if settled[u] == 0u && stop_f == inf { scaled[u] = inf; continue; }
        var lower = bitcast<f32>(dist[u]);
        if settled[u] == 0u { lower = bitcast<f32>(stop_f) - h[u]; }
        scaled[u] = bitcast<u32>(lower * 0.9999f);
    }
    workgroupBarrier();
    for (var u = (lane + 1u) % 64u; u < n; u += 64u) {
        if scaled[u] == inf { lookup[u] = inf; }
        else { lookup[u] = bitcast<u32>(max(0.0f, bitcast<f32>(scaled[u]) - 0.01f)); }
    }
}
