# eda_assistant: Tier 1 local assistant (docs/AI_FEATURES.md §6): llama-server supervisor, chat over
# loopback HTTP (WinHTTP), grounding checks, Explain and Recommend. Qt Core JSON only; no GUI.
set(CMAKE_AUTORCC ON)  # assistant.qrc: assets/assistant/playbook.md
eda_add_library(eda_assistant
    SOURCES
        assistant.qrc
        Grounding.cpp
        Assistant.cpp
        Ask.cpp ChartSpec.cpp
        LlamaServer.cpp
        Install.cpp
        Help.cpp
    PUBLIC_DEPS
        eda::eda_core
        eda::eda_data
        eda::eda_analytics
        eda::eda_workers
        Qt6::Core
    PRIVATE_DEPS
        winhttp
        ws2_32
        bcrypt
        eda_miniz)
