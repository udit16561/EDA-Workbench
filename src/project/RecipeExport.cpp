#include "project/RecipeExport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#include <format>
#include <set>
#include <system_error>

#include "project/JsonIo.h"

namespace eda::project {
namespace fs = std::filesystem;
using namespace detail;

namespace {

struct ExportStep {
    std::string id, op, name, relation;
    std::vector<std::string> statements;  // the SQL that makes the dataset
    std::string parquet;                  // instead: its result, "data/<file>"
    bool oneThread = false;               // derived steps run on one thread (Replay.h)
    QJsonObject params;                   // v1.2 U8: the step's choices (cluster.assign, anomaly.assign: the stored fit)
};

// v1.2 U8: the Discover steps with a stored fit checked again in Python.
bool checkedWithScikitLearn(const std::string& op) { return op == "cluster.assign" || op == "anomaly.assign"; }

// A Python string literal; UTF-8 passes through.
std::string pyString(std::string_view s) {
    std::string o = "\"";
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (ch == '\\') o += "\\\\";
        else if (ch == '"') o += "\\\"";
        else if (ch == '\n') o += "\\n";
        else if (ch == '\r') o += "\\r";
        else if (ch == '\t') o += "\\t";
        else if (c < 0x20 || c == 0x7f) o += std::format("\\x{:02x}", c);
        else o += ch;
    }
    return o + "\"";
}

// SQL as written, in ''' quotes, when nothing in it could be read differently by Python.
std::string pySql(const std::string& sql) {
    bool plain = !sql.empty() && sql.back() != '\'' && sql.find("'''") == std::string::npos;
    for (const char ch : sql) {
        const auto c = static_cast<unsigned char>(ch);
        if (ch == '\\' || ch == '\r' || (c < 0x20 && ch != '\n' && ch != '\t') || c == 0x7f) plain = false;
    }
    return plain ? "'''" + sql + "'''" : pyString(sql);
}

// One line of a comment.
std::string oneLine(std::string s) {
    for (char& ch : s)
        if (static_cast<unsigned char>(ch) < 0x20) ch = ' ';
    return s;
}

void replaceAll(std::string& s, const std::string& from, const std::string& to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
}

Status writeText(const fs::path& file, const std::string& text) {
    QSaveFile f(qpath(file));
    const QByteArray bytes = QByteArray::fromStdString(text);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit())
        return {ErrorCode::IoError, "cannot write " + u8(file) + ": " + f.errorString().toStdString()};
    return Status::ok();
}

const char* kImports = R"PY(import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

import duckdb
)PY";

// Everything after the settings: the same in the script and the notebook.
const char* kHelpers = R"PY(
if duckdb.__version__ != APP_DUCKDB:
    print(f"Note: the app used DuckDB {APP_DUCKDB}, this is {duckdb.__version__}; the checksums may differ.", file=sys.stderr)

con = duckdb.connect()
datasets = {}   # dataset name -> DuckDB relation; .df() gives a pandas DataFrame
relations = {}  # dataset name -> table
checksums = {}  # step -> checksum of its dataset


def source_file(source_id):
    path = Path(SOURCES[source_id])
    return Path(INPUT_DIR) / path.name if INPUT_DIR else path


def sql_path(path):
    """A file path as an SQL string, written as the app writes it."""
    return "'" + Path(path).absolute().as_posix().replace("'", "''") + "'"


def quote_name(name):
    return '"' + name.replace('"', '""') + '"'


def checksum(table):
    """The app's checksum of a dataset: column names, types and values, not the row order."""
    c = con.cursor()  # its own connection, so that times with a time zone are written in UTC
    try:
        c.execute("SET TimeZone = 'UTC'")
        columns = c.execute(f"SELECT column_name, column_type FROM (DESCRIBE SELECT * FROM {table})").fetchall()
        values = [f"CAST({quote_name(name)} AS VARCHAR)" for name, _ in columns]
        row = " || ".join(f"coalesce(strlen({v}) || ':' || {v}, 'N')" for v in values)
        rows = c.execute("SELECT concat_ws(',', count(*), coalesce(sum(md5_number_lower(r)), 0), "
                         f"coalesce(sum(md5_number_upper(r)), 0)) FROM (SELECT {row} AS r FROM {table})").fetchone()[0]
    finally:
        c.close()
    key = json.dumps({"columns": [[n, t] for n, t in columns], "rows": rows}, separators=(",", ":"), ensure_ascii=False)
    return hashlib.sha256(key.encode("utf-8")).hexdigest()


