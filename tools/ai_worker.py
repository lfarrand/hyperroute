# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Optional resident worker. Use the same supervisor and wire checks as the C++ host."""
import ctypes as c
from enum import Enum
import hashlib
from pathlib import Path
from typing import NamedTuple


class Artifact(NamedTuple):
    path: Path
    sha256: str


class Project(NamedTuple):
    directory: Path
    project: str
    revision: str
    consent: bool = False


class Grant(Enum):
    SELECTION = b"S"
    SELECTION_EXAMPLE = b"E"
    DIVIDER = b"D"
    DIVIDER_EXAMPLE = b"X"


def _text(value):
    data = str(value).encode("utf-8")
    if b"\0" in data:
        raise ValueError("Invalid worker argument")
    return data


def _scope(project):
    return (*map(_text, project[:3]), project.consent is True)


def _timeout(milliseconds):
    return milliseconds if type(milliseconds) is int and 0 < milliseconds <= 5000 else 0


def _binding(approved):
    # The host supplies its own installed binding and pin, independent of any project.
    path = approved.path
    if (not path.is_absolute() or str(path).replace("\\", "/").startswith("//")
            or path.is_symlink() or not path.is_file() or path.stat().st_size > 64 * 1024**2
            or hashlib.sha256(path.read_bytes()).hexdigest() != approved.sha256):
        raise ValueError("Unapproved worker binding")
    lib = c.CDLL(str(path))
    ptr, text = c.c_void_p, c.c_char_p
    scope = [ptr, text, text, text, c.c_bool]
    for function, arguments, result in (
            (lib.kr_ai_create, [], ptr),
            (lib.kr_ai_destroy, [ptr], None),
            (lib.kr_ai_close, [ptr], None),
            (lib.kr_ai_pid, [ptr], c.c_uint64),
            (lib.kr_ai_open, scope + [text] * 6 + [c.c_int], c.c_bool),
            (lib.kr_ai_predict, scope + [c.c_char, c.c_int, text], c.c_bool)):
        function.argtypes = arguments
        function.restype = result
    return lib


class Client:
    """Call close on change of project, revision or consent. It can interrupt predict."""

    def __init__(self, binding):
        self._lib = _binding(binding)
        self._handle = self._lib.kr_ai_create()
        if not self._handle:
            raise MemoryError("Cannot allocate worker client")

    def __del__(self):
        if getattr(self, "_handle", None):
            self._lib.kr_ai_destroy(self._handle)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    @property
    def pid(self):
        return self._lib.kr_ai_pid(self._handle)

    def close(self):
        self._lib.kr_ai_close(self._handle)

    def open(self, project, binary, model, tokenizer, timeout_ms=5000):
        """Replace the previous session even if the new approvals fail."""
        try:
            files = [_text(value) for f in (binary, model, tokenizer) for value in (f.path, f.sha256)]
            return self._lib.kr_ai_open(self._handle, *_scope(project), *files, _timeout(timeout_ms))
        except ValueError:
            self.close()
            return False

    def predict(self, project, grant, timeout_ms=5000):
        """Return one checked control sentence, or None if the worker is unavailable."""
        result = c.create_string_buffer(64)
        try:
            if isinstance(grant, Grant) and self._lib.kr_ai_predict(
                    self._handle, *_scope(project), grant.value, _timeout(timeout_ms), result):
                return result.value.decode("ascii")
        except ValueError:
            return None
        return None
