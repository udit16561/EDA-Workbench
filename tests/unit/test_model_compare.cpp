// v1.3b: the native side of the model comparison (src/workers/ModelCompare) without Python: the
// manifest, the five confirmations, and results that must not be accepted.
#include <gtest/gtest.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "support/TestUtil.h"
#include "workers/ModelCompare.h"

using namespace eda;
using namespace eda::workers;
using analytics::AdvisorPlan;
using analytics::ModelTask;

namespace {

CompareJob job() {
    CompareJob j;
    j.plan = AdvisorPlan{"load", ModelTask::Regression, "ts", "machine", 4, {}};
    for (auto c : analytics::kConfirmations) j.plan.confirmed.insert(c);
    j.inputs = {{"speed", true}, {"state \"x\"", false}};
    j.dataPath = "C:/data/compare.parquet";
    return j;
}

QJsonObject result() {
    QJsonArray folds, models, confirmed;
    for (int i = 1; i <= 2; ++i)
        folds.append(QJsonObject{{"fold", i}, {"train_rows", 100 * i}, {"test_rows", 50}, {"shared_rows", 0}, {"repeated_rows", 1},
                                 {"unseen_class_rows", 0}, {"train_until", "1704067200000000"}, {"test_from", "1704067200000001"},
                                 {"test_until", "1704070800000000"}, {"train_rows_not_before_test", 0}, {"train_groups", 3},
                                 {"test_groups", 1}, {"shared_groups", 0}});
    for (const char* name : {"baseline", "linear", "random_forest", "gradient_boosting"}) {
        const QJsonArray s{QJsonObject{{"mae", 2.0}, {"r2", 0.5}}, QJsonObject{{"mae", 3.0}, {"r2", 0.4}}};
        models.append(QJsonObject{{"name", name}, {"test", s}, {"train", s}});
    }
    for (auto c : analytics::kConfirmations) confirmed.append(analytics::toString(c));
    const QJsonObject comparison{{"task", "regression"}, {"rows", 400}, {"inputs", QJsonArray{"f0", "f1"}}, {"confirmed", confirmed},
                                 {"seed", 42}, {"preprocessing_fit_on", "train"}, {"validation", "chronological_group"}, {"metric", "mae"},
                                 {"higher_is_better", false}, {"folds", folds},
                                 {"skipped", QJsonArray{QJsonObject{{"fold", 3}, {"reason", "too few rows"}}}}, {"models", models},
                                 {"single_input_metric", "r2"},
                                 {"single_inputs", QJsonArray{QJsonObject{{"column", "f0"}, {"score", 0.4}}, QJsonObject{{"column", "f1"}, {"score", -0.1}}}}};
    return {{"schema_version", 1}, {"job_id", "c1"}, {"status", "ok"}, {"exit_code", 0}, {"worker", QJsonObject{}},
            {"versions", QJsonObject{}}, {"comparison", comparison}, {"timings_ms", QJsonObject{}}};
}

std::string text(const QJsonObject& o) { return QJsonDocument(o).toJson().toStdString(); }

// The result with one value of the comparison changed.
std::string with(const char* key, const QJsonValue& value) {
    QJsonObject r = result(), c = r["comparison"].toObject();
    c[key] = value;
    r["comparison"] = c;
    return text(r);
}
std::string withFold(const char* key, const QJsonValue& value) {
    QJsonArray folds = result()["comparison"].toObject()["folds"].toArray();
    QJsonObject f = folds[1].toObject();
    if (value.isUndefined()) f.remove(key);
    else f[key] = value;
    folds[1] = f;
    return with("folds", folds);
}

}  // namespace

TEST(ModelCompare, TheManifestSaysWhatWasConfirmedAndHowToTest) {
    const CompareJob j = job();
    const QJsonObject m = QJsonDocument::fromJson(QByteArray::fromStdString(compareManifest(j, "c1", "C:/x/cancel.request"))).object();
    EXPECT_EQ(m["kind"].toString(), "compare");
    EXPECT_EQ(m["confirmed"].toArray().size(), 5);
    EXPECT_EQ(m["validation"].toString(), "chronological_group");
    EXPECT_EQ(m["folds"].toInt(), 4);
    const QJsonArray inputs = m["inputs"].toArray();
    ASSERT_EQ(inputs.size(), 2);
    EXPECT_EQ(inputs[1].toObject()["column"].toString(), "f1") << "the worker never sees the user's column names";
    EXPECT_EQ(inputs[1].toObject()["type"].toString(), "category");
}

