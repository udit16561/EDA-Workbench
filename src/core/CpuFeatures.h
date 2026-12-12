#pragma once

// CPU features this process can use: the processor has them and, for AVX and AVX-512, Windows saves
// their registers. The app needs x86-64-v2 (SSE4.2 and POPCNT, about 2009); anything newer is optional
// and chosen at run time by the libraries (docs/CPU_PORTABILITY.md).

#include <string>

namespace eda {

struct CpuFeatures {
    bool sse42 = false;
    bool popcnt = false;
    bool avx = false;
    bool f16c = false;
    bool fma = false;
    bool avx2 = false;
    bool avx512f = false;
};

// Raw CPUID and XCR0 values, so that other processors can be tested on any PC.
struct CpuidValues {
    unsigned leaf1Ecx = 0;
    unsigned leaf7Ebx = 0;           // 0 when the processor has no leaf 7
    unsigned long long xcr0 = 0;     // 0 when OSXSAVE is off
};

CpuFeatures decodeCpuFeatures(const CpuidValues& v);
CpuFeatures queryCpuFeatures();

// "SSE4.2, POPCNT, AVX" (only what is available), or "none".
std::string describe(const CpuFeatures& f);

// Empty when the app can run; else the reason in plain words.
std::string unsupportedCpuReason(const CpuFeatures& f);

}  // namespace eda
