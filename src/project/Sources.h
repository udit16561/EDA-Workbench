#pragma once

// Source registry of a project (Phase 1): sources.json in the .edaproj folder.
// A source is an external file the recipe reads (never copies, never changes). Its id is
// "src_" + 16 bytes (hex) of SHA-256 over the normalized absolute path (lower-case on
// Windows), so registering the same file twice gives the same id. The record keeps size,
// modification time and the content SHA-256 at registration, so reopening can tell
// "unchanged", "changed" and "missing" apart, and tests can prove the file is byte-identical.

#include <QJsonObject>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"
#include "data/import/CsvImport.h"

namespace eda::project {

inline constexpr const char* kSourcesFile = "sources.json";

struct SourceRecord {
    std::string id;
    std::filesystem::path path;  // absolute
    std::uint64_t bytes = 0;
    std::string modifiedUtc;     // ISO-8601 UTC of the file's last write
    std::string sha256;          // hex, of the whole file at registration
};

enum class SourceState { Unchanged, Changed, Missing };
const char* toString(SourceState s) noexcept;

std::string sourceIdFor(const std::filesystem::path& file);

// Reads the file once (SHA-256) — call it inside a job. Cancellable.
Result<SourceRecord> describeSource(const std::filesystem::path& file, const CancellationToken* token = nullptr);
// Cheap check by size and modification time (no hashing).
SourceState checkSource(const SourceRecord& rec);
// Full check: hashes the file again.
Result<bool> sourceIsByteIdentical(const SourceRecord& rec, const CancellationToken* token = nullptr);

// sources.json; a missing file is an empty registry.
// Other servers the sources are on (lower case, not the one the project itself is on). Reading from a server
// makes Windows sign in there, so the app asks before it opens a project that names one.
std::vector<std::string> networkSources(const std::filesystem::path& projectDir, const std::vector<SourceRecord>& sources);

Result<std::vector<SourceRecord>> loadSources(const std::filesystem::path& projectDir);
Status saveSources(const std::filesystem::path& projectDir, const std::vector<SourceRecord>& sources);

// import.csv recipe parameters <-> the data layer's CSV import spec.
QJsonObject csvImportParams(const data::CsvImportSpec& spec);
Result<data::CsvImportSpec> csvImportSpecFromParams(const QJsonObject& params);

}  // namespace eda::project
