cmake_minimum_required(VERSION 3.25)

project(EDAWorkbench
    VERSION 0.1.0
    DESCRIPTION "EDA & ML Intelligence Workbench"
    LANGUAGES C CXX)  # C: Monocypher (third_party, v1.5 Z8b)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# All executables and DLLs land in one directory so DuckDB/Qt runtime DLLs resolve.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

option(EDA_BUILD_UI          "Build the Qt desktop application"     ON)
option(EDA_BUILD_TESTS       "Build unit/integration/perf tests"    ON)
option(EDA_BUILD_BENCHMARKS  "Build the benchmark harness"          ON)
option(EDA_BUILD_DEPCHECKS   "Build standalone dependency checks"   ON)
option(EDA_ASAN              "AddressSanitizer (preset asan, dev_loop.ps1 -Mode asan)" OFF)
if(EDA_ASAN AND MSVC)
    add_compile_options(/fsanitize=address /Zi)
    add_link_options(/INCREMENTAL:NO /DEBUG)
    # The static libraries (Arrow, GoogleTest, ...) are built without it: their strings and vectors have no
    # markers, and mixing both kinds would report errors that do not exist.
    add_compile_definitions(_DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
endif()

# The vcpkg triplet used by the presets is release-only (x64-windows-static-md-release)
# to halve the one-time dependency build on modest hardware. Mixing Debug CRT code with
# release static libraries is undefined/unlinkable on MSVC, so refuse it explicitly.
if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND VCPKG_TARGET_TRIPLET MATCHES "release")
    message(FATAL_ERROR "Debug builds are not supported with the release-only vcpkg triplet. "
                        "Use the RelWithDebInfo preset for debugging.")
endif()

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(CompilerOptions)
include(ToolsRoot)
eda_find_tools_root(EDA_TOOLS_ROOT_FOUND)
include(DuckDB)

find_package(Arrow CONFIG REQUIRED)
find_package(Eigen3 CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
if(TARGET Arrow::arrow_static)
    set(EDA_ARROW_TARGET Arrow::arrow_static)
else()
    set(EDA_ARROW_TARGET Arrow::arrow_shared)
endif()
message(STATUS "Arrow ${Arrow_VERSION} (${EDA_ARROW_TARGET}), Eigen ${Eigen3_VERSION}")

if(EDA_BUILD_UI)
    find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui Widgets Svg Test PrintSupport Concurrent Network)
    # Qt Graphs (GPL) is validated by a dependency smoke test only and never linked into the app (ADR-013).
    find_package(Qt6 6.11 QUIET COMPONENTS Quick Graphs)
    message(STATUS "Qt ${Qt6_VERSION} at ${Qt6_DIR}; Qt Graphs found: ${Qt6Graphs_FOUND}")
    get_filename_component(EDA_QT_BIN_DIR "${Qt6_DIR}/../../../bin" ABSOLUTE)
    qt_standard_project_setup()
    include(Qwt)   # Phase V charts (ADR-013): Qwt 6.3.0 DLL (install_dependencies.ps1 -Stage qwt)
endif()

add_subdirectory(src/core)
add_subdirectory(src/tools)
add_subdirectory(src/data)
add_subdirectory(src/analytics)
if(EDA_BUILD_UI)
    add_subdirectory(src/project)
    add_subdirectory(src/workers)
    add_subdirectory(src/assistant)
    add_subdirectory(src/ui)
    add_subdirectory(src/app)
endif()

if(EDA_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

if(EDA_BUILD_TESTS OR EDA_BUILD_DEPCHECKS)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
endif()
if(EDA_BUILD_DEPCHECKS)
    add_subdirectory(tests/dependency)
endif()
if(EDA_BUILD_TESTS)
    add_subdirectory(tests)
endif()
