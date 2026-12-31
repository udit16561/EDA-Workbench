# eda_ui: Qt Widgets presentation layer. Depends on the Qt-free modules, never the reverse.
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
eda_add_library(eda_ui
    SOURCES
        JobController.cpp JobController.h
        QueryTableModel.cpp QueryTableModel.h
        JobListModel.cpp JobListModel.h
        MetricsMonitor.cpp MetricsMonitor.h
        DataPage.cpp DataPage.h
        OverviewPage.cpp OverviewPage.h
        AuditPanel.cpp AuditPanel.h
        PipelineDialog.cpp PipelineDialog.h
        HelpDialog.cpp HelpDialog.h
        MainWindowAudit.cpp
        HeaderCards.cpp HeaderCards.h
        AnswerPage.cpp AnswerPage.h
        ExplorePage.cpp ExplorePage.h
        DashboardModel.cpp DashboardModel.h
        DashboardView.cpp DashboardView.h
        StatisticsPage.cpp StatisticsPage.h
        SuggestionsPanel.cpp SuggestionsPanel.h
        charts/ChartBackend.cpp charts/ChartBackend.h
        charts/ChartStyle.cpp charts/ChartStyle.h
        charts/ChartView.cpp charts/ChartView.h
        charts/CategoryViews.cpp charts/CategoryViews.h
        charts/ChartFormat.cpp charts/ChartFormat.h
        charts/ChartStyles.cpp charts/ChartStyles.h
        charts/GalleryChart.cpp charts/GalleryChart.h
        charts/DecompositionView.cpp charts/DecompositionView.h
        charts/SlicerView.cpp charts/SlicerView.h
        AssistantPanel.cpp AssistantPanel.h
        Tour.cpp Tour.h
        ChartGallery.cpp ChartGallery.h
        FormatPane.cpp FormatPane.h
        charts/CorrelationView.cpp charts/CorrelationView.h
        charts/DensityView.cpp charts/DensityView.h
        charts/EventDialog.cpp charts/EventDialog.h
        charts/HistogramView.cpp charts/HistogramView.h
        charts/SelectionModel.cpp charts/SelectionModel.h
        charts/TimeSeriesExplorer.cpp charts/TimeSeriesExplorer.h
        ImportWizard.cpp ImportWizard.h
        JobsPage.cpp JobsPage.h
        LongJobDialog.cpp LongJobDialog.h
        SyntheticDataDialog.cpp SyntheticDataDialog.h
        WindowDialog.cpp WindowDialog.h
        CleanDialog.cpp CleanDialog.h
        JoinDialog.cpp JoinDialog.h
        CompareDialog.cpp CompareDialog.h
        LabelRulesDialog.cpp LabelRulesDialog.h
        PcaDialog.cpp PcaDialog.h
        AnomaliesView.cpp AnomaliesView.h
        AnomalyDialog.cpp AnomalyDialog.h
        MapDialog.cpp MapDialog.h MapView.cpp MapView.h
        TextView.cpp TextView.h
        TextHealthView.cpp TextHealthView.h
        FieldsDialog.cpp FieldsDialog.h
        LogsView.cpp LogsView.h
        ClusterDialog.cpp ClusterDialog.h
        DiscoverPage.cpp DiscoverPage.h
        SplitDialog.cpp SplitDialog.h
        ValidationDialog.cpp ValidationDialog.h
        ModelAdvisorDialog.cpp ModelAdvisorDialog.h
        ReviewDialog.cpp ReviewDialog.h
        TextGroupsView.cpp TextGroupsView.h
        MainWindow.cpp MainWindow.h
        Panels.cpp Panels.h
        WorkflowRail.cpp WorkflowRail.h
        CommandPalette.cpp CommandPalette.h
        StartPage.cpp StartPage.h
        EmptyState.cpp EmptyState.h
        ChartPanel.cpp ChartPanel.h
        ProjectSettingsDialog.cpp ProjectSettingsDialog.h
        EnergyPackSettings.cpp EnergyPackSettings.h
        SourceImportDialog.cpp SourceImportDialog.h
        AnalysisSettings.cpp
        DiagnosticsDialog.cpp DiagnosticsDialog.h
        SelfCheck.cpp SelfCheck.h
        Region.cpp Region.h
        AppearanceDialog.cpp AppearanceDialog.h
        ThemeEditorDialog.cpp ThemeEditorDialog.h
        AiSettingsDialog.cpp AiSettingsDialog.h
        WhatsNewDialog.cpp WhatsNewDialog.h
        FlowLayout.cpp FlowLayout.h
        SaveFile.cpp SaveFile.h
        Theme.cpp Theme.h
        theme/Tokens.cpp theme/Tokens.h
        theme/PlotStyle.cpp theme/PlotStyle.h
        theme/Motion.cpp theme/Motion.h
        Icons.cpp Icons.h
        icons/icons.qrc
        fonts.qrc
    PUBLIC_DEPS
        eda::eda_core
        eda::eda_data
        eda::eda_analytics
        eda::eda_project
        Qwt::qwt
        eda::eda_workers
        eda::eda_assistant
        Qt6::Widgets
        Qt6::Svg)
if(WIN32)
    target_link_libraries(eda_ui PUBLIC dwmapi)  # v1.4 S4: the Mica backdrop (Theme.cpp)
endif()
