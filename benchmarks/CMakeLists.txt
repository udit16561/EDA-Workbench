add_executable(eda_bench main.cpp Scenarios.cpp Scenarios.h BudgetFile.h)
target_link_libraries(eda_bench PRIVATE eda::eda_data eda::eda_analytics eda::compiler_options)

if(EDA_BUILD_UI)
    add_executable(eda_ui_bench ui_bench.cpp)
    target_link_libraries(eda_ui_bench PRIVATE eda::eda_ui eda::compiler_options)
endif()

if(EDA_BUILD_UI)
    # Phase V gate: chart interaction latency at 5M rows, low-spec profile (dev_loop -Mode bench5m).
    add_executable(eda_chart_bench chart_bench.cpp)
    target_link_libraries(eda_chart_bench PRIVATE eda::eda_ui eda::compiler_options)
endif()

if(EDA_BUILD_UI)
    # Test week T2: latency of every feature at 5M rows, low-spec profile (dev_loop -Mode benchfeatures).
    add_executable(eda_feature_bench feature_bench.cpp BudgetFile.h)
    target_link_libraries(eda_feature_bench PRIVATE eda::eda_ui eda_miniz eda::compiler_options)
    target_compile_definitions(eda_feature_bench PRIVATE EDA_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
endif()
