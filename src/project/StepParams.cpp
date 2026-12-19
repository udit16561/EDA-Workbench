#include "project/StepParams.h"

#include <QJsonArray>

namespace eda::project {
using data::transform::CleanSpec;
using data::transform::JoinSpec;
using data::transform::LabelRule;
using data::transform::PcaSpec;
using data::transform::ReviewDecision;
using data::transform::SplitSpec;
using data::transform::WindowSpec;

QJsonObject joinParams(const JoinSpec& spec, const std::string& name) {
    QJsonArray keys;
    for (const auto& [a, b] : spec.keys) keys.append(QJsonObject{{"left", QString::fromStdString(a)}, {"right", QString::fromStdString(b)}});
    QJsonObject p{{"type", QString::fromStdString(spec.type)}, {"keys", keys}, {"name", QString::fromStdString(name)}};
    if (spec.asof)
        p.insert("asof", QJsonObject{{"left_time", QString::fromStdString(spec.asof->leftTime)},
                                     {"right_time", QString::fromStdString(spec.asof->rightTime)},
                                     {"direction", QString::fromStdString(spec.asof->direction)},
                                     {"tolerance_s", spec.asof->toleranceSeconds}});
    return p;
}

Result<JoinSpec> joinSpecFromParams(const QJsonObject& p) {
    JoinSpec s;
    s.type = p.value("type").toString().toStdString();
    for (const auto& v : p.value("keys").toArray()) {
        const QJsonObject o = v.toObject();
        if (!o.value("left").isString() || !o.value("right").isString()) return Status{ErrorCode::InvalidArgument, "join.tables: a key needs left and right"};
        s.keys.push_back({o.value("left").toString().toStdString(), o.value("right").toString().toStdString()});
    }
    if (p.contains("asof")) {
        const QJsonObject a = p.value("asof").toObject();
        if (!a.value("left_time").isString() || !a.value("right_time").isString())
            return Status{ErrorCode::InvalidArgument, "join.tables: a join by time needs left_time and right_time"};
        s.asof = data::transform::AsOfSpec{a.value("left_time").toString().toStdString(), a.value("right_time").toString().toStdString(),
                                           a.value("direction").toString("backward").toStdString(), a.value("tolerance_s").toDouble(0)};
    }
    return s;
}

QJsonObject cleanParams(const CleanSpec& s, const std::string& name) {
    QJsonObject p{{"action", QString::fromStdString(s.action)}, {"column", QString::fromStdString(s.column)}, {"name", QString::fromStdString(name)}};
    if (s.action == "sentinel" || s.action == "text_boilerplate") {
        QJsonArray v;
        for (const auto& x : s.values) v.append(QString::fromStdString(x));
        p.insert("values", v);
    } else if (s.action == "unit") {
        p.insert("from", QString::fromStdString(s.fromUnit));
        p.insert("to", QString::fromStdString(s.toUnit));
    } else if (s.action == "outlier_flag") {
        p.insert("method", QString::fromStdString(s.method));
        p.insert("k", s.k);
    } else if (s.action == "mask" || s.action == "text_dedupe") {
        p.insert("method", QString::fromStdString(s.method));
    } else if (s.action == "text_drop_empty") {
        p.insert("k", s.k);
    } else if (s.action == "spelling") {
        QJsonArray m;
        for (const auto& [a, b] : s.mapping) m.append(QJsonObject{{"from", QString::fromStdString(a)}, {"to", QString::fromStdString(b)}});
        p.insert("mapping", m);
    }
    return p;
}

Result<CleanSpec> cleanSpecFromParams(const QJsonObject& p) {
    CleanSpec s;
    s.action = p.value("action").toString().toStdString();
    s.column = p.value("column").toString().toStdString();
    for (const auto& v : p.value("values").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "clean.column: values must be texts"};
        s.values.push_back(v.toString().toStdString());
    }
    s.fromUnit = p.value("from").toString().toStdString();
    s.toUnit = p.value("to").toString().toStdString();
    if (p.contains("method")) s.method = p.value("method").toString().toStdString();
    if (p.contains("k")) s.k = p.value("k").toDouble();
    for (const auto& v : p.value("mapping").toArray()) {
        const QJsonObject o = v.toObject();
        if (!o.value("from").isString() || !o.value("to").isString()) return Status{ErrorCode::InvalidArgument, "clean.column: a spelling needs from and to"};
        s.mapping.push_back({o.value("from").toString().toStdString(), o.value("to").toString().toStdString()});
    }
    return s;
}

