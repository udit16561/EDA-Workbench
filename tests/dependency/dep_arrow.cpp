// Apache Arrow C++: array/record-batch construction, validation, IPC file
// round trip and the LZ4/ZSTD codecs used for IPC compression.
#include <arrow/api.h>
#include <arrow/config.h>
#include <arrow/io/file.h>
#include <arrow/io/memory.h>
#include <arrow/ipc/reader.h>
#include <arrow/ipc/writer.h>
#include <arrow/util/compression.h>

#include "DepCheck.h"

using depcheck::check;

int main() {
    const auto& bi = arrow::GetBuildInfo();
    std::printf("Arrow C++ %s (so_version %s, compiler %s %s)\n", bi.version_string.c_str(), bi.so_version.c_str(),
                bi.compiler_id.c_str(), bi.compiler_version.c_str());
    check(bi.version_major == 25, "Arrow major version is 25 (vcpkg baseline 2026.10.16)");

    arrow::Int64Builder kb;
    arrow::DoubleBuilder vb;
    arrow::StringBuilder sb;
    for (int i = 0; i < 1000; ++i) {
        (void)kb.Append(i);
        if (i % 10 == 0) (void)vb.AppendNull(); else (void)vb.Append(i * 0.5);
        (void)sb.Append("s" + std::to_string(i));
    }
    auto schema = arrow::schema({arrow::field("k", arrow::int64()), arrow::field("v", arrow::float64()),
                                 arrow::field("s", arrow::utf8())});
    auto batch = arrow::RecordBatch::Make(schema, 1000, {*kb.Finish(), *vb.Finish(), *sb.Finish()});
    check(batch->ValidateFull().ok(), "record batch validates");
    check(batch->column(1)->null_count() == 100, "validity bitmap: 100 nulls");

    for (auto codec : {arrow::Compression::UNCOMPRESSED, arrow::Compression::LZ4_FRAME, arrow::Compression::ZSTD}) {
        auto opts = arrow::ipc::IpcWriteOptions::Defaults();
        if (codec != arrow::Compression::UNCOMPRESSED) {
            auto c = arrow::util::Codec::Create(codec);
            check(c.ok(), "codec available: " + arrow::util::Codec::GetCodecAsString(codec));
            if (!c.ok()) continue;
            opts.codec = std::move(*c);
        }
        auto sink = *arrow::io::BufferOutputStream::Create();
        auto writer = *arrow::ipc::MakeFileWriter(sink, schema, opts);
        bool ok = writer->WriteRecordBatch(*batch).ok() && writer->Close().ok();
        auto buf = *sink->Finish();
        auto reader = arrow::ipc::RecordBatchFileReader::Open(std::make_shared<arrow::io::BufferReader>(buf));
        ok = ok && reader.ok();
        if (ok) {
            auto back = (*reader)->ReadRecordBatch(0);
            ok = back.ok() && (*back)->Equals(*batch);
        }
        check(ok, "IPC file round trip (" + arrow::util::Codec::GetCodecAsString(codec) + ", " +
                      std::to_string(buf->size()) + " bytes)");
    }
    return depcheck::finish("dep_arrow");
}
