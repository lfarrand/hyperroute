# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""One private HyperRoute child. One synchronous owner, plus concurrent cancel."""
import atexit
from contextlib import ExitStack
import ctypes
import json
import os
import queue
import signal
import struct
import subprocess
import threading
import time


_LIMIT = 1 << 20
_CAPS = ["ping", "run_job", "cancel", "shutdown", "open_document", "close_document", "route_document", "activity"]
_RULES = dict(min_clearance_um=0, edge_clearance_um=500, hole_clearance_um=250, hole_to_hole_um=250)


class WorkerError(RuntimeError):
    """The transport failed. Check artifacts before you submit another job."""


def _frame(message):
    data = json.dumps(message, ensure_ascii=False, allow_nan=False, separators=(",", ":")).encode("utf-8")
    if len(data) > _LIMIT:
        raise ValueError("Worker frame exceeds 1 MiB")
    return struct.pack("<I", len(data)) + data


def _write(fd, data):
    pending = memoryview(data)
    while pending:
        size = os.write(fd, pending)
        if not size:
            raise WorkerError("Worker pipe write made no progress")
        pending = pending[size:]


def _read(fd, size):
    data = bytearray()
    while len(data) < size:
        fragment = os.read(fd, size - len(data))
        if not fragment:
            raise WorkerError("Worker event pipe closed")
        data.extend(fragment)
    return data


def _receive(fd):
    size, = struct.unpack("<I", _read(fd, 4))
    if not 0 < size <= _LIMIT:
        raise WorkerError("Invalid worker frame length")
    message = json.loads(_read(fd, size).decode("utf-8"))
    if not isinstance(message, dict) or message.get("v") != 1:
        raise WorkerError("Invalid worker envelope")
    return message


def _drain(stream, tail):
    while chunk := stream.read(16384):
        tail.extend(chunk)
        del tail[:-65536]


def _events(fd, inbox, stop):
    # Bound read-ahead. The server coalesces progress while this queue is full.
    while not stop.is_set():
        try:
            event = _receive(fd)
        except (ValueError, WorkerError, OSError) as exc:
            event = exc
        while not stop.is_set():
            try:
                inbox.put(event, timeout=0.1)
                break
            except queue.Full:
                continue
        if isinstance(event, Exception):
            return


class _JobLimits(ctypes.Structure):
    # JOBOBJECT_EXTENDED_LIMIT_INFORMATION. Use pointer-size alignment for SIZE_T.
    _fields_ = [("times", ctypes.c_int64 * 2), ("flags", ctypes.c_uint32),
                ("working_set", ctypes.c_size_t * 2), ("processes", ctypes.c_uint32),
                ("affinity", ctypes.c_size_t), ("priority", ctypes.c_uint32 * 2),
                ("io", ctypes.c_uint64 * 6), ("memory", ctypes.c_size_t * 4)]


def _assign_job(proc, resources):
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateJobObjectW.restype = ctypes.c_void_p
    job = ctypes.c_void_p(kernel.CreateJobObjectW(None, None))
    if not job:
        raise ctypes.WinError(ctypes.get_last_error())
    resources.callback(kernel.CloseHandle, job)
    limits = _JobLimits()
    limits.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not kernel.SetInformationJobObject(job, 9, ctypes.byref(limits), ctypes.sizeof(limits)):
        raise ctypes.WinError(ctypes.get_last_error())
    if not kernel.AssignProcessToJobObject(job, ctypes.c_void_p(int(proc._handle))):
        raise ctypes.WinError(ctypes.get_last_error())


def _spawn(binary, child_fds):
    if os.name == "nt":
        import msvcrt
        ends = [msvcrt.get_osfhandle(fd) for fd in child_fds]
        for handle in ends:
            os.set_handle_inheritable(handle, True)
        options = dict(startupinfo=subprocess.STARTUPINFO(lpAttributeList={"handle_list": ends}),
                       creationflags=subprocess.CREATE_NO_WINDOW)
    else:
        ends = child_fds
        options = dict(pass_fds=child_fds, start_new_session=True)
    return subprocess.Popen([binary, "worker", "--protocol", "1", "--req-fd", str(ends[0]),
                             "--evt-fd", str(ends[1]), "--ctl-fd", str(ends[2])],
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            bufsize=0, close_fds=True, **options)


