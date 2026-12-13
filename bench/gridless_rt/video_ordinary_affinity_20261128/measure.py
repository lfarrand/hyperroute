from pathlib import Path
import ctypes as ct
from ctypes import wintypes as w
class Interruption(Exception): pass
import hashlib,json,os,re,struct,subprocess,sys,time,tempfile
base=Path('D:/hr-async-rt-f042771b')
sys.path[:0]=[str(Path('tools').resolve()),str(Path('bench/gridless_rt').resolve())]
import kicad_roundtrip as jobs
from router_guard import await_quiet,router_pids
kernel=ct.WinDLL('kernel32',use_last_error=True)
handle=w.HANDLE
class Entry(ct.Structure):
    _fields_=[('size',w.DWORD),('usage',w.DWORD),('tid',w.DWORD),('pid',w.DWORD),('priority',w.LONG),('delta',w.LONG),('flags',w.DWORD)]
class Affinity(ct.Structure):
    _fields_=[('mask',ct.c_size_t),('group',w.WORD),('reserved',w.WORD*3)]
def fn(name,result,*args):
    f=getattr(kernel,name);f.restype=result;f.argtypes=args;return f
snapshot=fn('CreateToolhelp32Snapshot',handle,w.DWORD,w.DWORD)
first=fn('Thread32First',w.BOOL,handle,ct.POINTER(Entry))
following=fn('Thread32Next',w.BOOL,handle,ct.POINTER(Entry))
close=fn('CloseHandle',w.BOOL,handle)
open_thread=fn('OpenThread',handle,w.DWORD,w.BOOL,w.DWORD)
owner=fn('GetProcessIdOfThread',w.DWORD,handle)
set_mask=fn('SetThreadAffinityMask',ct.c_size_t,handle,ct.c_size_t)
get_mask=fn('GetThreadGroupAffinity',w.BOOL,handle,ct.POINTER(Affinity))
times=fn('GetThreadTimes',w.BOOL,handle,*([ct.POINTER(ct.c_ulonglong)]*4))
proc_times=fn('GetProcessTimes',w.BOOL,handle,*([ct.POINTER(ct.c_ulonglong)]*4))
def checked(x):
    if not x: raise ct.WinError(ct.get_last_error())
    return x
def mask(h):
    a=Affinity();checked(get_mask(h,ct.byref(a)));assert a.group==0
    return a.mask
def cpu_time(h,reader):
    vs=[ct.c_ulonglong() for _ in range(4)]
    checked(reader(h,*(ct.byref(x) for x in vs)));return (vs[2].value+vs[3].value)*1e-7
def tids(pid):
    sh=snapshot(4,0)
    if sh==handle(-1).value:raise ct.WinError(ct.get_last_error())
    try:
        e=Entry();e.size=ct.sizeof(e);ok=first(sh,ct.byref(e));out=[]
        while ok:
            if e.pid==pid:out.append(e.tid)
            e.size=ct.sizeof(e);ok=following(sh,ct.byref(e))
        return out
    finally: close(sh)
protocol_path=Path(__file__).with_name('protocol.json')
protocol=json.loads(protocol_path.read_text())
exe, shader, dsn, refpath = [Path(protocol['input_paths'][k]) for k in ('exe','shader','dsn','reference')]
sha=lambda v: hashlib.sha256(v).hexdigest()
reference=refpath.read_bytes()
A=4; B=20; period=.1
original_resume=jobs._resume_windows_child
def run(dest, policy):
    mode='async'
    dest.mkdir()
    session=dest/'video.ses'
    env=os.environ.copy();env['HYPERROUTE_RT_SHADER']=str(shader);env.pop('HYPERROUTE_RT_ASYNC',None)
    if mode=='async':env['HYPERROUTE_RT_ASYNC']='1'
    cmd=[str(exe),'--input',str(dsn),'--output',str(session),'--report',str(dest/'video.json'),*protocol['flags']]
    assert not any(k.startswith('HYPERROUTE_') and k not in protocol['environment'] for k in env), 'Unexpected HyperRoute override'
    full=0;primary=None;tid=None;previous=None;nchange=0;audits=0;worker_masks=set();targets={};foreign=set();callbacks=0;start=0
    def apply(index):
        nonlocal previous,nchange,callbacks
        if policy=='free':return
        assert policy=='CPU20'
        cpu=B
        req=1<<cpu
        prior=checked(set_mask(primary,req))
        assert mask(primary)==req and (previous is None or previous==prior)
        nchange+=int(previous is not None and req!=previous)
        previous=req;callbacks+=1;targets[cpu]=targets.get(cpu,0)+1
    def prepare(k,pid):
        nonlocal full,primary,tid,start
        tid,=tids(pid);primary=checked(open_thread(0x0860,False,tid))
        assert owner(primary)==pid;full=mask(primary)
        assert full&(1<<A) and full&(1<<B)
        apply(0);start=time.perf_counter();original_resume(k,pid)
    jobs._resume_windows_child=prepare
    try:
        with (dest/'stderr.log').open('x') as log, jobs.windows_job_process(cmd,stdout=subprocess.DEVNULL,stderr=log,env=env) as (child,stop):
            deadline=start+period;next_audit=start+2;index=0;seen=False;max_gap=0;last=start
            while child.poll() is None:
                now=time.perf_counter()
                if now-start>800:stop();raise Interruption("run timed out after 800 s")
                pids=router_pids();seen|=child.pid in pids;foreign|=pids-{child.pid}
                if foreign: stop();child.wait();raise Interruption(f"Foreign router PIDs {sorted(foreign)}")
                if now>=next_audit:
                    assert mask(primary)==(full if policy=="free" else previous)
                    for other in tids(child.pid):
                        if other==tid:continue
                        h=open_thread(0x0800,False,other)
                        if h:
                            try:
                                if owner(h)==child.pid:worker_masks.add(mask(h));audits+=1
                            finally:close(h)
                    next_audit=now+5
                if now>=deadline and child.poll() is None:
                    index+=1
                    max_gap=max(max_gap,now-last);last=now;deadline=now+period
                try:child.wait(timeout=max(.001,deadline-time.perf_counter()))
                except subprocess.TimeoutExpired:pass
            end=time.perf_counter();max_gap=max(max_gap,end-last);wall=end-start;main_cpu=cpu_time(primary,times);process_cpu=cpu_time(int(child._handle),proc_times)
            assert child.returncode in (0,2) and seen
    finally:
        jobs._resume_windows_child=original_resume
        if primary:close(primary)
    data=session.read_bytes();assert data==reference
    report=json.loads((dest/'video.json').read_text());assert report['expansions']==715031871 and report['searches']==37011
    log=(dest/'stderr.log').read_text(errors='replace')
    assert 'persistent_rt' in log and ('rt_async queued=' in log)==(mode=='async')
    if mode=='async':assert re.search(r'rt_async queued=[1-9]\d* .*conflicts=0 failed=0',log)
    assert audits>0 and worker_masks=={full} and full==0xffffffff and nchange==0 and callbacks==int(policy!="free")
    row=dict(mode=mode,policy=policy,wall=wall,main_cpu=main_cpu,process_cpu=process_cpu,tid=tid,affinity_changes=nchange,mask_sets=callbacks,target_counts=targets,full_mask=full,worker_masks=sorted(worker_masks),worker_checks=audits,max_tick_gap_s=max_gap,expansions=report['expansions'],searches=report['searches'],bytes=len(data),sha256=sha(data),equals_reference=True,session=str(session))
    (dest/'measurement.json').write_text(json.dumps(row,indent=2));return row