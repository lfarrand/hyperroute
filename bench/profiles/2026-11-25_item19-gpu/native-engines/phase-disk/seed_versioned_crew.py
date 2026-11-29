# SPDX-License-Identifier: AGPL-3.0-or-later
"""Extend the archived demand-source diagnostic in a private, unpacked source tree."""
import hashlib
from pathlib import Path
import sys


def patch(root):
    def change(filename, old, new):
        path = root / 'src' / filename
        data = path.read_text()
        if data.count(old) != 1:
            raise ValueError(f'{filename} source mismatch at {old!r}')
        path.write_text(data.replace(old, new))

    hdr = 'router_internal.hpp'
    cpp = 'router_speculate.cpp'
    change(hdr, '    struct DemandObservation {', '''    struct CrewTrace {
        long long issue_ns=-1, issue_epoch=-1, issue_revision=-1, issuer=-1, rank=-1;
        long long dequeue_ns=-1, sync_ns=-1, sync_epoch=-1, sync_revision=-1, sync_end_ns=-1;
        long long start_ns=-1, finish_ns=-1, done_ns=-1, produced=-1;
        long long demand_ns=-1, consumer=-1, accept_ns=-1, discard_ns=-1, discard_state=-1;
        const char* reason="none";
    };
    // The task holds a stable pointer. The producer and consumer write distinct fields.
    std::deque<CrewTrace> crew_trace_;
    long long crew_revision_=0, crew_unit_=0;
    const std::chrono::steady_clock::time_point crew_origin_=std::chrono::steady_clock::now();
    long long crew_ns() const {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now()-crew_origin_).count();
    }
    long long crew_windows() const {
        long long n=0;
        for(const auto& cx:ctx_) n+=cx.searches;
        return n;
    }
    struct DemandObservation {''')
    change(hdr, '        std::size_t observation_index = 0;', '        CrewTrace* trace=nullptr;\n        std::size_t observation_index = 0;')
    change(hdr, '    void spec_drop_all();','    void spec_drop_all(const char* why="phase_end");')
    for name in ('router_endgame.cpp', 'router_repair.cpp'):
        change(name, 'spec_drop_all();  // the board changed', 'spec_drop_all("board_changed");  // the board changed')
    change(cpp, '#include <condition_variable>', '#include <condition_variable>\n#include <cstdlib>\n#include <string_view>')
    change(cpp, 'void discard(SpecTask& task) {', '''void discard(SpecTask& task, const char* why) {
        task.trace->discard_ns=master.crew_ns();
        task.trace->discard_state=task.done ? 2 : task.active ? 1 : 0;
        task.trace->reason=why;''')
    change(cpp, '        task.done = true;', '        task.trace->done_ns=master.crew_ns();\n        task.done = true;')
    change(cpp, '            ++busy;', '            ++busy;\n            task->trace->dequeue_ns=master.crew_ns();')
    change(cpp, '                        if (slots.empty()) {', '''                        task->trace->sync_ns=master.crew_ns();
                        task->trace->sync_epoch=master.map_epoch_;
                        task->trace->sync_revision=master.crew_revision_;
                        if (slots.empty()) {''')
    change(cpp, '                        run_it = true;', '                        task->trace->sync_end_ns=master.crew_ns();\n                        run_it = true;')
    change(cpp, '                    log = r.spec_run(task->key);', '''                    task->trace->start_ns=master.crew_ns();
                    log = r.spec_run(task->key);
                    task->trace->finish_ns=master.crew_ns();
                    task->trace->produced=log.work;''')
    change(cpp, 'const std::function<void()>& body) {', '''const std::function<void()>& run_body) {
    const long long unit=++crew_unit_;
    const long long entered=crew_ns();
    const auto body=[&] {
        const auto first=crew_windows();
        run_body();
        std::cerr << "crew-unit " << unit << ' ' << phase_index_ << ' ' << key.kind << ' ' << key.net
                  << ' ' << key.pass << ' ' << key.arg << ' ' << entered << ' ' << first << ' ' << crew_windows() << '\\n';
    };''')
    change(cpp, '        predict(next, 2 * static_cast<std::size_t>(width - 1));','''        static const std::size_t second_distance=[] {
            const char* e=std::getenv("HR_CREW_ISSUE_DISTANCE");
            if (e && std::string_view(e)=="2") return 2u;
            if (e && std::string_view(e)=="14") return 14u;
            throw std::invalid_argument("HR_CREW_ISSUE_DISTANCE must be 2 or 14");
        }();
        const auto distance=key.kind==kSpecSecond ? second_distance : 2*static_cast<std::size_t>(width-1);
        predict(next, distance);''')
    change(cpp, 'spec_pending_.size() >= 2 * static_cast<std::size_t>(width - 1)', 'spec_pending_.size() >= distance')
    change(cpp, '                t->key = k;', '''                t->key = k;
                auto& row=crew_trace_.emplace_back();
                row.issue_ns=crew_ns();
                row.issue_epoch=map_epoch_;
                row.issue_revision=crew_revision_;
                row.issuer=unit;
                row.rank=1+(&k-next.data());
                t->trace=&row;''')
    change(cpp, '            spec_drop_all();\n            task.reset();', '            spec_drop_all("log_rejected");\n            task.reset();')
    change(cpp, '    ++phase_open_.spec_used;', '''    ++phase_open_.spec_used;
    task->trace->accept_ns=crew_ns();''')
    change(cpp, 'spec_crew_->discard(*spec_pending_.front());','spec_crew_->discard(*spec_pending_.front(),"skipped");')
    change(cpp, '    sample.at_demand =', '    next->trace->demand_ns=crew_ns();\n    next->trace->consumer=crew_unit_;\n    sample.at_demand =')
    change(cpp, 'void GridRouter::spec_drop_all() {','''void GridRouter::spec_drop_all(const char* why) {
    if (std::string_view(why)=="board_changed") ++crew_revision_;''')
    change(cpp, 'spec_crew_->discard(*t);', 'spec_crew_->discard(*t,why);')
    change(cpp, '    res.work.spec_replicas = c.built;', '''    for (std::size_t i=0;i<crew_trace_.size();++i) {
        const auto& t=crew_trace_[i];
        const auto& o=demand_observations_[i];
        std::cerr << "crew-issue " << i << ' ' << o.key.kind << ' ' << o.key.net << ' ' << o.key.pass << ' ' << o.key.arg
                  << ' ' << t.issuer << ' ' << t.rank << ' ' << t.issue_ns << ' ' << t.issue_epoch << ' ' << t.issue_revision
                  << ' ' << t.dequeue_ns << ' ' << t.sync_ns << ' ' << t.sync_epoch << ' ' << t.sync_revision << ' ' << t.sync_end_ns
                  << ' ' << t.start_ns << ' ' << t.finish_ns << ' ' << t.done_ns << ' ' << t.produced
                  << ' ' << t.demand_ns << ' ' << t.consumer << ' ' << o.at_demand << ' ' << t.accept_ns
                  << ' ' << o.accepted_calls << ' ' << o.accepted_work << ' ' << t.discard_ns << ' ' << t.discard_state
                  << ' ' << t.reason << '\\n';
    }
    res.work.spec_replicas = c.built;''')
    change(cpp, '    SpecCall& c = l.calls[l.next++];', '''    SpecCall& c = l.calls[l.next++];
    const auto first=crew_windows();
    std::cerr << "crew-call " << crew_unit_ << ' ' << l.next-1 << ' ' << net << ' ' << first << ' ' << first+c.counts[1]
              << ' ' << c.counts[0] << ' ' << c.counts[4] << ' ' << crew_ns() << '\\n';''')


if __name__ == '__main__':
    patch(Path(sys.argv[1]))
