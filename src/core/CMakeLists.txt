# eda_core: Qt-free foundation (errors, cancellation, progress, logging, metrics, jobs).
eda_add_library(eda_core
    SOURCES
        Status.cpp
        CancellationToken.cpp
        Logger.cpp
        ProcessMetrics.cpp
        HostSizing.cpp
        CpuFeatures.cpp
        DllImports.cpp
        DllSearch.cpp
        Paths.cpp
        SafeText.cpp
        JobManager.cpp
        CrashHandler.cpp
    PRIVATE_DEPS
        $<$<PLATFORM_ID:Windows>:psapi>
        $<$<PLATFORM_ID:Windows>:dbghelp>)
