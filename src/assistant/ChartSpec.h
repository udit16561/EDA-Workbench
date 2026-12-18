#pragma once
// v1.1 A5: a chart from a sentence. The model writes one JSON chart spec, constrained by a grammar to the
// gallery's kinds, the aggregates and the dataset's own column names (so a name it invents cannot be
// written). The spec is then checked against the column types (validateChartSpec); a spec that does
// not fit is sent back once with the reason, and a second failure draws nothing. The user sees
// "Assistant made: <spec>" and changes it in the chart's own controls.

#include <optional>

#include <QJsonObject>
#include <string>

#include "assistant/Ask.h"
#include "assistant/ChatBackend.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/charts/Gallery.h"

namespace eda::assistant {

// GBNF: {"kind": …, "x": …, "measures": […], "agg": …, "split": …, "bucket": …} over the card's columns.
std::string chartSpecGrammar(const AskTable& t);
// The same fields as a JSON schema (a cloud model's structured output).
std::string chartSpecSchema(const AskTable& t);
std::string chartSpecSystemPrompt(const AskTable& t);
// The spec in a reply (JSON); nullopt with the reason when it is not one.
std::optional<data::charts::GallerySpec> parseChartSpec(const std::string& reply, std::string* problem = nullptr);
// Does the spec fit the dataset? "" when it does, else the reason (in words the model and the user read).
std::string validateChartSpec(const data::charts::GallerySpec& s, const data::DatasetInfo& ds);
// The spec as the model writes it (parseChartSpec reads it back; a rose's value goes into measures).
QJsonObject chartSpecJson(const data::charts::GallerySpec& s);
// "Column chart: average of sales by shop, split by region"
std::string describeChartSpec(const data::charts::GallerySpec& s);

struct ChartSpecAnswer {
    std::optional<data::charts::GallerySpec> spec;  // set only when it passed validateChartSpec
    std::string reply;                              // the last reply (diagnostics)
    std::string problem;                            // why there is no chart
    bool repaired = false;
    double ms = 0;
};
// `relation`: the dataset's relation; the card is read from it (as Ask does) under the dataset's name.
Result<ChartSpecAnswer> makeChartSpec(IChatBackend& backend, data::Connection& conn, const data::DatasetInfo& ds,
                                      const std::string& request, const CancellationToken* token);

}  // namespace eda::assistant
