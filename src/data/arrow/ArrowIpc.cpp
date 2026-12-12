#include "data/arrow/ArrowIpc.h"

#include <arrow/io/file.h>
#include <arrow/ipc/reader.h>
#include <arrow/ipc/writer.h>
#include <arrow/util/compression.h>

#include "core/Logger.h"
#include "core/SafeText.h"
#include "core/Stopwatch.h"
#include "data/arrow/ArrowBridge.h"

namespace eda::data {

namespace {
// Arrow's std::string file APIs expect UTF-8 on Windows; path::string() would yield the ANSI code page.
std::string utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
}  // namespace

Result<IpcExportStats> exportToIpcFile(Connection& conn, const StreamSource& source, const std::filesystem::path& path,
                                       const ExecuteOptions& options, IpcCompression compression,
                                       std::int64_t batchRows) {
    Stopwatch sw;
    std::filesystem::path partial = path;
    partial += ".partial";
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);

    auto ipcOptions = arrow::ipc::IpcWriteOptions::Defaults();
    if (compression != IpcCompression::None) {
        auto codec = arrow::util::Codec::Create(compression == IpcCompression::Lz4 ? arrow::Compression::LZ4_FRAME
                                                                                   : arrow::Compression::ZSTD);
        if (!codec.ok()) return fromArrow(codec.status(), "IPC compression codec");
        ipcOptions.codec = std::move(*codec);
    }

    std::shared_ptr<arrow::io::FileOutputStream> out;
    std::shared_ptr<arrow::ipc::RecordBatchWriter> writer;

    auto cleanup = [&](const Status& st) -> Status {
        if (writer) (void)writer->Close();
        if (out) (void)out->Close();
        std::filesystem::remove(partial, ec);
        logWarn("arrow", "IPC export aborted; partial file removed",
                {field("path", path.generic_string()), field("reason", logSafeError(st.toString()))});
        return st;
    };

    StreamOptions streamOpts;
    streamOpts.coalesceRows = batchRows;
    auto stats = streamAsArrow(
        conn, source, options,
        [&](const std::shared_ptr<arrow::Schema>& schema) -> Status {
            auto o = arrow::io::FileOutputStream::Open(utf8(partial));
            if (!o.ok()) return fromArrow(o.status(), "open " + partial.generic_string());
            out = *o;
            auto w = arrow::ipc::MakeFileWriter(out, schema, ipcOptions);
            if (!w.ok()) return fromArrow(w.status(), "MakeFileWriter");
            writer = *w;
            return Status::ok();
        },
        [&](const std::shared_ptr<arrow::RecordBatch>& batch) -> Status {
            return fromArrow(writer->WriteRecordBatch(*batch), "WriteRecordBatch");
        },
        streamOpts);

    if (!stats.isOk()) return cleanup(stats.status());
    if (Status st = fromArrow(writer->Close(), "close IPC writer"); !st.isOk()) return cleanup(st);
    if (Status st = fromArrow(out->Close(), "close IPC file"); !st.isOk()) return cleanup(st);

    std::filesystem::rename(partial, path, ec);
    if (ec) {
        std::filesystem::remove(partial, ec);
        return Status(ErrorCode::IoError, "cannot rename IPC file into place: " + ec.message());
    }

    IpcExportStats result;
    result.rows = stats->rows;
    result.batches = stats->batches;
    result.fileBytes = std::filesystem::file_size(path, ec);
    result.elapsedMs = sw.elapsedMs();
    logInfo("arrow", "IPC export complete",
            {field("path", path.generic_string()), field("rows", result.rows), field("batches", result.batches),
             field("bytes", result.fileBytes), field("ms", result.elapsedMs)});
    return result;
}

Result<std::shared_ptr<arrow::Table>> readIpcFile(const std::filesystem::path& path) {
    auto file = arrow::io::ReadableFile::Open(utf8(path));
    if (!file.ok()) return fromArrow(file.status(), "open " + path.generic_string());
    auto reader = arrow::ipc::RecordBatchFileReader::Open(*file);
    if (!reader.ok()) return fromArrow(reader.status(), "RecordBatchFileReader::Open");
    auto table = (*reader)->ToTable();
    if (!table.ok()) return fromArrow(table.status(), "ToTable");
    return *table;
}

}  // namespace eda::data
