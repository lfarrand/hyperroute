// Include after windows.h and psapi.h, inside the allocator's anonymous namespace.
std::atomic<unsigned long long> next_request{0};
std::atomic<unsigned long long> next_return{0};

unsigned long long timestamp() {
    FILETIME t;
    GetSystemTimePreciseAsFileTime(&t);
    return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

void trace(const char* kind, unsigned long long request, unsigned long long completion,
           const char* name, size_t bytes, size_t rounded, DWORD error,
           unsigned long long start, unsigned long long end) {
    PERFORMANCE_INFORMATION perf{};
    const bool memory_ok = K32GetPerformanceInfo(&perf, sizeof(perf)) != 0;
    // These are system counters sampled after the call. Zero values are invalid if memory_ok is zero.
    std::fprintf(stderr, "PAGE_TRACE %s %llu %llu %s %zu %zu %lu %lu %llu %llu %llu %d %zu %zu %zu\n",
                 kind, request, completion, name, bytes, rounded, error, GetCurrentThreadId(),
                 start, end, timestamp(), static_cast<int>(memory_ok),
                 perf.PhysicalAvailable * perf.PageSize, perf.CommitTotal * perf.PageSize,
                 perf.CommitLimit * perf.PageSize);
}

void setup_failure(const char* call, DWORD error) {
    const auto end = timestamp();
    trace("setup", 0, 0, call, 0, 0, error, end, end);
}
