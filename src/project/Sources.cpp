#include "project/Sources.h"

#include "core/Paths.h"
#include "core/SafeText.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>

#include <cctype>
#include <cmath>
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <format>
#include <system_error>

#include "project/JsonIo.h"

namespace eda::project {
namespace fs = std::filesystem;
using namespace detail;

const char* toString(SourceState s) noexcept {
    switch (s) {
        case SourceState::Unchanged: return "unchanged";
        case SourceState::Changed: return "changed";
        case SourceState::Missing: return "missing";
    }
    return "missing";
}

namespace {

fs::path absoluteNormal(const fs::path& p) {
    std::error_code ec;
    return fs::absolute(p, ec).lexically_normal();
}

std::string mtimeUtc(const fs::path& p) {
    std::error_code ec;
    const auto ft = fs::last_write_time(p, ec);
    if (ec) return {};
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    return std::format("{:%Y-%m-%dT%H:%M:%SZ}", std::chrono::floor<std::chrono::seconds>(sys));
}

Result<std::string> sha256File(const fs::path& p, const CancellationToken* token) {
    QFile f(qpath(p));
    if (!f.open(QIODevice::ReadOnly)) return Status{ErrorCode::IoError, "cannot read " + u8(p) + ": " + f.errorString().toStdString()};
    QCryptographicHash h(QCryptographicHash::Sha256);
    QByteArray buf;
    while (!(buf = f.read(4 << 20)).isEmpty()) {
        if (token && token->isCancelled()) return Status{ErrorCode::Cancelled, "cancelled"};
        h.addData(buf);
    }
    if (f.error() != QFileDevice::NoError) return Status{ErrorCode::IoError, "read error in " + u8(p) + ": " + f.errorString().toStdString()};
    return h.result().toHex().toStdString();
}

std::string charParam(char c) { return c ? std::string(1, c) : std::string(); }

}  // namespace

std::string sourceIdFor(const fs::path& file) {
    std::wstring key = absoluteNormal(file).wstring();
#ifdef _WIN32
    std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    std::replace(key.begin(), key.end(), L'/', L'\\');
#endif
    const QByteArray bytes = QString::fromStdWString(key).toUtf8();
    return "src_" + QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).left(16).toHex().toStdString();
}

Result<SourceRecord> describeSource(const fs::path& file, const CancellationToken* token) {
    std::error_code ec;
    const fs::path abs = absoluteNormal(file);
    if (Status st = checkPathLength(abs); !st.isOk()) return st;
    if (!fs::is_regular_file(abs, ec)) return Status{ErrorCode::NotFound, "source file not found: " + u8(abs)};
    SourceRecord r;
    r.id = sourceIdFor(abs);
    r.path = abs;
    r.bytes = fs::file_size(abs, ec);
    r.modifiedUtc = mtimeUtc(abs);
    EDA_ASSIGN_OR_RETURN(r.sha256, sha256File(abs, token));
    return r;
}

SourceState checkSource(const SourceRecord& rec) {
    std::error_code ec;
    if (!fs::is_regular_file(rec.path, ec)) return SourceState::Missing;
    if (fs::file_size(rec.path, ec) != rec.bytes || mtimeUtc(rec.path) != rec.modifiedUtc) return SourceState::Changed;
    return SourceState::Unchanged;
}

Result<bool> sourceIsByteIdentical(const SourceRecord& rec, const CancellationToken* token) {
    EDA_ASSIGN_OR_RETURN(std::string h, sha256File(rec.path, token));
    return h == rec.sha256;
}

namespace {

// The path of a source in the project file. A relative one must stay inside the project folder; a full one
// may be anywhere (the user's own data) but must be an ordinary file name, not a device or a hidden stream.
Status checkStoredPath(const QString& text) {
    const auto refuse = [](const char* why) { return Status{ErrorCode::InvalidArgument, std::string("the path of a source ") + why}; };
    if (text.isEmpty()) return refuse("is empty");
    const QString slashes = QString(text).replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (slashes.startsWith("//./") || slashes.startsWith("//?/")) return refuse("names a device");
    const fs::path p(text.toStdU16String());
    if (p.is_relative()) {
        if (p.has_root_name() || p.has_root_directory()) return refuse("is neither full nor inside the project");
        const fs::path clean = p.lexically_normal();
        if (clean.empty() || *clean.begin() == "..") return refuse("leaves the project folder");
    }
    for (const auto& part : p.lexically_normal().relative_path()) {
        const auto name = part.u8string();
        if (!name.empty() && !isSafeFileName(std::string(name.begin(), name.end()))) return refuse("is not an ordinary file name");
    }
    return Status::ok();
}

}  // namespace

