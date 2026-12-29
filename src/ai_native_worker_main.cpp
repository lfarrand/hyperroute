// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#elif defined(__linux__)
#include <cerrno>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#ifdef KR_HAS_LLAMACPP
#include <llama.h>
#endif
#ifdef KR_HAS_ONNXRUNTIME
#include <onnxruntime_c_api.h>
#endif

namespace {
using namespace kr::ai_worker_proto;
using kr::detail::JsonValue;

bool confine() {
#ifdef __APPLE__
    using Init=int(*)(const char*,std::uint64_t,char**);
    auto init=reinterpret_cast<Init>(dlsym(RTLD_DEFAULT,"sandbox_init"));
    return init && init("(version 1)(allow default)(deny network*)",0,nullptr)==0;
#elif defined(__linux__)
#if defined(__x86_64__)
    constexpr auto arch=AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    constexpr auto arch=AUDIT_ARCH_AARCH64;
#else
    constexpr auto arch=0U;
#endif
    // Filter all threads, including any started by linked runtimes. Reject
    // alternate ABIs and asynchronous socket creation through io_uring.
#define KR_DENY(name) BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,SYS_##name,0,1), BPF_STMT(BPF_RET|BPF_K,SECCOMP_RET_ERRNO|EPERM)
    sock_filter rules[]={
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS,offsetof(seccomp_data,arch)),
        BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K,arch,1,0),
        BPF_STMT(BPF_RET|BPF_K,SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS,offsetof(seccomp_data,nr)),
        BPF_JUMP(BPF_JMP|BPF_JGE|BPF_K,0x40000000U,0,1),
        BPF_STMT(BPF_RET|BPF_K,SECCOMP_RET_ERRNO|EPERM),
        KR_DENY(socket),KR_DENY(connect),KR_DENY(bind),KR_DENY(listen),KR_DENY(accept),
        KR_DENY(accept4),KR_DENY(sendto),KR_DENY(sendmsg),KR_DENY(sendmmsg),
        KR_DENY(io_uring_setup),KR_DENY(io_uring_enter),KR_DENY(pidfd_getfd),
        BPF_STMT(BPF_RET|BPF_K,SECCOMP_RET_ALLOW)};
#undef KR_DENY
    sock_fprog filter{static_cast<unsigned short>(std::size(rules)),rules};
    rlimit limit{};
    if(!arch || getrlimit(RLIMIT_NOFILE,&limit)) return false;
    limit.rlim_max=limit.rlim_cur=std::min<rlim_t>(limit.rlim_cur,1024);
    return setrlimit(RLIMIT_NOFILE,&limit)==0 && prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)==0 &&
        syscall(SYS_seccomp,SECCOMP_SET_MODE_FILTER,SECCOMP_FILTER_FLAG_TSYNC,&filter)==0;
#elif defined(_WIN32)
    // The launcher attaches the Job and capability-free AppContainer atomically.
    // A job alone limits resources but cannot deny network access.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    DWORD flags=JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    if(!QueryInformationJobObject(nullptr,JobObjectExtendedLimitInformation,&limits,sizeof(limits),nullptr) ||
       (limits.BasicLimitInformation.LimitFlags&flags)!=flags ||
       limits.BasicLimitInformation.ActiveProcessLimit!=1 || !limits.ProcessMemoryLimit) return false;
    HANDLE token{};
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)) return false;
    DWORD container{},size{};
    TOKEN_GROUPS capabilities{};
    bool ok=GetTokenInformation(token,TokenIsAppContainer,&container,sizeof(container),&size) &&
        container && GetTokenInformation(token,TokenCapabilities,&capabilities,sizeof(capabilities),&size) &&
        capabilities.GroupCount==0;
    CloseHandle(token);
    return ok;
#else
    return false;
#endif
}

struct Failure { const char* code; };
void require(bool ok,const char* code) {
    if(!ok) throw Failure{code};
}

Response reply(const Request& r,Event event) {
    Response out;
    out.event=event;
    out.id=r.id;
    return out;
}

void emit(const Response& out) {
    static std::mutex mutex;
    auto line=encode(out);
    std::lock_guard lock(mutex);
    std::cout<<line<<'\n'<<std::flush;
}

void validate_prompt(const Request& r) {
    require(!r.prompt.empty(),"missing_input");
}

