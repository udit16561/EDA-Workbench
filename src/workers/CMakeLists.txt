# eda_workers: native client for the optional out-of-process Python ML worker.
# Depends on Qt6::Core only (QJsonDocument for the manifest/result contract); no GUI.
eda_add_library(eda_workers
    SOURCES
        ResourceBudget.cpp
        WorkerProcess.cpp
        WorkerClient.cpp
        WorkerCheck.cpp
        TextGroupJob.cpp
        ModelCompare.cpp
        PipelineRun.cpp
    PUBLIC_DEPS
        eda::eda_core
        eda::eda_data
        eda::eda_analytics
        Qt6::Core)
