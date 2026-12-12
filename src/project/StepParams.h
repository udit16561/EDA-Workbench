#pragma once
// Recipe step params <-> the data layer's specs, shared by the dialogs and the replay without a
// window (project/Replay.h). `name` is the new dataset's display name. (import.csv: Sources.h)

#include <QJsonObject>

#include <string>

#include "core/Status.h"
#include "data/transform/Cleaning.h"
#include "data/transform/Join.h"
#include "data/transform/LabelRules.h"
#include "data/transform/Pca.h"
#include "data/transform/Splits.h"
#include "data/transform/Windows.h"

namespace eda::project {

// clean.column
QJsonObject cleanParams(const data::transform::CleanSpec& spec, const std::string& name);
Result<data::transform::CleanSpec> cleanSpecFromParams(const QJsonObject& params);

// window.fixed
QJsonObject windowParams(const data::transform::WindowSpec& spec, const std::string& name);
Result<data::transform::WindowSpec> windowSpecFromParams(const QJsonObject& params);

// join.tables
QJsonObject joinParams(const data::transform::JoinSpec& spec, const std::string& name);
Result<data::transform::JoinSpec> joinSpecFromParams(const QJsonObject& params);

// pca.scores
QJsonObject pcaParams(const data::transform::PcaSpec& spec, const std::string& name);
Result<data::transform::PcaSpec> pcaSpecFromParams(const QJsonObject& params);

// split.assign
QJsonObject splitParams(const data::transform::SplitSpec& spec, const std::string& name);
Result<data::transform::SplitSpec> splitSpecFromParams(const QJsonObject& params);

// label.functions
QJsonObject labelRulesParams(const std::vector<data::transform::LabelRule>& rules, const std::string& name);
Result<std::vector<data::transform::LabelRule>> labelRulesFromParams(const QJsonObject& params);

// label.rows
QJsonObject reviewParams(const std::vector<data::transform::ReviewDecision>& decisions, const std::string& name);
Result<std::vector<data::transform::ReviewDecision>> reviewFromParams(const QJsonObject& params);

}  // namespace eda::project
