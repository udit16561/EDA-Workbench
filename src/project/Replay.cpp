#include "project/Replay.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <format>
#include <map>
#include <system_error>
#include <utility>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/MultiFile.h"
#include "data/import/SourceTables.h"
#include "data/import/Xlsx.h"
#include "data/rules/Rules.h"
#include "data/transform/LabelIssues.h"
#include "data/transform/Sample.h"
#include "data/transform/TextGroups.h"
#include "data/transform/TextSimilar.h"
#include "project/JsonIo.h"
#include "project/ProjectFormat.h"
#include "project/Recipe.h"
#include "project/Sources.h"
#include "project/StepParams.h"

namespace eda::project {
namespace fs = std::filesystem;
using namespace detail;

namespace {

struct ReplaySource {
    SourceRecord recorded;  // as in sources.json
    SourceRecord actual;    // the file this run reads
    bool changed() const { return recorded.sha256 != actual.sha256; }
};
using SourceMap = std::map<std::string, ReplaySource>;  // by source id

std::string text(const QJsonObject& o, const char* key) { return o.value(key).toString().toStdString(); }

// "01_machine_sensors.parquet": never a path from the recipe.
std::string outputFileName(std::size_t number, const std::string& name) {
    std::string safe;
    for (char c : name.substr(0, 60)) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (ok) safe += c;
        else if (!safe.empty() && safe.back() != '_') safe += '_';
    }
    while (!safe.empty() && safe.back() == '_') safe.pop_back();
    return std::format("{:02}_{}.parquet", number, safe.empty() ? std::string("dataset") : safe);
}

// Derived steps run on one DuckDB thread; the number of threads comes back afterwards.
class OneThread {
public:
    static Result<std::unique_ptr<OneThread>> start(data::Connection& conn) {
        EDA_ASSIGN_OR_RETURN(std::int64_t threads, data::queryInt64(conn, "SELECT CAST(current_setting('threads') AS BIGINT)"));
        EDA_RETURN_IF_ERROR(data::executeStatement(conn, "SET threads = 1"));
        return std::unique_ptr<OneThread>(new OneThread(conn, threads));
    }
    ~OneThread() { (void)data::executeStatement(conn_, "SET threads = " + std::to_string(threads_)); }
    OneThread(const OneThread&) = delete;
    OneThread& operator=(const OneThread&) = delete;

private:
    OneThread(data::Connection& conn, std::int64_t threads) : conn_(conn), threads_(threads) {}
    data::Connection& conn_;
    std::int64_t threads_;
};

// The recipe names the CSV columns by position, so a new export with moved columns would be read
// into the wrong ones. Names the user changed at import cannot be compared: those are a warning.
Status checkCsvColumns(const fs::path& csv, const data::CsvImportSpec& spec, std::vector<std::string>& warnings) {
    if (!spec.dialect.header) return Status::ok();
    const auto sniff = data::sniffCsv(csv);
    if (!sniff) return Status::ok();  // the import itself reports an unreadable file
    std::vector<std::string> now, then;
    for (const auto& c : sniff->columns) now.push_back(c.name);
    for (const auto& c : spec.columns) then.push_back(c.name);
    if (now == then) return Status::ok();
    const std::string file = u8(csv.filename());
    if (now.size() != then.size())
        return {ErrorCode::InvalidArgument,
                file + " has " + std::to_string(now.size()) + " columns, but the recipe expects " + std::to_string(then.size())};
    auto a = now, b = then;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    if (a == b) return {ErrorCode::InvalidArgument, file + ": the columns are in another order than when the recipe was recorded"};
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (now[i] != then[i])
            warnings.push_back(file + ": column " + std::to_string(i + 1) + " is called \"" + now[i] + "\"; it is read as \"" + then[i] + "\".");
    }
    return Status::ok();
}

class Runner {
public:
    Runner(data::Connection& conn, const ReplayOptions& options, const SourceMap& sources, const CancellationToken* token)
        : conn_(conn), options_(options), sources_(sources) {
        exec_.token = token;
    }

