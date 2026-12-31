# Monocypher 4.0.2 (BSD-2-Clause or CC0, third_party/monocypher-4.0.2, unmodified): SHA-512 and Ed25519 for the
# signed release manifests (core/SignedManifest.h).
add_library(eda_monocypher STATIC ${PROJECT_SOURCE_DIR}/third_party/monocypher-4.0.2/monocypher.c
                                  ${PROJECT_SOURCE_DIR}/third_party/monocypher-4.0.2/monocypher-ed25519.c)
target_include_directories(eda_monocypher PUBLIC ${PROJECT_SOURCE_DIR}/third_party/monocypher-4.0.2)
if(MSVC)
    target_compile_options(eda_monocypher PRIVATE /W0)
endif()

# eda_core: Qt-free foundation (errors, cancellation, progress, logging, metrics, jobs).
eda_add_library(eda_core
    SOURCES
        Status.cpp
        CancellationToken.cpp
        Logger.cpp
        ProcessMetrics.cpp
        HostSizing.cpp
        HostInfo.cpp
        WorkPlanner.cpp
        CpuFeatures.cpp
        DllImports.cpp
        DllSearch.cpp
        Paths.cpp
        SafeText.cpp
        JobManager.cpp
        SignedManifest.cpp
        BuildSignature.cpp
        CrashHandler.cpp
    PRIVATE_DEPS
        $<$<PLATFORM_ID:Windows>:psapi>
        $<$<PLATFORM_ID:Windows>:dbghelp>
        $<$<PLATFORM_ID:Windows>:wintrust>
        $<$<PLATFORM_ID:Windows>:crypt32>
        eda_monocypher)

# v1.5 Z8b: the release public key (the owner's, made with scripts/make_signing_key.ps1) is built in when
# release/signing_public_key.txt exists; without it the build is unofficial (hashes are checked, no signature).
set(_eda_pubkey_file ${PROJECT_SOURCE_DIR}/release/signing_public_key.txt)
if(EXISTS ${_eda_pubkey_file})
    file(STRINGS ${_eda_pubkey_file} _eda_pubkey LIMIT_COUNT 1 REGEX "^[0-9a-fA-F]+$")
    if(_eda_pubkey MATCHES "^[0-9a-fA-F]+$")
        string(LENGTH "${_eda_pubkey}" _eda_pubkey_len)
        if(_eda_pubkey_len EQUAL 64)
            target_compile_definitions(eda_core PRIVATE EDA_RELEASE_PUBKEY="${_eda_pubkey}")
            message(STATUS "Release signing key built in: ${_eda_pubkey}")
        endif()
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_eda_pubkey_file})
endif()
