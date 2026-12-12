"""Records the peak working set of each pytest process (Windows) so memory use
of the worker environment is visible in every verification run."""
from __future__ import annotations

import ctypes
import sys


def _peak_working_set_mib() -> float:
    if sys.platform != "win32":
        return 0.0

    class PMC(ctypes.Structure):
        _fields_ = [("cb", ctypes.c_ulong), ("PageFaultCount", ctypes.c_ulong),
                    ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
                    ("QuotaPeakPagedPoolUsage", ctypes.c_size_t), ("QuotaPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t), ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                    ("PagefileUsage", ctypes.c_size_t), ("PeakPagefileUsage", ctypes.c_size_t)]

    pmc = PMC()
    pmc.cb = ctypes.sizeof(PMC)
    k32 = ctypes.WinDLL("kernel32")
    psapi = ctypes.WinDLL("psapi")
    psapi.GetProcessMemoryInfo.argtypes = [ctypes.c_void_p, ctypes.POINTER(PMC), ctypes.c_ulong]
    k32.GetCurrentProcess.restype = ctypes.c_void_p
    if not psapi.GetProcessMemoryInfo(k32.GetCurrentProcess(), ctypes.byref(pmc), pmc.cb):
        return 0.0
    return pmc.PeakWorkingSetSize / 1048576.0


def pytest_terminal_summary(terminalreporter):
    terminalreporter.write_line(f"[memory] peak working set of this pytest process: {_peak_working_set_mib():.1f} MiB")