QJsonObject windowParams(const WindowSpec& spec, const std::string& name) {
    QJsonArray sig;
    for (const auto& s : spec.signalColumns) sig.append(QString::fromStdString(s));
    QJsonObject p{{"time", QString::fromStdString(spec.time)},
                  {"signals", sig},
                  {"length", spec.length},
                  {"stride", spec.stride},
                  {"name", QString::fromStdString(name)}};
    if (!spec.entity.empty()) p.insert("entity", QString::fromStdString(spec.entity));
    return p;
}

Result<WindowSpec> windowSpecFromParams(const QJsonObject& p) {
    WindowSpec s;
    s.entity = p.value("entity").toString().toStdString();
    s.time = p.value("time").toString().toStdString();
    for (const auto& v : p.value("signals").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "window.fixed: signals must be column names"};
        s.signalColumns.push_back(v.toString().toStdString());
    }
    const double len = p.value("length").toDouble(-1), stride = p.value("stride").toDouble(-1);
    if (len != static_cast<int>(len) || stride != static_cast<int>(stride))
        return Status{ErrorCode::InvalidArgument, "window.fixed: length and stride must be whole numbers"};
    s.length = static_cast<int>(len);
    s.stride = static_cast<int>(stride);
    return s;
}

namespace {
// Numbers as text with 17 digits: exact, and always written the same way. A JSON number can be
// written differently after it was read (1e16), and then the step's id would no longer match.
QJsonArray numberArray(const std::vector<double>& values) {
    QJsonArray a;
    for (double v : values) a.append(QString::number(v, 'g', 17));
    return a;
}

Result<std::vector<double>> numbersFrom(const QJsonValue& value, const char* op = "pca.scores: center, scale and weights") {
    std::vector<double> out;
    for (const auto& v : value.toArray()) {
        bool ok = false;
        out.push_back(v.toString().toDouble(&ok));
        if (!ok) return Status{ErrorCode::InvalidArgument, std::string(op) + " must be numbers (as text)"};
    }
    return out;
}
}  // namespace

QJsonObject pcaParams(const PcaSpec& s, const std::string& name) {
    QJsonArray columns, weights;
    for (const auto& c : s.columns) columns.append(QString::fromStdString(c));
    for (const auto& w : s.weights) weights.append(numberArray(w));
    return {{"columns", columns}, {"center", numberArray(s.center)}, {"scale", numberArray(s.scale)}, {"weights", weights},
            {"name", QString::fromStdString(name)}};
}

Result<PcaSpec> pcaSpecFromParams(const QJsonObject& p) {
    PcaSpec s;
    for (const auto& v : p.value("columns").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "pca.scores: columns must be column names"};
        s.columns.push_back(v.toString().toStdString());
    }
    EDA_ASSIGN_OR_RETURN(s.center, numbersFrom(p.value("center")));
    EDA_ASSIGN_OR_RETURN(s.scale, numbersFrom(p.value("scale")));
    for (const auto& v : p.value("weights").toArray()) {
        EDA_ASSIGN_OR_RETURN(std::vector<double> w, numbersFrom(v));
        s.weights.push_back(std::move(w));
    }
    return s;
}

QJsonObject clusterParams(const data::transform::ClusterSpec& s, bool trainOnly, const std::string& name) {
    QJsonArray columns, centers;
    for (const auto& c : s.columns) columns.append(QString::fromStdString(c));
    for (const auto& c : s.centers) centers.append(numberArray(c));
    QJsonObject p{{"method", QString::fromLatin1(data::transform::clusterMethodId(s.method))},
                  {"columns", columns},
                  {"center", numberArray(s.center)},
                  {"scale", numberArray(s.scale)},
                  {"centers", centers},
                  {"fit_rows", trainOnly ? "train" : "all"},
                  {"name", QString::fromStdString(name)}};
    if (s.method == data::transform::ClusterMethod::Mixture) {
        QJsonArray variances;
        for (const auto& v : s.variances) variances.append(numberArray(v));
        p.insert("variances", variances);
        p.insert("weights", numberArray(s.weights));
    }
    return p;
}

