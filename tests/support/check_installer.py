# v1.4a: the per-user setup (scripts/installer.nsi, built by scripts/make_installer.ps1) installs,
# upgrades and uninstalls a small stand-in for the app. It runs as the current user under a test
# product name, so a real installation on this PC is not touched; its registry key and Start menu
# shortcut are removed again.
#   python check_installer.py <make_installer.ps1> <scratch folder>
import ctypes
import os
import shutil
import subprocess
import sys
import threading
import time
import winreg
from ctypes import wintypes
from pathlib import Path

PID = os.getpid()
PRODUCT_ID = f"EDAWorkbench-test-{PID}"
NAME = f"EDA Workbench test {PID}"
KEY = rf"Software\Microsoft\Windows\CurrentVersion\Uninstall\{PRODUCT_ID}"
SHORTCUT = Path(os.environ["APPDATA"]) / "Microsoft/Windows/Start Menu/Programs" / f"{NAME}.lnk"


def check(ok, what):
    if not ok:
        raise SystemExit(f"FAILED: {what}")
    print(f"ok: {what}")


def registry():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, KEY) as k:
            return {n: v for n, v, _ in (winreg.EnumValue(k, i) for i in range(winreg.QueryInfoKey(k)[1]))}
    except FileNotFoundError:
        return None


def tree(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob("*") if p.is_file()}


def write(root, files):
    for rel, data in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)


def build(script, scratch, version, files):
    source = scratch / f"payload {version}"
    write(source, files)
    setup = scratch / f"setup {version}.exe"
    r = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script), "-Source", str(source),
                        "-Out", str(setup), "-Version", version, "-ProductId", PRODUCT_ID, "-Name", NAME],
                       capture_output=True, text=True, errors="replace", timeout=120)
    check(r.returncode == 0 and setup.is_file(), f"setup {version} is built {r.stdout[-2000:]}{r.stderr[-2000:]}")
    return setup


def install(setup, target):
    # NSIS wants /D= last and without quotes, also for a path with spaces
    return subprocess.run(f'"{setup}" /S /D={target}', timeout=120).returncode


def uninstall_waiting(target):  # _?= keeps it in this process, so the exit code is its own
    return subprocess.run(f'"{target / "Uninstall.exe"}" /S _?={target}', timeout=120).returncode


def uninstall_as_windows_does(target):
    subprocess.run(registry()["QuietUninstallString"], timeout=120, check=True)
    for _ in range(300):  # it copies itself to the temporary folder and returns at once
        if registry() is None and not (target / "Uninstall.exe").exists():
            time.sleep(0.5)
            return
        time.sleep(0.1)
    raise SystemExit(f"FAILED: the uninstaller did not finish; still there: {sorted(tree(target))}, listed: {registry() is not None}")


class Locked:
    """Holds a file as Windows holds a running program: others may read it, not write or delete it."""

    def __init__(self, path):
        self.path = path

    def __enter__(self):
        create = ctypes.windll.kernel32.CreateFileW
        create.restype = wintypes.HANDLE
        self.handle = create(str(self.path), 0x80000000, 1, None, 3, 0x80, None)
        assert self.handle != wintypes.HANDLE(-1).value

    def __exit__(self, *exc):
        ctypes.windll.kernel32.CloseHandle(wintypes.HANDLE(self.handle))


V1 = {"EDAWorkbench.exe": b"app 1", "old.dll": b"only in version 1", "licenses/a.txt": b"licence",
      "samples/Sample project.edaproj/recipe.json": b"{}", "licenses/static-libraries/café $x.txt": b"text"}
V2 = {"EDAWorkbench.exe": b"app 2", "new.dll": b"only in version 2", "licenses/a.txt": b"licence"}
# v1.5 L4: the one setup carries the AI pack
V3 = {"EDAWorkbench.exe": b"app 3", "licenses/a.txt": b"licence", "aipack/python/python.exe": b"python 3",
      "aipack/models/model.onnx": b"model"}