    Result<data::DatasetInfo> run(const RecipeStep& step) {
        statements_.clear();
        auto made = opSpec(step.op)->sourceInputsOnly ? importStep(step) : derivedStep(step);
        if (made) datasets_[step.output] = *made;
        if (made && options_.onStep) options_.onStep(step, *made, statements_);
        return made;
    }
    std::vector<std::string> takeWarnings() { return std::exchange(warnings_, {}); }

private:
    fs::path workDir(const RecipeStep& step) const { return options_.workDir / step.output; }  // a checked hash, so a safe name
    // The options for the statements that make the step's dataset: recorded for the recipe export.
    data::ExecuteOptions recorded() {
        data::ExecuteOptions e = exec_;
        if (options_.onStep) e.onStatement = [this](std::string_view sql) { statements_.emplace_back(sql); };
        return e;
    }

    Result<data::DatasetInfo> derivedStep(const RecipeStep& step) {
        const auto base = datasets_.find(step.inputs[0]);
        if (base == datasets_.end()) return Status{ErrorCode::InvalidArgument, "its input was not made by this run"};
        EDA_ASSIGN_OR_RETURN(auto one, OneThread::start(conn_));
        EDA_ASSIGN_OR_RETURN(std::string select, derivedSelect(step, base->second));
        return catalog_.createDerived(conn_, base->second, text(step.params, "name"), select, recorded());
    }

    Result<data::DatasetInfo> importStep(const RecipeStep& step) {
        std::vector<fs::path> files;
        for (const auto& in : step.inputs) files.push_back(sources_.at(in).actual.path);
        const std::string name = text(step.params, "name");

        if (step.op == "import.union") {
            EDA_ASSIGN_OR_RETURN(data::SourceFormat format, data::commonFormat(files));
            EDA_ASSIGN_OR_RETURN(data::SchemaDiff diff, data::diffSchemas(conn_, files, exec_));
            warnings_ = diff.warnings();
            EDA_ASSIGN_OR_RETURN(std::string select, data::unionSelectSql(files, text(step.params, "source_column")));
            data::DatasetInfo base;
            base.source = files.front().parent_path();
            base.format = format;
            return catalog_.createDerived(conn_, base, name, select, recorded());
        }
        if (step.op == "import.source") {
            const auto kind = data::sourceKindFromString(text(step.params, "kind"));
            if (!kind) return Status{ErrorCode::InvalidArgument, "unknown kind '" + text(step.params, "kind") + "'"};
            data::TableSource source;
            source.kind = *kind;
            source.files = files;
            source.name = name;
            source.table = {text(step.params, "schema"), text(step.params, "table")};
            source.flatten = step.params.value("flatten").toBool(true);
            source.explode = text(step.params, "explode");
            source.paragraphs = step.params.value("paragraphs").toBool(false);
            source.chunks = step.params.value("chunks").toBool(false);
            const fs::path temp = workDir(step);
            const data::PdfReader pdf = [&](const std::vector<fs::path>& pdfs, const fs::path& parquet, const CancellationToken* token) {
                return workers::readPdfText(options_.textGroups, pdfs, parquet, temp / "pdf", token);
            };
            return data::importTableSource(conn_, catalog_, source, temp, pdf, warnings_, recorded());
        }

        data::ImportOptions opts;  // always copied: a linked dataset has the same rows
        opts.displayName = name;
        fs::path file = files[0];
        if (step.op != "import.parquet") {
            EDA_ASSIGN_OR_RETURN(data::CsvImportSpec spec, csvImportSpecFromParams(step.params));
            if (step.op == "import.xlsx") {
                std::error_code ec;
                fs::create_directories(workDir(step), ec);
                file = workDir(step) / "sheet.csv";
                EDA_ASSIGN_OR_RETURN(auto stats, data::xlsxSheetToCsv(files[0], text(step.params, "sheet"), file, exec_.token));
                (void)stats;
            }
            if (sources_.at(step.inputs[0]).changed()) EDA_RETURN_IF_ERROR(checkCsvColumns(file, spec, warnings_));
            opts.csv = std::move(spec);
        }
        EDA_ASSIGN_OR_RETURN(data::DatasetInfo info, catalog_.importFile(conn_, file, opts, recorded()));
        for (const auto& i : info.conversionIssues) {
            warnings_.push_back(std::to_string(i.count) + " values in \"" + i.column + "\" could not be read as " + data::toString(i.kind) +
                                "; they are empty.");
        }
        return info;
    }