Result<data::transform::ClusterSpec> clusterSpecFromParams(const QJsonObject& p) {
    data::transform::ClusterSpec s;
    EDA_ASSIGN_OR_RETURN(s.method, data::transform::clusterMethodFrom(p.value("method").toString().toStdString()));
    for (const auto& v : p.value("columns").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "cluster.assign: columns must be column names"};
        s.columns.push_back(v.toString().toStdString());
    }
    const char* what = "cluster.assign: centers, scales, variances and shares";
    EDA_ASSIGN_OR_RETURN(s.center, numbersFrom(p.value("center"), what));
    EDA_ASSIGN_OR_RETURN(s.scale, numbersFrom(p.value("scale"), what));
    for (const auto& v : p.value("centers").toArray()) {
        EDA_ASSIGN_OR_RETURN(std::vector<double> c, numbersFrom(v, what));
        s.centers.push_back(std::move(c));
    }
    for (const auto& v : p.value("variances").toArray()) {
        EDA_ASSIGN_OR_RETURN(std::vector<double> c, numbersFrom(v, what));
        s.variances.push_back(std::move(c));
    }
    EDA_ASSIGN_OR_RETURN(s.weights, numbersFrom(p.value("weights"), what));
    return s;
}

QJsonObject packClusterParams(const data::transform::PackClusterSpec& s, const std::string& name) {
    QJsonArray columns;
    for (const auto& c : s.columns) columns.append(QString::fromStdString(c));
    QJsonObject p{{"method", QString::fromLatin1(data::transform::packClusterMethodId(s.method))},
                  {"columns", columns},
                  {"center", numberArray(s.center)},
                  {"scale", numberArray(s.scale)},
                  {"seed", s.seed},
                  {"fit_rows", s.trainOnly ? "train" : "all"},
                  {"name", QString::fromStdString(name)}};
    if (s.method == data::transform::PackClusterMethod::Agglomerative) p.insert("k", s.k);
    else if (s.method == data::transform::PackClusterMethod::Dbscan) {
        p.insert("eps", s.eps);
        p.insert("min_samples", s.minSamples);
    } else p.insert("min_cluster_size", s.minClusterSize);
    return p;
}

Result<data::transform::PackClusterSpec> packClusterSpecFromParams(const QJsonObject& p) {
    data::transform::PackClusterSpec s;
    EDA_ASSIGN_OR_RETURN(s.method, data::transform::packClusterMethodFrom(p.value("method").toString().toStdString()));
    for (const auto& v : p.value("columns").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "cluster.pack: columns must be column names"};
        s.columns.push_back(v.toString().toStdString());
    }
    const char* what = "cluster.pack: centers and scales";
    EDA_ASSIGN_OR_RETURN(s.center, numbersFrom(p.value("center"), what));
    EDA_ASSIGN_OR_RETURN(s.scale, numbersFrom(p.value("scale"), what));
    s.k = p.value("k").toInt(3);
    s.minClusterSize = p.value("min_cluster_size").toInt(0);
    s.eps = p.value("eps").toDouble(0);
    s.minSamples = p.value("min_samples").toInt(0);
    s.seed = p.value("seed").toInt(42);
    s.trainOnly = p.value("fit_rows").toString() == QLatin1String("train");
    return s;
}

QJsonObject anomalyParams(const data::transform::AnomalySpec& s, bool trainOnly, const std::string& name) {
    QJsonArray columns;
    for (const auto& c : s.columns) columns.append(QString::fromStdString(c));
    QJsonObject p{{"method", QString::fromLatin1(data::transform::anomalyMethodId(s.method))},
                  {"columns", columns},
                  {"center", numberArray(s.center)},
                  {"scale", numberArray(s.scale)},
                  {"threshold", QString::number(s.threshold, 'g', 17)},
                  {"contamination", s.contamination},
                  {"fit_rows", trainOnly ? "train" : "all"},
                  {"name", QString::fromStdString(name)}};
    if (s.method == data::transform::AnomalyMethod::Mahalanobis) {
        QJsonArray m;
        for (const auto& row : s.precision) m.append(numberArray(row));
        p.insert("precision", m);
    }
    return p;
}

