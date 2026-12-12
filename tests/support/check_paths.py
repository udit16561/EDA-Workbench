"""The real app works when every folder of the user has an unusual name (docs/TEST_PLAN.md L3, L4).

    python -I check_paths.py <EDAWorkbench.exe> <scratch folder> [case]

For each case the profile, the temporary folder (which holds the project), the workspace and the data
file are below a folder with that name. The smoke test of the release then imports the file, opens every
chart, runs the checks, saves the project and writes the report. Afterwards --run replays a project with
the same name. "long" is longer than 260 characters: when long paths are off in Windows, opening the
database there and importing a file from there must say that the path is too long and what to do.
"""
import json
import os
import shutil
import subprocess
import sys
import winreg
from pathlib import Path

CASES = {
    "spaces": "Max Mustermann (Team 1) & Co",
    "german": "Jörg Größe",
    "hindi": "उदय डेटा",
    "chinese-emoji": "数据 分析 📊",
    "long": "long/" + "/".join(["a folder with a rather long name " + "x" * 30] * 4),
}
exe, work = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
wanted = sys.argv[3:] or list(CASES)
LONG = chr(92) * 2 + "?" + chr(92)  # Windows accepts longer paths with this prefix


def wipe(p: Path) -> None:
    if p.exists():
        shutil.rmtree(LONG + str(p))


def run(args, env, name):
    try:
        p = subprocess.run([str(exe), *map(str, args)], env=env, capture_output=True, timeout=240, cwd=work)
    except subprocess.TimeoutExpired:
        return f"{name}: still running after 240 s", None
    return None, p


def long_messages(env, ws, data) -> str | None:
    short = {**env, "TEMP": str(work), "TMP": str(work)}
    sample = samples / "sample_customers.csv"
    problem, p = run(["--workspace", ws, "--no-assistant", "--smoke", sample, "--smoke-report", work / "long-ws.json"], short, "long workspace")
    if problem or p.returncode != 1 or b"is too long for this PC" not in p.stderr:
        return problem or f"long workspace: {p.returncode & 0xFFFFFFFF:#x} {p.stderr[-300:]!r}"
    report = work / "long-data.json"
    report.unlink(missing_ok=True)
    problem, p = run(["--workspace", work / "short-ws", "--no-assistant", "--smoke", data, "--smoke-report", report], short, "long data file")
    text = report.read_text(encoding="utf-8") if report.exists() else ""
    if problem or p.returncode != 1 or "is too long for this PC" not in text or "timeout" in text:
        return problem or f"long data file: {p.returncode & 0xFFFFFFFF:#x} {text[-300:]}"
    return None


def check(name: str, folder: str) -> str | None:
    base = work / folder
    os.makedirs(LONG + str(base), exist_ok=True)
    dirs = {k: base / k for k in ("Local", "Roaming", "Temp", "ws", "data")}
    for d in dirs.values():
        os.makedirs(LONG + str(d), exist_ok=True)
    env = {**os.environ, "QT_QPA_PLATFORM": "offscreen", "USERPROFILE": str(base), "LOCALAPPDATA": str(dirs["Local"]),
           "APPDATA": str(dirs["Roaming"]), "TEMP": str(dirs["Temp"]), "TMP": str(dirs["Temp"])}
    stem = folder.split("/")[-1][:20]
    data = dirs["data"] / f"{stem} Kunden.csv"
    shutil.copy(samples / "sample_customers.csv", LONG + str(data))
    report = work / f"{name}.json"
    report.unlink(missing_ok=True)
    if name == "long" and not long_paths:
        return long_messages(env, dirs["ws"], data)
    problem, p = run(["--workspace", dirs["ws"], "--no-assistant", "--resource-profile", "low-spec", "--smoke", data, "--smoke-report", report], env, name)
    if problem:
        return problem
    if p.returncode == 0 and report.exists():
        r = json.loads(report.read_text(encoding="utf-8"))
        if not r["passed"] or r["rows"] != 2006:
            return f"{name}: {r}"
    else:
        why = report.read_text(encoding="utf-8")[-300:] if report.exists() else p.stderr.decode("utf-8", "replace")[-300:]
        return f"{name}: the smoke test ended with {p.returncode & 0xFFFFFFFF:#x}: {why}"
    project, out = base / f"{stem}.edaproj", base / f"{stem} out"
    for args in (["--make-sample-project", project, "--sample-csv", data],
                 ["--workspace", dirs["ws"], "--run", project, "--out", out]):
        problem, p = run(args, env, name)
        if problem or p.returncode:
            return problem or f"{name}: {args[0] if args[0] != '--workspace' else '--run'} ended with {p.returncode & 0xFFFFFFFF:#x}: {p.stderr.decode('utf-8', 'replace')[-300:]}"
    files = os.listdir(LONG + str(out))
    if "run.json" not in files or not any(f.endswith(".parquet") for f in files):
        return f"{name}: --run wrote {files}"
    return None


with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\FileSystem") as key:
    try:
        long_paths = bool(winreg.QueryValueEx(key, "LongPathsEnabled")[0])
    except FileNotFoundError:
        long_paths = False
wipe(work)
samples = work / "samples"
samples.mkdir(parents=True)
subprocess.run([str(exe), "--write-samples", str(samples)], check=True, timeout=120, env={**os.environ, "QT_QPA_PLATFORM": "offscreen"}, capture_output=True)
failures = [f for f in (check(n, CASES[n]) for n in wanted) if f]
print("\n".join(failures) or "ok: " + ", ".join(wanted))
if not failures:
    wipe(work)
sys.exit(1 if failures else 0)