    Result<std::string> derivedSelect(const RecipeStep& step, const data::DatasetInfo& base) {
        const QJsonObject& p = step.params;
        if (step.op == "suggestion.apply")
            return data::rules::applySelectSql(text(p, "action"), text(p, "predicate"), text(p, "column"), text(p, "flag_column"), base);
        if (step.op == "rows.sample")
            return data::transform::sampleSelectSql(std::uint64_t(p.value("rows").toDouble()), std::uint64_t(p.value("seed").toDouble()), base);
        if (step.op == "window.fixed") {
            EDA_ASSIGN_OR_RETURN(data::transform::WindowSpec spec, windowSpecFromParams(p));
            return data::transform::windowSelectSql(spec, base);
        }
        if (step.op == "clean.column") {
            EDA_ASSIGN_OR_RETURN(data::transform::CleanSpec spec, cleanSpecFromParams(p));
            return data::transform::cleanSelectSql(spec, base);
        }
        if (step.op == "pca.scores") {
            EDA_ASSIGN_OR_RETURN(data::transform::PcaSpec spec, pcaSpecFromParams(p));
            return data::transform::pcaSelectSql(spec, base);
        }
        if (step.op == "cluster.assign") {
            EDA_ASSIGN_OR_RETURN(data::transform::ClusterSpec spec, clusterSpecFromParams(p));
            return data::transform::clusterSelectSql(spec, base);
        }
        if (step.op == "anomaly.assign") {
            EDA_ASSIGN_OR_RETURN(data::transform::AnomalySpec spec, anomalySpecFromParams(p));
            return data::transform::anomalySelectSql(spec, base);
        }
        if (step.op == "text.extract") {  // also gated and compiled again: a recipe can come from anyone
            EDA_ASSIGN_OR_RETURN(data::transform::TextExtractSpec spec, textExtractSpecFromParams(p));
            EDA_RETURN_IF_ERROR(data::transform::checkTextExtract(conn_, spec, base, exec_));
            return data::transform::textExtractSelectSql(spec, base);
        }
        if (step.op == "split.assign") {
            EDA_ASSIGN_OR_RETURN(data::transform::SplitSpec spec, splitSpecFromParams(p));
            return data::transform::splitSelectSql(spec, base);
        }
        if (step.op == "join.tables") {
            const auto right = datasets_.find(step.inputs[1]);
            if (right == datasets_.end()) return Status{ErrorCode::InvalidArgument, "its second input was not made by this run"};
            EDA_ASSIGN_OR_RETURN(data::transform::JoinSpec spec, joinSpecFromParams(step.params));
            // new data can match differently (a key that is no longer unique), so it is checked on every run
            EDA_ASSIGN_OR_RETURN(data::transform::JoinPreview preview, data::transform::previewJoin(conn_, spec, base, right->second, exec_));
            warnings_ = std::move(preview.warnings);
            return data::transform::joinSelectSql(spec, base, right->second);
        }
        if (step.op == "label.cluster") return data::transform::labelGroupSelectSql(base, p.value("group").toInt(), text(p, "label"));
        if (step.op == "label.functions") {
            EDA_ASSIGN_OR_RETURN(auto rules, labelRulesFromParams(p));
            EDA_RETURN_IF_ERROR(data::transform::checkLabelRules(conn_, rules, base, exec_));  // a recipe can come from anyone
            return data::transform::labelRulesSelectSql(rules, base);
        }
        if (step.op == "label.rows") {
            EDA_ASSIGN_OR_RETURN(auto decisions, reviewFromParams(p));
            EDA_ASSIGN_OR_RETURN(std::uint64_t stale, data::transform::staleDecisions(conn_, decisions, base, exec_));
            if (stale > 0)
                warnings_.push_back(std::to_string(stale) + " of " + std::to_string(decisions.size()) +
                                    " reviewed rows are missing or different in this data; their reviewed labels were not used.");
            return data::transform::reviewSelectSql(decisions, base);
        }
        if (step.op == "text.groups") return textGroups(step, base);
        if (step.op == "label.issues") return labelIssues(step, base);
        if (step.op == "cluster.pack") return packClusters(step, base);
        if (step.op == "anomaly.pack") return packAnomalies(step, base);
        if (step.op == "map.pack") return packMap(step, base);
        if (step.op == "text.neardup") return nearDuplicates(step, base);
        if (step.op == "log.templates") return logTemplates(step, base);
        if (step.op == "text.fields")  // the Assistant's answers are kept in the app's project cache, not asked again here
            return Status{ErrorCode::InvalidArgument, "fields filled by the Assistant are made again only in the app (open the project there)"};
        return Status{ErrorCode::InvalidArgument, "this kind of step cannot be replayed yet"};
    }

