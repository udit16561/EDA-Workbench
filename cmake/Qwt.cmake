# Qwt 6.3.0 (ADR-013) is consumed as a DLL built by `scripts/install_dependencies.ps1 -Stage qwt`
# from the pinned source zip (cmake/qwt/CMakeLists.txt), installed at <EDA_TOOLS_ROOT>/qwt-6.3.0.
# Required since Phase V (charts).
set(EDA_QWT_VERSION "6.3.0" CACHE STRING "Pinned Qwt release")
set(_eda_tools "${EDA_TOOLS_ROOT_FOUND}")  # cmake/ToolsRoot.cmake
set(EDA_QWT_ROOT "${_eda_tools}/qwt-${EDA_QWT_VERSION}" CACHE PATH "Qwt install prefix (bin/qwt.dll, lib/qwt.lib, include/)")

set(EDA_HAVE_QWT OFF)
if(EXISTS "${EDA_QWT_ROOT}/bin/qwt.dll" AND EXISTS "${EDA_QWT_ROOT}/lib/qwt.lib" AND EXISTS "${EDA_QWT_ROOT}/include/qwt_plot.h")
    add_library(Qwt::qwt SHARED IMPORTED GLOBAL)
    set_target_properties(Qwt::qwt PROPERTIES
        IMPORTED_LOCATION "${EDA_QWT_ROOT}/bin/qwt.dll"
        IMPORTED_IMPLIB   "${EDA_QWT_ROOT}/lib/qwt.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${EDA_QWT_ROOT}/include"
        INTERFACE_COMPILE_DEFINITIONS "QWT_DLL"
        INTERFACE_LINK_LIBRARIES "Qt6::Widgets;Qt6::Svg;Qt6::PrintSupport;Qt6::Concurrent")
    file(COPY "${EDA_QWT_ROOT}/bin/qwt.dll" DESTINATION "${CMAKE_BINARY_DIR}/bin")
    set(EDA_HAVE_QWT ON)
    message(STATUS "Qwt ${EDA_QWT_VERSION} at ${EDA_QWT_ROOT} (DLL)")
else()
    message(FATAL_ERROR "Qwt ${EDA_QWT_VERSION} not installed at ${EDA_QWT_ROOT} (charts need it, Phase V). "
                        "Run: scripts/install_dependencies.ps1 -Stage qwt")
endif()
