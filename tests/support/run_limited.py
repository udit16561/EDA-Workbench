"""Runs a program and everything it starts inside one Windows job with a memory limit (docs/TEST_PLAN.md T6).

    python -I run_limited.py --limit-gb 8 [--path <folder added to PATH>] -- <program> [arguments]

The limit counts committed memory of all processes together, so it is stricter than the same amount of RAM
(Windows can also use a page file). It does not simulate the memory that Windows itself and other programs
need. A refused request counts in Windows' peak, so after one the peak can be too high. Prints the peak and returns the program's exit code; 98 = the limit could not be set.
"""
import argparse
import ctypes
import os
import subprocess
import sys
from ctypes import wintypes

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.CreateJobObjectW.restype = wintypes.HANDLE
k32.GetCurrentProcess.restype = wintypes.HANDLE
for fn, args in (("SetInformationJobObject", [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]),
                 ("QueryInformationJobObject", [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p]),
                 ("AssignProcessToJobObject", [wintypes.HANDLE, wintypes.HANDLE])):
    getattr(k32, fn).argtypes = args


class Basic(ctypes.Structure):
    _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64), ("LimitFlags", wintypes.DWORD),
                ("MinimumWorkingSetSize", ctypes.c_size_t), ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD),
                ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD), ("SchedulingClass", wintypes.DWORD)]


class Extended(ctypes.Structure):
    _fields_ = [("Basic", Basic), ("IoInfo", ctypes.c_uint64 * 6), ("ProcessMemoryLimit", ctypes.c_size_t), ("JobMemoryLimit", ctypes.c_size_t),
                ("PeakProcessMemoryUsed", ctypes.c_size_t), ("PeakJobMemoryUsed", ctypes.c_size_t)]


EXTENDED_LIMITS, JOB_MEMORY = 9, 0x200
ap = argparse.ArgumentParser()
ap.add_argument("--limit-gb", type=float, required=True)
ap.add_argument("--path", default="")
ap.add_argument("command", nargs=argparse.REMAINDER)
a = ap.parse_args()
command = a.command[1:] if a.command[:1] == ["--"] else a.command
job = k32.CreateJobObjectW(None, None)
info = Extended()
info.Basic.LimitFlags = JOB_MEMORY
info.JobMemoryLimit = int(a.limit_gb * (1 << 30))
# This process joins the job first, so every process it starts is in it from the beginning.
if not job or not k32.SetInformationJobObject(job, EXTENDED_LIMITS, ctypes.byref(info), ctypes.sizeof(info)) or \
        not k32.AssignProcessToJobObject(job, k32.GetCurrentProcess()):
    print(f"[limit] cannot limit the memory (Windows error {ctypes.get_last_error()})")
    sys.exit(98)
env = {**os.environ, "PATH": (a.path + os.pathsep if a.path else "") + os.environ["PATH"]}
code = subprocess.run(command, env=env).returncode
if not k32.QueryInformationJobObject(job, EXTENDED_LIMITS, ctypes.byref(info), ctypes.sizeof(info), None):
    print("[limit] cannot read the peak")
    sys.exit(98)
print(f"[limit] limit {a.limit_gb:g} GB for all processes together, peak {info.PeakJobMemoryUsed / (1 << 30):.2f} GB, "
      f"largest process {info.PeakProcessMemoryUsed / (1 << 30):.2f} GB, exit code {code}", flush=True)
sys.exit(code)
