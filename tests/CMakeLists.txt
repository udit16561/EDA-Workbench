include(GoogleTest)

find_package(Python3 COMPONENTS Interpreter QUIET)
set(EDA_TEST_PYTHON "" CACHE FILEPATH "Python with pyarrow for cross-language IPC checks (optional)")
if(NOT EDA_TEST_PYTHON)
    # Prefer the worker venv (pinned pyarrow from requirements.lock), then the system interpreter.
    set(_py_candidates "${PROJECT_SOURCE_DIR}/python_worker/.venv/Scripts/python.exe")
    if(Python3_Interpreter_FOUND)
        list(APPEND _py_candidates "${Python3_EXECUTABLE}")
    endif()
    foreach(_py IN LISTS _py_candidates)
        if(EXISTS "${_py}")
            execute_process(COMMAND "${_py}" -I -c "import pyarrow"
                            RESULT_VARIABLE _pyarrow_rc OUTPUT_QUIET ERROR_QUIET)
            if(_pyarrow_rc EQUAL 0)
                set(EDA_TEST_PYTHON "${_py}")
                break()
            endif()
        endif()
    endforeach()
endif()
message(STATUS "pyarrow cross-check interpreter: ${EDA_TEST_PYTHON}")

set(EDA_TEST_TMP "${CMAKE_BINARY_DIR}/test-tmp")
# Tools root (llama.cpp, models): cmake/ToolsRoot.cmake (EDA_TOOLS_ROOT, else a "tools" folder above the source).
set(EDA_TOOLS_ROOT "${EDA_TOOLS_ROOT_FOUND}")
file(MAKE_DIRECTORY ${EDA_TEST_TMP})
# Real datasets live outside the repo and are never committed (docs/DATASETS.md).
# Both next to the tools folder by default; tests that need them skip when they are absent.
set(EDA_SAMPLE_DIR "${EDA_TOOLS_ROOT}/../SAMPLE/SAMPLE" CACHE PATH "The owner's private sample files (read in place)")
set(EDA_DATA_DIR "${EDA_TOOLS_ROOT}/../data" CACHE PATH "Downloaded public datasets (Kelmarsh, Penmanshiel, ...)")
# v1.3 K6: a self-signed certificate for the TLS refusal test, made at configure time with the
# openssl that comes with Git for Windows (never committed: the public tree's secret scan blocks keys).
set(EDA_TEST_TLS_DIR "")
find_program(EDA_OPENSSL_EXE openssl HINTS "$ENV{ProgramFiles}/Git/usr/bin" "$ENV{ProgramFiles}/Git/mingw64/bin")
if(EDA_OPENSSL_EXE)
    set(_tls "${CMAKE_BINARY_DIR}/test-tls")
    if(NOT EXISTS "${_tls}/selfsigned.crt")
        file(MAKE_DIRECTORY "${_tls}")
        execute_process(COMMAND "${EDA_OPENSSL_EXE}" req -x509 -newkey rsa:2048 -nodes -keyout "${_tls}/selfsigned.key"
                                -out "${_tls}/selfsigned.crt" -days 3650 -subj "/CN=localhost"
                                -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
                        RESULT_VARIABLE _tls_rc OUTPUT_QUIET ERROR_QUIET)
    endif()
    if(EXISTS "${_tls}/selfsigned.crt")
        set(EDA_TEST_TLS_DIR "${_tls}")
    endif()
endif()
message(STATUS "Self-signed TLS test certificate: ${EDA_TEST_TLS_DIR}")
configure_file(support/TestConfig.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/TestConfig.h @ONLY)

set(_qt_bin "")
if(TARGET Qt6::Core)
    get_filename_component(_qt_bin "${Qt6_DIR}/../../../bin" ABSOLUTE)
endif()

