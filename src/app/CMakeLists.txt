qt_add_executable(eda_workbench WIN32 main.cpp)
set_target_properties(eda_workbench PROPERTIES OUTPUT_NAME "EDAWorkbench")
target_link_libraries(eda_workbench PRIVATE eda::eda_ui eda::compiler_options)
if(WIN32)
    target_sources(eda_workbench PRIVATE ${PROJECT_SOURCE_DIR}/cmake/windows-utf8.manifest)
endif()
if(MSVC)
    # 0xA00: LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 for the DLLs loaded before main()
    # (core/DllSearch.h covers the later ones).
    target_link_options(eda_workbench PRIVATE /DEPENDENTLOADFLAG:0xA00)
    # The map names the library of every function: the CPU test reads it (scripts/cpu_audit.py). Not shipped.
    target_link_options(eda_workbench PRIVATE "/MAP:$<TARGET_FILE_DIR:eda_workbench>/EDAWorkbench.map")
endif()
# Tools root of the development machine (local assistant): cmake/ToolsRoot.cmake.
set(EDA_APP_TOOLS_ROOT "${EDA_TOOLS_ROOT_FOUND}")
# Development defaults for the optional workers, in a file next to the exe of this build that is never shipped
# (package.ps1 checks it). They must not be in the exe: on another PC, anyone who can create a folder such as
# D:/... could make the app run their program. Options (--worker-python, ...) still win.
file(GENERATE OUTPUT "$<TARGET_FILE_DIR:eda_workbench>/EDAWorkbench.dev.txt" CONTENT
"worker-python=${PROJECT_SOURCE_DIR}/python_worker/.venv/Scripts/python.exe
worker-src=${PROJECT_SOURCE_DIR}/python_worker/src
label-worker=${PROJECT_SOURCE_DIR}/python_label_worker
tools-root=${EDA_APP_TOOLS_ROOT}
")

# Make build/bin self-contained for double-click launch: copy Qt runtime next to the exe.
if(WIN32 AND TARGET Qt6::windeployqt)
    add_custom_command(TARGET eda_workbench POST_BUILD
        COMMAND Qt6::windeployqt --no-translations --no-compiler-runtime --no-system-d3d-compiler
                --no-opengl-sw --verbose 0 $<TARGET_FILE:eda_workbench>
        COMMENT "Deploying Qt runtime next to EDAWorkbench.exe")
endif()

# `cmake --install build/release --prefix dist` produces a relocatable folder.
install(TARGETS eda_workbench RUNTIME DESTINATION .)
install(FILES "${EDA_DUCKDB_ROOT}/duckdb.dll" DESTINATION .)
qt_generate_deploy_app_script(TARGET eda_workbench OUTPUT_SCRIPT eda_deploy_script NO_TRANSLATIONS)
install(SCRIPT ${eda_deploy_script})