class WorkerClient:
    def __init__(self, executable):
        self.executable = os.fspath(executable)
        self._proc = None
        self._control = threading.Lock()
        self._active = None
        self.stdout_tail = bytearray()
        self.stderr_tail = bytearray()

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *exc):
        self.shutdown()

    @property
    def pid(self):
        return self._proc.pid if self._proc else None

    def is_alive(self):
        return self._proc is not None and self._proc.poll() is None

    def start(self):
        if self.is_alive():
            return
        self._close()
        version = subprocess.check_output([self.executable, "--version"], timeout=5,
                                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        banner = version.decode("utf-8").partition("\n")[0].split()
        if len(banner) != 2 or banner[0] != "hyperroute":
            raise WorkerError("Expected hyperroute --version")
        hello = dict(v=1, type="hello", engine_version=banner[1], max_frame_bytes=_LIMIT, capabilities=_CAPS)
        self._resources = ExitStack()
        self._stop = threading.Event()
        self._inbox = queue.Queue(maxsize=2)
        self._last = 0
        self.stdout_tail.clear()
        self.stderr_tail.clear()
        try:
            with ExitStack() as child:
                def pipe(reader, writer):
                    r, w = os.pipe()
                    reader.callback(os.close, r)
                    writer.callback(os.close, w)
                    return r, w

                req, self._requests = pipe(child, self._resources)
                events, evt = pipe(self._resources, child)
                ctl, self._controls = pipe(child, self._resources)
                self._proc = _spawn(self.executable, (req, evt, ctl))
            # The worker waits for hello before it can accept any work.
            if os.name == "nt":
                _assign_job(self._proc, self._resources)
            for target, args in [(_drain, (self._proc.stdout, self.stdout_tail)),
                                 (_drain, (self._proc.stderr, self.stderr_tail)),
                                 (_events, (events, self._inbox, self._stop))]:
                thread = threading.Thread(target=target, args=args, daemon=True)
                thread.start()
                self._resources.callback(thread.join)
            _write(self._requests, _frame(hello))
            if self._next(5) != dict(hello, type="ready"):
                raise WorkerError("Unexpected worker handshake")
            atexit.register(self._close)
        except BaseException:
            self._close()
            raise

    def _next(self, timeout, tick=None):
        deadline = time.monotonic() + timeout
        while True:
            try:
                event = self._inbox.get(timeout=timeout if tick is None else 0.05)
            except queue.Empty:
                if time.monotonic() >= deadline:
                    raise WorkerError("Worker response timed out") from None
                tick()
                continue
            if isinstance(event, Exception):
                raise WorkerError(str(event)) from event
            return event

    def _close(self):
        atexit.unregister(self._close)
        if self._proc is None:
            if hasattr(self, "_resources"):
                self._resources.close()
            return
        self._stop.set()
        with self._control:
            self._active = None
        proc, self._proc = self._proc, None
        try:
            if proc.poll() is None:
                if os.name == "nt":
                    proc.kill()
                else:
                    try:
                        os.killpg(proc.pid, signal.SIGKILL)
                    except (ProcessLookupError, PermissionError):
                        # Darwin can return EPERM when the last member exits
                        # between poll and killpg. Verify that exit and reap it.
                        proc.wait(timeout=2)
            proc.wait()
        finally:
            self._resources.close()
            proc.stdout.close()
            proc.stderr.close()

    def _call(self, method, progress=None, tick=None, **fields):
        if self._proc is None:
            raise WorkerError("Worker is not running")
        request = self._last + 1
        data = _frame(dict(v=1, type="request", id=request, method=method, **fields))
        self._last = request
        try:
            with self._control:
                if method in ("run_job", "route_document", "open_document"):
                    self._active = request
            _write(self._requests, data)
            sequence = 0
            while True:
                event = self._next(5 if method == "shutdown" else 15, tick)
                if event.get("id") != request:
                    raise WorkerError("Unexpected worker reply ID")
                if event.get("type") == "result":
                    result = event.get("result")
                    if not isinstance(result, dict) or type(result.get("exit_code")) is not int:
                        raise WorkerError("Invalid worker result")
                    if method in ("open_document", "close_document", "route_document"):
                        if not isinstance(result.get("document_id"), str) or type(result.get("revision")) is not int:
                            raise WorkerError("Invalid document result")
                    elif result.get("schema") != "kr.job-result.v1" or result.get("v") != 1:
                        raise WorkerError("Invalid job result")
                    if "document_id" in fields and any(result.get(k) != fields[k] for k in ("document_id", "revision")):
                        raise WorkerError("Unexpected document result")
                    return result
                sequence += 1
                if (event.get("type") != "event" or event.get("sequence") != sequence
                        or event.get("event") not in ("progress", "heartbeat")):
                    raise WorkerError("Unexpected worker event")
                if method == "route_document" and event["event"] == "progress":
                    regions = event.get("regions", [])
                    if (event.get("revision") != fields["revision"] or not isinstance(regions, list)
                            or len(regions) > 32):
                        raise WorkerError("Invalid document progress")
                if progress:
                    progress(event)
        except (OSError, WorkerError) as exc:
            self._close()
            raise WorkerError(f"{exc}\n{self.stderr_tail.decode('utf-8', 'replace')}") from exc
        except BaseException:
            self._close()
            raise
        finally:
            with self._control:
                self._active = None

    def ping(self):
        return self._call("ping")

    def open_document(self, path, rules=None):
        return self._call("open_document", path=os.fsdecode(path), rules={**_RULES, **(rules or {})})

    def route_document(self, document, session, report, *, only_nets=(), threads=1, max_expansions=0, progress=None):
        return self._call("route_document", progress, document_id=document["document_id"],
                          revision=document["revision"], session=os.fsdecode(session), report=os.fsdecode(report),
                          only_nets=list(only_nets), threads=threads, max_expansions=max_expansions)

    def close_document(self, document):
        return self._call("close_document", document_id=document["document_id"], revision=document["revision"])

    def run_job(self, args, *, progress=None, tick=None, **options):
        job = dict(schema="kr.job.v1", v=1, args=[os.fsdecode(a) for a in args], **options)
        return self._call("run_job", progress, tick, job=job)

    def cancel(self, request=None):
        with self._control:
            if self._active is not None and request in (None, self._active):
                _write(self._controls, _frame(dict(v=1, type="cancel", id=self._active)))
                self._active = None

    def shutdown(self):
        try:
            if self.is_alive():
                self._call("shutdown")
                self._proc.wait(timeout=5)
        finally:
            self._close()
