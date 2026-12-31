#include "assistant/Ask.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <regex>

#include "data/duckdb/SqlGate.h"

static void initAskPlaybook() { Q_INIT_RESOURCE(assistant); }

namespace eda::assistant {
namespace {

// Units from the column name, first match wins (as in scripts/spikes/ask_eval.py).
const std::pair<const char*, const char*> kUnits[] = {
    {"_l_min", "litres per minute"}, {"_mm_s", "mm/s"}, {"_eur", "EUR"}, {"_usd", "USD"}, {"_bar", "bar"},
    {"_kg", "kg"},  {"_kw", "kW"},   {"_pct", "percent"}, {"_days", "days"}, {"_c", "degrees C"}};

const std::string& playbookFile() {
    static const std::string text = [] {
        initAskPlaybook();
        QFile f(QStringLiteral(":/assistant/ask_playbook.md"));
        return f.open(QIODevice::ReadOnly) ? f.readAll().toStdString() : std::string();
    }();
    return text;
}

bool plainName(const std::string& s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (unsigned char c : s)
        if (!(std::isalnum(c) || c == '_')) return false;
    return true;
}
std::string sqlName(const std::string& s) { return plainName(s) ? s : data::quoteIdentifier(s); }

// At most n characters, not cutting a UTF-8 sequence.
std::string prefix(const std::string& s, std::size_t n) {
    std::size_t i = 0, chars = 0;
    while (i < s.size() && chars < n) {
        ++i;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        ++chars;
    }
    return s.substr(0, i);
}

std::string withCommas(std::int64_t v) {
    std::string d = std::to_string(v < 0 ? -v : v), out;
    for (std::size_t i = 0; i < d.size(); ++i) {
        if (i && (d.size() - i) % 3 == 0) out += ',';
        out += d[i];
    }
    return v < 0 ? "-" + out : out;
}

Result<QJsonValue> jsonOf(data::Connection& conn, const std::string& sql, const data::ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(std::string text, data::queryString(conn, sql, exec));
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString("[" + text + "]"), &err);
    if (err.error != QJsonParseError::NoError) return Status(ErrorCode::Internal, "unreadable result");
    return doc.array().at(0);
}

std::string cellText(const QJsonValue& v) {
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (std::fabs(d - std::round(d)) < 1e-9 && std::fabs(d) < 1e15) return std::to_string(static_cast<long long>(std::llround(d)));
        return QString::number(d, 'g', 10).toStdString();
    }
    if (v.isString()) return v.toString().toStdString();
    if (v.isBool()) return v.toBool() ? "true" : "false";
    if (v.isArray()) return QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact).toStdString();
    if (v.isObject()) return QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact).toStdString();
    return {};
}

// Gate, then run. On success fills the result of `a`; otherwise returns the problem.
std::string gateAndRun(data::Connection& conn, const std::string& sql, const std::string& table, AskAnswer& a,
                       const data::ExecuteOptions& exec) {
    const data::GateVerdict v = data::checkReadOnlyQuery(conn, sql, {table});
    if (!v.allowed) return v.reason;
    // "\n)": a query that ends in a -- comment must not comment out the closing bracket
    auto head = data::execute(conn, "SELECT * FROM (" + sql + "\n) LIMIT 0", exec);
    if (!head) return head.status().message();
    const std::uint64_t n = head->columnCount();
    std::vector<std::string> header, alias;
    for (std::uint64_t i = 0; i < n; ++i) {
        header.push_back(head->columnName(i));
        alias.push_back("c" + std::to_string(i));
    }
    std::string aliases;
    for (const auto& x : alias) aliases += (aliases.empty() ? "" : ", ") + x;
    auto rows = jsonOf(conn,
                       "SELECT CAST(coalesce(to_json(list(r)), '[]') AS VARCHAR) FROM (SELECT * FROM (" + sql + "\n) AS r(" + aliases +
                           ") LIMIT " + std::to_string(kAskMaxRows + 1) + ") r",
                       exec);
    if (!rows) return rows.status().message();
    a.header = header;
    a.cells.clear();
    a.rows = {};
    const QJsonArray list = rows->toArray();
    a.truncated = list.size() > static_cast<qsizetype>(kAskMaxRows);
    for (qsizetype r = 0; r < list.size() && r < static_cast<qsizetype>(kAskMaxRows); ++r) {
        const QJsonObject o = list.at(r).toObject();
        std::vector<std::string> cells;
        QJsonArray typed;
        for (const auto& k : alias) {
            cells.push_back(cellText(o.value(QString::fromStdString(k))));
            typed.append(o.value(QString::fromStdString(k)));
        }
        a.cells.push_back(std::move(cells));
        a.rows.append(typed);
    }
    return {};
}

}  // namespace

