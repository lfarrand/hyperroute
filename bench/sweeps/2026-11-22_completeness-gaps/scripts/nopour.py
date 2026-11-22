import sys, pcbnew
p = sys.argv[1]
b = pcbnew.LoadBoard(p)
n = 0
for z in b.Zones():
    if not z.GetIsRuleArea(): z.UnFill(); n += 1
b.BuildConnectivity()
print(p.split('/')[-1], 'pours unfilled', n, '| connections the designer made only through a pour:', b.GetConnectivity().GetUnconnectedCount(False), flush=True)
import os; os._exit(0)
