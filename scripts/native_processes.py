"""Bounded diagnostic child supervision; this module never declares game success."""
from __future__ import annotations

import ctypes
import os
from pathlib import Path
import runpy
import signal
import subprocess
import sys
import time


class _WindowsJob:
    def __init__(self):
        from ctypes import wintypes as W

        class Basic(ctypes.Structure):
            _fields_ = [("process_time", ctypes.c_int64), ("job_time", ctypes.c_int64),
                        ("flags", W.DWORD), ("min_working_set", ctypes.c_size_t),
                        ("max_working_set", ctypes.c_size_t), ("active_processes", W.DWORD),
                        ("affinity", ctypes.c_size_t), ("priority", W.DWORD), ("scheduling", W.DWORD)]

        class Limits(ctypes.Structure):
            _fields_ = [("basic", Basic), ("io", ctypes.c_uint64 * 6),
                        ("process_memory", ctypes.c_size_t), ("job_memory", ctypes.c_size_t),
                        ("peak_process_memory", ctypes.c_size_t), ("peak_job_memory", ctypes.c_size_t)]

        self.api = ctypes.WinDLL("kernel32", use_last_error=True)
        self.api.CreateJobObjectW.argtypes = [ctypes.c_void_p, W.LPCWSTR]
        self.api.CreateJobObjectW.restype = W.HANDLE
        self.api.SetInformationJobObject.argtypes = [W.HANDLE, ctypes.c_int, ctypes.c_void_p, W.DWORD]
        self.api.AssignProcessToJobObject.argtypes = [W.HANDLE, W.HANDLE]
        self.api.TerminateJobObject.argtypes = [W.HANDLE, W.UINT]
        self.api.CloseHandle.argtypes = [W.HANDLE]
        self.handle = self.api.CreateJobObjectW(None, None)
        if not self.handle:
            raise ctypes.WinError(ctypes.get_last_error())
        limits = Limits()
        limits.basic.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not self.api.SetInformationJobObject(self.handle, 9, ctypes.byref(limits), ctypes.sizeof(limits)):
            error = ctypes.WinError(ctypes.get_last_error())
            self.api.CloseHandle(self.handle)
            raise error

    def add(self, child):
        if not self.api.AssignProcessToJobObject(self.handle, int(child._handle)):
            raise ctypes.WinError(ctypes.get_last_error())

    def stop(self):
        if not self.api.TerminateJobObject(self.handle, 143):
            raise ctypes.WinError(ctypes.get_last_error())

    def close(self):
        self.api.CloseHandle(self.handle)


class NativeProcesses:
    """Python workers keep their PID and cannot spawn before tree ownership is established."""

    def __init__(self, cwd: Path, environment=None):
        self.cwd = Path(cwd)
        self.environment = os.environ.copy() if environment is None else dict(environment)
        self.children = {}
        self.required = set()
        self.streams = []
        self.job = _WindowsJob() if os.name == "nt" else None
        self.closed = False

    def start(self, name, script, arguments=(), *, log, required=True):
        if self.closed or name in self.children:
            raise ValueError("Closed process owner or duplicate child name")
        script = Path(script).resolve()
        if not script.is_file():
            raise FileNotFoundError(script)
        stream = Path(log).open("xb")
        self.streams.append(stream)
        command = [sys.executable, "-u", str(Path(__file__).resolve()), "--worker", str(script), *map(str, arguments)]
        child = subprocess.Popen(command, cwd=self.cwd, env=self.environment, stdin=subprocess.PIPE,
                                 stdout=stream, stderr=subprocess.STDOUT,
                                 creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
                                 start_new_session=os.name != "nt")
        self.children[name] = child
        if required:
            self.required.add(name)
        try:
            if self.job:
                self.job.add(child)
            child.stdin.write(b"START\n")
            child.stdin.flush()
        except BaseException:
            child.terminate()
            child.wait(timeout=10)
            raise
        finally:
            child.stdin.close()
        return child

    def outcomes(self):
        return {name: child.poll() for name, child in self.children.items()}

    def wait_for(self, primary, *, timeout, cancel_file=None):
        if primary not in self.children or timeout <= 0:
            raise ValueError("Missing primary child or nonpositive deadline")
        deadline = time.monotonic() + timeout
        while True:
            if cancel_file is not None and Path(cancel_file).exists():
                return {"kind": "user_cancelled"}
            codes = self.outcomes()
            if codes[primary] not in (None, 0):
                return {"kind": "native_exit", "native_exit_code": codes[primary]}
            for name in self.children:
                if name in self.required and codes[name] not in (None, 0):
                    return {"kind": "experiment_invalid", "failed_child": name, "exit_code": codes[name]}
            if codes[primary] == 0:
                return {"kind": "native_exit", "native_exit_code": 0}
            if time.monotonic() >= deadline:
                return {"kind": "supervisor_deadline"}
            time.sleep(0.025)

    def close(self):
        if self.closed:
            return
        self.closed = True
        try:
            if self.job:
                self.job.stop()
            else:
                for child in self.children.values():
                    try:
                        os.killpg(child.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
            for child in self.children.values():
                child.wait(timeout=10)
        finally:
            if self.job:
                self.job.close()
            for stream in self.streams:
                stream.close()

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.close()


def _worker():
    # A closed parent's pipe is NOT authorization to run the payload.
    if sys.stdin.buffer.readline() != b"START\n":
        raise SystemExit(2)
    script = Path(sys.argv[2]).resolve()
    sys.argv = [str(script), *sys.argv[3:]]
    sys.path.insert(0, str(script.parent))
    runpy.run_path(str(script), run_name="__main__")


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] != "--worker":
        raise SystemExit("Internal worker entry requires --worker SCRIPT")
    _worker()
