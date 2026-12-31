#pragma once

// Project report (v1.0 item 6, UPGRADE_PLAN §5.5): one self-contained, offline HTML file with
// the dataset summary, the recipe steps with row counts, suggestions, saved statistics results, saved dataset comparisons,
// saved model advisor results,
// selected charts (PNG embedded as data URIs plus their underlying values as CSV) and a
// provenance appendix (sources with SHA-256, step output ids, versions, seeds).
// Rendering is a pure function of its input: the caller gathers row counts and chart images in
// a job; the same input gives byte-identical HTML. The markup stays within what QTextDocument
// renders, so the UI can print the same HTML to PDF.

#include <QJsonArray>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "data/rules/Rules.h"
#include <optional>
#include <set>

#include "analytics/Audit.h"
#include "project/ProjectFormat.h"
#include "project/Recipe.h"
#include "project/ReportDiscover.h"
#include "project/Sources.h"

namespace eda::project {

struct ReportColumn {
    std::string name;
    std::string type;          // DuckDB type name
    std::int64_t missing = -1; // -1 = not computed
};

struct ReportChart {
    std::string title;
    std::string note;  // e.g. the sampling badge text
    std::string png;   // PNG bytes; empty = no image
    std::string csv;   // the plotted values (UTF-8 CSV); empty = none
};

struct ReportInput {
    ProjectInfo project;
    std::string generatedUtc;  // ISO-8601 UTC
    std::string appVersion;
    std::string duckdbVersion;
    std::string datasetName;
    std::int64_t datasetRows = -1;
    std::vector<ReportColumn> columns;
    Recipe recipe;
    std::map<std::string, std::int64_t> rowsByOutput;  // step output id -> row count
    std::vector<SourceRecord> sources;
    std::vector<data::rules::Suggestion> suggestions;
    QJsonArray statistics;  // statistics.json entries as saved by the Statistics page
    QJsonArray comparisons; // comparisons.json entries as saved by Compare datasets (v1.1 C2)
    QJsonArray modelResults;    // advisor.json entries as saved by the Model advisor (v1.1 C5)
    QJsonArray pipelines;       // pipelines.json entries (AI week part 3); the report shows the newest 3
    std::string datasetOutput;  // recipe output id of the summarised dataset; "" = not recorded
    std::vector<ReportChart> charts;
    // AI week part 2: the latest data audit of the summarised dataset, without the dismissed findings.
    std::optional<analytics::audit::Result> audit;
    std::set<std::string> auditDismissed;
    // v1.2 U8: the Discover section (clusters, unusual rows, text groups, extracted columns); empty = no section.
    std::vector<ReportTable> discover;
    // v1.3 K4a: the data story (written by a cloud model from the audit's facts, edited and saved by the user);
    // empty = no section. storyBy: "Anthropic, claude-sonnet-5-5".
    std::string story;
    std::string storyBy;
    // v1.5 L2: answers of the analyst the user added (answers.json); empty = no section.
    QJsonArray answers;
};

std::string renderReportHtml(const ReportInput& in);

// A p-value cell (final polish F2): "&lt; 0.001" below 0.001, else 3 decimals, "—" when missing; the
// full value in its tooltip. CSV and JSON exports keep the full precision.
std::string pValueCell(const QJsonValue& p);

}  // namespace eda::project
