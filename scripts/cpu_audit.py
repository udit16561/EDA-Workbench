"""Counts AVX, AVX2 and AVX-512 code per function in x64 binaries or static libraries (docs/CPU_PORTABILITY.md).

    python -I scripts/cpu_audit.py --dumpbin <dumpbin.exe> [--json out.json] <file or folder>...

dumpbin disassembles; a function is an unwind entry (.pdata) of a DLL or EXE, or an object file of a
static library, or a symbol of the linker map (--map). Data inside code can decode as a random
instruction, so a function counts only with at least 3 VEX or EVEX instructions, and with a map the
switch tables are left out. With names (a library
or a map), functions that read one of MSVC's CPU flags are reported separately. The tool sees that the
flag is read, not that every path tests it; for other DLLs it only lists the code.
"""
import argparse
import bisect
import json
import re
import struct
import subprocess
import sys
from pathlib import Path

MIN_HITS = 3
LINE = re.compile(r"^\s+([0-9A-F]{8,16}):\s+((?:[0-9A-F]{2} )+)\s*(\S+)?\s*(.*)$")
MAP_LINE = re.compile(r"^ [0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s+(?:f )?(?:i )?\s*(\S+)$")
# MSVC's own CPU flags. Code that the compiler vectorises for AVX2 or AVX-512 without /arch, and the inline
# wmemcmp and wmemchr, read one of them first. A function that reads one counts as checked.
CHECKED = ("_Avx2WmemEnabled", "__isa_available", "__isa_enabled")
# MSVC's standard library keeps its vector helpers in this object; the functions that call them check first.
DISPATCHED = re.compile(r"^msvcprt:vector_algorithms\.obj$", re.I)
FLAGS = re.compile(r"[/-]arch:\S+|[/-]march=\S+|[/-]mtune=native|-mavx\S*|-mfma")


