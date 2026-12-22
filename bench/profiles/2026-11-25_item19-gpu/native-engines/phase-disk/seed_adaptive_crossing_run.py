# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the private scalar observer, then run or import under an explicitly released Mac lane."""
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from zipfile import ZipFile

from seed_coupled_route_run import ROOT, census, digest, require

CACHE = Path.home()/'Library/Caches/hyperroute-item19'
BASE = 'm5-seed-edge-demand.zip'
PIN = '5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602'


def instrument(s):
    def replace(a,b):
        nonlocal s
        require(s.count(a)==1, a)
        s=s.replace(a,b)
    replace('#include "live_queue_trace.hpp"', '#include "live_queue_trace.hpp"\n#include "seed_adaptive_crossing.hpp"')
    a=s.index('    const bool sampled = ordinal==')
    s=s[:a]+'''    const bool sampled = false;
    const bool target = ordinal == 19903;
    crossing::Audit audit;
    if (target) audit.start();
'''+s[s.index('\n',a):]
    replace('        if (recording) patch_pushes.push_back(key);','''        if (audit.active && audit.row) {
            audit.offers.words({audit.row, uint32_t(node), uint32_t(key>>32)});
            audit.offers.value(cx.nodes[node]);
        }
        if (recording) patch_pushes.push_back(key);''')
    replace('    auto h = [&](int l, int x, int y) -> float {','    auto original_h = [&](int l, int x, int y) -> float {')
    replace('    // Single-cell checks', '''    auto h = [&](int l,int x,int y) {
        float hv=original_h(l,x,y);
        if (audit.active) audit.field(unsigned(heur_b4_active) | (unsigned(heur_fine_active)<<1),
                                     l*layer_cells_+y*nx_+x,hv);
        return hv;
    };
    // Single-cell checks''')
    replace('    while (!open.empty()) {\n        auto trigger_rekey', '''    auto cell = [&](int n) {
        if (!audit.active || !audit.known_cells.insert(n).second) return;
        audit.cells.words({uint32_t(n), static_cell_[n], uint32_t(cnt[n]), std::bit_cast<uint32_t>(hist_[n]),
            uint32_t(cx.nodes[n].flags & ~kFlagExpanded), uint32_t(cx.forbid_on && cx.forbid[n]==cx.forbid_gen),
            uint32_t(cx.sites[n % layer_stride].own)});
    };
    while (!open.empty()) {
        auto trigger_rekey''')
    replace('            cx.rekey_buf.clear();','''            if (target) {
                audit.queue(fine_stage ? "pre2" : "pre1",open);
                audit.row=0;
            }
            cx.rekey_buf.clear();''')
    replace('            if (open.empty()) {','''            if (target) {
                audit.queue(fine_stage ? "post2" : "post1",open);
                if (!fine_stage) {
                    if (!single || hard_ || !penalised() || p.has_neck || count_dom || cx.corr_on ||
                        nl_!=4 || p.via<0 || !hist_nonneg || net!=331 || mode.pops!=8192)
                        throw std::logic_error("adaptive crossing mode");
                    audit.sparse("flags","sites",cx.nodes,cx.sites,cx.search_gen);
                    audit.labels("labels",cx.nodes,cx.search_gen);
                    audit.meta.words({uint32_t(nx_),uint32_t(ny_),uint32_t(nl_),cx.search_gen,
                        uint32_t(rx0),uint32_t(ry0),uint32_t(rx1),uint32_t(ry1),
                        uint32_t(cx.no_track_layers),uint32_t(via_steps),uint32_t(via_cache_valid),
                        uint32_t(active_trigger),uint32_t(s2_trig),uint32_t(cx.met_edge)});
                    audit.meta.value(pres_); audit.meta.value(vc_f); audit.meta.value(g_); audit.meta.value(p.via_spacing);
                    for (const auto& row : bend_tab) for (float v:row) audit.meta.value(v);
                    for (int ll=0;ll<nl_;++ll) for (float v:dir_step_[ll]) audit.meta.value(v);
                    audit.active=true;
                }
            }
            if (open.empty()) {''')
    replace('        const float hn = h(l, x, y);\n        if (!std::isfinite(hn)', '''        if (audit.active) {
            audit.row=uint32_t(cx.expansions-e_start+1);
            audit.raw.words({audit.row,uint32_t(n),uint32_t(top>>32)});
        }
        const float hn = h(l, x, y);
        if (!std::isfinite(hn)''')
    replace('        trace.accepted(top);','''        if (target) audit.keys.value(top);
        if (audit.active) cell(n);
        trace.accepted(top);''')
    replace('                    const int nb = n + step_n[d];\n                    if (forbid_on', '''                    const int nb = n + step_n[d];
                    if (audit.active) cell(nb);
                    if (forbid_on''')
    replace('                        if (recording) std::fprintf(stderr, "hr_scalar_edge %u %d %d %d 1', '''                        if (audit.active) audit.edges.words({audit.row,uint32_t(n),uint32_t(d),1,uint32_t(ok)});
                        if (recording) std::fprintf(stderr, "hr_scalar_edge %u %d %d %d 1''')
    replace('                        if (recording) std::fprintf(stderr, "hr_scalar_edge %u %d %d %d 0', '''                        if (audit.active) audit.edges.words({audit.row,uint32_t(n),uint32_t(d),0,uint32_t(bl==kFree || bl==net)});
                        if (recording) std::fprintf(stderr, "hr_scalar_edge %u %d %d %d 0''')
    replace('                const int nb = n + (l2 - l) * layer_stride;\n                if', '''                const int nb = n + (l2 - l) * layer_stride;
                if (audit.active) cell(nb);
                if''')
    replace('                int occ = via_check(cx, net, x, y);','''                int occ = via_check(cx, net, x, y);
                if (audit.active) audit.vias.words({audit.row,uint32_t(n),uint32_t(occ),uint32_t(cand_mask)});''')
    replace('            std::reverse(path.begin(), path.end());\n            return true;', '''            std::reverse(path.begin(), path.end());
            if (audit.active) {
                audit.labels("exit-labels",cx.nodes,cx.search_gen); audit.queue("exit-queue",open);
                crossing::Writer result; result.start("exit"); result.words({audit.row,uint32_t(cx.met_edge),1});
                for (int c:path) result.value(c);
            }
            return true;''')
    replace('    return false;\n}\n\nvoid GridRouter::mark_neck_zone', '''    if (audit.active) {
        audit.labels("exit-labels",cx.nodes,cx.search_gen); audit.queue("exit-queue",open);
        crossing::Writer result; result.start("exit"); result.words({audit.row,uint32_t(cx.met_edge),0});
    }
    return false;
}

void GridRouter::mark_neck_zone''')
    replace('                    if (!via_near) {', '''                    if (audit.active) audit.near.words({audit.row,uint32_t(n),uint32_t(via_near)});
                    if (!via_near) {''')
    s=s.replace('audit.labels("exit-labels"', 'audit.sparse("exit-flags","exit-sites",cx.nodes,cx.sites,cx.search_gen); audit.labels("exit-labels"')
    return s