def run_step(step, name, table, statements=(), one_thread=False, parquet=None):
    """Makes one dataset as the app does and returns it as a DuckDB relation."""
    threads = con.execute("SELECT current_setting('threads')").fetchone()[0]
    if one_thread:  # as in the app, so that averages have the same last digits
        con.execute("SET threads = 1")
    try:
        if parquet:  # a step only the app can do: its result, saved next to this code
            con.execute(f"CREATE TABLE {table} AS SELECT * FROM read_parquet({sql_path(HERE / parquet)})")
        for sql in statements:
            for source_id in SOURCES:
                sql = sql.replace("@@" + source_id + "@@", sql_path(source_file(source_id)))
            con.execute(sql)
    finally:
        con.execute(f"SET threads = {threads}")
    checksums[step] = checksum(table)
    relations[name] = table
    datasets[name] = con.sql(f"SELECT * FROM {table}")
    return datasets[name]


def compare():
    """Compares each dataset with the app's; returns how many differ."""
    differ = 0
    for step, value in checksums.items():
        same = APP_CHECKSUMS.get(step) == value
        differ += not same
        print(f"{step}: {'same as in the app' if same else 'DIFFERENT from the app'} ({value[:12]}...)")
    return differ


def write_parquet(folder):
    """Writes each dataset as a Parquet file, named as the app names them."""
    Path(folder).mkdir(parents=True, exist_ok=True)
    for number, (name, table) in enumerate(relations.items(), start=1):
        safe = re.sub(r"[^A-Za-z0-9-]+", "_", name[:60]).strip("_") or "dataset"
        con.execute(f"COPY (SELECT * FROM {table}) TO {sql_path(Path(folder) / f'{number:02}_{safe}.parquet')} (FORMAT parquet)")
)PY";

// v1.2 U8: only in exports with cluster.assign or anomaly.assign steps (needs numpy and scikit-learn).
const char* kScikitLearn = R"PY(

def scikit_learn_check(step, op, name, params):
    """A Discover step again in Python. The stored fit gives the app's result row by row (k-means through
    scikit-learn); for clusters, a fresh scikit-learn fit on the same rows (the train split when the app
    used it) is compared with the app's clusters. Returns True when the stored fit gives the app's result."""
    import numpy as np
    from sklearn.metrics import adjusted_rand_score, pairwise_distances_argmin

    df = datasets[name].df()
    x = df[params["columns"]].astype(float).to_numpy()
    ok = np.isfinite(x).all(axis=1)
    z = (x[ok] - np.array(params["center"], dtype=float)) / np.array(params["scale"], dtype=float)
    fit = z
    if params.get("fit_rows") == "train":
        fit = z[(df["split"].astype(str) == "train").to_numpy()[ok]]
    if op == "cluster.assign":
        centers = np.array(params["centers"], dtype=float)
        k = len(centers)
        if params["method"] == "kmeans":
            from sklearn.cluster import KMeans
            best = pairwise_distances_argmin(z, centers)
            fresh = KMeans(n_clusters=k, n_init=10, random_state=0).fit(fit).predict(z)
        else:
            from sklearn.mixture import GaussianMixture
            var = np.array(params["variances"], dtype=float)
            weights = np.array(params["weights"], dtype=float)
            loglik = (np.log(weights) - 0.5 * np.log(2 * np.pi * var).sum(axis=1)
                      - 0.5 * ((z[:, None, :] - centers[None, :, :]) ** 2 / var[None, :, :]).sum(axis=2))
            best = loglik.argmax(axis=1)
            fresh = GaussianMixture(n_components=k, covariance_type="diag", random_state=0).fit(fit).predict(z)
        app = df["cluster"].to_numpy()[ok].astype(str)
        labels = np.array([str(i + 1).zfill(len(str(k))) for i in best])
        same = int((labels == app).sum())
        print(f"{step}: the stored fit gives the app's cluster for {same:,} of {int(ok.sum()):,} rows; "
              f"a fresh scikit-learn fit agrees with them at adjusted Rand index {adjusted_rand_score(app, fresh):.3f}")
    else:
        if params["method"] == "mahalanobis":
            precision = np.array(params["precision"], dtype=float)
            score = np.sqrt(np.maximum(np.einsum("ij,jk,ik->i", z, precision, z), 0))
        else:
            score = np.abs(z).max(axis=1)
        flag = score > float(params["threshold"])
        app = df["is_anomaly"].to_numpy()[ok].astype(bool)
        same = int((flag == app).sum())
        print(f"{step}: the stored fit flags the app's rows for {same:,} of {int(ok.sum()):,} rows "
              f"({int(flag.sum()):,} unusual)")
    return same == int(ok.sum())
)PY";

