# Windows large-page refusal on video, 28 November 2026

**Windows returned 1450 (ERROR_NO_SYSTEM_RESOURCES) for three of four `nodes` blocks.** The full-size asynchronous warm-up wrote a session identical to the saved CPU session. Only 66.60% of the reported allocation bytes had large-page backing.

## First refusal

Request 11 mapped a 260,386,880-byte `nodes` block. Requests 16, 17 and 18 each asked for the same size, rounded to 262,144,000 bytes (125 Windows large pages). Each returned 1450. Request 16 also had completion number 16. The Windows message was “Insufficient system resources exist to complete the requested service.”

The calling thread (148704) read `GetLastError()` immediately. At 11:40:10.108747 UTC, the first failure returned. A system sample 1.417 ms later showed 47,543,779,328 bytes of available physical memory. System commit was 140,771,733,504 of 161,802,252,288 bytes, with 21,030,518,784 bytes remaining. The trace records request and return order separately. Both are observations around the API call.

The trace recorded 23 successful requests, three real refusals and zero setup errors. The router agreed on all three refusals and their array. Large pages backed 1,557,333,593 of 2,338,494,233 live bytes. The shortfall equals three original `nodes` blocks.

Error 1450 identifies insufficient system resources for these allocations. The sampled totals exceeded the request. They do not identify which kernel resource ran short or establish physical fragmentation. One warm-up shows the fallback occurred on this host. It cannot establish its frequency. CPU20 confirmation still requires full backing and a passing calibration. The evidence does not justify a host or allocator change.

## Checks

- The six boundary cases covered 2 MiB minus one byte, exactly 2 MiB and 2 MiB plus one byte, both normally and under forced refusal. Below the boundary the pool made no large-page call. At and above it the test recorded 2 MiB and 4 MiB requests. Forced failures reported injected error 1455. The tests wrote and read every byte, checked live and backed bytes, block and refusal counts, and released the allocations.
- The original executable and diagnostic produced the same 2,194 bytes on ecc83-pp, with 35 searches and 51,968 expansions. The first test used different session filenames and changed the header. The corrected test used the same filename in separate directories.
- The accepted video guard observed the child in 1,130 samples, found zero foreign router PIDs and recorded a maximum gap of 0.4898 seconds. The Windows named mutex covered the build or reuse check, tests and routing in each attempt. One thread acquired and released the mutex in a finally block.
- The diagnostic used the protocol flags, 32 threads, the saved DSN and the original shader. The 245,191 session bytes matched the CPU reference directly. The router completed 37,011 searches and 715,031,871 expansions. It queued 17,863 async operations and reported zero conflicts and zero failures.
- The first three attempts stopped on foreign-router overlap. One video launch stopped on a monitor gap before any allocation trace. One full-size run completed. Its launcher expected zero exit status and rejected the project’s partial-board outcome. The launcher retained both outputs and the accepted guard record. It did not retain the numeric exit code. The independent audit checked the saved bytes, counters, trace and guard. The corrected launcher records the exit status and accepts the project's documented partial-board status.

## Files and reproduction

The diagnostic source, tests and runners are in this folder. `overlay.py` reads each original file directly and refuses an existing destination. `trace.inc` and `boundary.cpp` supply the Windows tracing and test. The source manifest is in `D:/hr-video-page-diag-20261128-d/src/source-sha256.json`. The build is in that attempt’s `build/Release` directory.

The completed warm-up, raw log, router report and guard record are in `D:/hr-video-page-diag-20261128-f`. `audit_result.json` contains the full trace, exact input and executable fingerprints, backing by array, boundary cases and the direct comparison.

To reproduce on this host, run `python -B run_final.py D:/<fresh-directory>` from a hidden console in this folder. To check the saved evidence without running the router, run `python -B audit_saved.py D:/hr-video-page-diag-20261128-f D:/<new-report>.json`. Both require a new destination. The accepted run used `run_validated.py`. The changes in `run_final.py` affect exit-status recording and validation only.
