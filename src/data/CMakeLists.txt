# miniz 3.1.2 (MIT, third_party/miniz-3.1.2, unmodified): zip reading for .xlsx sources.
enable_language(C)
add_library(eda_miniz STATIC ${PROJECT_SOURCE_DIR}/third_party/miniz-3.1.2/miniz.c)
target_include_directories(eda_miniz PUBLIC ${PROJECT_SOURCE_DIR}/third_party/miniz-3.1.2)
target_compile_definitions(eda_miniz PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(eda_miniz PRIVATE /W0)
endif()

# eda_data: DuckDB (stable C API), Arrow bridge/IPC, dataset catalog, preview paging,
# synthetic fixtures. Qt-free.
eda_add_library(eda_data
    SOURCES
        duckdb/DuckDb.cpp
        duckdb/SqlGate.cpp duckdb/SqlGate.h
        arrow/ArrowBridge.cpp
        arrow/ArrowIpc.cpp
        catalog/DatasetCatalog.cpp
        charts/CategoryCharts.cpp
        charts/ChartData.cpp
        charts/Gallery.cpp charts/Gallery.h
        charts/Trends.cpp charts/Trends.h
        charts/EventMarkers.cpp charts/EventMarkers.h
        rules/EnergyPack.cpp
        samples/Samples.cpp
        rules/Rules.cpp
        transform/Windows.cpp
        transform/Sample.cpp
        transform/Cleaning.cpp
        transform/Join.cpp
        transform/LabelIssues.cpp
        transform/LabelRules.cpp
        transform/Pca.cpp
        transform/Anomalies.cpp
        transform/Maps.cpp
        transform/TextExtract.cpp
        transform/TextSimilar.cpp
        transform/TextHealth.cpp
        transform/Clusters.cpp
        transform/Splits.cpp
        transform/TextGroups.cpp
        catalog/ColumnProfile.cpp
        catalog/Approx.cpp
        catalog/Overview.cpp
        catalog/PreviewPage.cpp
        import/CsvImport.cpp
        import/CsvSniffer.cpp
        import/MultiFile.cpp
        import/SourceTables.cpp
        import/Xlsx.cpp
        synthetic/SyntheticScada.cpp
    PUBLIC_DEPS
        eda::eda_core
        DuckDB::duckdb
        ${EDA_ARROW_TARGET}
    PRIVATE_DEPS
        eda_miniz
        unofficial::sqlite3::sqlite3)