def save(p, value):
    with p.open('x') as f:
        json.dump(value, f, indent=2)


def build(q):
    q.mkdir(exist_ok=False)
    src=q/'source'
    require(digest(ROOT/BASE)==PIN,'base archive')
    with ZipFile(ROOT/BASE) as z:
        settings=json.loads(z.read('scalar/settings.json'))
        for member,pin in settings['pins'].items():
            if member.startswith('scalar/source/'):
                dest=src/member.removeprefix('scalar/source/')
                dest.parent.mkdir(parents=True,exist_ok=True)
                dest.write_bytes(z.read(member))
                require(digest(dest)==pin,member)
    cpp=src/'src/router_search.cpp'
    cpp.write_text(instrument(cpp.read_text()))
    header='seed_adaptive_crossing.hpp'
    (src/'src'/header).write_bytes((ROOT/header).read_bytes())
    config=['cmake','-S',str(src),'-B',str(q/'build'),'-DCMAKE_BUILD_TYPE=Release','-DKR_BUILD_TESTS=OFF',
            '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON','-DHR_OWNER_FIELD=ON','-DKR_NATIVE_GPU=OFF','-DHR_OWNER_METAL=OFF']
    for cmd,log in [(config,'configure.log'),(['cmake','--build',str(q/'build'),'--target','hyperroute','-j','8'],'build.log')]:
        with (q/log).open('x') as f:
            subprocess.run(cmd,check=True,stdout=f,stderr=subprocess.STDOUT)
    save(q/'build.json',dict(config=config,source=digest(cpp),header=digest(src/'src'/header),
        binary=digest(q/'build/hyperroute'),base=PIN,compiler=subprocess.check_output(['c++','--version'],text=True),
        host=subprocess.check_output(['sysctl','-n','machdep.cpu.brand_string','hw.logicalcpu'],text=True).splitlines()))


def idle(q, name):
    current=census()
    save(q/name,current)
    require(not any(p['name'] in ('hyperroute','kicad-cli','fused-router') for p in current),'Mac lane busy')


def route(q):
    with ZipFile(ROOT/BASE) as z:
        args=json.loads(z.read('scalar/process.json'))['command'][1:]
        pins=json.loads(z.read('scalar/import.json'))
    gold=CACHE/'via-owners-v1/imports/video/ab/dsns'
    for ext,key in [('dsn','dsn_sha256'),('kicad_pro','project_sha256'),('kicad_pcb','stripped_sha256')]:
        require(digest(gold/('video.'+ext))==pins[key],key)
    require(digest(Path(args[1]))==pins['dsn_sha256'] and not (gold/'video.kicad_dru').exists(),'export')
    idle(q,'before-route.json')
    (q/'checks').mkdir()
    cmd=[str(q/'build/hyperroute'),*args]
    env={k:v for k,v in os.environ.items() if not k.startswith(('HR_','DYLD_'))}
    with (q/'checks/video.log').open('xb') as log:
        start=time.monotonic_ns()
        p=subprocess.Popen(cmd,cwd=q,env=env,stdout=log,stderr=subprocess.STDOUT)
        save(q/'started.json',dict(pid=p.pid,parent=os.getpid(),command=cmd))
        save(q/'during-route.json',census())
        code=p.wait()
    save(q/'process.json',dict(returncode=code,wall_ns=time.monotonic_ns()-start,command=cmd))
    require(code==2,'route')

if __name__=='__main__':
    op,q=sys.argv[1],Path(sys.argv[2]).resolve()
    if op=='build': build(q)
    elif op=='route': route(q)
    elif op=='import':
        idle(q,'before-import.json')
        python = os.environ.get('KICAD_PYTHON', '/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3')
        subprocess.run([python, '-B', ROOT/'seed_coupled_route_import.py', q, CACHE], check=True)
    else: raise ValueError(op)
