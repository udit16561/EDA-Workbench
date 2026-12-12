"""Text of PDF files, one row per page (pypdf, BSD-3-Clause, pure Python; no OCR).

Manifest: {"files": [paths], "output_path": parquet, "cancel_file": path}. Output columns: file
(int32, index in `files`), page (int32, from 1), text. The result file <manifest>.result.json is
written last, atomically: {"status": "ok", "pages": n} or {"status": "error", "error": {...}}.
"""
from __future__ import annotations

import json
import os
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

SCHEMA = pa.schema([("file", pa.int32()), ("page", pa.int32()), ("text", pa.string())])


class PdfError(Exception):
    pass


def _clean(text: str) -> str:
    # lone surrogates (broken font tables) cannot be stored as UTF-8; NUL ends strings elsewhere
    return text.encode("utf-8", "replace").decode("utf-8").replace("\x00", "").replace("\r\n", "\n").replace("\r", "\n")


def extract(files: list[str], output: str, cancelled) -> int:
    from pypdf import PdfReader
    from pypdf.errors import PyPdfError

    pages = 0
    with pq.ParquetWriter(output, SCHEMA) as writer:
        for index, name in enumerate(files):
            rows: dict[str, list] = {"file": [], "page": [], "text": []}
            try:
                reader = PdfReader(name)
                if reader.is_encrypted and not reader.decrypt(""):
                    raise PdfError(f"{Path(name).name} is protected with a password")
                for number, page in enumerate(reader.pages, start=1):
                    if cancelled():
                        raise KeyboardInterrupt
                    rows["file"].append(index)
                    rows["page"].append(number)
                    rows["text"].append(_clean(page.extract_text() or ""))
            except (PyPdfError, NotImplementedError, ValueError, KeyError, TypeError, RecursionError, OSError, ImportError) as exc:
                # ImportError: an encryption that needs the optional package "cryptography" (not shipped)
                raise PdfError(f"{Path(name).name} cannot be read: {exc}") from exc
            pages += len(rows["page"])
            writer.write_table(pa.table(rows, schema=SCHEMA))
    return pages


def run_file(manifest_path: str) -> int:
    path = Path(manifest_path)
    out = path.with_name(path.name + ".result.json")
    try:
        manifest = json.loads(path.read_text(encoding="utf-8"))
        cancel = Path(manifest["cancel_file"])
        result, code = {"status": "ok", "pages": extract(manifest["files"], manifest["output_path"], cancel.exists)}, 0
    except KeyboardInterrupt:
        return 5  # a cancelled job never leaves a result
    except (PdfError, OSError, ValueError, KeyError) as exc:
        result, code = {"status": "error", "error": {"kind": "pdf", "message": str(exc)}}, 2
    tmp = out.with_suffix(".tmp")
    tmp.write_text(json.dumps(result), encoding="utf-8")
    os.replace(tmp, out)
    return code
