# SPDX-License-Identifier: AGPL-3.0-or-later
"""Choose fresh entries by chronological rank among windows that reach pop 8,193."""
from clock_modes import window_modes
from node_access import selected_windows


def selection():
    excluded = {w['ordinal'] for holdout in (False,True) for w in selected_windows(holdout)}
    modes = window_modes()
    result = []
    for phase in ('negotiation','second chance'):
        pool = [w for w in modes if w['family']==phase and w['ordinal'] not in excluded and
                w['count']>=8193 and (w['layers'],w['disk'],w['neck'],w['count_dom'])==(4,1,0,0)]
        for i in range(12):
            rank = (2*i+1)*len(pool)//24
            result.append(dict(phase=phase,ordinal=pool[rank]['ordinal'],rank=rank,pool=len(pool)))
    return result
