# SPDX-License-Identifier: AGPL-3.0-or-later
"""Record which heuristic ran on each side of the existing StudyPC clock split."""
import argparse
from pathlib import Path
from instrument import change
from window_modes import prepare as record_modes


def prepare(tree):
    record_modes(tree)
    src = tree / "src"
    header = src / "router_internal.hpp"
    change(header, "    PhaseProfile phase_open_;", "    unsigned activation_window_ = 0;\n    PhaseProfile phase_open_;")
    search = src / "router_search.cpp"
    change(search, "    ++cx.searches;", """    ++cx.searches;
    const auto clock_ordinal = activation_window_++;
    const auto clock_entry = cx.expansions;
    auto observed_coarse = [&](const std::vector<int>& valid_sources, bool fine_stage) {
        const auto before = cx.coarse_expansions;
        const auto entry_pop = cx.expansions - clock_entry;
        const bool ok = activate_coarse_heuristic(cx, net, valid_sources, rx0, ry0, rx1, ry1, fine_stage);
        std::fprintf(stderr, "hr_activation %u %lld %u %u %lld\\n", clock_ordinal,
                     static_cast<long long>(entry_pop), unsigned(fine_stage), unsigned(ok),
                     static_cast<long long>(cx.coarse_expansions-before));
        return ok;
    };""")
    for stage in ("false", "fine_stage"):
        # Restrict the replacement to the call sites following the observation helper.
        text = search.read_text()
        cut = text.index("    const bool prof_corr", text.index("    auto observed_coarse"))
        dest = "activate_coarse_heuristic(cx, net, valid_sources, rx0, ry0, rx1, ry1, " + stage + ")"
        body = text[cut:]
        if body.count(dest) != 1:
            raise ValueError("unexpected initial or rekey activation")
        search.write_text(text[:cut] + body.replace(dest, "observed_coarse(valid_sources, " + stage + ")"))


def observed(lines, windows):
    calls = [[] for _ in windows]
    ordinal = 0
    for line in lines:
        if line.startswith("hr_activation "):
            seq, at, fine, ok, expansions = map(int, line.split()[1:])
            if (seq != ordinal or ordinal >= len(windows) or not 0 <= at <= windows[ordinal]["count"]
                    or windows[ordinal]["adaptive"] != 1 or fine not in (0, 1) or ok not in (0, 1)
                    or expansions < 0 or (calls[ordinal] and at < calls[ordinal][-1][0])):
                raise ValueError("invalid heuristic activation or window")
            calls[ordinal].append((at, fine, ok, expansions))
        elif line.startswith("hr_live_indexed "):
            ordinal += 1
    if ordinal != len(windows):
        raise ValueError("incomplete activation trace")
    return calls


def split_clock(calls, coarse_ns, suffix_coarse_ns):
    """Attribute each measured interval only when the observed calls identify its stage."""
    if not 0 <= suffix_coarse_ns <= coarse_ns:
        raise ValueError("invalid nested clock")
    times = {"block_only": 0, "fine_only": 0, "mixed": 0}
    for after, interval in ((False, coarse_ns-suffix_coarse_ns), (True, suffix_coarse_ns)):
        kinds = {fine for at, fine, _, _ in calls if (at >= 8193) == after}
        if not kinds:
            if interval:
                raise ValueError("clock time without a matching activation")
            continue
        name = "mixed" if len(kinds) > 1 else ("fine_only" if 1 in kinds else "block_only")
        times[name] += interval
    return times


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
