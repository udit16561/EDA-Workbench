# eda_analytics: native numerical routines (Eigen) over Arrow data, and the statistics
# engine (DuckDB sufficient statistics + Boost.Math distributions). Qt-free.
find_package(boost_math CONFIG REQUIRED)
eda_add_library(eda_analytics
    SOURCES
        NumericSummary.cpp
        ColumnSummaryService.cpp
        StatMath.cpp
        StatEngine.cpp
        Drift.cpp
        Pca.cpp
        Anomalies.cpp
        Clusters.cpp
        ModelAdvisor.cpp
        SplitCheck.cpp
        Validation.cpp
        Audit.cpp
        Pipeline.cpp
        Insight.cpp
    PUBLIC_DEPS
        eda::eda_core
        eda::eda_data
        ${EDA_ARROW_TARGET}
        Eigen3::Eigen  # v1.2 U1: analytics/Clusters.h holds the fitted sample as an Eigen matrix
    PRIVATE_DEPS
        Boost::math)