int askPlaybookVersion() {
    const std::string& t = playbookFile();
    const auto p = t.find("ask-playbook-version:");
    return p == std::string::npos ? 0 : std::atoi(t.c_str() + p + 21);
}

std::string askTableName(const std::string& datasetName) {
    std::string out;
    for (unsigned char c : datasetName) {
        if (std::isalnum(c) && c < 0x80) out += static_cast<char>(std::tolower(c));
        else if (!out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) return "data";
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out = "t_" + out;
    return out;
}

std::string unitOf(const std::string& column) {
    for (const auto& [suffix, unit] : kUnits) {
        const std::string s = suffix;
        if (column.size() >= s.size() && column.compare(column.size() - s.size(), s.size(), s) == 0) return unit;
    }
    return {};
}

Result<AskTable> readAskTable(data::Connection& conn, const std::string& table, const data::ExecuteOptions& exec, const std::string& question) {
    AskTable t;
    t.name = table;
    const std::string rel = data::quoteIdentifier(table);
    EDA_ASSIGN_OR_RETURN(QJsonValue cols, jsonOf(conn,
                                                  "SELECT CAST(to_json(list({'n': column_name, 't': column_type})) AS VARCHAR) FROM (DESCRIBE SELECT * FROM " +
                                                      rel + ")",
                                                  exec));
    const QJsonArray all = cols.toArray();
    std::vector<std::string> names;
    for (const auto& c : all) names.push_back(c.toObject().value("n").toString().toStdString());
    for (std::size_t i : rankColumns(names, question, std::size_t(kAskMaxColumns))) {
        AskColumn col;
        col.name = names[i];
        col.type = all.at(qsizetype(i)).toObject().value("t").toString().toStdString();
        col.unit = unitOf(col.name);
        t.columns.push_back(std::move(col));
    }
    t.columnsLeftOut = static_cast<int>(names.size() - t.columns.size());
    std::string counts = "count(*)";
    for (const auto& c : t.columns) counts += ", count(*) - count(" + data::quoteIdentifier(c.name) + ")";
    EDA_ASSIGN_OR_RETURN(QJsonValue n, jsonOf(conn, "SELECT CAST(to_json(list_value(" + counts + ")) AS VARCHAR) FROM " + rel, exec));
    const QJsonArray nn = n.toArray();
    t.rows = static_cast<std::int64_t>(nn.at(0).toDouble());
    // v1.5 Z5: a big table's examples come from one random sample (one scan instead of one per column)
    std::string from = rel;
    if (std::uint64_t(t.rows) > kAskExampleSampleRows) {
        std::string sampleCols;
        for (const auto& c : t.columns) sampleCols += (sampleCols.empty() ? "" : ", ") + data::quoteIdentifier(c.name);
        EDA_RETURN_IF_ERROR(data::executeStatement(conn, "CREATE OR REPLACE TEMP TABLE ask_examples_sample AS SELECT " + sampleCols + " FROM " + rel +
                                                             " USING SAMPLE reservoir(" + std::to_string(kAskExampleSampleRows) + " ROWS) REPEATABLE (42)",
                                                   exec));
        from = "ask_examples_sample";
        t.examplesFromRows = kAskExampleSampleRows;
    }
    for (std::size_t i = 0; i < t.columns.size(); ++i) {
        auto& c = t.columns[i];
        c.missing = nn.at(static_cast<qsizetype>(i + 1)).toDouble() > 0;
        const std::string x = data::quoteIdentifier(c.name);
        EDA_ASSIGN_OR_RETURN(QJsonValue ex, jsonOf(conn,
                                                    "SELECT CAST(coalesce(to_json(list(v ORDER BY k DESC, v)), '[]') AS VARCHAR) FROM (SELECT CAST(" + x +
                                                        " AS VARCHAR) AS v, count(*) AS k FROM " + from + " WHERE " + x + " IS NOT NULL GROUP BY " + x +
                                                        " ORDER BY k DESC, v LIMIT 3)",
                                                    exec));
        for (const auto& v : ex.toArray()) c.examples.push_back(v.toString().toStdString());
    }
    if (t.examplesFromRows) EDA_RETURN_IF_ERROR(data::executeStatement(conn, "DROP TABLE IF EXISTS ask_examples_sample", exec));
    return t;
}

namespace {
// Lower-case words of a column name or a question: split at non-letters/digits and at lower-to-upper changes.
std::vector<std::string> wordsOf(const std::string& s) {
    std::vector<std::string> out;
    std::string w;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(s[i]);
        const bool alnum = std::isalnum(ch) || ch >= 0x80;
        const bool camel = i > 0 && std::isupper(ch) && std::islower(static_cast<unsigned char>(s[i - 1]));
        if (!alnum || camel) {
            if (!w.empty()) out.push_back(w);
            w.clear();
        }
        if (alnum) w += static_cast<char>(std::tolower(ch));
    }
    if (!w.empty()) out.push_back(w);
    return out;
}
}  // namespace

