#pragma once
// Recipe step params <-> the data layer's specs, shared by the dialogs and the replay without a
// window (project/Replay.h). `name` is the new dataset's display name. (import.csv: Sources.h)

#include <QJsonArray>
#include <QJsonObject>

#include <string>

#include "core/Status.h"
#include "data/transform/Cleaning.h"
#include "data/transform/Anomalies.h"
#include "data/transform/Maps.h"
#include "data/transform/TextExtract.h"
#include "data/transform/TextSimilar.h"
#include "data/transform/Clusters.h"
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

// cluster.assign (v1.2 U1); `trainOnly`: the fit used the train split's rows only (the model advisor reads it)
QJsonObject clusterParams(const data::transform::ClusterSpec& spec, bool trainOnly, const std::string& name);
Result<data::transform::ClusterSpec> clusterSpecFromParams(const QJsonObject& params);
// cluster.pack (v1.2 U1): HDBSCAN or agglomerative from the AI pack
QJsonObject packClusterParams(const data::transform::PackClusterSpec& spec, const std::string& name);
Result<data::transform::PackClusterSpec> packClusterSpecFromParams(const QJsonObject& params);
// anomaly.assign and anomaly.pack (v1.2 U2); `trainOnly` as for clusters
QJsonObject anomalyParams(const data::transform::AnomalySpec& spec, bool trainOnly, const std::string& name);
Result<data::transform::AnomalySpec> anomalySpecFromParams(const QJsonObject& params);
QJsonObject packAnomalyParams(const data::transform::PackAnomalySpec& spec, const std::string& name);
Result<data::transform::PackAnomalySpec> packAnomalySpecFromParams(const QJsonObject& params);
// v1.2 U4: text.extract (features or a pattern out of a text column)
QJsonObject textExtractParams(const data::transform::TextExtractSpec& spec, const std::string& name);
Result<data::transform::TextExtractSpec> textExtractSpecFromParams(const QJsonObject& params);
// v1.2 U3: map.pack (UMAP / t-SNE in the AI pack; the worker's Parquet is read on replay)
// v1.2 U4d: text.neardup (near-duplicate texts by the AI pack)
QJsonObject nearDupParams(const data::transform::NearDupSpec& spec, const std::string& name);
Result<data::transform::NearDupSpec> nearDupSpecFromParams(const QJsonObject& params);
QJsonObject logTemplatesParams(const data::transform::LogTemplatesSpec& spec, const std::string& name);  // v1.2 U5
Result<data::transform::LogTemplatesSpec> logTemplatesSpecFromParams(const QJsonObject& params);
// v1.2 U4f: text.fields (fields filled by the Assistant). `fields` keeps each field's name, type,
// description and allowed values (so the step can be run again), the spec only names and types.
QJsonObject textFieldsParams(const std::string& column, const QJsonArray& fields, int maxRows, const std::string& name);
Result<data::transform::TextFieldsSpec> textFieldsSpecFromParams(const QJsonObject& params);
QJsonObject packMapParams(const data::transform::PackMapSpec& spec, const std::string& name);
Result<data::transform::PackMapSpec> packMapSpecFromParams(const QJsonObject& params);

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
