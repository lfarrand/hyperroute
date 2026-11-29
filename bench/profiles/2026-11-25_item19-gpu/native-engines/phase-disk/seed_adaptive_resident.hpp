// SPDX-License-Identifier: AGPL-3.0-or-later
// Fixed-width replay ABI. The kernel runs one serial heap on one lane.
// All pointer arguments refer to separate allocations and contain no host objects.
#pragma once
namespace resident {
using U = unsigned;
using I = int;
using K = unsigned long long;
using B = unsigned char;
static_assert(sizeof(U)==4 && sizeof(I)==4 && sizeof(K)==8);
#if defined(__HIP__)
#define HR_RUN __attribute__((host,device))
#else
#define HR_RUN
#endif

struct Meta {
    U nx,ny,nl,gen,x0,y0,x1,y1,no_tracks,via_steps,cache_valid,first,second,border;
    float pressure,via;
    double grid,spacing;
    float bends[72],steps[32];
};
struct Node {
    U id,sc,occ;
    float hist;
    U fixed,forbid,own,present; // bit 0: cell, bit 1: coarse H, bit 2: coarse + fine H
    float h[2];
};
struct Label { float g; I parent; U seen; B dir,flags,since,pad; };
struct Site { U id,valid,occ,own; I reply; }; // -2 missing, -3 conflicting
struct Edge { U id; I ok; }; // (source node * 8 + direction) * 2 + callback kind
struct Event { U row,id,high; };
struct Offer { Event e; Label label; };
struct Input {
    Meta m;
    const Node* nodes;
    const Edge* edges;
    U nn,ne,ns;
};
enum Status : U { Running, Goal, Empty, NoNode, NoCell, NoField, NoEdge, NoVia,
                  Conflict, Capacity, InvalidState };
struct State {
    U status,row,stage,heap_size,peak,cache_valid,border,bad_node,detail,goal;
    U raw_count,accepted_count,offer_count,tracks,vias,edge_calls,via_calls,via_near,near_blocks;
    U stages[2],pre[2],post[2],path_length,phase,cursor;
};
struct Work {
    Label* labels;
    U* pending;
    Site* sites;
    K* heap;
    U heap_cap;
    U* path;
    U path_cap;
};
struct Log {
    Event* raw;
    K* accepted;
    Offer* offers;
    K* stages[4]; // physical heap order before/after activations
    U raw_cap,accepted_cap,offers_cap,stage_cap;
};
static_assert(sizeof(Meta)==496 && sizeof(Node)==40 && sizeof(Label)==16 &&
              sizeof(Site)==20 && sizeof(Event)==12 && sizeof(Offer)==28);

template<class T> HR_RUN I lookup(const T* a,U count,U id) {
    U lo=0,hi=count;
    while (lo<hi) {
        U mid=lo+(hi-lo)/2;
        if (a[mid].id<id) lo=mid+1; else hi=mid;
    }
    return lo<count && a[lo].id==id ? I(lo) : -1;
}
HR_RUN K priority(float f,U id) {
    U bits=__builtin_bit_cast(U,f+0.0f);
    return (K(bits^(bits>>31 ? ~0u : 0x80000000u))<<32)|id;
}
HR_RUN float decode(K k) {
    U hi=U(k>>32);
    return __builtin_bit_cast(float,hi^(hi>>31 ? 0x80000000u : ~0u));
}
struct Loop {
    Input in;
    Work w;
    Log log;
    State& s;

