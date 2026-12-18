# eda_project: the .edaproj project folder (project.json, recipe.json, sources.json; UPGRADE_PLAN §5.1).
# Qt6::Core only (QJsonDocument, QSaveFile for atomic writes, QCryptographicHash); no GUI.
# eda_data provides the CSV import spec that import.csv recipe steps store.
# eda_analytics checks the validation rules of a replay (RunValidation.h).
# eda_workers runs the text grouping and PDF steps of a replay (Replay.h).
set(CMAKE_AUTORCC ON)  # pipeline_code.qrc: the worker's pipeline_core.py, exported with pipelines
eda_add_library(eda_project
    SOURCES
        JsonIo.cpp
        ModelResults.cpp
        AuditFile.cpp
        PipelineResults.cpp
        PipelineExport.cpp
        pipeline_code.qrc
        ProjectFormat.cpp
        ProjectLock.cpp
        ProjectSession.cpp
        Recipe.cpp
        RecipeExport.cpp
        Replay.cpp
        RunValidation.cpp
        Report.cpp
        ReportDiscover.cpp
        Sources.cpp
        StepParams.cpp
    PUBLIC_DEPS
        eda::eda_core
        eda::eda_data
        eda::eda_analytics
        eda::eda_workers
        Qt6::Core)
