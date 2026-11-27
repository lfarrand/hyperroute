# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the split queue boundaries against independently recorded offers and settlements."""
import heapq
import struct

from backward_global_evidence import keys
from radeon_backward_evidence import study as ranked_study
from resident_regions_evidence import records


class SplitQueue:
    def __init__(self, seed):
        if seed != sorted(seed):
            raise ValueError("unsorted entry queue")
        self.seed = seed
        self.cursor = 0
        self.generated = []

    def pop(self):
        if self.cursor < len(self.seed) and (
            not self.generated or self.seed[self.cursor] <= self.generated[0]
        ):
            key = self.seed[self.cursor]
            self.cursor += 1
            return key
        return heapq.heappop(self.generated)

    def ordered(self):
        return sorted(self.seed[self.cursor:] + self.generated)

    def replay(self, answer):
        pops, events, (count, _, next_node, pending) = records(bytes(64) + answer)
        targets = iter(struct.iter_unpack("<3I", pops))
        for kind, node, data in events:
            if kind == 0:
                wanted, priority, _ = next(targets)
                if node != wanted:
                    raise ValueError("mutation names a different settlement")
                key = self.pop()
                while key < (priority, wanted):
                    key = self.pop()  # stale keys ahead of the committed corner
                if key != (priority, wanted):
                    raise ValueError("settled key missing")
            elif kind == 1:
                _, priority = struct.unpack("<2I", data)
                heapq.heappush(self.generated, (priority, node))
        if next(targets, None) is not None or count != len(pops)//12:
            raise ValueError("missing settlement")
        size = len(self.seed) - self.cursor + len(self.generated)
        if size < pending:
            raise ValueError("too few pending keys")
        for _ in range(size-pending):
            self.pop()  # stale retirements preceding a spatial miss
        ordered = self.ordered()
        if (ordered[0][1] if ordered else 0xffffffff) != next_node:
            raise ValueError("next raw priority differs")


def study(read, log):
    rows = ranked_study(read, log, retain_signed_events=True)
    observed = {}
    finals = {}
    for line in log.splitlines():
        tag, _, values = line.partition(" ")
        if tag in {"hr_split_walk", "hr_split_final"}:
            build, *values = map(int, values.split())
            if tag == "hr_split_walk":
                part, *values = values
                table, key = observed, (build, part)
            else:
                table, key = finals, build
            if key in table:
                raise ValueError("duplicate split event")
            table[key] = values
    queues = {}
    for row in rows:
        build, part = row["build"], row["dispatch"]
        if build not in queues:
            queues[build] = SplitQueue(keys(read(f"global-{build}-initial.bin")))
        queue = queues[build]
        cursor, generated = queue.cursor, len(queue.generated)
        stem = f"{build}-part-{part}.bin"
        if keys(read("rank-"+stem)) != queue.ordered()[:257]:
            raise ValueError("ranked split queue differs")
        queue.replay(read("answer-"+stem))
        counts = [cursor, queue.cursor, generated, len(queue.generated)]
        measured = observed.pop((build,part))
        if measured != [*counts, 49152]:
            raise ValueError("device cursor, generated size or shared allocation differs")
        row["event_pair_consistent"] = (min(row["device_unpack_ms"], row["device_walk_ms"]) >= 0 and
            row["device_unpack_ms"] + row["device_walk_ms"] <= row["command_sync_ns"]/1e6)
        row.update(seed_before=cursor, seed_after=queue.cursor, generated_before=generated,
                   generated_after=len(queue.generated), shared_reserved_bytes=measured[-1],
                   shared_restore_bytes=8*generated, shared_save_bytes=8*len(queue.generated),
                   audit_counter_read_bytes=8, final_read_bytes=0)
    for build, queue in queues.items():
        n = len(queue.generated)
        if (finals.pop(build) != [queue.cursor, n, 8+8*n] or
                queue.ordered() != keys(read(f"global-{build}-final.bin"))):
            raise ValueError("split queue handback differs")
        last = next(row for row in reversed(rows) if row["build"] == build)
        last["final_read_bytes"] = 8 + 8*n
    if observed or finals:
        raise ValueError("unmatched split event")
    return rows