TEST(ModelCompare, AcceptsACompleteResult) {
    const auto c = parseComparison(text(result()), "c1", job());
    ASSERT_TRUE(c.isOk()) << c.status().toString();
    EXPECT_EQ(c->rows, 400u);
    ASSERT_EQ(c->folds.size(), 2u);
    EXPECT_EQ(c->folds[1].trainRows, 200u);
    EXPECT_EQ(c->folds[0].testFrom - c->folds[0].trainUntil, 1) << "microseconds are kept exactly";
    ASSERT_EQ(c->models.size(), 4u);
    EXPECT_EQ(c->models[0].test, (std::vector<double>{2.0, 3.0}));
    ASSERT_EQ(c->alone.size(), 2u);
    EXPECT_EQ(c->alone[1].first, "state \"x\"") << "the user's column name again";
    EXPECT_EQ(c->skipped, std::vector<std::string>{"Fold 3: too few rows"});
}

TEST(ModelCompare, RejectsResultsThatDoNotFitThePlan) {
    const auto rejects = [](const std::string& json, const std::string& why) {
        const auto c = parseComparison(json, "c1", job());
        ASSERT_FALSE(c.isOk()) << why;
        EXPECT_NE(c.status().message().find(why), std::string::npos) << c.status().message();
    };
    rejects(with("validation", "random"), "another validation");
    rejects(with("validation", "chronological"), "another validation");
    rejects(with("task", "classification"), "another task");
    rejects(with("preprocessing_fit_on", "all"), "training rows only");
    rejects(with("metric", "r2"), "another score");
    rejects(with("higher_is_better", true), "another score");
    rejects(with("confirmed", QJsonArray{"target", "task", "time", "groups"}), "not every confirmation");
    rejects(withFold("shared_rows", 1), "fold 2 mixes");
    rejects(withFold("shared_groups", 1), "fold 2 mixes");
    rejects(withFold("train_rows_not_before_test", 1), "fold 2 mixes");
    rejects(withFold("test_from", "1704067200000000"), "fold 2 mixes");
    for (const char* key : {"shared_rows", "repeated_rows", "shared_groups", "train_until", "train_rows_not_before_test"})
        rejects(withFold(key, QJsonValue(QJsonValue::Undefined)), "audit of a fold is incomplete");
    rejects(with("folds", QJsonArray{}), "fewer than two folds");
    rejects(with("single_inputs", QJsonArray{}), "audit of an input is missing");
    QJsonArray models = result()["comparison"].toObject()["models"].toArray();
    QJsonObject linear = models[1].toObject();
    linear["test"] = QJsonArray{QJsonObject{{"mae", 2.0}}};
    models[1] = linear;
    rejects(with("models", models), "incomplete");
    models.removeFirst();
    rejects(with("models", models), "a model is missing");
    EXPECT_FALSE(parseComparison(text(result()), "another", job()).isOk());
    QJsonObject train = result();
    train.remove("comparison");
    EXPECT_FALSE(parseComparison(text(train), "c1", job()).isOk()) << "the result of another kind of job";

    QJsonObject error = result();
    error["status"] = "error";
    error["exit_code"] = 3;
    error["error"] = QJsonObject{{"kind", "invalid_split"}, {"message", "too few groups"}};
    EXPECT_EQ(parseComparison(text(error), "c1", job()).status().message(), "too few groups");
}

TEST(ModelCompare, NeverStartsWithoutTheFiveConfirmations) {
    for (auto c : analytics::kConfirmations) {
        CompareJob j = job();
        j.plan.confirmed.erase(c);
        const auto r = runModelComparison(WorkerConfig{}, j);
        ASSERT_FALSE(r.isOk());
        EXPECT_NE(r.status().message().find(std::string("not confirmed yet: ") + analytics::toString(c)), std::string::npos);
    }
}

TEST(ModelCompare, SaysWhyItIsLockedAndFindsTheAiPack) {
    EXPECT_NE(modelCompareUnavailableReason(WorkerConfig{}).find("needs the AI pack"), std::string::npos);
    EXPECT_EQ(runModelComparison(WorkerConfig{}, job()).status().code(), ErrorCode::NotFound);

    test::TempDir app("compare-pack");
    const auto pack = app / "aipack";
    for (const char* d : {"python", "python_label_worker", "models", "python_worker/src/eda_worker"}) std::filesystem::create_directories(pack / d);
    test::writeText(pack / "python" / "python.exe", "");
    test::writeText(pack / "python_label_worker" / "label_job.py", "");
    test::writeText(pack / "python_worker/src/eda_worker/__main__.py", "");
    WorkerConfig c;
    EXPECT_FALSE(useAiPackWorker(app.path(), c)) << "an older pack, without the comparison";
    EXPECT_TRUE(c.python.empty()) << "unchanged";
    WorkerConfig older;
    older.python = pack / "python" / "python.exe";
    older.workerSrc = pack / "python_worker/src";
    EXPECT_NE(modelCompareUnavailableReason(older).find("replace it"), std::string::npos);
    test::writeText(pack / "python_worker/src/eda_worker/compare.py", "");
    ASSERT_TRUE(useAiPackWorker(app.path(), c));
    EXPECT_EQ(c.python, pack / "python" / "python.exe");
    EXPECT_TRUE(modelCompareUnavailableReason(c).empty());
}
