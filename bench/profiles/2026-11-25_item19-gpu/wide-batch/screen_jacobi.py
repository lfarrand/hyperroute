# SPDX-License-Identifier: AGPL-3.0-or-later
"""Stage 1 quality & convergence screen for GPU-friendly wide-batch Jacobi negotiation + batched second chance."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

REPO = Path(__file__).resolve().parents[4]
CACHE = Path.home() / 'Library/Caches/hyperroute-item19'
STAGE = CACHE / 'wide-batch-screen'
IMPORTS = CACHE / 'via-owners-v1/imports'

JACOBI_HOOK = r'''
    if (const char* jw = std::getenv("HR_JACOBI_WAVES"); jw && std::atoi(jw) > 0 && !hard_) {
        const int K = std::max(1, std::atoi(jw));
        const char* jm = std::getenv("HR_JACOBI_MODE");
        const std::string mode = jm ? jm : "self";
        const char* js = std::getenv("HR_JACOBI_SPLIT");
        const std::string split = js ? js : "maxcut";
        const char* jt = std::getenv("HR_JACOBI_TAIL");
        const int tail_n = jt ? std::atoi(jt) : 0;
        if (tail_n > 0 && pass_index_ > 0 && static_cast<int>(todo.size()) <= tail_n) {
            // Fall through to standard route_pass when only a small tail remains.
        } else {
        const int waves_n = pass_index_ == 0 ? 1 : std::min(K, static_cast<int>(todo.size()));
        std::vector<std::vector<int>> waves(static_cast<std::size_t>(waves_n));
        if (waves_n == 1) {
            waves[0] = todo;
        } else if (split == "maxcut") {
            // Deterministic greedy K-partition minimizing overlapping widened net boxes within each wave.
            std::vector<std::array<int, 4>> wboxes(todo.size());
            std::vector<char> has_b(todo.size(), 0);
            for (std::size_t i = 0; i < todo.size(); ++i) {
                int bx[4];
                if (net_widen_box(todo[i], bx)) {
                    wboxes[i] = {bx[0], bx[1], bx[2], bx[3]};
                    has_b[i] = 1;
                }
            }
            std::vector<std::vector<std::size_t>> widx(static_cast<std::size_t>(waves_n));
            for (std::size_t i = 0; i < todo.size(); ++i) {
                int best_w = 0;
                int best_ov = std::numeric_limits<int>::max();
                std::size_t best_sz = std::numeric_limits<std::size_t>::max();
                // Deterministic rotating tie-break across passes to prevent static pairing.
                const int rot = (pass_index_ + static_cast<int>(i)) % waves_n;
                for (int r = 0; r < waves_n; ++r) {
                    const int w = (r + rot) % waves_n;
                    int ov = 0;
                    if (has_b[i]) {
                        for (std::size_t j : widx[static_cast<std::size_t>(w)]) {
                            if (has_b[j] && boxes_overlap(wboxes[i].data(), wboxes[j].data())) ++ov;
                        }
                    }
                    const std::size_t sz = widx[static_cast<std::size_t>(w)].size();
                    if (ov < best_ov || (ov == best_ov && sz < best_sz)) {
                        best_ov = ov;
                        best_sz = sz;
                        best_w = w;
                    }
                }
                widx[static_cast<std::size_t>(best_w)].push_back(i);
                waves[static_cast<std::size_t>(best_w)].push_back(todo[i]);
            }
        } else {
            for (std::size_t idx = 0; idx < todo.size(); ++idx) {
                const int n = todo[idx];
                int w = 0;
                if (split == "stride") {
                    w = static_cast<int>(idx % static_cast<std::size_t>(waves_n));
                } else if (split == "block") {
                    w = static_cast<int>((idx * static_cast<std::size_t>(waves_n)) / todo.size());
                } else {
                    uint32_t h = static_cast<uint32_t>(n) * 2654435761u ^ static_cast<uint32_t>(pass_index_ + 1) * 2246822519u;
                    h ^= h >> 16;
                    h *= 0x7feb352du;
                    h ^= h >> 15;
                    w = static_cast<int>(h % static_cast<uint32_t>(waves_n));
                }
                waves[static_cast<std::size_t>(w)].push_back(n);
            }
        }
        Ctx& c0 = ctx_[0];
        for (const auto& W : waves) {
            if (W.empty() || out_of_time()) continue;
            const bool use_seed = (mode == "self_partial" || partial) && pass_index_ > 0;
            if (mode == "all") {
                batch_seeds_.assign(W.size(), {});
                if (use_seed) {
                    for (std::size_t k = 0; k < W.size(); ++k)
                        batch_seeds_[k].ok = clean_seed(W[k], batch_seeds_[k].conns, batch_seeds_[k].pads);
                }
                for (int n : W) stamp_net(n, -1);
                for (std::size_t k = 0; k < W.size(); ++k) {
                    if (out_of_time()) break;
                    route_batch_net(c0, W, k);
                }
                for (int n : W) stamp_net(n, +1);
            } else {
                // True Jacobi: every net in W routes independently against the exact frozen wave-start
                // occupancy map with ONLY its own previous copper subtracted.
                std::vector<NetState> new_states(W.size());
                for (std::size_t k = 0; k < W.size(); ++k) {
                    if (out_of_time()) {
                        new_states[k] = states_[W[k]];
                        continue;
                    }
                    const int n = W[k];
                    Seed sd;
                    if (use_seed) sd.ok = clean_seed(n, sd.conns, sd.pads);
                    NetState saved = states_[n];
                    stamp_net(n, -1);
                    if (sd.ok)
                        route_net_from(c0, n, sd.conns, sd.pads);
                    else
                        route_net(c0, n);
                    new_states[k] = std::move(states_[n]);
                    states_[n] = std::move(saved);
                    stamp_net(n, +1);
                }
                for (int n : W) stamp_net(n, -1);
                for (std::size_t k = 0; k < W.size(); ++k) {
                    states_[W[k]] = std::move(new_states[k]);
                    stamp_net(W[k], +1);
                }
            }
            ++phase_open_.batches;
            phase_open_.batched_nets += static_cast<int>(W.size());
        }
        return;
        }
    }
'''

SC_HOOK = r'''
    if (const char* bsc = std::getenv("HR_BATCH_SC"); bsc && std::atoi(bsc) > 0) {
        // Batched GPU-friendly second chance: for each pass (0..3), evaluate all eligible
        // incomplete nets independently against the frozen post-endgame map (each subtracting
        // only its own copper), commit non-overlapping winners in deterministic order, and
        // re-batch only winners that collided with an earlier committed winner.
        for (int pass = first_pass; pass < 4; ++pass) {
            if (out_of_time()) break;
            const bool penalised = pass >= 2;
            std::vector<int> cand;
            for (int n : order)
                if (states_[n].routed < states_[n].connections) cand.push_back(n);
            for (int retry_round = 0; retry_round < 4 && !cand.empty(); ++retry_round) {
                if (out_of_time()) break;
                if (penalised && !extra_left()) break;
                struct CandSeed {
                    int net = -1;
                    bool has_seed = false;
                    std::vector<Conn> conns;
                    std::vector<uint8_t> pads;
                };
                std::vector<CandSeed> wave;
                wave.reserve(cand.size());
                for (int n : cand) {
                    if (states_[n].routed >= states_[n].connections) continue;
                    CandSeed cs;
                    cs.net = n;
                    if (pass == 0 || pass == 2) {
                        cs.has_seed = clean_seed(n, cs.conns, cs.pads, /*need_conflict=*/false);
                        if (!cs.has_seed) continue;
                    }
                    wave.push_back(std::move(cs));
                }
                if (wave.empty()) break;
                ++phase_open_.batches;
                phase_open_.batched_nets += static_cast<int>(wave.size());
                std::vector<char> won(wave.size(), 0);
                std::vector<NetState> winners(wave.size());
                for (std::size_t k = 0; k < wave.size(); ++k) {
                    if (out_of_time()) break;
                    if (penalised && !extra_left()) break;
                    const int n = wave[k].net;
                    NetState& st = states_[n];
                    NetState saved = st;
                    int obx[4];
                    const bool had_box = net_widen_box(n, obx);
                    stamp_net(n, -1);
                    const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
                    net_conflicts_[static_cast<std::size_t>(n)] = 0;
                    std::vector<std::pair<int, int>> saved_c;
                    if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                    if (penalised) {
                        hard_ = false;
                        pres_ = kPenalisedPres;
                        penalised_ = true;
                        want_clean_ = true;
                        extra_begin();
                    }
                    auto search = [&] {
                        if (pass == 0 || pass == 2) route_net_from(cx, n, wave[k].conns, wave[k].pads);
                        else route_net(cx, n);
                        return st.routed > saved.routed;
                    };
                    if (!penalised) {
                        search();
                    } else {
                        begin_forbid(cx);
                        const detail::ForbidRun fr = detail::run_forbid_rounds(
                            detail::kForbidRounds, search,
                            [&] {
                                stamp_net(n, +1);
                                const int barred = bar_reverse_conflicts(cx, n, net_conflicts_);
                                stamp_net(n, -1);
                                return barred;
                            },
                            [&] { st = saved; });
                        cx.forbid_on = false;
                        t.forbid_retries += fr.barred_rounds;
                        t.forbid_exhausted += fr.exhausted ? 1 : 0;
                    }
                    if (penalised) {
                        hard_ = true;
                        pres_ = 0;
                        penalised_ = false;
                        want_clean_ = false;
                        extra_end();
                    }
                    stamp_net(n, +1);
                    const bool ok = st.routed > saved.routed && !introduced_conflicts(n, net_conflicts_);
                    stamp_net(n, -1);
                    if (ok) {
                        won[k] = 1;
                        winners[k] = std::move(st);
                    }
                    st = std::move(saved);
                    stamp_net(n, +1);
                    net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                    for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                }
                std::vector<int> retry;
                for (std::size_t k = 0; k < wave.size(); ++k) {
                    if (!won[k]) continue;
                    const int n = wave[k].net;
                    NetState& st = states_[n];
                    NetState saved = st;
                    int obx[4];
                    const bool had_box = net_widen_box(n, obx);
                    stamp_net(n, -1);
                    const int saved_self_c = net_conflicts_[static_cast<std::size_t>(n)];
                    net_conflicts_[static_cast<std::size_t>(n)] = 0;
                    std::vector<std::pair<int, int>> saved_c;
                    if (had_box) refresh_conflicts_near(n, obx, &saved_c);
                    st = std::move(winners[k]);
                    stamp_net(n, +1);
                    if (introduced_conflicts(n, net_conflicts_)) {
                        stamp_net(n, -1);
                        st = std::move(saved);
                        stamp_net(n, +1);
                        net_conflicts_[static_cast<std::size_t>(n)] = saved_self_c;
                        for (const auto& [o, prev] : saved_c) net_conflicts_[static_cast<std::size_t>(o)] = prev;
                        retry.push_back(n);
                    } else if (penalised) {
                        ++t.penalised_wins;
                    }
                }
                cand.swap(retry);
            }
        }
        return;
    }
'''


def build():
    src = STAGE / 'source'
    bld = STAGE / 'build'
    sig = hashlib.sha256((JACOBI_HOOK + SC_HOOK).encode()).hexdigest()
    sig_file = STAGE / 'hook.sha'
    if (bld / 'hyperroute').exists() and sig_file.exists() and sig_file.read_text().strip() == sig:
        return bld / 'hyperroute'
    if STAGE.exists():
        shutil.rmtree(STAGE)
    STAGE.mkdir(parents=True)
    src.mkdir(parents=True)
    for item in ('CMakeLists.txt', 'cmake', 'include', 'src'):
        p = REPO / item
        if p.is_dir():
            shutil.copytree(p, src / item)
        elif p.exists():
            shutil.copy2(p, src / item)
    neg = src / 'src/router_negotiate.cpp'
    txt = neg.read_text()
    anchor = 'void GridRouter::route_pass(const std::vector<int>& todo, bool partial) {'
    assert txt.count(anchor) == 1
    if '#include <cstdlib>' not in txt:
        txt = txt.replace('#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>', 1)
    txt = txt.replace(anchor, anchor + '\n' + JACOBI_HOOK, 1)
    neg.write_text(txt)

    eg = src / 'src/router_endgame.cpp'
    etxt = eg.read_text()
    eanchor = 'void GridRouter::second_chance(Ctx& cx, const std::vector<int>& order, int first_pass, EndgameTally& t) {'
    assert etxt.count(eanchor) == 1
    if '#include <cstdlib>' not in etxt:
        etxt = etxt.replace('#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>', 1)
    etxt = etxt.replace(eanchor, eanchor + '\n' + SC_HOOK, 1)
    eg.write_text(etxt)

    subprocess.run(['cmake', '-S', str(src), '-B', str(bld), '-DCMAKE_BUILD_TYPE=Release',
                    '-DKR_BUILD_TESTS=OFF', '-DKR_NATIVE_GPU=OFF'], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(['cmake', '--build', str(bld), '--target', 'hyperroute', '-j', '12'], check=True, stdout=subprocess.DEVNULL)
    sig_file.write_text(sig + '\n')
    return bld / 'hyperroute'


def board_flags(board):
    meta = json.loads((CACHE / 'inputs/input-manifest.json').read_bytes())
    return meta['boards'][board]['project_rules']


def run_one(exe, board, tag, extra_env=None, extra_args=None):
    out_dir = STAGE / 'runs' / board / tag
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True)
    dsn = IMPORTS / board / 'ab/dsns' / f'{board}.dsn'
    cmd = [str(exe), '--input', str(dsn), '--output', str(out_dir / f'{board}.ses'),
           '--report', str(out_dir / f'{board}.json'), '--threads', '1',
           *board_flags(board), *(extra_args or [])]
    env = {k: v for k, v in os.environ.items() if not k.startswith('HR_')}
    if extra_env:
        env.update({k: str(v) for k, v in extra_env.items()})
    p = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode not in (0, 2):
        raise RuntimeError(f'{board}/{tag} failed rc={p.returncode}:\n{p.stdout[-1000:]}')
    rep = json.loads((out_dir / f'{board}.json').read_bytes())
    neg = [ph for ph in rep['phases'] if ph['phase'].startswith('negotiate ')]
    sc_phases = [ph for ph in rep['phases'] if ph['phase'] == 'second chance']
    sc = sum(ph['seconds'] for ph in sc_phases)
    sc_exp = sum(ph['expansions'] for ph in sc_phases)
    sc_batches = sum(ph.get('batches', 0) for ph in sc_phases)
    sc_bnets = sum(ph.get('batched_nets', 0) for ph in sc_phases)
    end_exp = sum(ph['expansions'] for ph in rep['phases'] if ph['phase'] == 'endgame')
    neg_exp = sum(ph['expansions'] for ph in neg)
    neg_batches = sum(ph.get('batches', 0) for ph in neg)
    neg_bnets = sum(ph.get('batched_nets', 0) for ph in neg)
    last_conf = neg[-1].get('conflict_nets', -1) if neg else 0
    return dict(
        board=board, tag=tag, rc=p.returncode,
        routed=rep['connections_routed'], total=rep['connections'],
        exp=rep['expansions'], searches=rep['searches'],
        passes=len(neg), last_conf=last_conf,
        neg_batches=neg_batches, mean_wave=(neg_bnets / neg_batches) if neg_batches else 0.0,
        sc_batches=sc_batches, sc_mean=(sc_bnets / sc_batches) if sc_batches else 0.0,
        neg_exp=neg_exp, end_exp=end_exp, sc_exp=sc_exp,
        sec=rep['seconds'], sc_sec=sc, out_dir=str(out_dir),
    )


def main():
    exe = build()
    mode = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1].startswith('--') else '--default'
    boards = [a for a in sys.argv[1:] if not a.startswith('--')] or ['interf_u', 'kit-dev-coldfire-xilinx_5213']
    if mode == '--video':
        configs = [
            ('self_K2_mc_bsc', {'HR_JACOBI_WAVES': 2, 'HR_JACOBI_MODE': 'self', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
            ('self_K4_mc_bsc', {'HR_JACOBI_WAVES': 4, 'HR_JACOBI_MODE': 'self', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
            ('self_part_K2_mc_bsc', {'HR_JACOBI_WAVES': 2, 'HR_JACOBI_MODE': 'self_partial', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
            ('self_part_K4_mc_bsc', {'HR_JACOBI_WAVES': 4, 'HR_JACOBI_MODE': 'self_partial', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
        ]
    else:
        configs = [
            ('baseline_bsc', {'HR_BATCH_SC': 1}, []),
            ('self_K2_mc_bsc', {'HR_JACOBI_WAVES': 2, 'HR_JACOBI_MODE': 'self', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
            ('self_K4_mc_bsc', {'HR_JACOBI_WAVES': 4, 'HR_JACOBI_MODE': 'self', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
            ('self_part_K2_mc_bsc', {'HR_JACOBI_WAVES': 2, 'HR_JACOBI_MODE': 'self_partial', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
            ('self_part_K4_mc_bsc', {'HR_JACOBI_WAVES': 4, 'HR_JACOBI_MODE': 'self_partial', 'HR_JACOBI_SPLIT': 'maxcut', 'HR_BATCH_SC': 1}, ['--max-iterations', '25', '--stall-iterations', '8']),
        ]
    results = []
    print(f"{'board':12s} {'tag':20s} {'routed':>9s} {'pass':>4s} {'lastC':>5s} {'nWav':>4s} {'nMean':>5s} {'sWav':>4s} {'sMean':>5s} {'exp_M':>7s} {'negM':>6s} {'scM':>6s} {'mac_s':>6s}", flush=True)
    for board in boards:
        for tag, env, args in configs:
            r = run_one(exe, board, tag, env, args)
            results.append(r)
            print(f"{board[:12]:12s} {tag:20s} {r['routed']:4d}/{r['total']:<4d} {r['passes']:4d} {r['last_conf']:5d} {r['neg_batches']:4d} {r['mean_wave']:5.1f} {r['sc_batches']:4d} {r['sc_mean']:5.1f} {r['exp']/1e6:7.2f} {r['neg_exp']/1e6:6.2f} {r['sc_exp']/1e6:6.2f} {r['sec']:6.2f}", flush=True)
    out = STAGE / f"screen_{mode.lstrip('-')}.json"
    out.write_text(json.dumps(results, indent=2) + '\n')


if __name__ == '__main__':
    main()
