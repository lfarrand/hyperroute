"""Count, per routed board, the vias whose net's tracks touch them on fewer than two copper layers.
Read-only analysis of bench.py's routed boards (KiCad's pcbnew). A via touched on one layer changes
no layer for a track: it may still join a pad of another layer (not counted here)."""
import re, sys, json


def board_key(path):
    """The last two parts of `path` joined with '/', whichever separator the path uses, so the
    keys are the same on Windows and Linux (variant folder / board file)."""
    return '/'.join([p for p in re.split(r'[\\/]+', path) if p][-2:])


def seg_dist2(px,py,ax,ay,bx,by):
    dx,dy=bx-ax,by-ay
    L=dx*dx+dy*dy
    t=0 if L==0 else max(0,min(1,((px-ax)*dx+(py-ay)*dy)/L))
    cx,cy=ax+t*dx,ay+t*dy
    return (px-cx)**2+(py-cy)**2
out={}
if __name__ == '__main__':
    import pcbnew
for path in (sys.argv[1:] if __name__ == '__main__' else []):
    b=pcbnew.LoadBoard(path)
    bynet={}
    vias=[]
    for t in b.GetTracks():
        if t.GetClass()=='PCB_VIA': vias.append(t)
        elif t.GetClass()=='PCB_TRACK':
            bynet.setdefault(t.GetNetCode(),[]).append((t.GetStart().x,t.GetStart().y,t.GetEnd().x,t.GetEnd().y,t.GetLayer(),t.GetWidth()))
    hist={0:0,1:0,2:0}
    for v in vias:
        p=v.GetPosition(); layers=set()
        tol=1000  # 1 um
        for ax,ay,bx,by,l,w in bynet.get(v.GetNetCode(),[]):
            if seg_dist2(p.x,p.y,ax,ay,bx,by)<=tol*tol: layers.add(l)
        hist[min(len(layers),2)]+=1
    out[board_key(path)]={'vias':len(vias),'touched_on_0_layers':hist[0],'touched_on_1_layer':hist[1],'touched_on_2_or_more':hist[2]}
if __name__ == '__main__':
    print(json.dumps(out,indent=1))
