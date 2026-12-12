#include "core/CpuFeatures.h"

#if defined(_MSC_VER) && defined(_M_X64)
#include <immintrin.h>
#include <intrin.h>
#endif

namespace eda {

CpuFeatures decodeCpuFeatures(const CpuidValues& v) {
    const auto bit = [](unsigned reg, int n) { return ((reg >> n) & 1u) != 0; };
    CpuFeatures f;
    f.sse42 = bit(v.leaf1Ecx, 20);
    f.popcnt = bit(v.leaf1Ecx, 23);
    const bool ymm = bit(v.leaf1Ecx, 27) && (v.xcr0 & 0x6) == 0x6;  // OSXSAVE, XMM and YMM state
    const bool zmm = ymm && (v.xcr0 & 0xE0) == 0xE0;                // opmask and ZMM state
    f.avx = ymm && bit(v.leaf1Ecx, 28);
    f.f16c = f.avx && bit(v.leaf1Ecx, 29);
    f.fma = f.avx && bit(v.leaf1Ecx, 12);
    f.avx2 = f.avx && bit(v.leaf7Ebx, 5);
    f.avx512f = f.avx2 && zmm && bit(v.leaf7Ebx, 16);
    return f;
}

CpuFeatures queryCpuFeatures() {
    CpuidValues v;
#if defined(_MSC_VER) && defined(_M_X64)
    int r[4]{};
    __cpuid(r, 0);
    const int maxLeaf = r[0];
    __cpuid(r, 1);
    v.leaf1Ecx = static_cast<unsigned>(r[2]);
    if ((v.leaf1Ecx >> 27) & 1u) v.xcr0 = _xgetbv(0);
    if (maxLeaf >= 7) {
        __cpuidex(r, 7, 0);
        v.leaf7Ebx = static_cast<unsigned>(r[1]);
    }
#endif
    return decodeCpuFeatures(v);
}

std::string describe(const CpuFeatures& f) {
    std::string out;
    const auto add = [&](bool on, const char* name) {
        if (on) out += (out.empty() ? "" : ", ") + std::string(name);
    };
    add(f.sse42, "SSE4.2");
    add(f.popcnt, "POPCNT");
    add(f.avx, "AVX");
    add(f.f16c, "F16C");
    add(f.fma, "FMA");
    add(f.avx2, "AVX2");
    add(f.avx512f, "AVX-512");
    return out.empty() ? "none" : out;
}

std::string unsupportedCpuReason(const CpuFeatures& f) {
    if (f.sse42 && f.popcnt) return {};
    return "EDA Workbench needs a processor with SSE4.2 and POPCNT (about 2009 or newer). This processor has: " + describe(f) + ".";
}

}  // namespace eda