    Result<std::string> textGroups(const RecipeStep& step, const data::DatasetInfo& base) {
        workers::TextGroupJob job;
        job.jobDir = workDir(step);
        job.dataPath = job.jobDir / "texts.parquet";
        job.outputPath = job.jobDir / "groups.parquet";
        job.cacheDir = options_.workDir / "embeddings";
        job.model = text(step.params, "model");
        job.seed = step.params.value("seed").toInt();
        job.exactOutlierScore = text(step.params, "outlier_score") == "exact";
        if (step.params.contains("cluster_method")) job.clusterMethod = text(step.params, "cluster_method");
        EDA_ASSIGN_OR_RETURN(std::string select, data::transform::textGroupsSelectSql(base, job.outputPath));
        EDA_ASSIGN_OR_RETURN(std::string copy, data::transform::textInputCopySql(base, text(step.params, "column"), job.dataPath));
        std::error_code ec;
        fs::create_directories(job.jobDir, ec);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn_, copy, exec_));
        auto done = options_.textGroupRunner ? options_.textGroupRunner(job, exec_.token)
                                             : workers::runTextGroups(options_.textGroups, job, exec_.token);
        if (!done) return done.status();
        return select;
    }

    Result<std::string> packClusters(const RecipeStep& step, const data::DatasetInfo& base) {
        EDA_ASSIGN_OR_RETURN(data::transform::PackClusterSpec spec, packClusterSpecFromParams(step.params));
        workers::PackClusterJob job;
        job.jobDir = workDir(step);
        job.dataPath = job.jobDir / "rows.parquet";
        job.outputPath = job.jobDir / "clusters.parquet";
        job.method = data::transform::packClusterMethodId(spec.method);
        job.k = spec.k;
        job.minClusterSize = spec.minClusterSize;
        job.eps = spec.eps;
        job.minSamples = spec.minSamples;
        job.seed = spec.seed;
        EDA_ASSIGN_OR_RETURN(std::string select, data::transform::packClusterSelectSql(spec, base, job.outputPath));
        EDA_ASSIGN_OR_RETURN(std::string copy, data::transform::packClusterInputCopySql(spec, base, job.dataPath));
        std::error_code ec;
        fs::create_directories(job.jobDir, ec);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn_, copy, exec_));
        auto done = options_.packClusterRunner ? options_.packClusterRunner(job, exec_.token)
                                               : workers::runPackClusters(options_.textGroups, job, exec_.token);
        if (!done) return done.status();
        return select;
    }

    Result<std::string> packAnomalies(const RecipeStep& step, const data::DatasetInfo& base) {
        EDA_ASSIGN_OR_RETURN(data::transform::PackAnomalySpec spec, packAnomalySpecFromParams(step.params));
        workers::PackAnomalyJob job;
        job.jobDir = workDir(step);
        job.dataPath = job.jobDir / "rows.parquet";
        job.outputPath = job.jobDir / "anomalies.parquet";
        job.method = data::transform::packAnomalyMethodId(spec.method);
        job.contamination = spec.contamination;
        job.seed = spec.seed;
        EDA_ASSIGN_OR_RETURN(std::string select, data::transform::packAnomalySelectSql(spec, base, job.outputPath));
        EDA_ASSIGN_OR_RETURN(std::string copy, data::transform::packAnomalyInputCopySql(spec, base, job.dataPath));
        std::error_code ec;
        fs::create_directories(job.jobDir, ec);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn_, copy, exec_));
        auto done = options_.packAnomalyRunner ? options_.packAnomalyRunner(job, exec_.token)
                                               : workers::runPackAnomalies(options_.textGroups, job, exec_.token);
        if (!done) return done.status();
        return select;
    }

    Result<std::string> packMap(const RecipeStep& step, const data::DatasetInfo& base) {
        EDA_ASSIGN_OR_RETURN(data::transform::PackMapSpec spec, packMapSpecFromParams(step.params));
        workers::PackMapJob job;
        job.jobDir = workDir(step);
        job.dataPath = job.jobDir / "rows.parquet";
        job.outputPath = job.jobDir / "map.parquet";
        job.method = data::transform::packMapMethodId(spec.method);
        job.neighbors = spec.neighbors;
        job.perplexity = spec.perplexity;
        job.seed = spec.seed;
        EDA_ASSIGN_OR_RETURN(std::string select, data::transform::packMapSelectSql(spec, base, job.outputPath));
        EDA_ASSIGN_OR_RETURN(std::string copy, data::transform::packMapInputCopySql(spec, base, job.dataPath));
        std::error_code ec;
        fs::create_directories(job.jobDir, ec);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn_, copy, exec_));
        auto done = options_.packMapRunner ? options_.packMapRunner(job, exec_.token) : workers::runPackMap(options_.textGroups, job, exec_.token);
        if (!done) return done.status();
        return select;
    }

    Result<std::string> nearDuplicates(const RecipeStep& step, const data::DatasetInfo& base) {
        EDA_ASSIGN_OR_RETURN(data::transform::NearDupSpec spec, nearDupSpecFromParams(step.params));
        workers::NearDupJob job;
        job.jobDir = workDir(step);
        job.dataPath = job.jobDir / "texts.parquet";
        job.outputPath = job.jobDir / "near_duplicates.parquet";
        job.cacheDir = options_.workDir / "embeddings";
        job.model = text(step.params, "model");
        job.threshold = spec.threshold;
        EDA_ASSIGN_OR_RETURN(std::string select, data::transform::nearDupSelectSql(spec, base, job.outputPath));
        EDA_ASSIGN_OR_RETURN(std::string copy, data::transform::textRowsCopySql(spec.column, base, job.dataPath));
        std::error_code ec;
        fs::create_directories(job.jobDir, ec);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn_, copy, exec_));
        auto done = options_.nearDupRunner ? options_.nearDupRunner(job, exec_.token) : workers::runNearDuplicates(options_.textGroups, job, exec_.token);
        if (!done) return done.status();
        return select;
    }

    Result<std::string> logTemplates(const RecipeStep& step, const data::DatasetInfo& base) {
        EDA_ASSIGN_OR_RETURN(data::transform::LogTemplatesSpec spec, logTemplatesSpecFromParams(step.params));
        workers::LogTemplatesJob job;
        job.jobDir = workDir(step);
        job.dataPath = job.jobDir / "messages.parquet";
        job.outputPath = job.jobDir / "templates.parquet";
        job.similarity = spec.similarity;
        job.params = spec.params;
        EDA_ASSIGN_OR_RETURN(std::string select, data::transform::logTemplatesSelectSql(spec, base, job.outputPath));
        EDA_ASSIGN_OR_RETURN(std::string copy, data::transform::textRowsCopySql(spec.column, base, job.dataPath));
        std::error_code ec;
        fs::create_directories(job.jobDir, ec);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn_, copy, exec_));
        auto done = options_.logTemplatesRunner ? options_.logTemplatesRunner(job, exec_.token) : workers::runLogTemplates(options_.textGroups, job, exec_.token);
        if (!done) return done.status();
        return select;
    }

    Result<std::string> labelIssues(const RecipeStep& step, const data::DatasetInfo& base) {
        workers::LabelIssuesJob job;
        job.jobDir = workDir(step);
        job.dataPath = job.jobDir / "labels.parquet";
        job.outputPath = job.jobDir / "issues.parquet";
        job.cacheDir = options_.workDir / "embeddings";
        job.model = text(step.params, "model");
        job.seed = step.params.value("seed").toInt();
        EDA_ASSIGN_OR_RETURN(std::string select, data::transform::labelIssuesSelectSql(base, job.outputPath));
        EDA_ASSIGN_OR_RETURN(std::string copy,
                             data::transform::labelIssuesInputCopySql(base, text(step.params, "column"), text(step.params, "label_column"),
                                                                      text(step.params, "group"), job.dataPath));
        std::error_code ec;
        fs::create_directories(job.jobDir, ec);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn_, copy, exec_));
        auto done = options_.labelIssuesRunner ? options_.labelIssuesRunner(job, exec_.token)
                                               : workers::runLabelIssues(options_.textGroups, job, exec_.token);
        if (!done) return done.status();
        return select;
    }

    data::Connection& conn_;
    const ReplayOptions& options_;
    const SourceMap& sources_;
    data::ExecuteOptions exec_;
    data::DatasetCatalog catalog_;
    std::map<std::string, data::DatasetInfo> datasets_;  // by output id
    std::vector<std::string> warnings_;
    std::vector<std::string> statements_;  // of the current step, when options_.onStep is set
};

