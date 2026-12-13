# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join live seed counts to the corresponding fine window, including pre-initialization exits."""


def count_seeds(log):
    pending = None
    windows = emitted = offered_total = unique_total = lane_total = 0
    max_lane = max_unique = 0
    for line in log.splitlines():
        fields = line.split()
        if fields[:1] == ["hr_seed_list"]:
            key = tuple(map(int, fields[1:6]))
            offered, unique, lanes, peak = map(int, fields[6:])
            if pending is not None or not (0 <= unique <= offered and 0 <= lanes <= min(unique, 32)
                    and 0 <= peak <= unique <= peak * lanes and peak + max(0, lanes - 1) <= unique):
                raise ValueError("invalid seed group")
            pending = key
            emitted += 1
            offered_total += offered
            unique_total += unique
            lane_total += lanes
            max_lane = max(peak, max_lane)
            max_unique = max(unique, max_unique)
        elif fields[:1] == ["hr_live_indexed"]:
            key = tuple(map(int, fields[1:6]))
            if pending != key and (pending is not None or int(fields[6]) > 0):
                raise ValueError("seed list and accepted window differ")
            windows += 1
            pending = None
    if pending is not None or not windows:
        raise ValueError("incomplete window log")
    return dict(windows=windows, initialized_windows=emitted, offered=offered_total, unique=unique_total,
                nonempty_lanes=lane_total, largest_lane=max_lane, largest_seed_list=max_unique)