// The fixture accepts just a single JSON-escaped literal production. Full
// GBNF belongs to the native sampler. Never silently ignore a constraint.
std::string fixture_output(const Request& r) {
    validate_prompt(r);
    if(r.grammar.empty()) return "{\"board_sha256\":\""+r.board_sha256+"\"}";
    std::string_view rule=r.grammar;
    auto trim=[&] { rule.remove_prefix(std::min(rule.size(),rule.find_first_not_of(" \t\r\n"))); };
    trim();
    require(rule.starts_with("root"),"invalid_grammar");
    rule.remove_prefix(4);
    trim();
    require(rule.starts_with("::="),"invalid_grammar");
    rule.remove_prefix(3);
    JsonValue value;
    std::string error;
    require(kr::detail::StrictJsonParser(rule).parse(value,error) && value.kind==JsonValue::Kind::String &&
            value.str_val.find('\0')==std::string::npos,"invalid_grammar");
    return value.str_val;
}

void self_test(Response& result) {
    Request probe;
    probe.op=Operation::infer_stream;
    probe.id="smoke";
    probe.board_sha256=kr::input_sha256("abc");
    result.runtime_ok=probe.board_sha256=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
        decode_request(encode(probe)).id==probe.id;
    try {
        fixture_output(probe);
    } catch(const Failure& failure) {
        result.missing_input_refused=std::string_view(failure.code)=="missing_input";
    }
    probe.prompt="Return the board digest";
    JsonValue value;
    std::string error;
    auto json=fixture_output(probe);
    result.grounded_json=kr::detail::StrictJsonParser(json).parse(value,error) &&
        value.obj_val.at("board_sha256").str_val==probe.board_sha256;
}

struct Stream {
    Response done;
    const std::atomic<bool>& cancel;
    void token(std::string text) {
        Response part;
        part.id=done.id;
        part.event=Event::token;
        part.token=std::move(text);
        emit(part);
        ++done.generated_tokens;
    }
};

// A board digest selects a slot, never the number of reusable tokens.
// Compare actual input tokens and replay at least the last to refresh logits.
template<class Tokens>
struct Prefix {
    std::string board;
    Tokens tokens;
    int reusable(const std::string& key,const Tokens& prompt) const {
        if(board!=key) return 0;
        auto pair=std::mismatch(tokens.begin(),tokens.end(),prompt.begin(),prompt.end()-1);
        return static_cast<int>(pair.first-tokens.begin());
    }
};

template<class T>
std::size_t select_slot(const std::vector<Prefix<T>>& slots,std::size_t& next,const std::string& board) {
    for(std::size_t i=0;i<slots.size();++i)
        if(slots[i].board==board) return i;
    auto slot=next;
    next=(next+1)%slots.size();
    return slot;
}

struct Fixture {
    std::vector<Prefix<std::string>> slots{1};
    std::size_t next=0;
    int context=4096;
    void run(const Request& r,Stream& stream) {
        auto output=fixture_output(r);
        require(r.prompt.size()+r.max_tokens<=static_cast<std::size_t>(context),"context_exceeded");
        auto& slot=slots[select_slot(slots,next,r.board_sha256)];
        stream.done.reused_tokens=slot.reusable(r.board_sha256,r.prompt);
        slot={r.board_sha256,r.prompt};
        for(std::size_t i=0;i<output.size() && stream.done.generated_tokens<r.max_tokens && !stream.cancel;) {
            auto start=i++;
            while(i<output.size() && (static_cast<unsigned char>(output[i])&192U)==128) ++i;
            stream.token(output.substr(start,i-start));
        }
    }
};

// NATIVE_BACKENDS

struct Engine {
    bool fixture;
    bool sandbox;
    Fixture fake;
#ifdef KR_HAS_LLAMACPP
    std::unique_ptr<Model> model;
#endif
    Engine(bool testing,bool enforced):fixture(testing),sandbox(enforced) {}