// The sources the enabled steps read, each with the file of this run.
Result<SourceMap> resolveSources(const Recipe& recipe, const fs::path& projectDir, const fs::path& input, const CancellationToken* token) {
    EDA_ASSIGN_OR_RETURN(std::vector<SourceRecord> recorded, loadSources(projectDir));
    SourceMap out;
    std::map<QString, std::string> byName;  // lower case: Windows file names ignore case
    std::error_code ec;
    if (!input.empty() && !fs::is_directory(input, ec)) return Status{ErrorCode::NotFound, "not a folder: " + u8(input)};
    for (const auto& step : recipe.steps) {
        if (!step.enabled) continue;
        for (const auto& in : step.inputs) {
            if (in.rfind("src_", 0) != 0 || out.count(in)) continue;
            const auto rec = std::find_if(recorded.begin(), recorded.end(), [&](const SourceRecord& r) { return r.id == in; });
            if (rec == recorded.end()) {
                return Status{ErrorCode::NotFound,
                              step.id + ": source " + in + " is not in " + kSourcesFile + " (this file must be next to the recipe)"};
            }
            fs::path file = rec->path;
            if (!input.empty()) {
                if (!byName.emplace(qpath(file.filename()).toLower(), in).second) {
                    return Status{ErrorCode::InvalidArgument,
                                  "two sources are called " + u8(file.filename()) + ", so they cannot be told apart in one folder"};
                }
                file = input / file.filename();
            }
            EDA_ASSIGN_OR_RETURN(SourceRecord actual, describeSource(file, token));
            out.emplace(in, ReplaySource{*rec, std::move(actual)});
        }
    }
    return out;
}

}  // namespace

