#pragma once
// v1.3 K4b (cloud extra, Settings > AI > Cloud extras): the Assistant with read-only tools. The model may
// call run_sql (the same SQL gate as Ask: one read-only query on the dataset's view, at most 20 rows back),
// column_profile (counts, missing, distinct, range or the most common values), and three proposals that
// change nothing: propose_chart (checked like Chart from a sentence), propose_discover (checked like the
// Discover intent) and propose_step (a recipe step in words). At most 6 tool calls; every call and its
// result are kept in the trace the panel shows. Tool arguments are untrusted: parsed and checked here.
// Row values go back to the model, so the loop is data-sharing level 3 (asked once per project) and every
// column a tool read is named in the request, so a sensitive one is refused before anything is sent.

#include <optional>
#include <string>
#include <vector>

#include "assistant/Ask.h"
#include "assistant/ChatBackend.h"
#include "assistant/DiscoverIntent.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/charts/Gallery.h"

namespace eda::assistant {

inline constexpr int kMaxToolCalls = 6;
inline constexpr std::size_t kToolRows = 20;  // rows of a run_sql result sent back

struct ToolTrace {
    std::string tool;
    std::string arguments;  // as the model wrote them (shown, never run as is)
    std::string result;     // what went back to the model
    bool refused = false;   // the gate or a check said no
};

struct ToolAnswer {
    std::string text;  // the model's answer (plain text)
    std::vector<ToolTrace> trace;
    std::optional<data::charts::GallerySpec> chart;  // propose_chart, checked
    std::optional<DiscoverIntent> discover;          // propose_discover, checked
    std::string step;                                // propose_step, in words
    bool limitReached = false;
};

std::vector<ToolDef> assistantTools();
// One tool call against the dataset's view `table` (run by the loop; exposed for tests). `read` collects the
// columns the call read.
ToolTrace runTool(const ToolCall& call, data::Connection& conn, const AskTable& table, const data::DatasetInfo& ds, ToolAnswer& answer,
                  std::vector<std::string>& read, const data::ExecuteOptions& exec = {});

Result<ToolAnswer> askWithTools(IChatBackend& backend, data::Connection& conn, const data::DatasetInfo& ds, const std::string& question,
                                const CancellationToken* token);

}  // namespace eda::assistant