const char* kMain = R"PY(

def main(argv=None):
    global INPUT_DIR
    parser = argparse.ArgumentParser(description="Makes the datasets of the recipe again and compares them with the app's.")
    parser.add_argument("--input", help="folder with the source files, found by file name (default: where the app read them)")
    parser.add_argument("--out", help="write each dataset as a Parquet file to this folder")
    parser.add_argument("--check", action="store_true", help="exit code 1 when a dataset differs from the app's")
    if SCIKIT_LEARN:
        parser.add_argument("--scikit-learn", action="store_true", dest="scikit_learn",
                            help="also check the Discover steps with numpy and scikit-learn")
    args = parser.parse_args(argv)
    if args.input:
        INPUT_DIR = args.input
    run_steps()
    differ = compare()
    if SCIKIT_LEARN and args.scikit_learn:
        differ += sum(not scikit_learn_check(*check) for check in SCIKIT_LEARN)
    if args.out:
        write_parquet(args.out)
    return 1 if args.check and differ else 0


if __name__ == "__main__":
    sys.exit(main())
)PY";

std::string settings(const std::vector<std::pair<std::string, std::string>>& sources, const QJsonArray& datasets, const std::string& duckdbVersion) {
    std::string s = "# The files the app read, by source. Change them, or set INPUT_DIR, to run the recipe on other data.\nSOURCES = {\n";
    for (const auto& [id, file] : sources) s += "    " + pyString(id) + ": " + pyString(file) + ",\n";
    s += "}\nINPUT_DIR = None  # a folder: each source is read from there by its file name\n\n";
    s += "# The app's checksum of each dataset, for these files.\nAPP_CHECKSUMS = {\n";
    for (const auto& v : datasets) {
        const QJsonObject d = v.toObject();
        s += "    " + pyString(d.value("step").toString().toStdString()) + ": " + pyString(d.value("checksum").toString().toStdString()) + ",\n";
    }
    s += "}\nAPP_DUCKDB = " + pyString(duckdbVersion) + "\n";
    return s;
}

std::string stepCall(const ExportStep& st, const std::string& indent) {
    std::string c = indent + "run_step(" + pyString(st.id) + ", " + pyString(st.name) + ", " + pyString(st.relation);
    if (!st.parquet.empty()) return c + ", parquet=" + pyString(st.parquet) + ")\n";
    c += ", [\n";
    for (const auto& sql : st.statements) c += indent + "    " + pySql(sql) + ",\n";
    return c + indent + "]" + (st.oneThread ? ", one_thread=True" : "") + ")\n";
}

std::string header(const RecipeExportOptions& o, const std::string& duckdbVersion, bool script) {
    std::string h = "# Recipe \"" + oneLine(o.title) + "\", exported by EDA Workbench " + oneLine(o.replay.appVersion) + " on " + nowUtc() + ".\n";
    h += "# Makes every dataset of the recipe again with the app's SQL and compares it with the app's checksum.\n";
    h += "# Needs Python 3.10 or later and: pip install duckdb==" + duckdbVersion + " pandas\n";
    if (script) h += "# Run: python recipe.py [--input FOLDER] [--out FOLDER] [--check]\n";
    return h;
}