Result<data::transform::AnomalySpec> anomalySpecFromParams(const QJsonObject& p) {
    data::transform::AnomalySpec s;
    EDA_ASSIGN_OR_RETURN(s.method, data::transform::anomalyMethodFrom(p.value("method").toString().toStdString()));
    for (const auto& v : p.value("columns").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "anomaly.assign: columns must be column names"};
        s.columns.push_back(v.toString().toStdString());
    }
    const char* what = "anomaly.assign: centers, scales, the matrix and the threshold";
    EDA_ASSIGN_OR_RETURN(s.center, numbersFrom(p.value("center"), what));
    EDA_ASSIGN_OR_RETURN(s.scale, numbersFrom(p.value("scale"), what));
    for (const auto& v : p.value("precision").toArray()) {
        EDA_ASSIGN_OR_RETURN(std::vector<double> row, numbersFrom(v, what));
        s.precision.push_back(std::move(row));
    }
    bool ok = false;
    s.threshold = p.value("threshold").toString().toDouble(&ok);
    if (!ok) return Status{ErrorCode::InvalidArgument, std::string(what) + " must be numbers (as text)"};
    s.contamination = p.value("contamination").toDouble();
    return s;
}

QJsonObject packAnomalyParams(const data::transform::PackAnomalySpec& s, const std::string& name) {
    QJsonArray columns;
    for (const auto& c : s.columns) columns.append(QString::fromStdString(c));
    return {{"method", QString::fromLatin1(data::transform::packAnomalyMethodId(s.method))},
            {"columns", columns},
            {"center", numberArray(s.center)},
            {"scale", numberArray(s.scale)},
            {"contamination", s.contamination},
            {"seed", s.seed},
            {"fit_rows", s.trainOnly ? "train" : "all"},
            {"name", QString::fromStdString(name)}};
}

Result<data::transform::PackAnomalySpec> packAnomalySpecFromParams(const QJsonObject& p) {
    data::transform::PackAnomalySpec s;
    EDA_ASSIGN_OR_RETURN(s.method, data::transform::packAnomalyMethodFrom(p.value("method").toString().toStdString()));
    for (const auto& v : p.value("columns").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "anomaly.pack: columns must be column names"};
        s.columns.push_back(v.toString().toStdString());
    }
    const char* what = "anomaly.pack: centers and scales";
    EDA_ASSIGN_OR_RETURN(s.center, numbersFrom(p.value("center"), what));
    EDA_ASSIGN_OR_RETURN(s.scale, numbersFrom(p.value("scale"), what));
    s.contamination = p.value("contamination").toDouble();
    s.seed = p.value("seed").toInt(42);
    s.trainOnly = p.value("fit_rows").toString() == QLatin1String("train");
    return s;
}

QJsonObject textExtractParams(const data::transform::TextExtractSpec& s, const std::string& name) {
    QJsonObject p{{"column", QString::fromStdString(s.column)}, {"kind", QString::fromStdString(s.kind)}, {"name", QString::fromStdString(name)}};
    if (s.kind == "features") {
        QJsonArray features;
        for (const auto& f : s.features) features.append(QString::fromStdString(f));
        p.insert("features", features);
    } else {
        p.insert("pattern", QString::fromStdString(s.pattern));
        p.insert("output", QString::fromStdString(s.output));
        if (s.pattern == "own") {
            p.insert("regex", QString::fromStdString(s.regex));
            p.insert("type", QString::fromStdString(s.type));
        }
    }
    return p;
}

Result<data::transform::TextExtractSpec> textExtractSpecFromParams(const QJsonObject& p) {
    data::transform::TextExtractSpec s;
    s.column = p.value("column").toString().toStdString();
    s.kind = p.value("kind").toString().toStdString();
    for (const auto& v : p.value("features").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "text.extract: features must be names"};
        s.features.push_back(v.toString().toStdString());
    }
    s.pattern = p.value("pattern").toString().toStdString();
    s.output = p.value("output").toString().toStdString();
    s.regex = p.value("regex").toString().toStdString();
    s.type = p.value("type").toString(QStringLiteral("text")).toStdString();
    return s;
}

QJsonObject nearDupParams(const data::transform::NearDupSpec& s, const std::string& name) {
    return {{"column", QString::fromStdString(s.column)}, {"threshold", s.threshold}, {"model", "minilm-l6-v2"}, {"name", QString::fromStdString(name)}};
}