Result<std::string> datasetChecksum(data::Connection& conn, const std::string& relation, const data::ExecuteOptions& exec) {
    // Its own connection, because the time zone is a connection setting: times with a zone must not
    // be written in the PC's zone.
    EDA_ASSIGN_OR_RETURN(data::Connection c, data::Connection::connect(conn.database()));
    EDA_RETURN_IF_ERROR(data::executeStatement(c, "SET TimeZone = 'UTC'"));
    EDA_ASSIGN_OR_RETURN(data::QueryResult described,
                         data::execute(c, "SELECT column_name, column_type FROM (DESCRIBE SELECT * FROM " + relation + ")", exec));
    QJsonArray columns;
    std::string row;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(data::DataChunk chunk, described.fetchChunk());
        if (!chunk.valid()) break;
        auto* names = static_cast<duckdb_string_t*>(duckdb_vector_get_data(chunk.vector(0)));
        auto* types = static_cast<duckdb_string_t*>(duckdb_vector_get_data(chunk.vector(1)));
        for (std::uint64_t r = 0; r < chunk.size(); ++r) {
            const std::string name(duckdb_string_t_data(&names[r]), duckdb_string_t_length(names[r]));
            const std::string type(duckdb_string_t_data(&types[r]), duckdb_string_t_length(types[r]));
            columns.append(QJsonArray{QString::fromStdString(name), QString::fromStdString(type)});
            // The length comes first, so ("ab", "c") and ("a", "bc") differ; "N" is a missing value.
            const std::string v = "CAST(" + data::quoteIdentifier(name) + " AS VARCHAR)";
            row += std::string(row.empty() ? "" : " || ") + "coalesce(strlen(" + v + ") || ':' || " + v + ", 'N')";
        }
    }
    // Sums of the two halves of each row's MD5: the row order does not matter, duplicate rows do
    // (they would cancel out with XOR).
    EDA_ASSIGN_OR_RETURN(std::string rows,
                         data::queryString(c,
                                           "SELECT concat_ws(',', count(*), coalesce(sum(md5_number_lower(r)), 0), "
                                           "coalesce(sum(md5_number_upper(r)), 0)) FROM (SELECT " + row + " AS r FROM " + relation + ")",
                                           exec));
    const QJsonObject key{{"columns", columns}, {"rows", QString::fromStdString(rows)}};
    return QCryptographicHash::hash(QJsonDocument(key).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex().toStdString();
}