QJsonObject cell(const char* type, const std::string& text) {
    QJsonObject c{{"cell_type", type}, {"metadata", QJsonObject{}}, {"source", QString::fromStdString(text)}};
    if (std::string_view(type) == "code") {
        c.insert("execution_count", QJsonValue::Null);
        c.insert("outputs", QJsonArray{});
    }
    return c;
}

}  // namespace

bool exportedAsSql(const std::string& op) {
    static const std::set<std::string> ops{"import.csv",  "import.parquet", "import.union",  "suggestion.apply",
                                           "window.fixed", "clean.column",   "pca.scores",    "join.tables",
                                           "label.cluster", "label.functions", "label.rows",   "split.assign",
                                           "cluster.assign", "anomaly.assign", "text.extract", "rows.sample"};
    return ops.count(op) > 0;
}

Result<RecipeExportResult> exportRecipeCode(const std::shared_ptr<data::Database>& db, const RecipeExportOptions& options,
                                            const CancellationToken* token) {
    std::error_code ec;
    if (options.out.empty()) return Status{ErrorCode::InvalidArgument, "choose an output folder"};
    const fs::path out = fs::absolute(options.out, ec);
    if (fs::exists(out, ec) && !(fs::is_directory(out, ec) && fs::is_empty(out, ec)))
        return Status{ErrorCode::InvalidArgument, "the output folder is not empty: " + u8(out)};

    ReplayOptions replay = options.replay;
    const fs::path work = fs::absolute(options.replay.workDir, ec);
    replay.out = work / "run";
    replay.workDir = work / "steps";
    std::vector<ExportStep> steps;
    replay.onStep = [&steps](const RecipeStep& step, const data::DatasetInfo& made, const std::vector<std::string>& statements) {
        steps.push_back({step.id, step.op, made.name, made.relation, statements, {}, !opSpec(step.op)->sourceInputsOnly, step.params});
    };
    EDA_ASSIGN_OR_RETURN(QJsonObject run, replayRecipe(db, replay, token));

    // Source files become variables; a statement that still names a file of this run cannot be repeated.
    std::vector<std::pair<std::string, std::string>> sources;
    std::vector<std::pair<std::string, std::string>> literals;  // SQL text of a file, placeholder
    for (const auto& v : run.value("sources").toArray()) {
        const QJsonObject s = v.toObject();
        const std::string id = s.value("id").toString().toStdString();
        const fs::path file = s.value("file").toString().toStdU16String();
        sources.emplace_back(id, u8(file));
        for (const fs::path& p : {file, fs::absolute(file, ec), file.lexically_normal()}) literals.emplace_back(data::sqlPath(p), "@@" + id + "@@");
    }
    const std::string workSql = data::sqlPath(work), workText = workSql.substr(1, workSql.size() - 2);  // as SQL writes it

    RecipeExportResult result;
    result.run = run;
    const QJsonArray datasets = run.value("datasets").toArray();
    if (std::size_t(datasets.size()) != steps.size()) return Status{ErrorCode::Internal, "the run and the recorded steps differ"};
    for (std::size_t i = 0; i < steps.size(); ++i) {
        ExportStep& st = steps[i];
        for (auto& sql : st.statements)
            for (const auto& [from, to] : literals) replaceAll(sql, from, to);
        bool asSql = exportedAsSql(st.op) && !st.statements.empty();
        for (const auto& sql : st.statements)
            if (sql.find(workText) != std::string::npos) asSql = false;
        if (asSql) continue;
        const std::string file = datasets[qsizetype(i)].toObject().value("file").toString().toStdString();
        fs::create_directories(out / "data", ec);
        fs::copy_file(replay.out / file, out / "data" / file, ec);
        if (ec) return Status{ErrorCode::IoError, "cannot copy " + file + " to " + u8(out / "data") + ": " + ec.message()};
        st.statements.clear();
        st.parquet = "data/" + file;
        result.fromFiles.push_back(st.name);
    }
    result.datasets = int(steps.size());

    std::string duckdbVersion = data::Database::libraryVersion();
    if (duckdbVersion.starts_with('v')) duckdbVersion.erase(0, 1);
    const std::string top = settings(sources, datasets, duckdbVersion);

    // v1.2 U8: the Discover steps with a stored fit, checked again with numpy and scikit-learn on request.
    std::string checks;
    for (const auto& st : steps)
        if (checkedWithScikitLearn(st.op))
            checks += "    (" + pyString(st.id) + ", " + pyString(st.op) + ", " + pyString(st.name) + ", json.loads(" +
                      pyString(QJsonDocument(st.params).toJson(QJsonDocument::Compact).toStdString()) + ")),\n";
    const std::string sklearn = checks.empty() ? std::string("\nSCIKIT_LEARN = []\n")
                                               : std::string(kScikitLearn) + "\n\n# Discover steps checked by --scikit-learn (numpy and scikit-learn needed).\nSCIKIT_LEARN = [\n" + checks + "]\n";
    std::string script = header(options, duckdbVersion, true) + "\n" + kImports + "\nHERE = Path(__file__).resolve().parent\n\n" + top + kHelpers + sklearn +
                         "\n\ndef run_steps():\n";
    for (const auto& st : steps) script += "    # " + st.id + ": " + st.op + " -> " + oneLine(st.name) + "\n" + stepCall(st, "    ");
    script += kMain;

    QJsonArray cells;
    cells.append(cell("markdown", "# Recipe: " + oneLine(options.title) +
                                      "\n\nExported by EDA Workbench " + oneLine(options.replay.appVersion) +
                                      ". Each cell below makes one dataset again with the app's SQL (DuckDB); `datasets[name].df()` "
                                      "gives it as a pandas DataFrame. The last cell compares every dataset with the app's checksum.\n\n"
                                      "Needs `pip install duckdb==" + duckdbVersion + " pandas`. Start Jupyter in this folder."));
    cells.append(cell("code", header(options, duckdbVersion, false) + "\n" + kImports +
                                  "\nHERE = Path.cwd()  # Jupyter starts in the notebook's folder\n\n" + top + kHelpers + (checks.empty() ? "" : kScikitLearn)));
    for (const auto& st : steps) {
        cells.append(cell("markdown", "## " + st.id + ": " + oneLine(st.name) + "\n\n`" + st.op + "`" +
                                          (st.parquet.empty() ? std::string() : " (made by the app; read from `" + st.parquet + "`)")));
        cells.append(cell("code", stepCall(st, "") + "datasets[" + pyString(st.name) + "].limit(5).df()"));
        if (checkedWithScikitLearn(st.op))
            cells.append(cell("code", "# Check with numpy and scikit-learn (pip install numpy scikit-learn)\nscikit_learn_check(" + pyString(st.id) + ", " +
                                          pyString(st.op) + ", " + pyString(st.name) + ", json.loads(" +
                                          pyString(QJsonDocument(st.params).toJson(QJsonDocument::Compact).toStdString()) + "))"));
    }
    cells.append(cell("markdown", "## Compare with the app"));
    cells.append(cell("code", "compare()"));
    const QJsonObject notebook{{"cells", cells},
                               {"metadata", QJsonObject{{"kernelspec", QJsonObject{{"display_name", "Python 3"}, {"language", "python"}, {"name", "python3"}}},
                                                        {"language_info", QJsonObject{{"name", "python"}}}}},
                               {"nbformat", 4},
                               {"nbformat_minor", 4}};

    fs::create_directories(out, ec);
    EDA_RETURN_IF_ERROR(writeText(out / kRecipeScriptFile, script));
    EDA_RETURN_IF_ERROR(writeJsonAtomic(out / kRecipeNotebookFile, notebook));
    return result;
}

}  // namespace eda::project
