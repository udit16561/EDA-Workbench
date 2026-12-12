# Shared compiler settings applied through an INTERFACE target so every module
# opts in explicitly (no global flag pollution of third-party code).
add_library(eda_compiler_options INTERFACE)
add_library(eda::compiler_options ALIAS eda_compiler_options)

if(MSVC)
    target_compile_options(eda_compiler_options INTERFACE
        /W4             # high warning level
        /permissive-    # standards conformance
        /utf-8          # source and execution charset
        /Zc:__cplusplus # report the real __cplusplus value (Qt requires it)
        /EHsc
        /MP)
    target_compile_definitions(eda_compiler_options INTERFACE
        NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
else()
    target_compile_options(eda_compiler_options INTERFACE -Wall -Wextra -Wpedantic)
endif()

# Helper: declare a module library with the project conventions.
function(eda_add_library name)
    cmake_parse_arguments(ARG "" "" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS" ${ARGN})
    add_library(${name} STATIC ${ARG_SOURCES})
    add_library(eda::${name} ALIAS ${name})
    target_include_directories(${name} PUBLIC ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(${name}
        PUBLIC ${ARG_PUBLIC_DEPS}
        PRIVATE eda::compiler_options ${ARG_PRIVATE_DEPS})
endfunction()