def functions(path):
    """Sorted (start, end) addresses of the unwind entries, with the image base added."""
    data = path.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[:2] != b"MZ" or data[pe:pe + 4] != b"PE\0\0":
        raise ValueError(f"{path} is not a PE file")
    machine, nsec = struct.unpack_from("<HH", data, pe + 4)
    if machine != 0x8664:
        return None
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    base = struct.unpack_from("<Q", data, opt + 24)[0]
    rva, size = struct.unpack_from("<II", data, opt + 112 + 3 * 8)  # exception directory
    for i in range(nsec):
        vsize, vaddr, rsize, raw = struct.unpack_from("<IIII", data, opt + opt_size + 40 * i + 8)
        if vaddr <= rva < vaddr + max(vsize, rsize):
            at = raw + rva - vaddr
            return sorted((base + a, base + b) for a, b, _ in struct.iter_unpack("<III", data[at:at + size // 12 * 12]) if a)
    return []


def read_map(path):
    """Sorted [(address, symbol, object)] of the linker map."""
    out = []
    for line in path.read_text(encoding="latin-1").splitlines():
        m = MAP_LINE.match(line)
        if m:
            out.append((int(m.group(2), 16), m.group(1), m.group(3)))
    if not out:
        raise RuntimeError(f"no symbols in {path}")
    return sorted(out)


def jump_tables(path, symbols):
    """Address ranges of switch tables: at a compiler label ($LN...), at least 3 four-byte addresses in a
    row that all point into the function around the label. Such data can look like AVX code. The function
    is everything from its own symbol to the next one: the compiler can split it into several unwind
    entries, with the table in one and the code in another."""
    data = path.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec, opt_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    base = struct.unpack_from("<Q", data, pe + 24 + 24)[0]
    sections = [struct.unpack_from("<IIII", data, pe + 24 + opt_size + 40 * i + 8) for i in range(nsec)]
    names = [a for a, name, _ in symbols if not name.startswith("$LN")]
    out = []
    for at, name, _ in symbols:
        i = bisect.bisect_right(names, at)
        if not name.startswith("$LN") or i == 0 or i == len(names):
            continue
        low, high = names[i - 1] - base, names[i] - base
        for _, vaddr, rsize, raw in sections:
            if vaddr <= at - base < vaddr + rsize:
                pos, n = raw + at - base - vaddr, 0
                while pos + 4 * n + 4 <= raw + rsize and low <= struct.unpack_from("<I", data, pos + 4 * n)[0] < high:
                    n += 1
                if n >= 3:
                    out.append((at, at + 4 * n))
    return sorted(out)


def kind(code, mnemonic, operands):
    """'avx', 'avx2' or 'avx512' for a VEX or EVEX instruction, else ''."""
    if not mnemonic or not mnemonic.startswith("v") or mnemonic in ("verr", "verw") or mnemonic.startswith("vm"):
        if not (mnemonic and mnemonic.startswith(("vmov", "vmul", "vmax", "vmin", "vmask"))):
            return ""
    first = next((b for b in code if b not in (0x66, 0xF2, 0xF3)), 0)
    if first == 0x62:
        return "avx512"
    if first not in (0xC4, 0xC5):
        return ""
    # integer operations on 256-bit registers, broadcasts from registers, gathers and FMA need AVX2 or FMA3
    if mnemonic.startswith(("vfm", "vfnm", "vpgather", "vgather", "vpbroadcast", "vperm", "vinserti", "vextracti", "vpsllv", "vpsrlv", "vpsrav",
                            "vpblendd", "vpmaskmov")) and not mnemonic.startswith("vperm2f") and not mnemonic.startswith("vpermil"):
        return "avx2"
    return "avx2" if mnemonic.startswith("vp") and "ymm" in operands and not mnemonic.startswith(("vptest", "vpermil")) else "avx"


def audit(path, dumpbin, symbols=None):
    library = path.suffix.lower() in (".lib", ".obj")
    funcs = None if library else functions(path)
    if funcs is None and not library:
        return {"file": path.name, "skipped": "not x64"}
    starts = [a for a, _ in funcs] if funcs else []
    tables = jump_tables(path, symbols) if symbols else []
    table_starts = [a for a, _ in tables]
    markers = CHECKED if library else tuple(f"[{a:016X}h]" for a, name, _ in symbols or () if name in CHECKED)
    if symbols and not markers:
        raise RuntimeError("the map has none of the CPU flags")
    hits = {}
    checked = set()
    instructions = 0
    unit = path.name
    addresses = [s[0] for s in symbols or ()]
    cmd = [dumpbin, "/nologo", "/disasm", str(path)]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="latin-1") as p:
        for line in p.stdout:
            if library and line[:1] not in (" ", "\n") and line.rstrip().endswith(":"):
                unit = line.strip()[:-1]  # the function symbol
                continue
            m = LINE.match(line)
            if not m or not m.group(3):
                continue
            instructions += 1
            if tables:
                i = bisect.bisect_right(table_starts, int(m.group(1), 16)) - 1
                if i >= 0 and int(m.group(1), 16) < tables[i][1]:
                    continue
            k = kind(bytes.fromhex(m.group(2)), m.group(3), m.group(4))
            marked = any(c in m.group(4) for c in markers)
            if not k and not marked:
                continue
            if library:
                key = unit
            elif symbols:  # by symbol: an optimised function can have several unwind entries
                key = symbols[max(0, bisect.bisect_right(addresses, int(m.group(1), 16)) - 1)][1:]
            else:
                at = int(m.group(1), 16)
                i = bisect.bisect_right(starts, at) - 1
                key = hex(funcs[i][0]) if i >= 0 and at < funcs[i][1] else f"leaf@{at >> 8:x}"
            if marked:
                checked.add(key)
            if not k:
                continue
            hits.setdefault(key, {"avx": 0, "avx2": 0, "avx512": 0})[k] += 1
    if not library and not funcs and not p.returncode and not instructions:
        return {"file": path.name, "skipped": "no code"}
    if p.returncode or not instructions:
        raise RuntimeError(f"dumpbin could not disassemble {path} (exit code {p.returncode}, {instructions} instructions)")
    found = {k: v for k, v in hits.items() if sum(v.values()) >= MIN_HITS}
    safe = {k for k in found if k in checked or (symbols and DISPATCHED.search(k[1]))}
    real = {k: v for k, v in found.items() if k not in safe}
    out = {"file": path.name, "instructions": instructions, "functions": len(starts)}
    for k in ("avx", "avx2", "avx512"):
        out[k + "_functions"] = sum(1 for v in real.values() if v[k])
    out["vector_functions"] = len(real)
    def text(k):
        return f"{k[0]} ({k[1]})" if symbols else k
    out["names"] = sorted(map(text, real))
    out["checked"] = sorted(map(text, safe))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dumpbin", required=True)
    ap.add_argument("--json")
    ap.add_argument("--map", type=Path, help="linker map of the .exe")
    ap.add_argument("--flags", type=Path, help="compile_commands.json: fail on compiler flags for a newer CPU")
    ap.add_argument("--forbid", action="store_true", help="exit with 1 if any file has such a function")
    ap.add_argument("paths", nargs="+", type=Path)
    a = ap.parse_args()
    files = []
    for p in a.paths:
        if not p.exists():
            sys.exit(f"not found: {p}")
        files += sorted(f for f in p.rglob("*") if f.suffix.lower() in (".dll", ".exe", ".pyd")) if p.is_dir() else [p]
    if not files:
        sys.exit("no binary to check")
    if a.flags:
        commands = [c["command"] for c in json.loads(a.flags.read_text(encoding="utf-8"))]
        found = sorted({m for c in commands for m in FLAGS.findall(c)})
        print(f"[cpu] {len(commands)} compile commands, flags for a newer CPU: {', '.join(found) or 'none'}")
        if found or not commands:
            sys.exit(1)
    symbols = read_map(a.map) if a.map else None
    results = []
    for f in files:
        r = audit(f, a.dumpbin, symbols if f.suffix.lower() == ".exe" else None)
        results.append(r)
        print("[cpu] " + r["file"] + ": " + (r.get("skipped") or
              f"{r['vector_functions']} functions with AVX code (AVX2: {r['avx2_functions']}, AVX-512: {r['avx512_functions']})"
              + (f", and {len(r['checked'])} behind a CPU check" if r["checked"] else "")), flush=True)
        if a.forbid and r.get("vector_functions"):
            print("      " + ", ".join(r["names"][:8]))
    if a.json:
        Path(a.json).write_text(json.dumps(results, indent=1), encoding="utf-8")
    sys.exit(1 if a.forbid and any(r.get("vector_functions") for r in results) else 0)


if __name__ == "__main__":
    main()