Result<QJsonObject> replayRecipe(const std::shared_ptr<data::Database>& db, const ReplayOptions& options, const CancellationToken* token) {
    std::error_code ec;
    const fs::path recipeFile = fs::absolute(fs::is_directory(options.recipe, ec) ? options.recipe / kRecipeFile : options.recipe, ec);
    EDA_ASSIGN_OR_RETURN(Recipe recipe, loadRecipeFile(recipeFile));
    std::vector<RecipeStep> steps;
    for (const auto& s : recipe.steps) {
        if (s.enabled && s.op != "suggestion.dismiss") steps.push_back(s);  // a dismissed suggestion changes no data
    }
    if (steps.empty()) return Status{ErrorCode::InvalidArgument, "the recipe has no steps to run"};
    if (options.out.empty()) return Status{ErrorCode::InvalidArgument, "choose an output folder"};
    const fs::path out = fs::absolute(options.out, ec);
    if (fs::exists(out, ec) && !(fs::is_directory(out, ec) && fs::is_empty(out, ec)))
        return Status{ErrorCode::InvalidArgument, "the output folder is not empty: " + u8(out)};
    EDA_ASSIGN_OR_RETURN(SourceMap sources, resolveSources(recipe, recipeFile.parent_path(), options.input, token));
    EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
    ec.clear();
    fs::create_directories(out, ec);
    if (ec) return Status{ErrorCode::IoError, "cannot create " + u8(out) + ": " + ec.message()};

    QJsonObject report{{"schema_version", 1},
                       {"started", QString::fromStdString(nowUtc())},
                       {"app_version", QString::fromStdString(options.appVersion)},
                       {"engine", QString::fromStdString("DuckDB " + data::Database::libraryVersion())}};
    QJsonArray sourceList, datasets, warnings;
    for (const auto& [id, s] : sources) {
        sourceList.append(QJsonObject{{"id", QString::fromStdString(id)},
                                      {"file", qpath(s.actual.path)},
                                      {"sha256", QString::fromStdString(s.actual.sha256)},
                                      {"changed", s.changed()}});  // since it was recorded in the project
    }

    Runner runner(conn, options, sources, token);
    QCryptographicHash all(QCryptographicHash::Sha256);
    data::ExecuteOptions exec;
    exec.token = token;
    const auto runStep = [&](const RecipeStep& step) -> Status {
        auto made = runner.run(step);
        for (const auto& w : runner.takeWarnings()) warnings.append(QString::fromStdString(step.id + ": " + w));
        if (!made) return made.status();
        EDA_ASSIGN_OR_RETURN(std::string checksum, datasetChecksum(conn, made->relation, exec));
        const std::string file = outputFileName(std::size_t(datasets.size()) + 1, made->name);
        EDA_RETURN_IF_ERROR(data::executeStatement(
            conn, "COPY (SELECT * FROM " + made->relation + ") TO " + data::sqlPath(out / file) + " (FORMAT parquet)", exec));
        all.addData(QByteArray::fromStdString(checksum));
        datasets.append(QJsonObject{{"step", QString::fromStdString(step.id)},
                                    {"op", QString::fromStdString(step.op)},
                                    {"id", QString::fromStdString(step.output)},
                                    {"name", QString::fromStdString(made->name)},
                                    {"rows", double(made->rowCount)},
                                    {"columns", int(made->columns.size())},
                                    {"checksum", QString::fromStdString(checksum)},
                                    {"file", QString::fromStdString(file)}});
        return Status::ok();
    };
    Status status;
    for (const auto& step : steps) {
        status = runStep(step);
        if (status.isOk()) continue;
        status = status.withContext(step.id + " (" + step.op + ")");
        break;
    }
    report.insert("sources", sourceList);
    report.insert("datasets", datasets);
    report.insert("warnings", warnings);
    report.insert("status", status.isOk() ? "ok" : "failed");
    if (status.isOk()) report.insert("checksum", QString::fromLatin1(all.result().toHex()));  // of all datasets, in order
    else report.insert("error", QString::fromStdString(status.message()));
    report.insert("finished", QString::fromStdString(nowUtc()));
    const Status written = writeJsonAtomic(out / kRunFile, report);
    if (!status.isOk()) return status;
    if (!written.isOk()) return written;
    return report;
}

}  // namespace eda::project
