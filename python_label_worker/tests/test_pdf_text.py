"""PDF text extraction (eda_label_worker/pdf_text.py) on PDFs made here."""
import json
import subprocess
import sys
from pathlib import Path

import pyarrow.parquet as pq
from pypdf import PdfReader, PdfWriter
from pypdf.generic import DecodedStreamObject, DictionaryObject, NameObject

WORKER = Path(__file__).resolve().parents[1]


def make_pdf(path: Path, pages: list[str], password: str | None = None) -> None:
    writer = PdfWriter()
    for text in pages:
        page = writer.add_blank_page(width=300, height=200)
        font = DictionaryObject({NameObject("/Type"): NameObject("/Font"), NameObject("/Subtype"): NameObject("/Type1"),
                                 NameObject("/BaseFont"): NameObject("/Helvetica")})
        page[NameObject("/Resources")] = DictionaryObject({NameObject("/Font"): DictionaryObject({NameObject("/F1"): writer._add_object(font)})})
        stream = DecodedStreamObject()
        stream.set_data(f"BT /F1 12 Tf 20 100 Td ({text}) Tj ET".encode("latin-1") if text else b"")
        page[NameObject("/Contents")] = writer._add_object(stream)
    if password:
        writer.encrypt(password, algorithm="RC4-128")
    with open(path, "wb") as f:
        writer.write(f)


def run(tmp_path: Path, files: list[Path]):
    manifest, out = tmp_path / "manifest.json", tmp_path / "pages.parquet"
    manifest.write_text(json.dumps({"files": [str(f) for f in files], "output_path": str(out), "cancel_file": str(tmp_path / "cancel")}), encoding="utf-8")
    p = subprocess.run([sys.executable, "-I", "-X", "utf8", str(WORKER / "pdf_job.py"), str(manifest)], capture_output=True, text=True, timeout=120)
    result = tmp_path / "manifest.json.result.json"
    return p.returncode, json.loads(result.read_text(encoding="utf-8")) if result.exists() else None, out


def test_one_row_per_page_in_file_order(tmp_path):
    a, b = tmp_path / "a.pdf", tmp_path / "bé.pdf"
    make_pdf(a, ["Invoice for March", "Second page"])
    make_pdf(b, ["", "After an empty page"])
    assert len(PdfReader(a).pages) == 2
    before = a.read_bytes()
    code, result, out = run(tmp_path, [a, b])
    assert (code, result) == (0, {"status": "ok", "pages": 4})
    rows = [(r["file"], r["page"], r["text"].strip()) for r in pq.read_table(out).to_pylist()]
    assert rows == [(0, 1, "Invoice for March"), (0, 2, "Second page"), (1, 1, ""), (1, 2, "After an empty page")]
    assert a.read_bytes() == before


def test_protected_and_broken_files_are_named(tmp_path):
    locked, broken = tmp_path / "locked.pdf", tmp_path / "broken.pdf"
    make_pdf(locked, ["secret"], password="pw")
    broken.write_bytes(b"not a pdf")
    code, result, _ = run(tmp_path, [locked])
    assert code == 2 and "locked.pdf is protected with a password" in result["error"]["message"]
    code, result, _ = run(tmp_path, [broken])
    assert code == 2 and "broken.pdf cannot be read" in result["error"]["message"]


def test_a_cancelled_job_leaves_no_result(tmp_path):
    a = tmp_path / "a.pdf"
    make_pdf(a, ["text"])
    (tmp_path / "cancel").touch()
    code, result, _ = run(tmp_path, [a])
    assert code == 5 and result is None