std::vector<std::size_t> rankColumns(const std::vector<std::string>& names, const std::string& question, std::size_t keep) {
    std::vector<std::size_t> idx(names.size());
    for (std::size_t i = 0; i < idx.size(); ++i) idx[i] = i;
    if (names.size() <= keep) return idx;
    const auto q = wordsOf(question);
    std::vector<int> score(names.size(), 0);
    for (std::size_t i = 0; i < names.size(); ++i) {
        for (const auto& w : wordsOf(names[i])) {
            for (const auto& qw : q) {
                if (w == qw) score[i] += 4;
                else if (w.size() >= 3 && qw.size() >= 3 && (w.rfind(qw.substr(0, 3), 0) == 0 || qw.rfind(w.substr(0, 3), 0) == 0)) score[i] += 1;
            }
        }
    }
    std::stable_sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return score[a] > score[b]; });
    idx.resize(keep);
    std::sort(idx.begin(), idx.end());
    return idx;
}

std::string tableCard(const AskTable& t) {
    std::string s = "Table: " + t.name + " (" + withCommas(t.rows) + " rows). Columns:";
    for (const auto& c : t.columns) {
        s += "\n- " + sqlName(c.name) + " " + c.type;
        if (!c.unit.empty()) s += ", unit " + c.unit;
        std::string ex;
        for (const auto& v : c.examples) ex += (ex.empty() ? "" : ", ") + (c.type == "VARCHAR" ? "'" + prefix(v, 40) + "'" : v);
        if (!ex.empty()) s += ", e.g. " + ex;
        if (c.missing) s += " (has missing values)";
    }
    if (t.columnsLeftOut > 0) s += "\n(" + std::to_string(t.columnsLeftOut) + " more columns are not listed and cannot be used.)";
    if (t.examplesFromRows) s += "\n(Example values are the most frequent in a random sample of " + withCommas(std::int64_t(t.examplesFromRows)) + " rows.)";
    return s;
}

std::string askGrammar() { return R"g(root ::= ("SELECT" | "WITH") [ \n] [^;`]+ ";"?)g" "\n"; }

