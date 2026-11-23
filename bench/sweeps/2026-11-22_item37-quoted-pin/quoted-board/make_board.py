import sys, pcbnew
src, out = sys.argv[1], sys.argv[2]
b = pcbnew.LoadBoard(src)
fps = sorted(b.GetFootprints(), key=lambda f: f.GetReference())
names = ['TA-101', 'R 7', 'Q"1', '-X', 'P1']
changed = []
for fp, nm in zip(fps, names):
    old = fp.GetReference()
    fp.SetReference(nm)
    pads = list(fp.Pads())
    if nm == 'R 7':
        pads[0].SetNumber('A-1')
    if nm == 'P1':
        pads[0].SetNumber('A-1'); 
        if len(pads) > 1: pads[1].SetNumber('B 2')
    if nm == '-X' and len(pads) > 1:
        pads[1].SetNumber('-2')
    changed.append((old, nm, [(p.GetNumber(), p.GetNetname()) for p in pads]))
pcbnew.SaveBoard(out, b)
for c in changed: print(c)