    HR_RUN void fail(Status reason,U n,U detail=0) {
        if (s.status==Running) { s.status=reason; s.bad_node=n; s.detail=detail; }
    }
    HR_RUN I slot(U id,bool cell=false) {
        I i=lookup(in.nodes,in.nn,id);
        if (i<0) fail(NoNode,id);
        else if (cell && !(in.nodes[i].present&1)) { fail(NoCell,id); return -1; }
        return i;
    }
    HR_RUN float field(I i) {
        if (!(in.nodes[i].present & (2u<<s.stage))) fail(NoField,in.nodes[i].id,s.stage);
        return in.nodes[i].h[s.stage];
    }
    HR_RUN void push(K k) {
        if (s.heap_size==w.heap_cap) { fail(Capacity,U(k),1); return; }
        U i=s.heap_size++;
        if (s.heap_size>s.peak) s.peak=s.heap_size;
        while (i && w.heap[(i-1)/2]>k) { w.heap[i]=w.heap[(i-1)/2]; i=(i-1)/2; }
        w.heap[i]=k;
    }
    HR_RUN K pop() {
        K top=w.heap[0],tail=w.heap[--s.heap_size];
        U i=0;
        while (2*i+1<s.heap_size) {
            U child=2*i+1;
            if (child+1<s.heap_size && w.heap[child+1]<w.heap[child]) ++child;
            if (tail<=w.heap[child]) break;
            w.heap[i]=w.heap[child]; i=child;
        }
        w.heap[i]=tail;
        return top;
    }
    // Each mark, label scan, or diagnostic key copy consumes one dispatch unit.
    HR_RUN void begin_stage(U stage) {
        s.stage=stage;
        s.pre[stage]=s.heap_size;
        s.cursor=0;
        s.phase=1;
    }
    HR_RUN void activation_step() {
        U stage=s.stage;
        if (s.phase==1) {
            if (s.cursor==s.heap_size) { s.cursor=0; s.heap_size=0; s.phase=2; return; }
            K key=w.heap[s.cursor];
            if (log.stages[2*stage]) {
                if (s.cursor>=log.stage_cap) { fail(Capacity,U(key),2); return; }
                log.stages[2*stage][s.cursor]=key;
            }
            ++s.cursor;
            I i=slot(U(key));
            if (i<0) return;
            if (w.labels[i].seen!=in.m.gen) { fail(InvalidState,U(key)); return; }
            if (!(w.labels[i].flags&16)) w.pending[i]=1;
        } else if (s.phase==2) {
            if (s.cursor==in.nn) {
                s.post[stage]=s.heap_size;
                s.cursor=0;
                s.phase=log.stages[2*stage+1] ? 3 : 0;
                return;
            }
            U i=s.cursor++;
            if (!w.pending[i]) return;
            w.pending[i]=0;
            float h=field(i);
            if (s.status==Running && __builtin_isfinite(h)) push(priority(w.labels[i].g+h,in.nodes[i].id));
        } else {
            if (s.cursor==s.heap_size) { s.cursor=0; s.phase=0; return; }
            if (s.cursor>=log.stage_cap) { fail(Capacity,0,2); return; }
            log.stages[2*stage+1][s.cursor]=w.heap[s.cursor];
            ++s.cursor;
        }
    }
    HR_RUN bool track_ok(const Node& c) {
        U owner=c.sc&0x0fffffffu;
        return c.fixed&1 || (!(c.sc&(1u<<28)) && (owner==331 || owner==0x0fffffffu));
    }
    HR_RUN float cost(const Node& c,U occ) {
        return (1.0f+c.hist)*(1.0f+in.m.pressure*float(occ));
    }
    HR_RUN void relax(I i,U parent,float ng,float fpop,B dir,B since) {
        Label& prev=w.labels[i];
        if (prev.seen==in.m.gen && ng>=prev.g) return;
        float h=field(i);
        if (s.status!=Running || !__builtin_isfinite(h)) return;
        if (prev.flags&16) {
            if (since<prev.since) s.cache_valid=0;
            since=prev.since;
        }
        const Node& c=in.nodes[i];
        prev={ng,I(parent),in.m.gen,dir,B(c.fixed),since,0};
        float f=ng+h;
        K key=priority(fpop>f ? fpop : f,c.id);
        push(key);
        if (log.offers) {
            if (s.offer_count>=log.offers_cap) { fail(Capacity,c.id,3); return; }
            log.offers[s.offer_count]={{s.row,c.id,U(key>>32)},prev};
        }
        ++s.offer_count;
        if (dir==8) ++s.vias; else ++s.tracks;
    }
    HR_RUN bool recent(I i,int x,int y,U stride) {
        if (s.cache_valid && w.labels[i].since>=in.m.via_steps) return false;
        for (U k=0;k<in.m.via_steps && i>=0;++k) {
            const Label& a=w.labels[i];
            U site=in.nodes[i].id%stride;
            double dx=int(site%in.m.nx)-x,dy=int(site/in.m.nx)-y;
            if (a.dir==8 && __builtin_sqrt(dx*dx+dy*dy)*in.m.grid<in.m.spacing) return true;
            if (a.parent<0) break;
            i=slot(U(a.parent));
        }
        return false;
    }
    HR_RUN void neighbours(I i,K top,int x,int y,U layer,U site,U stride) {
        const auto& m=in.m;
        const auto& src=in.nodes[i];
        Label a=w.labels[i];
        float fpop=decode(top);
        const int dx[8]={1,1,0,-1,-1,-1,0,1},dy[8]={0,1,1,1,0,-1,-1,-1};
        if (!(m.no_tracks&(1u<<layer))) for (U d=0;d<8 && s.status==Running;++d) {
            int xx=x+dx[d],yy=y+dy[d];
            if (xx<int(m.x0) || xx>int(m.x1) || yy<int(m.y0) || yy>int(m.y1)) continue;
            I j=slot(layer*stride+U(yy)*m.nx+U(xx),true);
            if (j<0) return;
            const auto& c=in.nodes[j];
            if (c.forbid) continue;
            const auto& prev=w.labels[j];
            float step=m.steps[8*layer+d],bend=m.bends[8*(a.dir<8?a.dir:8)+d];
            if (prev.seen==m.gen && (a.g+(step+bend)>=prev.g ||
                                      a.g+(step*(1.0f+c.hist)+bend)>=prev.g)) continue;
            if (!track_ok(c)) continue;
            U term=(src.fixed|c.fixed)&1;
            if (term || ((src.sc|c.sc)&(1u<<29))) {
                U id=(src.id*8+d)*2+term;
                I e=lookup(in.edges,in.ne,id);
                if (e<0) { fail(NoEdge,src.id,2*d+term); return; }
                ++s.edge_calls;
                if (in.edges[e].ok<0) { fail(Conflict,src.id,2*d+term); return; }
                if (!in.edges[e].ok) continue;
            }
            relax(j,src.id,a.g+(step*cost(c,c.occ)+bend),fpop,B(d),a.since==255?255:B(a.since+1));
        }
        if (a.dir==8 || src.own || s.status!=Running) return;
        I candidates[4]; U count=0;
        for (U l=0;l<m.nl;++l) {
            if (l==layer) continue;
            I j=slot(l*stride+site,true);
            if (j<0) return;
            const auto& c=in.nodes[j];
            const auto& prev=w.labels[j];
            if (c.forbid || (prev.seen==m.gen && (a.g+m.via>=prev.g || a.g+m.via*cost(c,0)>=prev.g))) continue;
            if (track_ok(c)) candidates[count++]=j;
        }
        if (!count) return;
        ++s.via_calls;
        I v=lookup(w.sites,in.ns,site);
        if (v<0) { fail(NoVia,src.id,site); return; }
        auto& memo=w.sites[v];
        if (memo.reply==-3) { fail(Conflict,src.id,site); return; }
        if (!memo.valid) {
            if (memo.reply==-2) { fail(NoVia,src.id,site); return; }
            memo.valid=1;
            memo.occ=memo.reply<0?65535u:U(memo.reply);
        }
        if (memo.occ==65535) return;
        ++s.via_near;
        if (recent(i,x,y,stride)) { ++s.near_blocks; return; }
        for (U k=0;k<count && s.status==Running;++k) {
            I j=candidates[k];
            const Node& c=in.nodes[j];
            relax(j,src.id,a.g+m.via*cost(c,memo.occ>c.occ?memo.occ:c.occ),fpop,8,0);
        }
    }
    HR_RUN void run(U budget) {
        if (s.status!=Running) return;
        const Meta& m=in.m;
        U stride=m.nx*m.ny;
        while (budget-- && s.status==Running) {
            if (s.phase==4) {
                U i=s.cursor;
                if (s.path_length>=w.path_cap) { fail(Capacity,in.nodes[i].id,6); return; }
                w.path[s.path_length++]=in.nodes[i].id;
                I parent=w.labels[i].parent;
                if (parent<0) { s.status=Goal; return; }
                I j=slot(U(parent));
                if (j<0) return;
                s.cursor=U(j);
                continue;
            }
            if (s.phase) { activation_step(); continue; }
            if (!s.heap_size) { s.status=Empty; return; }
            if (s.stage==2) { begin_stage(0); continue; }
            if (s.row==m.second && s.stage==0) { begin_stage(1); continue; }
            K k=pop(); U id=U(k);
            if (log.raw) {
                if (s.raw_count>=log.raw_cap) { fail(Capacity,id,4); return; }
                log.raw[s.raw_count]={s.row+1,id,U(k>>32)};
            }
            ++s.raw_count;
            I i=slot(id);
            if (i<0) return;
            Label& a=w.labels[i];
            float h=field(i);
            if (s.status!=Running) return;
            if (!__builtin_isfinite(h) || (a.flags&16)) continue;
            if (!(in.nodes[i].present&1)) { fail(NoCell,id); return; }
            if (log.accepted) {
                if (s.accepted_count>=log.accepted_cap) { fail(Capacity,id,5); return; }
                log.accepted[s.accepted_count]=k;
            }
            ++s.accepted_count; ++s.row; ++s.stages[s.stage];
            U layer=id/stride,site=id%stride,x=site%m.nx,y=site/m.nx;
            s.border|=x==m.x0 || x==m.x1 || y==m.y0 || y==m.y1;
            if (a.flags&2) {
                s.goal=id;
                s.phase=4;
                s.cursor=U(i);
                continue;
            }
            a.flags|=16;
            neighbours(i,k,int(x),int(y),layer,site,stride);
        }
    }
};
#if defined(__HIP__)
extern "C" __attribute__((global)) void resident_suffix(Input in,Work w,Log log,State* state,U budget) {
    // The loader launches exactly one block of one thread.
    Loop{in,w,log,*state}.run(budget);
}
#endif
#undef HR_RUN
}
