# DuckDB is consumed as the official prebuilt release (libduckdb-windows-amd64.zip)
# through its stable C API only. scripts/fetch_duckdb.py downloads it and verifies
# the pinned SHA-256 before extraction.
set(EDA_DUCKDB_VERSION "1.5.6" CACHE STRING "Pinned DuckDB release")
set(EDA_DUCKDB_ROOT "${PROJECT_SOURCE_DIR}/third_party/duckdb-${EDA_DUCKDB_VERSION}"
    CACHE PATH "Directory containing duckdb.h, duckdb.lib and duckdb.dll")

foreach(f duckdb.h duckdb.lib duckdb.dll)
    if(NOT EXISTS "${EDA_DUCKDB_ROOT}/${f}")
        message(FATAL_ERROR "DuckDB file '${f}' not found in ${EDA_DUCKDB_ROOT}. "
                            "Run: python scripts/fetch_duckdb.py")
    endif()
endforeach()

add_library(DuckDB::duckdb SHARED IMPORTED GLOBAL)
set_target_properties(DuckDB::duckdb PROPERTIES
    IMPORTED_LOCATION "${EDA_DUCKDB_ROOT}/duckdb.dll"
    IMPORTED_IMPLIB   "${EDA_DUCKDB_ROOT}/duckdb.lib"
    INTERFACE_INCLUDE_DIRECTORIES "${EDA_DUCKDB_ROOT}"
    # Compile only against the stable, non-deprecated C API surface.
    INTERFACE_COMPILE_DEFINITIONS "DUCKDB_API_NO_DEPRECATED")

# Copy duckdb.dll next to the build outputs so executables and tests run in place.
file(COPY "${EDA_DUCKDB_ROOT}/duckdb.dll" DESTINATION "${CMAKE_BINARY_DIR}/bin")
