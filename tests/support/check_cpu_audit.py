"""The CPU audit (scripts/cpu_audit.py) must still find unchecked AVX2 code (docs/CPU_PORTABILITY.md):
a rule against false alarms must never hide it.

    python -I check_cpu_audit.py <cl.exe> <dumpbin.exe> <cpu_audit.py> <scratch folder>

Compiles a function with /arch:AVX2 (also one around a switch table) and expects the audit to fail for the
object file and for the linked program with its map. The same code without the flag must pass.
"""
import shutil
import subprocess
import sys
from pathlib import Path

cl, dumpbin, audit, work = sys.argv[1], sys.argv[2], sys.argv[3], Path(sys.argv[4]).resolve()
if work.exists():
    shutil.rmtree(work)
work.mkdir(parents=True)
PLAIN = """
extern "C" __declspec(noinline) int sum(const int* p, int n) { int s = 0; for (int i = 0; i < n; ++i) s += p[i] * 3; return s; }
"""
AVX = """
#include <immintrin.h>
extern "C" __declspec(noinline) int sum(const int* p, int n) {
    __m256i s = _mm256_setzero_si256();
    for (int i = 0; i + 8 <= n; i += 8) s = _mm256_add_epi32(s, _mm256_loadu_si256((const __m256i*)(p + i)));
    int o[8];
    _mm256_storeu_si256((__m256i*)o, s);
    switch (o[0] & 7) {  // a switch table in the same function
        case 0: return o[1] * 3; case 1: return o[2] - 5; case 2: return o[3] ^ 7; case 3: return o[4] + 11;
        case 4: return o[5] / 3; case 5: return o[6] % 5; case 6: return o[7] << 2; default: return o[0];
    }
}
"""
MAIN = 'extern "C" int sum(const int*, int); int main(int c, char**) { int a[64]{}; a[0] = c; return sum(a, 64); }\n'
failures = []
for name, code, flags, want in (("plain", PLAIN, [], 0), ("avx2", AVX, ["/arch:AVX2"], 1)):
    (work / f"{name}.cpp").write_text(code, encoding="utf-8")
    (work / "main.cpp").write_text(MAIN, encoding="utf-8")
    subprocess.run([cl, "/nologo", "/O2", "/MD", "/EHsc", *flags, f"{name}.cpp", "main.cpp", f"/Fe{name}.exe", "/link", f"/MAP:{name}.map"],
                   cwd=work, check=True, capture_output=True)
    for what, args in (("object", [f"{name}.obj"]), ("program", ["--map", f"{name}.map", f"{name}.exe"])):
        p = subprocess.run([sys.executable, "-I", "-X", "utf8", audit, "--dumpbin", dumpbin, "--forbid", *args], cwd=work, capture_output=True, text=True)
        found = "sum" in p.stdout
        if p.returncode != want or (want == 1 and not found):
            failures.append(f"{name} {what}: exit code {p.returncode}, expected {want}\n{p.stdout}{p.stderr}")
print("\n".join(failures) or "ok")
sys.exit(1 if failures else 0)
