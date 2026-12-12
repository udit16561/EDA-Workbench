"""DLLs the app needs are never taken from the current folder or PATH (docs/TEST_PLAN.md C7).

    python -I check_dll_search.py <EDAWorkbench.exe> <scratch folder>

Copies the app without one DLL. A working copy of it then lies in the current folder, and afterwards in
a folder of PATH: the app must refuse to start each time. The app imports all four; qwt.dll or the Qt
DLLs need the two Qt ones as well. The complete folder must start.
"""
import ctypes
import os
import shutil
import subprocess
import sys
from pathlib import Path

DLL_NOT_FOUND = 0xC0000135
exe, work = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
if work.exists():
    shutil.rmtree(work)
app, current = work / "app", work / "current"
app.mkdir(parents=True)
current.mkdir()
for f in [exe, *exe.parent.rglob("*.dll")]:
    target = app / f.relative_to(exe.parent)
    target.parent.mkdir(parents=True, exist_ok=True)
    os.link(f, target)

# Without this, Windows shows a message box about the missing DLL and waits; child processes inherit it.
ctypes.windll.kernel32.SetErrorMode(0x0001 | 0x0002)
windows = os.environ["SystemRoot"]


def run(cwd: Path, extra_path: str = "") -> int:
    env = {**os.environ, "QT_QPA_PLATFORM": "offscreen", "PATH": f"{windows}/System32;{windows}" + extra_path}
    report = work / "report.txt"
    report.unlink(missing_ok=True)
    p = subprocess.run([str(app / exe.name), "--workspace", str(work / "ws"), "--no-assistant", "--selfcheck", "--selfcheck-report", str(report)],
                       cwd=cwd, env=env, capture_output=True, timeout=120)
    return p.returncode & 0xFFFFFFFF


failures = []
for dll in ("qwt.dll", "duckdb.dll", "Qt6Svg.dll", "Qt6Core.dll"):
    shutil.move(app / dll, current / dll)
    for name, code in (("the current folder", run(current)), ("PATH", run(work, f";{current}"))):
        if code != DLL_NOT_FOUND:
            failures.append(f"{dll} was loaded from {name} (exit code {code:#x}, expected {DLL_NOT_FOUND:#x})")
    shutil.move(current / dll, app / dll)
if (code := run(current)) != 0:
    failures.append(f"the complete app folder does not start (exit code {code:#x})")
print("\n".join(failures) or "ok")
sys.exit(1 if failures else 0)
