#include "project/PipelineExport.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include "project/JsonIo.h"

static void initPipelineCode() { Q_INIT_RESOURCE(pipeline_code); }

namespace eda::project {

namespace fs = std::filesystem;

namespace {

Status write(const fs::path& file, const QByteArray& bytes) {
    QFile f(detail::qpath(file));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(bytes) != bytes.size()) return {ErrorCode::IoError, "could not write " + detail::u8(file)};
    f.close();
    return Status::ok();
}

// The steps after loading, shared by the script and the notebook.
const char* kLoad = R"PY(import json
import sys
from pathlib import Path

HERE = Path(globals().get("__file__", "run_pipeline.py")).resolve().parent
sys.path.insert(0, str(HERE))
import pipeline_core as core

card = json.loads((HERE / "card.json").read_text(encoding="utf-8"))
inputs = json.loads((HERE / "inputs.json").read_text(encoding="utf-8"))
expected = json.loads((HERE / "expected.json").read_text(encoding="utf-8"))
columns = core.load_parquet(str(HERE / "data.parquet"))
)PY";

const char* kRun = R"PY(result = core.finite(core.run(columns, inputs, card))
for m in result["models"]:
    print(f"{m['model']:<24} {result['metric']} {m['mean']}")
print("chosen:", result["chosen"], result["chosen_params"], "holdout:", result["holdout"])
)PY";

const char* kCheck = R"PY(TOLERANCE = 1e-6


def worst_difference(a, b):
    """The largest difference between two results, over every score of every fold and the holdout."""
    if isinstance(a, dict) and isinstance(b, dict):
        return max([worst_difference(a.get(k), b.get(k)) for k in set(a) | set(b)] or [0.0])
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            return float("inf")
        return max([worst_difference(x, y) for x, y in zip(a, b)] or [0.0])
    if isinstance(a, (int, float)) and isinstance(b, (int, float)) and not isinstance(a, bool):
        return abs(float(a) - float(b))
    return 0.0 if a == b else float("inf")


scores = lambda r: {"models": [{"model": m["model"], "test": m["test"]} for m in r["models"]], "holdout": r["holdout"], "chosen": r["chosen"]}  # noqa: E731
difference = worst_difference(scores(expected), scores(result))
print(f"largest difference from the app's scores: {difference:.3g} (tolerance {TOLERANCE})")
)PY";

const char* kPipeline = R"PY(# The chosen model as a scikit-learn Pipeline, fitted on every row (as the app does before the holdout)
x, kinds, y, t, g, prev_y = core.prepare(columns, inputs, card)
if result["chosen"] not in ("seasonal_naive",):
    pipe = core.build_pipeline(result["chosen"], list(x), kinds, card, int(card["seed"]), result["chosen_params"])
    print(pipe)
)PY";

QJsonArray lines(const std::string& code) {
    QJsonArray out;
    const QStringList parts = QString::fromStdString(code).split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < parts.size(); ++i) {
        if (i + 1 == parts.size() && parts[i].isEmpty()) break;
        out.append(parts[i] + (i + 1 < parts.size() ? QStringLiteral("\n") : QString()));
    }
    return out;
}

QJsonObject codeCell(const std::string& code) {
    return QJsonObject{{"cell_type", "code"}, {"metadata", QJsonObject{}}, {"execution_count", QJsonValue()}, {"outputs", QJsonArray{}}, {"source", lines(code)}};
}
QJsonObject textCell(const std::string& text) { return QJsonObject{{"cell_type", "markdown"}, {"metadata", QJsonObject{}}, {"source", lines(text)}}; }

}  // namespace

std::string pipelineCoreSource() {
    initPipelineCode();
    QFile f(QStringLiteral(":/pipeline/pipeline_core.py"));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.readAll().toStdString();
}

Result<std::vector<fs::path>> exportPipelineCode(const PipelineExport& e) {
    const std::string core = pipelineCoreSource();
    if (core.empty()) return Status{ErrorCode::Internal, "the pipeline code is missing from this build"};
    std::error_code ec;
    fs::create_directories(e.folder, ec);
    if (ec) return Status{ErrorCode::IoError, "could not create " + detail::u8(e.folder) + ": " + ec.message()};
    std::vector<fs::path> out;
    const auto add = [&](const char* name, const QByteArray& bytes) -> Status {
        EDA_RETURN_IF_ERROR(write(e.folder / name, bytes));
        out.push_back(e.folder / name);
        return Status::ok();
    };
    fs::copy_file(e.data, e.folder / "data.parquet", fs::copy_options::overwrite_existing, ec);
    if (ec) return Status{ErrorCode::IoError, "could not copy the data: " + ec.message()};
    out.push_back(e.folder / "data.parquet");
    EDA_RETURN_IF_ERROR(add("card.json", QJsonDocument(QJsonDocument::fromJson(QByteArray::fromStdString(e.cardJson)).object()).toJson(QJsonDocument::Indented)));
    QJsonArray inputs;
    for (std::size_t i = 0; i < e.inputs.size(); ++i)
        inputs.append(QJsonObject{{"column", QStringLiteral("f%1").arg(i)}, {"name", QString::fromStdString(e.inputs[i].column)}, {"type", QString::fromStdString(e.inputs[i].type)}});
    EDA_RETURN_IF_ERROR(add("inputs.json", QJsonDocument(inputs).toJson(QJsonDocument::Indented)));
    EDA_RETURN_IF_ERROR(add("expected.json", QJsonDocument(e.result).toJson(QJsonDocument::Indented)));
    EDA_RETURN_IF_ERROR(add("pipeline_core.py", QByteArray::fromStdString(core)));
    const std::string script = std::string("\"\"\"Reruns a pipeline exported from EDA Workbench and checks that every score equals the app's within 1e-6.\n\n"
                                           "Needs Python 3.10+ with numpy, pyarrow and scikit-learn (LightGBM, XGBoost or CatBoost only if the card uses them).\n"
                                           "Run: python run_pipeline.py   (exit code 0 when the scores match)\n\"\"\"\n") +
                               kLoad + "\n" + kRun + "\n" + kCheck + "\n" + kPipeline +
                               "\nsys.exit(0 if difference <= TOLERANCE else 1)\n";
    EDA_RETURN_IF_ERROR(add("run_pipeline.py", QByteArray::fromStdString(script)));
    const QJsonArray cells{textCell("# Pipeline exported from EDA Workbench\n\nThe card, the data and the app's scores are in this folder. The cells rerun the card "
                                    "with the same seed and compare every score with the app's (tolerance 1e-6), then show the chosen model as a "
                                    "scikit-learn Pipeline.\n"),
                           codeCell(kLoad), codeCell(kRun), codeCell(kCheck + std::string("assert difference <= TOLERANCE\n")), codeCell(kPipeline)};
    const QJsonObject nb{{"cells", cells},
                         {"metadata", QJsonObject{{"kernelspec", QJsonObject{{"display_name", "Python 3"}, {"language", "python"}, {"name", "python3"}}},
                                                  {"language_info", QJsonObject{{"name", "python"}}}}},
                         {"nbformat", 4},
                         {"nbformat_minor", 5}};
    EDA_RETURN_IF_ERROR(add("pipeline.ipynb", QJsonDocument(nb).toJson(QJsonDocument::Indented)));
    return out;
}

}  // namespace eda::project