Result<data::transform::NearDupSpec> nearDupSpecFromParams(const QJsonObject& p) {
    data::transform::NearDupSpec s;
    s.column = p.value("column").toString().toStdString();
    s.threshold = p.value("threshold").toDouble(0.95);
    if (s.column.empty()) return Status{ErrorCode::InvalidArgument, "text.neardup: no column"};
    return s;
}

QJsonObject logTemplatesParams(const data::transform::LogTemplatesSpec& s, const std::string& name) {
    return {{"column", QString::fromStdString(s.column)}, {"similarity", s.similarity}, {"params", s.params}, {"name", QString::fromStdString(name)}};
}

Result<data::transform::LogTemplatesSpec> logTemplatesSpecFromParams(const QJsonObject& p) {
    data::transform::LogTemplatesSpec s;
    s.column = p.value("column").toString().toStdString();
    s.similarity = p.value("similarity").toDouble(0.4);
    s.params = p.value("params").toInt(4);
    if (s.column.empty()) return Status{ErrorCode::InvalidArgument, "log.templates: no column"};
    return s;
}

QJsonObject textFieldsParams(const std::string& column, const QJsonArray& fields, int maxRows, const std::string& name) {
    return {{"column", QString::fromStdString(column)}, {"fields", fields}, {"max_rows", maxRows}, {"name", QString::fromStdString(name)}};
}

Result<data::transform::TextFieldsSpec> textFieldsSpecFromParams(const QJsonObject& p) {
    data::transform::TextFieldsSpec s;
    s.column = p.value("column").toString().toStdString();
    s.maxRows = p.value("max_rows").toInt(data::transform::kDefaultFieldRows);
    for (const auto& v : p.value("fields").toArray()) {
        const QJsonObject f = v.toObject();
        if (!f.value("name").isString()) return Status{ErrorCode::InvalidArgument, "text.fields: a field without a name"};
        s.fields.emplace_back(f.value("name").toString().toStdString(), f.value("type").toString(QStringLiteral("text")).toStdString());
    }
    if (s.column.empty() || s.fields.empty()) return Status{ErrorCode::InvalidArgument, "text.fields: no column or no fields"};
    return s;
}

QJsonObject packMapParams(const data::transform::PackMapSpec& s, const std::string& name) {
    QJsonArray columns;
    for (const auto& c : s.columns) columns.append(QString::fromStdString(c));
    return {{"method", QString::fromLatin1(data::transform::packMapMethodId(s.method))},
            {"columns", columns},
            {"center", numberArray(s.center)},
            {"scale", numberArray(s.scale)},
            {"neighbors", s.neighbors},
            {"perplexity", s.perplexity},
            {"seed", s.seed},
            {"fit_rows", s.trainOnly ? "train" : "all"},
            {"name", QString::fromStdString(name)}};
}

Result<data::transform::PackMapSpec> packMapSpecFromParams(const QJsonObject& p) {
    data::transform::PackMapSpec s;
    EDA_ASSIGN_OR_RETURN(s.method, data::transform::packMapMethodFrom(p.value("method").toString().toStdString()));
    for (const auto& v : p.value("columns").toArray()) {
        if (!v.isString()) return Status{ErrorCode::InvalidArgument, "map.pack: columns must be column names"};
        s.columns.push_back(v.toString().toStdString());
    }
    const char* what = "map.pack: centers and scales";
    EDA_ASSIGN_OR_RETURN(s.center, numbersFrom(p.value("center"), what));
    EDA_ASSIGN_OR_RETURN(s.scale, numbersFrom(p.value("scale"), what));
    s.neighbors = p.value("neighbors").toInt(15);
    s.perplexity = p.value("perplexity").toDouble(30);
    s.seed = p.value("seed").toInt(42);
    s.trainOnly = p.value("fit_rows").toString() == QLatin1String("train");
    return s;
}

QJsonObject splitParams(const SplitSpec& s, const std::string& name) {
    QJsonObject p{{"method", QString::fromStdString(toString(s.method))},
                  {"train", s.trainPercent},
                  {"validation", s.validationPercent},
                  {"test", s.testPercent},
                  {"seed", static_cast<double>(s.seed)},
                  {"column", QString::fromStdString(s.column)},
                  {"name", QString::fromStdString(name)}};
    if (!s.target.empty()) p.insert("target", QString::fromStdString(s.target));
    if (!s.time.empty()) p.insert("time", QString::fromStdString(s.time));
    if (!s.group.empty()) p.insert("group", QString::fromStdString(s.group));
    return p;
}

