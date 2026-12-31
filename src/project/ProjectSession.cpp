#include "project/ProjectSession.h"

#include <QDateTime>
#include <QJsonArray>

#include <algorithm>
#include <cwctype>
#include <system_error>

#include "project/JsonIo.h"

namespace eda::project {
namespace fs = std::filesystem;
using namespace detail;

ProjectSession::ProjectSession(fs::path dir, ProjectInfo info, Recipe recipe, std::vector<SourceRecord> sources,
                               std::string appVersion)
    : dir_(std::move(dir)),
      info_(std::move(info)),
      recipe_(std::move(recipe)),
      sources_(std::move(sources)),
      appVersion_(std::move(appVersion)) {}

Result<std::unique_ptr<ProjectSession>> ProjectSession::create(const fs::path& dir, const std::string& name,
                                                                const std::string& appVersion) {
    auto info = createProject(dir, name, appVersion);
    if (!info) return info.status();
    return std::unique_ptr<ProjectSession>(new ProjectSession(dir, *info, Recipe{}, {}, appVersion));
}

Result<std::unique_ptr<ProjectSession>> ProjectSession::open(const fs::path& dir, const std::string& appVersion) {
    auto info = openProject(dir);
    if (!info) return info.status();
    auto recipe = loadRecipe(dir);
    if (!recipe) return recipe.status();
    auto sources = loadSources(dir);
    if (!sources) return sources.status();
    return std::unique_ptr<ProjectSession>(new ProjectSession(dir, *info, *recipe, *sources, appVersion));
}

const SourceRecord* ProjectSession::source(const std::string& id) const {
    for (const auto& s : sources_) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

Status ProjectSession::registerSource(const SourceRecord& rec) {
    std::vector<SourceRecord> next = sources_;
    auto it = std::find_if(next.begin(), next.end(), [&](const SourceRecord& s) { return s.id == rec.id; });
    if (it != next.end()) *it = rec;
    else next.push_back(rec);
    EDA_RETURN_IF_ERROR(saveSources(dir_, next));
    sources_ = std::move(next);
    return Status::ok();
}

Result<RecipeStep> ProjectSession::appendStep(const std::string& op, const QJsonObject& params,
                                              const std::vector<std::string>& inputs, const std::string& author) {
    Recipe next = recipe_;
    auto step = project::appendStep(next, op, params, inputs, author);
    if (!step) return step.status();
    EDA_RETURN_IF_ERROR(saveRecipe(dir_, next));
    recipe_ = std::move(next);
    return step;
}

Status ProjectSession::setStepEnabled(const std::string& stepId, bool enabled) {
    Recipe next = recipe_;
    auto it = std::find_if(next.steps.begin(), next.steps.end(), [&](const RecipeStep& s) { return s.id == stepId; });
    if (it == next.steps.end()) return {ErrorCode::NotFound, "no step " + stepId};
    it->enabled = enabled;
    EDA_RETURN_IF_ERROR(saveRecipe(dir_, next));  // validates: an enabled step may not use a disabled one
    recipe_ = std::move(next);
    return Status::ok();
}

Status ProjectSession::saveInfo(ProjectInfo next) {
    next.appVersion = appVersion_;
    EDA_RETURN_IF_ERROR(saveProjectInfo(dir_, next));
    info_ = std::move(next);
    return Status::ok();
}

Status ProjectSession::setSetting(const std::string& key, const std::string& value) {
    if (key.empty()) return {ErrorCode::InvalidArgument, "setting key is empty"};
    ProjectInfo next = info_;
    next.settings[key] = value;
    return saveInfo(std::move(next));
}

Status ProjectSession::rename(const std::string& name) {
    if (name.empty()) return {ErrorCode::InvalidArgument, "project name is empty"};
    ProjectInfo next = info_;
    next.name = name;
    return saveInfo(std::move(next));
}

QJsonArray ProjectSession::statisticsResults() const {
    auto o = readJsonObject(dir_ / kStatisticsFile);
    return o ? o->value("results").toArray() : QJsonArray{};
}

Status ProjectSession::saveStatisticsResults(const QJsonArray& results) {
    return writeJsonAtomic(dir_ / kStatisticsFile, QJsonObject{{"schema_version", 1}, {"results", results}});
}

QJsonArray ProjectSession::comparisonResults() const {
    auto o = readJsonObject(dir_ / kComparisonsFile);
    return o ? o->value("results").toArray() : QJsonArray{};
}

Status ProjectSession::saveComparisonResults(const QJsonArray& results) {
    return writeJsonAtomic(dir_ / kComparisonsFile, QJsonObject{{"schema_version", 1}, {"results", results}});
}

QJsonArray ProjectSession::assistantHistory() const {
    auto o = readJsonObject(dir_ / kAssistantFile);
    return o && o->value("schema_version").toInt() == 1 ? o->value("entries").toArray() : QJsonArray{};
}

Status ProjectSession::saveAssistantHistory(const QJsonArray& entries) {
    return writeJsonAtomic(dir_ / kAssistantFile, QJsonObject{{"schema_version", 1}, {"entries", entries}});
}

QJsonArray ProjectSession::reportAnswers() const {
    auto o = readJsonObject(dir_ / kAnswersFile);
    return o && o->value("schema_version").toInt() == 1 ? o->value("answers").toArray() : QJsonArray{};
}

Status ProjectSession::saveReportAnswers(const QJsonArray& answers) {
    return writeJsonAtomic(dir_ / kAnswersFile, QJsonObject{{"schema_version", 1}, {"answers", answers}});
}

// ---------------------------------------------------------------- RecentProjects

namespace {

// Absolute, normalized, without a trailing separator (so filename() is the folder name).
fs::path normalized(const fs::path& p) {
    std::error_code ec;
    std::wstring s = fs::absolute(p, ec).lexically_normal().wstring();
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return fs::path(s);
}

// Comparison key: normalized, and lower-case on Windows (case-insensitive file system).
std::wstring key(const fs::path& p) {
    std::wstring s = normalized(p).wstring();
#ifdef _WIN32
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    std::replace(s.begin(), s.end(), L'/', L'\\');
#endif
    return s;
}

}  // namespace

RecentProjects::RecentProjects(fs::path file) : file_(std::move(file)) {}

std::vector<fs::path> RecentProjects::list() const {
    std::vector<fs::path> out;
    auto o = readJsonObject(file_);
    if (!o) return out;  // missing or unreadable → empty list (it is only a convenience)
    for (const auto& v : o->value("recent").toArray()) {
        if (v.isString() && !v.toString().isEmpty()) out.emplace_back(v.toString().toStdU16String());
        if (int(out.size()) == kMaxRecent) break;
    }
    return out;
}

std::string RecentProjects::openedAt(const fs::path& projectDir) const {
    auto o = readJsonObject(file_);
    if (!o) return {};
    const QJsonObject opened = o->value("opened").toObject();
    for (auto it = opened.begin(); it != opened.end(); ++it)
        if (key(fs::path(it.key().toStdU16String())) == key(projectDir)) return it.value().toString().toStdString();
    return {};
}

Status RecentProjects::write(const std::vector<fs::path>& items, const fs::path& opened) const {
    std::error_code ec;
    fs::create_directories(file_.parent_path(), ec);
    QJsonArray arr;
    QJsonObject times;
    const QJsonObject before = [&] {
        auto o = readJsonObject(file_);
        return o ? o->value("opened").toObject() : QJsonObject{};
    }();
    for (const auto& p : items) {
        const QString path = QString::fromStdU16String(p.u16string());
        arr.append(path);
        if (!opened.empty() && key(p) == key(opened)) times.insert(path, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        else if (before.contains(path)) times.insert(path, before.value(path));
    }
    return writeJsonAtomic(file_, QJsonObject{{"schema_version", 1}, {"recent", arr}, {"opened", times}});
}

Status RecentProjects::touch(const fs::path& projectDir) {
    const fs::path abs = normalized(projectDir);
    std::vector<fs::path> items{abs};
    for (const auto& p : list()) {
        if (key(p) != key(abs)) items.push_back(p);
    }
    if (int(items.size()) > kMaxRecent) items.resize(kMaxRecent);
    return write(items, abs);
}

Status RecentProjects::remove(const fs::path& projectDir) {
    std::vector<fs::path> items;
    for (const auto& p : list()) {
        if (key(p) != key(projectDir)) items.push_back(p);
    }
    return write(items);
}

ProjectSummary summarizeProject(const fs::path& dir) {
    ProjectSummary s;
    auto info = openProject(dir);
    if (!info) return s;
    s.exists = true;
    s.name = info->name;
    s.modified = info->modified;
    if (auto recipe = loadRecipe(dir)) {
        for (const auto& st : recipe->steps)
            if (st.enabled && st.op.rfind("import.", 0) == 0) ++s.datasets;
    }
    return s;
}

Status RecentProjects::prune() {
    std::vector<fs::path> items;
    for (const auto& p : list()) {
        if (looksLikeProject(p)) items.push_back(p);
    }
    return write(items);
}

}  // namespace eda::project
