# ADR-013: the MIT app must not link a GPL-only Qt module. Lists the direct DLL imports of the
# app executable with dumpbin and fails if Qt Graphs, Qt Charts, Qt Data Visualization, Qt Quick 3D
# (or the Qt Quick/QML stack they need) appear. Qt Graphs is used only by tests/dependency.
#   cmake -DEXE=<path> -DDUMPBIN=<path> -P check_app_imports.cmake
if(NOT EXISTS "${EXE}")
    message(FATAL_ERROR "executable not found: ${EXE}")
endif()
execute_process(COMMAND "${DUMPBIN}" /nologo /dependents "${EXE}"
                OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "dumpbin failed (${rc}): ${err}")
endif()
string(REGEX MATCHALL "[A-Za-z0-9_.-]+[.][dD][lL][lL]" dlls "${out}")
list(REMOVE_DUPLICATES dlls)
if(NOT dlls)
    message(FATAL_ERROR "no DLL imports parsed from dumpbin output:\n${out}")
endif()
set(bad "")
foreach(d IN LISTS dlls)
    if(d MATCHES "^Qt6(Graphs|GraphsWidgets|Charts|DataVisualization|Quick3D|Quick|Qml)")
        list(APPEND bad "${d}")
    endif()
endforeach()
string(REPLACE ";" ", " shown "${dlls}")
if(bad)
    string(REPLACE ";" ", " bad "${bad}")
    message(FATAL_ERROR "the app imports GPL-only or Quick/QML Qt modules: ${bad}\n(all imports: ${shown})")
endif()
message(STATUS "app imports (${EXE}): ${shown}")
