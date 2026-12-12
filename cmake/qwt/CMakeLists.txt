# Builds Qwt 6.3.0 (Qwt License 1.0 = LGPL-2.1 with exceptions) as a DLL against the
# project's Qt 6.11.3, ADR-013. It replaces the vcpkg `qwt` port, which would pull in
# vcpkg's own qtbase and link it statically into Qwt (a second Qt next to the aqt one).
#
# Run by `scripts/install_dependencies.ps1 -Stage qwt` (in a build lane), never by the
# main build. Source: the pinned qwt-6.3.0.zip (SHA-256 in docs/DEPENDENCIES.md).
# The Qwt sources are used unmodified; this file only replaces qmake.
#
# Configuration = upstream qwtconfig.pri with QwtDll, QwtPlot, QwtWidgets, QwtSvg and
# QwtPolar on; QwtOpenGL, the Designer plugin, examples and playground off (the app
# targets PCs without a GPU, and Qt 6 has no QGLWidget for qwt_plot_glcanvas).
cmake_minimum_required(VERSION 3.27)
project(qwt VERSION 6.3.0 LANGUAGES CXX)

set(QWT_SOURCE_DIR "" CACHE PATH "Extracted qwt-6.3.0 source tree")
if(NOT EXISTS "${QWT_SOURCE_DIR}/src/qwt_global.h")
    message(FATAL_ERROR "QWT_SOURCE_DIR does not contain src/qwt_global.h: '${QWT_SOURCE_DIR}'")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui Widgets Concurrent PrintSupport Svg)

file(GLOB QWT_SOURCES CONFIGURE_DEPENDS "${QWT_SOURCE_DIR}/src/*.cpp")
file(GLOB QWT_HEADERS CONFIGURE_DEPENDS "${QWT_SOURCE_DIR}/src/*.h")
# OpenGL canvases are left out (QwtOpenGL off): glcanvas is Qt 5 only, the OpenGL canvas needs a GPU path.
list(FILTER QWT_SOURCES EXCLUDE REGEX "qwt_plot_(glcanvas|opengl_canvas)\\.cpp$")
list(FILTER QWT_HEADERS EXCLUDE REGEX "qwt_plot_(glcanvas|opengl_canvas)\\.h$")

add_library(qwt SHARED ${QWT_SOURCES} ${QWT_HEADERS})
target_compile_definitions(qwt PRIVATE QWT_MAKEDLL PUBLIC QWT_DLL)
target_include_directories(qwt PUBLIC $<BUILD_INTERFACE:${QWT_SOURCE_DIR}/src> $<INSTALL_INTERFACE:include>)
target_link_libraries(qwt PUBLIC Qt6::Widgets Qt6::Concurrent Qt6::PrintSupport Qt6::Svg)
if(MSVC)
    target_compile_options(qwt PRIVATE /W1 /MP /utf-8)
endif()
set_target_properties(qwt PROPERTIES VERSION ${PROJECT_VERSION} OUTPUT_NAME qwt)

install(TARGETS qwt RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
install(FILES ${QWT_HEADERS} DESTINATION include)
install(FILES "${QWT_SOURCE_DIR}/COPYING" DESTINATION share/qwt RENAME LICENSE-Qwt-1.0.txt)