int fitAskTable(AskTable& t, const IChatBackend& backend) {
    if (backend.dataLevel() >= kLevelExamples) return kLevelExamples;
    for (auto& c : t.columns) c.examples.clear();
    return kLevelAggregates;
}

std::string askSystemPrompt(const AskTable& t) {
    static const std::string playbook = std::regex_replace(playbookFile(), std::regex(R"(<!--[\s\S]*?-->\s*)"), "");
    return playbook + "\n## Your table\n" + tableCard(t);
}

std::string extractSql(const std::string& reply) {
    std::smatch m;
    std::string s = std::regex_search(reply, m, std::regex(R"(```(?:sql|SQL)?\s*([\s\S]*?)```)")) ? m[1].str() : reply;
    auto blank = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
    while (!s.empty() && (blank(s.back()) || s.back() == ';')) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && blank(s[i])) ++i;
    return s.substr(i);
}

std::vector<std::string> columnsRead(const std::string& sql, const AskTable& t) {
    std::string low;
    for (unsigned char c : sql) low += static_cast<char>(std::tolower(c));
    auto word = [](unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; };
    std::vector<std::string> out;
    for (const auto& c : t.columns) {
        std::string name;
        for (unsigned char ch : c.name) name += static_cast<char>(std::tolower(ch));
        for (std::size_t p = low.find(name); p != std::string::npos; p = low.find(name, p + 1)) {
            const bool before = p == 0 || !word(static_cast<unsigned char>(low[p - 1]));
            const bool after = p + name.size() >= low.size() || !word(static_cast<unsigned char>(low[p + name.size()]));
            if (before && after) {
                out.push_back(c.name);
                break;
            }
        }
    }
    return out;
}

std::string runGatedQuery(data::Connection& conn, const std::string& sql, const std::string& table, AskAnswer& a,
                          const data::ExecuteOptions& exec) {
    return gateAndRun(conn, sql, table, a, exec);
}

Result<AskAnswer> ask(IChatBackend& backend, data::Connection& conn, const std::string& relation, const std::string& datasetName,
                      const std::string& question, const CancellationToken* token) {
    const auto t0 = std::chrono::steady_clock::now();
    data::ExecuteOptions exec;
    exec.token = token;
    exec.stage = "Ask";
    AskAnswer a;
    a.table = askTableName(datasetName);
    EDA_RETURN_IF_ERROR(data::executeStatement(conn, "CREATE OR REPLACE TEMP VIEW " + data::quoteIdentifier(a.table) + " AS SELECT * FROM " + relation, exec));
    EDA_ASSIGN_OR_RETURN(AskTable table, readAskTable(conn, a.table, exec, question));

    ChatRequest rq;
    rq.feature = "ask";
    rq.dataLevel = fitAskTable(table, backend);
    a.columnsLeftOut = table.columnsLeftOut;
    rq.system = askSystemPrompt(table);
    rq.user = "Question: " + question;
    rq.grammar = askGrammar();
    EDA_ASSIGN_OR_RETURN(ChatReply reply, backend.chat(rq, token));
    a.sql = extractSql(reply.text);
    std::string problem = gateAndRun(conn, a.sql, a.table, a, exec);
    if (token && token->isCancelled()) return Status(ErrorCode::Cancelled, "cancelled");
    if (!problem.empty()) {
        // One repair: the query and what went wrong (as in the evaluation's stage 4).
        ChatRequest fix = rq;
        fix.user = rq.user + "\n\nYour query:\n" + a.sql + "\nfailed with: " + prefix(problem, 300) + "\nWrite a corrected query.";
        EDA_ASSIGN_OR_RETURN(ChatReply second, backend.chat(fix, token));
        a.sql = extractSql(second.text);
        a.repaired = true;
        problem = gateAndRun(conn, a.sql, a.table, a, exec);
        if (token && token->isCancelled()) return Status(ErrorCode::Cancelled, "cancelled");
    }
    a.answered = problem.empty();
    a.problem = problem;
    a.columns = columnsRead(a.sql, table);
    a.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return a;
}

}  // namespace eda::assistant
