"""The real application writes a crash report (core/CrashHandler.h).

    python -I check_crash.py <EDAWorkbench.exe> <scratch folder>

--crash-test crashes after the window opens (offscreen here, so no message box waits for anyone).
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ACCESS_VIOLATION = 0xC0000005
exe, work = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
if work.exists():
    shutil.rmtree(work)
work.mkdir(parents=True)
p = subprocess.run([str(exe), "--workspace", str(work / "ws"), "--no-assistant", "--crash-test"],
                   env={**os.environ, "QT_QPA_PLATFORM": "offscreen"}, capture_output=True, timeout=120)
failures = []
if p.returncode & 0xFFFFFFFF != ACCESS_VIOLATION:
    failures.append(f"exit code {p.returncode & 0xFFFFFFFF:#x}, expected {ACCESS_VIOLATION:#x}")
logs = work / "ws" / "logs"
texts, dumps = list(logs.glob("crash-*.txt")), list(logs.glob("crash-*.dmp"))
if len(texts) != 1 or len(dumps) != 1:
    failures.append(f"expected one report in {logs}, found {texts + dumps}")
else:
    text = texts[0].read_text(encoding="utf-8")
    for part in ("version: ", "error: access violation", "at: EDAWorkbench.exe+0x", '"msg":"Starting"', "Crashing on purpose"):
        if part not in text:
            failures.append(f"the report lacks {part!r}")
    if dumps[0].read_bytes()[:4] != b"MDMP":
        failures.append("the .dmp file is not a minidump")
    profile = os.environ.get("USERPROFILE", "").lower()
    if profile and (profile in text.lower() or profile.replace("\\", "\\\\") in text.lower()):
        failures.append("the report names the user's folder")
print("\n".join(failures) or "ok")
sys.exit(1 if failures else 0)