# eda_add_test(<name> LABEL <label> SOURCES ... LIBS ... [CUSTOM_MAIN] [SERIAL] [TIMEOUT s])
# SERIAL: timing-sensitive suites (GUI lag percentiles, cancel latency, memory deferral) run alone
# even when dev_loop runs ctest in parallel (-j 4 / -j 8 inside its lane).
function(eda_add_test name)
    cmake_parse_arguments(ARG "CUSTOM_MAIN;SERIAL" "LABEL;TIMEOUT" "SOURCES;LIBS" ${ARGN})
    set(_serial FALSE)
    if(ARG_SERIAL)
        set(_serial TRUE)
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_link_libraries(${name} PRIVATE ${ARG_LIBS} GTest::gtest eda::compiler_options)
    if(NOT ARG_CUSTOM_MAIN)
        target_link_libraries(${name} PRIVATE GTest::gtest_main)
    endif()
    if(NOT ARG_TIMEOUT)
        set(ARG_TIMEOUT 300)
    endif()
    if(WIN32)  # the same code page and path rules as the app
        target_sources(${name} PRIVATE ${PROJECT_SOURCE_DIR}/cmake/windows-utf8.manifest)
    endif()
    # gtest discovery (PRE_TEST) runs the exe without the ENVIRONMENT_MODIFICATION below,
    # so every imported DLL it needs (e.g. Qt6Test.dll) must sit next to it.
    if(WIN32)
        set(_dlls "$<TARGET_RUNTIME_DLLS:${name}>")
        add_custom_command(TARGET ${name} POST_BUILD
            COMMAND "$<IF:$<BOOL:${_dlls}>,${CMAKE_COMMAND};-E;copy_if_different;${_dlls};$<TARGET_FILE_DIR:${name}>,${CMAKE_COMMAND};-E;true>"
            COMMAND_EXPAND_LISTS
            VERBATIM)
    endif()
    gtest_discover_tests(${name}
        DISCOVERY_MODE PRE_TEST
        DISCOVERY_TIMEOUT 60
        PROPERTIES
            LABELS "${ARG_LABEL}"
            TIMEOUT ${ARG_TIMEOUT}
            RUN_SERIAL ${_serial}
            # Single entry on purpose (list values do not survive gtest_discover_tests);
            # the exe directory (build/bin, holding duckdb.dll) is searched first by Windows anyway.
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")
endfunction()

# ---- unit -------------------------------------------------------------------
eda_add_test(eda_unit_core LABEL unit SERIAL
    SOURCES unit/test_core.cpp unit/test_job_manager.cpp unit/test_dll_imports.cpp unit/test_dll_search.cpp unit/test_crash_handler.cpp
        unit/test_signed_manifest.cpp
    LIBS eda::eda_core eda::eda_data eda_monocypher)
# A program that crashes on purpose, for the crash handler tests.
add_executable(eda_crash_me support/crash_me.cpp)
target_link_libraries(eda_crash_me PRIVATE eda::eda_core eda::compiler_options)
add_dependencies(eda_unit_core eda_crash_me)
if(WIN32)
    target_link_libraries(eda_unit_core PRIVATE dbghelp)
endif()
target_compile_definitions(eda_unit_core PRIVATE EDA_CRASH_ME="$<TARGET_FILE:eda_crash_me>")
add_dependencies(eda_unit_core eda_sign)
target_compile_definitions(eda_unit_core PRIVATE EDA_SIGN_TOOL="$<TARGET_FILE:eda_sign>")
eda_add_test(eda_unit_data LABEL unit
    SOURCES unit/test_duckdb.cpp unit/test_catalog_preview.cpp unit/test_arrow_analytics.cpp unit/test_synthetic.cpp
            unit/test_csv_sniffer.cpp unit/test_csv_import.cpp unit/test_xlsx.cpp unit/test_column_profile.cpp unit/test_chart_data.cpp unit/test_text_extract.cpp unit/test_category_charts.cpp unit/test_gallery.cpp unit/test_trends.cpp unit/test_text_health.cpp unit/test_approx.cpp unit/test_event_markers.cpp unit/test_nonfinite.cpp unit/test_samples.cpp unit/test_rules.cpp unit/test_sql_gate.cpp unit/test_windows.cpp unit/test_cleaning.cpp unit/test_join.cpp unit/test_label_rules.cpp unit/test_label_issues.cpp unit/test_multifile.cpp unit/test_text_groups.cpp unit/test_source_tables.cpp unit/test_disk_full.cpp
    LIBS eda::eda_data eda::eda_analytics eda_miniz unofficial::sqlite3::sqlite3)

# Malformed files: every one ends with a clean error or a partial import (docs/TEST_PLAN.md R1 to R4).
# The corpus is generated in the build folder, never in git.
add_executable(eda_import_one fuzz/import_one.cpp)
target_link_libraries(eda_import_one PRIVATE eda::eda_data eda::eda_analytics eda::compiler_options)
if(WIN32)
    target_sources(eda_import_one PRIVATE ${PROJECT_SOURCE_DIR}/cmake/windows-utf8.manifest)
endif()
if(EDA_TEST_PYTHON)
    add_test(NAME import_malformed_files
             COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/run_corpus.py
                     --exe $<TARGET_FILE:eda_import_one> --corpus ${CMAKE_BINARY_DIR}/fuzz-corpus
                     --timeout $<IF:$<BOOL:${EDA_ASAN}>,1200,30>)  # AddressSanitizer makes the code several times slower
    set_tests_properties(import_malformed_files PROPERTIES LABELS fuzz TIMEOUT 3600 RUN_SERIAL TRUE)
endif()

# Native side of the model comparison, without Python (v1.3b).
if(EDA_BUILD_UI)
    eda_add_test(eda_unit_workers LABEL unit
        SOURCES unit/test_model_compare.cpp unit/test_pipeline_run.cpp
        LIBS eda::eda_workers)
endif()

# Budget-file parser used by eda_bench (G9); links the real scenario list.
eda_add_test(eda_unit_bench LABEL unit
    SOURCES unit/test_bench_budgets.cpp ${PROJECT_SOURCE_DIR}/benchmarks/Scenarios.cpp
    LIBS eda::eda_data eda::eda_analytics)
target_include_directories(eda_unit_bench PRIVATE ${PROJECT_SOURCE_DIR}/benchmarks)

# .edaproj folder format (Phase 1); Qt Core JSON, so only with the Qt build.
if(EDA_BUILD_UI)
    eda_add_test(eda_unit_project LABEL unit
        SOURCES unit/test_project.cpp unit/test_recipe.cpp unit/test_project_session.cpp unit/test_sources.cpp unit/test_report.cpp unit/test_replay.cpp unit/test_recipe_export.cpp unit/test_model_results.cpp unit/test_audit_file.cpp unit/test_pipeline_results.cpp
                unit/test_run_validation.cpp
        LIBS eda::eda_project eda::eda_data)  # eda_data: support/TestUtil.h includes DuckDb.h
    # Statistics engine vs SciPy fixtures; Qt Core only to read the fixture JSON.
    eda_add_test(eda_unit_stats LABEL unit
        SOURCES unit/test_stats.cpp unit/test_drift.cpp unit/test_pca.cpp unit/test_anomalies.cpp unit/test_clusters.cpp unit/test_model_advisor.cpp unit/test_splits.cpp unit/test_validation.cpp unit/test_audit.cpp unit/test_pipeline_card.cpp unit/test_insight.cpp
        LIBS eda::eda_analytics eda::eda_data Qt6::Core)
    target_compile_definitions(eda_unit_stats PRIVATE EDA_STATS_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/stats_scipy.json"
                               EDA_DRIFT_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/drift_scipy.json"
                               EDA_PCA_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/pca_sklearn.json")
endif()

# ---- integration --------------------------------------------------------------
# User-visible text stays general (docs/GENERALIZATION.md).
eda_add_test(eda_unit_wording LABEL unit
    SOURCES unit/test_wording.cpp
    LIBS eda::eda_core)
target_compile_definitions(eda_unit_wording PRIVATE EDA_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

eda_add_test(eda_integration_pipeline LABEL integration TIMEOUT 600
    SOURCES integration/test_pipeline.cpp
    LIBS eda::eda_data)
if(EDA_BUILD_UI)
    eda_add_test(eda_integration_ui LABEL ui CUSTOM_MAIN SERIAL
        SOURCES integration/test_ui.cpp support/MockHttpServer.cpp
        LIBS eda::eda_ui Qt6::Test Qt6::Network eda_miniz)
    if(MSVC)  # one large test file: more sections than the default object format holds
        target_compile_options(eda_integration_ui PRIVATE /bigobj)
    endif()
    # GUI tests force QT_QPA_PLATFORM=offscreen; windeployqt (for the app) deploys only qwindows,
    # and a missing platform plugin makes QApplication abort behind a blocking error dialog.
    function(eda_deploy_offscreen_plugin target)
        if(WIN32 AND TARGET Qt6::QOffscreenIntegrationPlugin)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${target}>/platforms
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        $<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin> $<TARGET_FILE_DIR:${target}>/platforms/
                VERBATIM)
        endif()
    endfunction()
    eda_deploy_offscreen_plugin(eda_integration_ui)
    # Screenshot gallery: <build>/screens/<item>/*-dark.png|*-light.png + index.html (owner review).
    eda_add_test(eda_screens LABEL ui CUSTOM_MAIN SERIAL
        SOURCES integration/screens.cpp
        LIBS eda::eda_ui Qt6::Test eda_miniz)
    if(MSVC)  # one large test file: more sections than the default object format holds
        target_compile_options(eda_integration_ui PRIVATE /bigobj)
    endif()
    eda_deploy_offscreen_plugin(eda_screens)
    # Qt Graphs availability is checked by tests/dependency (dep_qtgraphs).
    # ADR-013: the app executable never imports Qt Graphs / Charts / Quick 3D (GPL or not needed).
    if(MSVC)
        get_filename_component(_eda_linker_dir "${CMAKE_LINKER}" DIRECTORY)
        find_program(EDA_DUMPBIN dumpbin HINTS "${_eda_linker_dir}")
        if(EDA_DUMPBIN)
            add_test(NAME app_imports_no_gpl_qt
                     COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:eda_workbench> -DDUMPBIN=${EDA_DUMPBIN}
                             -P ${CMAKE_CURRENT_SOURCE_DIR}/support/check_app_imports.cmake)
            set_tests_properties(app_imports_no_gpl_qt PROPERTIES LABELS unit)
        endif()
    endif()

    # CPU portability (docs/CPU_PORTABILITY.md): no AVX code in our libraries or the app except behind a CPU check.
    if(MSVC AND EDA_DUMPBIN AND EDA_TEST_PYTHON)
        add_test(NAME cpu_own_code_has_no_avx
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${PROJECT_SOURCE_DIR}/scripts/cpu_audit.py --dumpbin ${EDA_DUMPBIN} --forbid
                         --flags ${CMAKE_BINARY_DIR}/compile_commands.json
                         $<TARGET_FILE:eda_core> $<TARGET_FILE:eda_data> $<TARGET_FILE:eda_analytics> $<TARGET_FILE:eda_project>
                         $<TARGET_FILE:eda_workers> $<TARGET_FILE:eda_assistant> $<TARGET_FILE:eda_ui> $<TARGET_FILE:eda_miniz>)
        add_test(NAME cpu_app_avx_only_behind_checks
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${PROJECT_SOURCE_DIR}/scripts/cpu_audit.py --dumpbin ${EDA_DUMPBIN} --forbid
                         --map $<TARGET_FILE_DIR:eda_workbench>/EDAWorkbench.map
                         $<TARGET_FILE:eda_workbench> $<TARGET_FILE:Qwt::qwt>)
        add_test(NAME cpu_audit_still_finds_avx
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/support/check_cpu_audit.py
                         ${CMAKE_CXX_COMPILER} ${EDA_DUMPBIN} ${PROJECT_SOURCE_DIR}/scripts/cpu_audit.py ${EDA_TEST_TMP}/cpu-audit)
        set_tests_properties(cpu_own_code_has_no_avx cpu_app_avx_only_behind_checks cpu_audit_still_finds_avx PROPERTIES LABELS unit TIMEOUT 300)
    else()
        message(STATUS "CPU portability tests are off: they need dumpbin and Python")
    endif()

    # The system check of the real application binary (the program folder of the build has no AI pack).
    add_test(NAME app_selfcheck
        COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:eda_workbench> -DDIR=${EDA_TEST_TMP}/app-selfcheck -DSOURCE=${PROJECT_SOURCE_DIR}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/support/check_selfcheck.cmake)
    set_tests_properties(app_selfcheck PROPERTIES LABELS integration TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")

    # Numbers in other regions: German (12,5) and Hindi (own digits). Qt takes the region from LANG.
    foreach(region de_DE hi_IN)
        add_test(NAME ui_region_${region}
            COMMAND eda_integration_ui
                    "--gtest_filter=Region.*:*TypedLimits*:*Wizard*:*Excel*:*Statistic*:*Report*:*Clean*:*Join*:*LabelRules*:*PrincipalComponents*:*Calendar*:*ModelAdvisor*:*ProjectSettings*")
        set_tests_properties(ui_region_${region} PROPERTIES LABELS ui TIMEOUT 600 RUN_SERIAL TRUE
            ENVIRONMENT "LANG=${region};LC_ALL=${region};EDA_TEST_REGION=${region};QT_QPA_PLATFORM=offscreen"
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")
    endforeach()
    # Every user folder with spaces, non-English names or more than 260 characters.
    if(EDA_TEST_PYTHON)
        add_test(NAME app_unusual_paths
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/support/check_paths.py
                         $<TARGET_FILE:eda_workbench> ${EDA_TEST_TMP}/app-paths)
        set_tests_properties(app_unusual_paths PROPERTIES LABELS integration TIMEOUT 1500
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")
    endif()
    # Security: no path of the development PC that the app would use (D:/... may be anyone's folder elsewhere).
    if(EDA_TEST_PYTHON)
        add_test(NAME app_has_no_dev_paths
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/support/check_no_dev_paths.py
                         $<TARGET_FILE:eda_workbench> ${PROJECT_SOURCE_DIR}/python_worker ${PROJECT_SOURCE_DIR}/python_label_worker
                         ${EDA_TOOLS_ROOT}/models ${EDA_TOOLS_ROOT}/llama.cpp)
        set_tests_properties(app_has_no_dev_paths PROPERTIES LABELS unit)
    endif()
    # Security: the real application binary never takes a DLL from the current folder or PATH.
    if(EDA_TEST_PYTHON)
        add_test(NAME app_dll_search
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/support/check_dll_search.py
                         $<TARGET_FILE:eda_workbench> ${EDA_TEST_TMP}/app-dll-search)
        set_tests_properties(app_dll_search PROPERTIES LABELS integration TIMEOUT 600)
    endif()

    # A crash of the real application binary leaves a report.
    if(EDA_TEST_PYTHON)
        add_test(NAME app_crash_report
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/support/check_crash.py
                         $<TARGET_FILE:eda_workbench> ${EDA_TEST_TMP}/app-crash)
        set_tests_properties(app_crash_report PROPERTIES LABELS integration TIMEOUT 180
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")
    endif()

    # 1.4c: the SBOM of a package lists every program file, and no licence appears unrecorded.
    if(EDA_TEST_PYTHON)
        add_test(NAME package_sbom
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/support/check_sbom.py
                         ${PROJECT_SOURCE_DIR} ${_qt_bin}/.. ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}
                         ${EDA_TEST_TMP}/sbom)
        set_tests_properties(package_sbom PROPERTIES LABELS unit TIMEOUT 300)
    endif()

    # v1.4a: the per-user setup installs, upgrades and uninstalls (a stand-in for the app, under a test name).
    if(EDA_TEST_PYTHON AND EXISTS "${EDA_TOOLS_ROOT}/nsis-3.13/makensis.exe")
        add_test(NAME installer_roundtrip
                 COMMAND ${EDA_TEST_PYTHON} -I -X utf8 ${CMAKE_CURRENT_SOURCE_DIR}/support/check_installer.py
                         ${PROJECT_SOURCE_DIR}/scripts/make_installer.ps1 ${EDA_TEST_TMP}/installer)
        set_tests_properties(installer_roundtrip PROPERTIES LABELS integration TIMEOUT 600 RUN_SERIAL TRUE)
    else()
        message(STATUS "installer_roundtrip is off: it needs Python and NSIS (install_dependencies.ps1 -Stage nsis)")
    endif()

    # ---- Tier 1 assistant (docs/AI_FEATURES.md §6): scripted backend (unit), real llama-server (assistant)
    eda_add_test(eda_unit_assistant LABEL unit
        SOURCES unit/test_assistant.cpp unit/test_analyst.cpp
        LIBS eda::eda_assistant eda_miniz)
    eda_add_test(eda_assistant_llama LABEL assistant SERIAL TIMEOUT 900
        SOURCES integration/test_assistant_llama.cpp
        LIBS eda::eda_assistant)

    # ---- v1.3 cloud AI (ADR-017): providers, AiClient and the router against a local mock server; no internet
    eda_add_test(eda_unit_ai LABEL unit CUSTOM_MAIN SERIAL
        SOURCES unit/test_ai_cloud.cpp support/MockHttpServer.cpp
        LIBS eda::eda_assistant Qt6::Network)
    if(WIN32 AND TARGET Qt6::QSchannelBackendPlugin)  # Qt finds TLS backends in <exe dir>/tls
        add_custom_command(TARGET eda_unit_ai POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:eda_unit_ai>/tls
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::QSchannelBackendPlugin> $<TARGET_FILE_DIR:eda_unit_ai>/tls/
            VERBATIM)
    endif()

    # ---- ML worker integration (label: worker; run separately from 'deps') ----
    eda_add_test(eda_worker_client LABEL worker CUSTOM_MAIN SERIAL TIMEOUT 900
        SOURCES integration/test_worker_client.cpp
        LIBS eda::eda_workers eda::eda_project)
    eda_add_test(eda_worker_resilience LABEL worker CUSTOM_MAIN SERIAL TIMEOUT 900
        SOURCES integration/test_worker_resilience.cpp
        LIBS eda::eda_workers)
    eda_add_test(eda_worker_ui LABEL worker CUSTOM_MAIN SERIAL TIMEOUT 600
        SOURCES integration/test_worker_ui.cpp
        LIBS eda::eda_ui)
    eda_deploy_offscreen_plugin(eda_worker_ui)
    # v1.0 item 4: the real text grouping worker (python_label_worker, local MiniLM)
    eda_add_test(eda_text_group_worker LABEL worker CUSTOM_MAIN SERIAL TIMEOUT 900
        SOURCES integration/test_text_group_worker.cpp
        LIBS eda::eda_workers)
    target_compile_definitions(eda_text_group_worker PRIVATE EDA_TEST_LABEL_WORKER="${PROJECT_SOURCE_DIR}/python_label_worker")
    # Real public datasets through the whole app (docs/VALIDATION.md); -Mode full only (minutes).
    eda_add_test(eda_acceptance LABEL acceptance CUSTOM_MAIN SERIAL TIMEOUT 5400
        SOURCES integration/test_acceptance.cpp
        LIBS eda::eda_ui Qt6::Test)
    eda_deploy_offscreen_plugin(eda_acceptance)
    target_compile_definitions(eda_acceptance PRIVATE EDA_TEST_LABEL_WORKER="${PROJECT_SOURCE_DIR}/python_label_worker")
    # Final night O3: every feature in one session on the built-in samples (AI pack and Assistant parts
    # skipped with the reason when they are missing); minutes, so -Mode full and the release, not quick.
    eda_add_test(eda_e2e_all_features LABEL e2e CUSTOM_MAIN SERIAL TIMEOUT 5400
        SOURCES e2e/all_features.cpp
        LIBS eda::eda_ui eda::eda_assistant Qt6::Test eda_miniz)
    if(MSVC)
        target_compile_options(eda_e2e_all_features PRIVATE /bigobj)
    endif()
    eda_deploy_offscreen_plugin(eda_e2e_all_features)
    target_compile_definitions(eda_e2e_all_features PRIVATE EDA_TEST_LABEL_WORKER="${PROJECT_SOURCE_DIR}/python_label_worker")
    # The real application binary launches the worker through its GUI job system.
    add_test(NAME app_worker_check
        COMMAND eda_workbench --workspace ${EDA_TEST_TMP}/app-worker-check
                --worker-check ${EDA_TEST_TMP}/app-worker-check-report.json)
    set_tests_properties(app_worker_check PROPERTIES LABELS worker TIMEOUT 900 RUN_SERIAL TRUE
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")
    # v1.1d: the real application binary runs a recipe without a window, twice.
    add_test(NAME app_run_recipe
        COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:eda_workbench> -DDIR=${EDA_TEST_TMP}/app-run-recipe
                -P ${CMAKE_CURRENT_SOURCE_DIR}/support/check_app_run.cmake)
    set_tests_properties(app_run_recipe PROPERTIES LABELS integration TIMEOUT 600
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qt_bin}")
endif()

# ---- repository hygiene: no data files are ever tracked (docs/DATASETS.md) ------
add_test(NAME repo_has_no_data_files
    COMMAND ${CMAKE_COMMAND} -DREPO=${PROJECT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/support/check_no_data_files.cmake)
set_tests_properties(repo_has_no_data_files PROPERTIES LABELS unit TIMEOUT 60)

# ---- performance regression (opt-in: ctest -L perf) ---------------------------
if(EDA_BUILD_BENCHMARKS)
    add_test(NAME perf_regression_quick
        COMMAND eda_bench --suite quick --rows 100000 --reps 3 --profile low-spec
                --budgets ${CMAKE_CURRENT_SOURCE_DIR}/performance/budgets_quick.json
                --data-dir ${CMAKE_BINARY_DIR}/bench-data --out ${CMAKE_BINARY_DIR}/perf-results)
    set_tests_properties(perf_regression_quick PROPERTIES LABELS perf TIMEOUT 1800)
endif()
