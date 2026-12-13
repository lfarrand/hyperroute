const fs = require('node:fs');
const path = require('node:path');
const root = process.argv[2];
const net = "ECP5_VREF";
const parse = dir => {
    const lineRecords = fs.readFileSync(path.join(root, dir, 'orangecrab_ext_pll.ses'), 'utf8').split(/\r?\n/);
    const items = [];
    let netName;
    for (const line of lineRecords) {
        const heading = line.match(/^      \(net ("[^"]*"|\S+)/);
        if (heading) {netName = heading[1].replace(/^"|"$/g, ''); continue;}
        const wire = line.match(/^        \(wire \(path (\S+) (\d+) +([^)]+)\)\)/);
        if (wire) {
            const coords = wire[3].trim().split(/\s+/).map(s => Number(s) / 10);
            for (let i = 0; i + 3 < coords.length; i += 2)
                items.push({netName, layer: wire[1], r: Number(wire[2]) / 20,
                    a: coords.slice(i, i + 2), b: coords.slice(i + 2, i + 4)});
        }
        const via = line.match(/^        \(via Via\[0-5\]_(\d+):\d+_um +(-?\d+) +(-?\d+)/);
        if (via) {
            const point = [Number(via[2]) / 10, Number(via[3]) / 10];
            items.push({netName, layer: null, r: Number(via[1]) / 2, a: point, b: point});
        }
    }
    return items;
};
const offset = (a, b) => [a[0] - b[0], a[1] - b[1]];
const dot = (a, b) => a[0] * b[0] + a[1] * b[1];
const cross = (a, b) => a[0] * b[1] - a[1] * b[0];
function pointToSegment(p, a, b) {
    const v = offset(b, a);
    const w = offset(p, a);
    const lengthSquared = dot(v, v);
    const along = lengthSquared ? Math.max(0, Math.min(1, dot(w, v) / lengthSquared)) : 0;
    return Math.hypot(w[0] - along * v[0], w[1] - along * v[1]);
}
function segmentDistance(x, y) {
    const v = offset(x.b, x.a);
    const w = offset(y.b, y.a);
    const between = offset(y.a, x.a);
    const determinant = cross(v, w);
    if (determinant) {
        const t = cross(between, w) / determinant;
        const u = cross(between, v) / determinant;
        if (t >= 0 && t <= 1 && u >= 0 && u <= 1) return 0;
    }
    return Math.min(pointToSegment(x.a, y.a, y.b), pointToSegment(x.b, y.a, y.b),
                    pointToSegment(y.a, x.a, x.b), pointToSegment(y.b, x.a, x.b));
}
const ctrl = parse('diag_control_profile');
const cand = parse('diag_candidate_profile');
const referenceNet = ctrl.filter(i => i.netName === net);
if (!referenceNet.length || !cand.length) throw new Error('Missing parsed geometry');
function conflictingNets(session) {
    const blocked = new Map();
    for (const vref of referenceNet)
        for (const other of session) {
            if (other.netName === net || (vref.layer && other.layer && vref.layer !== other.layer)) continue;
            const gap = segmentDistance(vref, other) - vref.r - other.r;
            if (gap >= 0) continue;
            const row = blocked.get(other.netName) ?? {net: other.netName, pairs: 0, smallestGapUm: 0};
            row.pairs += 1;
            if (gap < row.smallestGapUm) {
                row.smallestGapUm = gap;
                row.witness = {vref, other};
            }
            blocked.set(other.netName, row);
        }
    return [...blocked.values()].sort((a, b) => a.net.localeCompare(b.net));
}
console.log(JSON.stringify({referenceItems: referenceNet.length, candidateItems: cand.length,
    controlCopperOverlaps: conflictingNets(ctrl), candidateCopperOverlaps: conflictingNets(cand)}, null, 2));
