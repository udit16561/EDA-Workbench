#pragma once

// Arrow IPC file export/import. This is the large-payload interchange format
// for the future out-of-process Python ML worker (Phase 6): the native side
// writes an Arrow IPC file, the worker memory-maps it with pyarrow. No JSON or
// Python lists are used for row data.

#include <arrow/api.h>

#include <filesystem>
#include <memory>
#include <string_view>

#include "core/Status.h"
#include "data/arrow/ArrowBridge.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data {

enum class IpcCompression { None, Lz4, Zstd };

struct IpcExportStats {
    std::int64_t rows = 0;
    std::int64_t batches = 0;
    std::uint64_t fileBytes = 0;
    double elapsedMs = 0.0;
};

// Streams `source` into an Arrow IPC *file* at `path` with bounded memory.
// Writes to "<path>.partial" and renames on success; on error or cancellation
// the partial file is removed so no truncated artifact is left behind.
Result<IpcExportStats> exportToIpcFile(Connection& conn, const StreamSource& source, const std::filesystem::path& path,
                                       const ExecuteOptions& options = {},
                                       IpcCompression compression = IpcCompression::None,
                                       std::int64_t batchRows = 65536);

Result<std::shared_ptr<arrow::Table>> readIpcFile(const std::filesystem::path& path);

}  // namespace eda::data