    Response handle(const Request& r) {
        auto out=reply(r,Event::capabilities);
        out.sandbox_enforced=sandbox;
        out.fixture=fixture;
        out.locality=sandbox?"100% LOCAL · ZERO NETWORK":"sandbox_unavailable";
        if(r.op==Operation::probe_capabilities) {
#ifdef KR_HAS_LLAMACPP
            out.llamacpp=true;
            out.devices=devices();
#endif
#ifdef KR_HAS_ONNXRUNTIME
            out.onnxruntime=true;
            if(!out.llamacpp) out.devices.emplace_back("cpu");
#endif
        } else if(r.op==Operation::self_test) {
            out.event=Event::self_test;
            self_test(out);
        } else if(r.op==Operation::load_model) {
            out.event=Event::loaded;
            if(fixture && r.pack_path=="fixture") {
                fake=Fixture{};
                fake.slots.resize(static_cast<std::size_t>(r.kv_slots));
                fake.context=r.context_size;
                out.backend="fixture";
            } else {
#ifdef KR_HAS_LLAMACPP
                require(sandbox && !fixture,"backend_unavailable");
                auto loaded=std::make_unique<Model>(r);
                out.backend=loaded->backend;
                model=std::move(loaded);
#else
                throw Failure{"backend_unavailable"};
#endif
            }
        } else if(r.op==Operation::onnx_score) {
#ifdef KR_HAS_ONNXRUNTIME
            require(sandbox && !fixture,"backend_unavailable");
            out.event=Event::score;
            out.score=score(r);
#else
            throw Failure{"backend_unavailable"};
#endif
        }
        return out;
    }
    void run(const Request& r,Stream& stream) {
        validate_prompt(r);
        if(fixture) return fake.run(r,stream);
#ifdef KR_HAS_LLAMACPP
        require(model!=nullptr,"model_not_loaded");
        model->run(r,stream);
#else
        throw Failure{"backend_unavailable"};
#endif
    }
};

class Session {
    Engine engine;
    std::mutex state;
    std::string active;
    std::atomic<bool> cancel{false};
    std::thread thread;

    void infer(const Request& r) {
        Stream stream{reply(r,Event::done),cancel};
        try {
            engine.run(r,stream);
        } catch(const Failure& f) {
            stream.done.event=Event::error;
            stream.done.error=f.code;
        } catch(const std::exception&) {
            stream.done.event=Event::error;
            stream.done.error="inference_failed";
        }
        std::lock_guard lock(state);
        stream.done.cancelled=cancel;
        stream.done.kv_cache_hit=stream.done.reused_tokens>0;
        active.clear();
        emit(stream.done);
    }

public:
    Session(bool fixture,bool sandbox):engine(fixture,sandbox) {}
    void stop() {
        cancel=true;
        if(thread.joinable()) thread.join();
    }
    ~Session() {stop();}

    bool dispatch(const Request& r) {
        if(r.op==Operation::shutdown) {
            stop();
            emit(reply(r,Event::shutdown));
            return false;
        }
        std::lock_guard lock(state);
        if(r.op==Operation::cancel) {
            require(active==r.id,"not_active");
            cancel=true;
            return true; // Single terminal done event for the cancelled request.
        }
        require(active.empty(),"busy");
        if(thread.joinable()) thread.join();
        if(r.op==Operation::infer_stream) {
            cancel=false;
            thread=std::thread(&Session::infer,this,r);
            active=r.id;
        } else {
            emit(engine.handle(r));
        }
        return true;
    }
};
} // namespace

int main(int argc,char** argv) {
    bool fixture=false, sandbox=true;
    for(int i=1;i<argc;++i) {
        std::string_view arg=argv[i];
        if(arg=="--fixture-mode") fixture=true;
        else if(arg=="--sandbox") sandbox=true;
        else if(arg=="--sandbox=off") sandbox=false;
        else return 2;
    }
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Session session(fixture,sandbox && confine());
    std::string line;
    while(std::cout) {
        line.clear();
        bool overflow=false;
        char c;
        while(std::cin.get(c) && c!='\n') {
            if(line.size()<max_line) line+=c;
            else overflow=true;
        }
        if(!std::cin) break;
        Request r;
        try {
            require(!overflow,"frame_too_large");
            r=decode_request(line);
            if(!session.dispatch(r)) break;
        } catch(const Failure& f) {
            auto out=reply(r,Event::error);
            out.error=f.code;
            emit(out);
        } catch(const std::exception&) {
            auto out=reply(r,Event::error);
            out.error="invalid_request";
            emit(out);
        }
    }
    return 0;
}
