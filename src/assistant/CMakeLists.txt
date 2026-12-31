# eda_assistant: Tier 1 local assistant (docs/AI_FEATURES.md §6): llama-server supervisor, chat over
# loopback HTTP (WinHTTP), grounding checks, Explain and Recommend. Qt Core JSON only; no GUI.
# v1.3: cloud providers with the user's own key through AiClient (Qt Network, Schannel), AiRouter.
set(CMAKE_AUTORCC ON)  # assistant.qrc: assets/assistant/playbook.md
eda_add_library(eda_assistant
    SOURCES
        assistant.qrc
        Grounding.cpp
        Assistant.cpp
        Ask.cpp ChartSpec.cpp FieldExtract.cpp DiscoverIntent.cpp ToolAssistant.cpp Analyst.cpp
        LlamaServer.cpp
        Install.cpp
        Help.cpp
        AiPresets.cpp AiClient.cpp CloudProvider.cpp AiRouter.cpp
    PUBLIC_DEPS
        eda::eda_core
        eda::eda_data
        eda::eda_analytics
        eda::eda_workers
        Qt6::Core
    PRIVATE_DEPS
        Qt6::Network  # v1.3 K1: AiClient only (cloud AI with the user's own key, ADR-017)
        advapi32      # Credential Manager (CredWriteW / CredReadW)
        winhttp
        ws2_32
        bcrypt
        eda_miniz)
