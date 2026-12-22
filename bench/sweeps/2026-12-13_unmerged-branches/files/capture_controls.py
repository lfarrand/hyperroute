from pathlib import Path
import sys, json, hashlib
from collections import Counter
import pcbnew as k
from native_contacts import snapshot, assess, sha, copper, key
sys.path.insert(0, str(Path.cwd() / 'tools'))
import kicad_roundtrip as rt
base=Path('D:/hr-krt-9557422-2026-11-23/boards')
review=Path('D:/hr-krt-review-2026-11-23/ulx3s-reimports')
dest=Path(__file__).parent
controls=json.loads((dest/'ulx3s-controls.json').read_text(encoding='utf8'))
assert sha(base/'ulx3s.ses')==controls['ses_sha256']
s=base/'ulx3s.kicad_pcb'
before=json.loads((base/'ulx3s.unrouted.drc.json').read_text(encoding='utf8'))['violations']
def cnt(v):return Counter(rt.violation_signature(q) for q in v)
rows={}
for tag in ['windows','reimport-1','reimport-2','reimport-3']:
 board=base/'ulx3s.routed.kicad_pcb' if tag=='windows' else review/(tag+'.kicad_pcb')
 report=base/'ulx3s.routed.drc.json' if tag=='windows' else review/(tag+'.json')
 after=json.loads(report.read_text(encoding='utf8'))['violations']
 snap=snapshot(before,after,s,board)
 control=controls['controls'][tag]
 for field in snap: assert snap[field]==control[field],(tag,field)
 b=k.LoadBoard(str(board)); geometry=copper(b); contacts={}
 for fp in b.GetFootprints():
  if fp.GetReference() not in ('RP1','RP2','RP3'): continue
  for g in fp.GraphicalItems():
   if g.GetLayer() not in (k.B_Cu,k.B_Mask):continue
   gs=g.GetEffectiveShape(g.GetLayer()); entries=Counter()
   for t in b.GetTracks():
    if t.IsOnLayer(k.B_Cu) and gs.Collide(t.GetEffectiveShape(k.B_Cu),0):
     entries[key(geometry[t.m_Uuid.AsString()])]+=1
   contacts[fp.GetReference()+' '+g.GetLayerName()]=dict(sorted(entries.items()))
 added=cnt(after)-cnt(before);lost=cnt(before)-cnt(after)
 rows[tag]=dict(board_sha=sha(board),report_sha=sha(report),native=snap,contacts=contacts,added=dict(added),lost=dict(lost))
 print(tag,sum(added.values()),sum(lost.values()),snap['copper_multiset_sha256'][:12],{s:sum(x.values()) for s,x in contacts.items()})
assert all(row['contacts']==rows['windows']['contacts'] for row in rows.values())
(dest/'verified-ulx3s.json').write_text(json.dumps(dict(source_ses=controls['ses_sha256'],version=k.Version(),rows=rows),indent=2))
