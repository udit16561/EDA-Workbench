# Standalone dependency verification programs (ctest label: deps).
# Build only these with:  cmake --build --preset release --target dependency_checks
# They link the third-party libraries directly and do not use the application's modules.
set(EDA_DEPCHECK_OUT "${CMAKE_BINARY_DIR}/depcheck-out")
file(MAKE_DIRECTORY ${EDA_DEPCHECK_OUT})
find_package(boost_math CONFIG REQUIRED)

add_custom_target(dependency_checks)

function(eda_depcheck name)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS" ${ARGN})
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_LIBS} eda::compiler_options $<$<PLATFORM_ID:Windows>:psapi>)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_dependencies(dependency_checks ${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES LABELS deps TIMEOUT 300
        ENVIRONMENT "EDA_DEPCHECK_OUT=${EDA_DEPCHECK_OUT}"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${EDA_QT_BIN_DIR}")
endfunction()

eda_depcheck(dep_duckdb       SOURCES dep_duckdb.cpp       LIBS DuckDB::duckdb)
eda_depcheck(dep_arrow        SOURCES dep_arrow.cpp        LIBS ${EDA_ARROW_TARGET})
eda_depcheck(dep_arrow_duckdb SOURCES dep_arrow_duckdb.cpp LIBS DuckDB::duckdb ${EDA_ARROW_TARGET})
eda_depcheck(dep_parquet      SOURCES dep_parquet.cpp      LIBS DuckDB::duckdb)
eda_depcheck(dep_timeseries_duckdb SOURCES dep_timeseries_duckdb.cpp LIBS DuckDB::duckdb)
# 'write' half runs in ctest; the 'verify' half runs after the Python side (verify_dependencies.ps1).
eda_depcheck(dep_interchange  SOURCES dep_interchange.cpp  LIBS DuckDB::duckdb ${EDA_ARROW_TARGET})
eda_depcheck(dep_eigen_boost  SOURCES dep_eigen_boost.cpp  LIBS Eigen3::Eigen Boost::math)
eda_depcheck(dep_gtest        SOURCES dep_gtest.cpp        LIBS GTest::gtest GTest::gtest_main)
if(WIN32)
    # Needs the worker venv: EDA_WORKER_PYTHON/EDA_WORKER_SRC are set by verify_dependencies.ps1.
    eda_depcheck(dep_worker_process SOURCES dep_worker_process.cpp)
    set_tests_properties(dep_worker_process PROPERTIES SKIP_RETURN_CODE 77 DEPENDS dep_arrow_duckdb)
endif()
if(EDA_BUILD_UI)
    eda_depcheck(dep_qt_widgets SOURCES dep_qt_widgets.cpp LIBS Qt6::Widgets)
    if(Qt6Graphs_FOUND AND Qt6Quick_FOUND)
        # Qt Graphs 2D + 3D instantiate (GoogleTest-based; shared with the integration suite).
        eda_depcheck(dep_qtgraphs SOURCES ../integration/test_qtgraphs_smoke.cpp
                                  LIBS Qt6::Quick Qt6::Graphs GTest::gtest)
        # Qt6Core.dll is deployed into build/bin, so Qt derives its prefix from there and finds no
        # qml/ directory; point the QML engine at the Qt installation's modules.
        get_filename_component(_qt_qml_dir "${EDA_QT_BIN_DIR}/../qml" ABSOLUTE)
        set_property(TEST dep_qtgraphs APPEND PROPERTY ENVIRONMENT "QML_IMPORT_PATH=${_qt_qml_dir}")
    else()
        message(WARNING "Qt Graphs/Quick not found: dep_qtgraphs check not built")
    endif()
endif()