def run(script, scratch):
    one = build(script, scratch, "1.0-rc1", V1)
    two = build(script, scratch, "2.0", V2)
    three = build(script, scratch, "3.0", V3)

    # a folder with other files in it is refused and left alone
    foreign = scratch / "someone's documents"
    write(foreign, {"licenses/a.txt": b"mine"})
    check(install(one, foreign) == 2, "a folder with other files is refused (exit code 2)")
    check(tree(foreign) == {"licenses/a.txt": b"mine"} and registry() is None, "nothing was written")

    target = scratch / "Program Files of Jürgen" / "EDA Workbench"
    code = install(one, target)
    check(code == 0, f"silent install, into a path with spaces and an umlaut (exit code {code})")
    got = tree(target)
    check(all(got.get(k) == v for k, v in V1.items()), "every file is installed unchanged")
    check((target / "Uninstall.exe").is_file(), "the uninstaller is there")
    reg = registry()
    check(reg is not None and reg["DisplayName"] == NAME and reg["DisplayVersion"] == "1.0-rc1", "listed in Installed apps")
    check(reg["InstallLocation"] == str(target) and reg["NoModify"] == 1 and reg["EstimatedSize"] >= 1, "location and size are recorded")
    check(str(target / "Uninstall.exe") in reg["UninstallString"] and "/S" in reg["QuietUninstallString"], "uninstall commands")
    check(SHORTCUT.is_file(), "Start menu shortcut")

    check(install(one, scratch / "second place") == 4, "a second copy elsewhere is refused (exit code 4)")
    check(not (scratch / "second place" / "EDAWorkbench.exe").exists(), "no second copy")

    # what a user adds: own files, the AI pack, the self-check report
    own = {"my notes.txt": b"mine", "samples/Sample project.edaproj/results.json": b"my results"}
    pack = {"aipack/python/python.exe": b"python", "aipack/python/__pycache__/x.pyc": b"cache"}
    write(target, own | pack | {"eda-system-check.txt": b"report"})

    with Locked(target / "EDAWorkbench.exe"):
        before = tree(target)
        check(install(two, target) == 3, "an upgrade while the app runs is refused (exit code 3)")
        check(uninstall_waiting(target) == 3, "an uninstall while the app runs is refused (exit code 3)")
        check(tree(target) == before and registry()["DisplayVersion"] == "1.0-rc1", "nothing changed")

    check(install(two, target) == 0, "upgrade in place")
    got = tree(target)
    check(all(got.get(k) == v for k, v in V2.items()), "the new files are there")
    check("old.dll" not in got and "licenses/static-libraries/café $x.txt" not in got, "files of the old version are gone")
    check(all(got.get(k) == v for k, v in (own | pack).items()), "own files and the AI pack are kept")
    check(registry()["DisplayVersion"] == "2.0", "the new version is listed")

    uninstall_as_windows_does(target)
    check(tree(target) == own, f"uninstall leaves only the user's own files: {sorted(tree(target))}")
    check(not (target / "aipack").exists() and not (target / "licenses").exists(), "no empty program folders")
    check(registry() is None and not SHORTCUT.exists(), "registry entry and shortcut are removed")

    clean = scratch / "clean"
    check(install(two, clean) == 0, "install again")
    uninstall_as_windows_does(clean)
    for _ in range(50):
        if not clean.exists():
            break
        time.sleep(0.1)
    check(not clean.exists(), "without own files the folder is removed")

    # v1.5 L4: version 2 with a pack the user unzipped, then the setup with the pack inside: the old pack is
    # replaced (none of its files stays); the uninstall removes the new pack with the app
    packed = scratch / "packed"
    check(install(two, packed) == 0, "install version 2")
    write(packed, pack | own)
    check(install(three, packed) == 0, "upgrade to the setup with the AI pack")
    got = tree(packed)
    check(all(got.get(k) == v for k, v in V3.items()), "the new app and its pack are there")
    check("aipack/python/__pycache__/x.pyc" not in got, "no file of the separately unzipped pack stays")
    check(all(got.get(k) == v for k, v in own.items()), "own files are kept")
    write(packed, {"aipack/python/__pycache__/y.pyc": b"written by the pack's Python while it ran"})
    uninstall_as_windows_does(packed)
    check(tree(packed) == own and not (packed / "aipack").exists(), f"uninstall removes the pack with the app: {sorted(tree(packed))}")

    # v1.5 L9: a virus scanner holds the new program for a moment; that is not a running app
    held = scratch / "held"
    check(install(two, held) == 0, "install to be held")
    lock = Locked(held / "EDAWorkbench.exe")
    lock.__enter__()
    threading.Timer(2, lock.__exit__).start()
    check(uninstall_waiting(held) == 0, "an uninstall waits while a scanner holds the program for 2 seconds")
    check(not (held / "EDAWorkbench.exe").exists() and registry() is None, "and then removes it")


def main():
    script, scratch = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True)
    try:
        run(script, scratch)
    finally:  # only the test product's own entries
        try:
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, KEY)
        except FileNotFoundError:
            pass
        SHORTCUT.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