Result<SplitSpec> splitSpecFromParams(const QJsonObject& p) {
    SplitSpec s;
    EDA_ASSIGN_OR_RETURN(s.method, data::transform::splitMethodFrom(p.value("method").toString().toStdString()));
    int* shares[3] = {&s.trainPercent, &s.validationPercent, &s.testPercent};
    const char* keys[3] = {"train", "validation", "test"};
    for (int i = 0; i < 3; ++i) {
        const double v = p.value(keys[i]).toDouble(-1);
        if (!(v >= 0 && v <= 100) || v != static_cast<int>(v)) return Status{ErrorCode::InvalidArgument, "split.assign: the shares must be whole percentages"};
        *shares[i] = static_cast<int>(v);
    }
    const double seed = p.value("seed").toDouble(-1);
    if (!(seed >= 0 && seed <= static_cast<double>(data::transform::kMaxSplitSeed)) || seed != static_cast<double>(static_cast<std::int64_t>(seed)))
        return Status{ErrorCode::InvalidArgument, "split.assign: the seed must be a whole number from 0 to " + std::to_string(data::transform::kMaxSplitSeed)};
    s.seed = static_cast<std::int64_t>(seed);
    s.target = p.value("target").toString().toStdString();
    s.time = p.value("time").toString().toStdString();
    s.group = p.value("group").toString().toStdString();
    s.column = p.value("column").toString().toStdString();
    return s;
}

QJsonObject labelRulesParams(const std::vector<LabelRule>& rules, const std::string& name) {
    QJsonArray functions;
    for (const auto& r : rules) {
        QJsonObject o{{"name", QString::fromStdString(r.name)}, {"kind", QString::fromStdString(r.kind)}, {"label", QString::fromStdString(r.label)}};
        if (r.kind == "sql") {
            o.insert("condition", QString::fromStdString(r.condition));
        } else {
            o.insert("column", QString::fromStdString(r.column));
            if (r.kind == "pattern") {
                o.insert("pattern", QString::fromStdString(r.pattern));
            } else {
                QJsonArray v;
                for (const auto& x : r.values) v.append(QString::fromStdString(x));
                o.insert("values", v);
            }
        }
        functions.append(o);
    }
    return {{"functions", functions}, {"name", QString::fromStdString(name)}};
}

Result<std::vector<LabelRule>> labelRulesFromParams(const QJsonObject& p) {
    std::vector<LabelRule> out;
    for (const auto& f : p.value("functions").toArray()) {
        const QJsonObject o = f.toObject();
        const auto text = [&o](const char* key) { return o.value(QLatin1String(key)).toString().toStdString(); };
        LabelRule r{text("name"), text("kind"), text("column"), {}, text("pattern"), text("condition"), text("label")};
        for (const auto& v : o.value("values").toArray()) {
            if (!v.isString()) return Status{ErrorCode::InvalidArgument, "label.functions: values must be texts"};
            r.values.push_back(v.toString().toStdString());
        }
        out.push_back(std::move(r));
    }
    return out;
}

QJsonObject reviewParams(const std::vector<ReviewDecision>& decisions, const std::string& name) {
    QJsonArray rows;
    for (const auto& d : decisions)
        rows.append(QJsonObject{{"row", qint64(d.row)}, {"check", QString::fromStdString(d.check)}, {"label", QString::fromStdString(d.label)}});
    return {{"rows", rows}, {"name", QString::fromStdString(name)}};
}

Result<std::vector<ReviewDecision>> reviewFromParams(const QJsonObject& p) {
    std::vector<ReviewDecision> out;
    for (const auto& v : p.value("rows").toArray()) {
        const QJsonObject o = v.toObject();
        // an absent label must not be read as "remove the review"
        if (!o.value("row").isDouble() || !o.value("check").isString() || !o.value("label").isString())
            return Status{ErrorCode::InvalidArgument, "label.rows: a row needs row, check and label"};
        out.push_back({o.value("row").toInteger(-1), o.value("check").toString().toStdString(), o.value("label").toString().toStdString()});
    }
    return out;
}

}  // namespace eda::project