std::vector<std::string> networkSources(const fs::path& projectDir, const std::vector<SourceRecord>& sources) {
    const auto server = [](const fs::path& p) {
        const std::string root = u8(p.lexically_normal().root_name());  // \\server for a network path, C: for a drive
        if (root.size() < 3 || (root[0] != '\\' && root[0] != '/')) return std::string();
        std::string name = root.substr(2);
        for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
        return name;
    };
    std::error_code ec;
    const std::string own = server(fs::absolute(projectDir, ec));
    std::vector<std::string> out;
    for (const auto& s : sources) {
        const std::string name = server(s.path);
        if (!name.empty() && name != own && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
    }
    return out;
}

Result<std::vector<SourceRecord>> loadSources(const fs::path& projectDir) {
    std::vector<SourceRecord> out;
    std::error_code ec;
    const fs::path file = projectDir / kSourcesFile;
    if (!fs::exists(file, ec)) return out;
    EDA_ASSIGN_OR_RETURN(QJsonObject o, readJsonObject(file));
    EDA_ASSIGN_OR_RETURN(int version, readSchemaVersion(o, kSourcesFile));
    if (version > 1) return Status{ErrorCode::InvalidArgument, std::string(kSourcesFile) + " was written by a newer version"};
    const auto bad = [](const std::string& why) { return Status{ErrorCode::InvalidArgument, std::string(kSourcesFile) + ": " + why}; };
    if (o.contains("sources") && !o.value("sources").isArray()) return bad("sources must be an array");
    for (const auto& v : o.value("sources").toArray()) {
        if (!v.isObject()) return bad("a source must be an object");
        const QJsonObject s = v.toObject();
        for (const char* key : {"id", "path", "modified", "sha256"})
            if (s.contains(key) && !s.value(key).isString()) return bad(std::string("the ") + key + " of a source must be text");
        constexpr double kMaxExact = 9007199254740992.0;  // 2^53: the largest whole number JSON keeps exactly
        if (s.contains("bytes")) {
            const double n = s.value("bytes").isDouble() ? s.value("bytes").toDouble() : -1.0;
            if (!(n >= 0.0 && n <= kMaxExact && std::floor(n) == n)) return bad("the size of a source must be a whole number of bytes");
        }
        if (Status st = checkStoredPath(s.value("path").toString()); !st.isOk()) return bad(st.message());
        SourceRecord r;
        r.id = s.value("id").toString().toStdString();
        r.path = fs::path(s.value("path").toString().toStdU16String());
        if (r.path.is_relative()) r.path = (projectDir / r.path).lexically_normal();  // a source inside the project folder
        r.bytes = static_cast<std::uint64_t>(s.value("bytes").toDouble());
        r.modifiedUtc = s.value("modified").toString().toStdString();
        r.sha256 = s.value("sha256").toString().toStdString();
        if (r.id.rfind("src_", 0) != 0 || r.path.empty())
            return Status{ErrorCode::InvalidArgument, std::string(kSourcesFile) + ": a source needs an id (src_…) and a path"};
        out.push_back(std::move(r));
    }
    return out;
}

Status saveSources(const fs::path& projectDir, const std::vector<SourceRecord>& sources) {
    QJsonArray arr;
    std::error_code ec;
    const fs::path base = fs::absolute(projectDir, ec).lexically_normal();
    for (const auto& r : sources) {
        // a source inside the project folder is stored relative to it, so the folder can be moved or zipped
        fs::path stored = r.path;
        const fs::path rel = r.path.lexically_relative(base);
        if (!rel.empty() && rel.native().rfind(L"..", 0) != 0 && !rel.is_absolute()) stored = rel;
        arr.append(QJsonObject{{"id", QString::fromStdString(r.id)},
                               {"path", QString::fromStdU16String(stored.generic_u16string())},
                               {"bytes", double(r.bytes)},
                               {"modified", QString::fromStdString(r.modifiedUtc)},
                               {"sha256", QString::fromStdString(r.sha256)}});
    }
    return writeJsonAtomic(projectDir / kSourcesFile, QJsonObject{{"schema_version", 1}, {"sources", arr}});
}

// ---------------------------------------------------------------- import.csv params

QJsonObject csvImportParams(const data::CsvImportSpec& spec) {
    const auto& d = spec.dialect;
    QJsonArray nulls;
    for (const auto& t : d.nullTokens) nulls.append(QString::fromStdString(t));
    QJsonArray cols;
    for (const auto& c : spec.columns) {
        QJsonObject o{{"name", QString::fromStdString(c.name)}, {"type", QString::fromLatin1(data::toString(c.kind))}};
        if (!c.format.empty()) o.insert("format", QString::fromStdString(c.format));
        if (c.fillDown) o.insert("fill_down", true);
        cols.append(o);
    }
    QJsonObject p{{"delimiter", QString::fromStdString(charParam(d.delimiter))},
                  {"quote", QString::fromStdString(charParam(d.quote))},
                  {"header", d.header},
                  {"skip_rows", d.skipLines},
                  {"encoding", QString::fromStdString(d.encoding)},
                  {"decimal", QString::fromStdString(charParam(d.decimal))},
                  {"null_values", nulls},
                  {"columns", cols}};
    if (d.quotedNewlines) p.insert("multiline", true);
    if (d.thousands) p.insert("thousands", QString::fromStdString(charParam(d.thousands)));
    return p;
}

Result<data::CsvImportSpec> csvImportSpecFromParams(const QJsonObject& p) {
    data::CsvImportSpec spec;
    auto& d = spec.dialect;
    auto oneChar = [&](const char* key, char& out, bool allowEmpty) -> Status {
        if (!p.contains(key)) return Status::ok();
        const std::string s = p.value(key).toString().toStdString();
        if (s.size() > 1 || (s.empty() && !allowEmpty))
            return {ErrorCode::InvalidArgument, std::string("import.csv: '") + key + "' must be one character"};
        out = s.empty() ? 0 : s[0];
        return Status::ok();
    };
    EDA_RETURN_IF_ERROR(oneChar("delimiter", d.delimiter, false));
    EDA_RETURN_IF_ERROR(oneChar("quote", d.quote, false));
    EDA_RETURN_IF_ERROR(oneChar("decimal", d.decimal, false));
    EDA_RETURN_IF_ERROR(oneChar("thousands", d.thousands, true));
    d.header = p.value("header").toBool(true);
    d.quotedNewlines = p.value("multiline").toBool(false);
    d.skipLines = p.value("skip_rows").toInt(0);
    if (d.skipLines < 0) return Status{ErrorCode::InvalidArgument, "import.csv: 'skip_rows' must not be negative"};
    if (p.contains("encoding")) d.encoding = p.value("encoding").toString().toStdString();
    if (d.encoding != "utf-8" && d.encoding != "utf-16" && d.encoding != "latin-1")
        return Status{ErrorCode::InvalidArgument, "import.csv: unsupported encoding '" + d.encoding + "'"};
    for (const auto& v : p.value("null_values").toArray()) d.nullTokens.push_back(v.toString().toStdString());
    static const std::vector<std::pair<std::string, data::ColumnKind>> kinds = {
        {"integer", data::ColumnKind::Integer}, {"double", data::ColumnKind::Double},     {"boolean", data::ColumnKind::Boolean},
        {"date", data::ColumnKind::Date},       {"timestamp", data::ColumnKind::Timestamp}, {"time", data::ColumnKind::Time},
        {"duration", data::ColumnKind::Duration}, {"text", data::ColumnKind::Text}};
    for (const auto& v : p.value("columns").toArray()) {
        const QJsonObject c = v.toObject();
        data::CsvColumnSpec col;
        col.name = c.value("name").toString().toStdString();
        const std::string type = c.value("type").toString().toStdString();
        const auto it = std::find_if(kinds.begin(), kinds.end(), [&](const auto& k) { return k.first == type; });
        if (col.name.empty() || it == kinds.end())
            return Status{ErrorCode::InvalidArgument, "import.csv: column needs a name and a known type (got '" + type + "')"};
        col.kind = it->second;
        col.format = c.value("format").toString().toStdString();
        col.fillDown = c.value("fill_down").toBool(false);
        const bool needsFormat = col.kind == data::ColumnKind::Date || col.kind == data::ColumnKind::Timestamp || col.kind == data::ColumnKind::Time;
        if (needsFormat && col.format.empty())
            return Status{ErrorCode::InvalidArgument, "import.csv: column '" + col.name + "' (" + type + ") needs a format"};
        spec.columns.push_back(std::move(col));
    }
    return spec;
}

}  // namespace eda::project
