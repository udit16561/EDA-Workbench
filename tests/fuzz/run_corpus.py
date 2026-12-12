"""Malformed files (docs/TEST_PLAN.md R1 to R4): makes the corpus and imports every file with eda_import_one.

    python -I run_corpus.py --exe <eda_import_one.exe> --corpus <folder outside git> [--jobs 4] [--only text] [--timeout 30]

The corpus is always the same (fixed seeds). A file passes when every route ends with an outcome within the
time limit (each route is an import of its own, as in the app): "ok", "partial" (with warnings: these become Problems entries) or "error" with a message. A crash,
a hang, an exception, too much memory or an empty message fails. Files with a known result must also give it.
"""
import argparse
import base64
import concurrent.futures
import json
import os
import random
import shutil
import sqlite3
import struct
import subprocess
import sys
import time
import zipfile
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

SHEET_NS = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"'
RELS_NS = 'xmlns="http://schemas.openxmlformats.org/package/2006/relationships"'


def xlsx(path: Path, rows: str, shared: str | None = None, styles: str | None = None, skip: tuple = (), extra: dict | None = None) -> None:
    parts = {
        "[Content_Types].xml": "<Types/>",
        "xl/workbook.xml": f'<workbook {SHEET_NS} xmlns:r="r"><sheets><sheet name="Data" sheetId="1" r:id="rId1"/></sheets></workbook>',
        "xl/_rels/workbook.xml.rels": f'<Relationships {RELS_NS}><Relationship Id="rId1" Target="worksheets/sheet1.xml"/></Relationships>',
        "xl/worksheets/sheet1.xml": f"<worksheet {SHEET_NS}><sheetData>{rows}</sheetData></worksheet>",
    }
    if shared is not None:
        parts["xl/sharedStrings.xml"] = shared
    if styles is not None:
        parts["xl/styles.xml"] = styles
    parts.update(extra or {})
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, text in parts.items():
            if name not in skip:
                z.writestr(name, text)


def table_rows(n: int = 40) -> str:
    head = '<row r="1"><c r="A1" t="inlineStr"><is><t>id</t></is></c><c r="B1" t="inlineStr"><is><t>value</t></is></c></row>'
    return head + "".join(f'<row r="{i}"><c r="A{i}"><v>{i}</v></c><c r="B{i}"><v>{i / 4}</v></c></row>' for i in range(2, n + 2))


def docx(path: Path, body: str) -> None:
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", "<Types/>")
        z.writestr("word/document.xml", f'<w:document xmlns:w="w"><w:body>{body}</w:body></w:document>')


def make(corpus: Path, exe: Path) -> dict[str, str]:
    """Writes every file; returns {file name: expected outcome of the first route, or "any"}."""
    if corpus.exists():
        shutil.rmtree(corpus)
    corpus.mkdir(parents=True)
    expect: dict[str, str] = {}

    def add(name: str, content: bytes | str, want: str = "any") -> None:
        (corpus / name).write_bytes(content.encode("utf-8") if isinstance(content, str) else content)
        expect[name] = want

    def made(name: str, want: str = "any") -> Path:
        expect[name] = want
        return corpus / name

    good = "id,name,value\n" + "".join(f"{i},name {i},{i * 1.5}\n" for i in range(500))
    # ---- CSV
    add("csv_good.csv", good, "ok")
    add("csv_empty.csv", "", "error")
    add("csv_only_bom.csv", b"\xef\xbb\xbf")
    add("csv_only_newlines.csv", "\n" * 5000)
    add("csv_only_header.csv", "id,name,value\n")
    add("csv_one_value.csv", "x")
    add("csv_nul_bytes.csv", good.encode().replace(b"name 7", b"na\x00me 7"))
    add("csv_all_nul.csv", b"\x00" * 100_000)
    add("csv_random.csv", random.Random(1).randbytes(200_000))
    add("csv_utf16_no_bom.csv", good.encode("utf-16-le"))
    add("csv_utf16_odd.csv", b"\xff\xfe" + good.encode("utf-16-le")[:-1])
    add("csv_bad_utf8.csv", good.encode().replace(b"name 9", b"na\xff\xfeme 9"))
    add("csv_utf8_then_latin1.csv", good.encode() + "501,Jörg,1\n".encode("latin-1"))
    add("csv_open_quote.csv", good + '501,"never closed,1\n' + good)
    add("csv_open_quote_first.csv", '"' + good)
    add("csv_quotes_only.csv", '"' * 20_000)
    add("csv_uneven_rows.csv", good + "1,2,3,4,5\n1\n\n,,,,,,,,\n" + good)
    add("csv_one_bad_number.csv", "id,value\n" + "".join(f"{i},{i}\n" for i in range(50_000)) + "50000,not a number\n" + "50001,3\n" * 5, "partial")
    add("csv_huge_field.csv", "id,text\n1," + "x" * 20_000_000 + "\n2,y\n")
    add("csv_huge_line.csv", ",".join(str(i) for i in range(300_000)) + "\n")
    add("csv_5000_columns.csv", ",".join(f"c{i}" for i in range(5000)) + "\n" + (",".join("1" * 1 for _ in range(5000)) + "\n") * 5, "partial")
    add("csv_same_names.csv", "a,a,A,a \n1,2,3,4\n5,6,7,8\n")
    add("csv_sql_names.csv", 'a"; DROP TABLE t; --,' + "x' OR '1'='1,select\n1,2,3\n4,5,6\n")
    add("csv_control_names.csv", "a\x01b,\x1b[31mred,‮abc\n1,2,3\n")
    add("csv_huge_numbers.csv", "id,v\n" + "1,9" * 1 + "9" * 400 + "\n2,1e999\n3,-1e-999\n4,NaN\n5,Infinity\n")
    add("csv_long_numbers.csv", "id,v\n" + "".join(f"{i},{'7' * 40}\n" for i in range(50)))
    add("csv_bad_dates.csv", "day,v\n" + "".join(f"2021-02-{d:02d},1\n" for d in range(1, 29)) + "2021-02-30,1\n0000-00-00,1\n99999-01-01,1\n")
    add("csv_mixed_line_ends.csv", good.replace("\n", "\r", 100).replace("\n", "\r\n", 100))
    add("csv_cr_only.csv", good.replace("\n", "\r"))
    add("csv_emoji.csv", "id,text\n" + "".join(f"{i},{'📊' * 20} उदय\n" for i in range(50)))
    add("csv_not_csv.csv", (corpus / "csv_random.csv").read_bytes()[:2] + b"PK\x03\x04" + random.Random(2).randbytes(5000))
    # ---- JSON
    jl = "".join(json.dumps({"id": i, "a": {"b": i / 2, "c": [1, 2, i]}, "t": f"x{i}"}) + "\n" for i in range(300))
    add("json_good.jsonl", jl, "ok")
    add("json_empty.json", "", "error")
    add("json_null.json", "null")
    add("json_number.json", "42")
    add("json_text.json", '"hello"')
    add("json_empty_list.json", "[]")
    add("json_empty_objects.json", "[{},{},{}]")
    add("json_cut.json", json.dumps([{"a": 1, "b": "x" * 50}] * 200)[:-37], "error")
    add("json_bad_line.jsonl", jl + "{not json}\n" + jl)
    add("json_not_utf8.json", b'[{"a": "\xff\xfe"}]')
    add("json_nul.json", b'[{"a": 1}, \x00 {"a": 2}]')
    add("json_deep_lists.json", "[" * 100_000 + "]" * 100_000, "error")
    add("json_deep_objects.json", '{"a":' * 5000 + "1" + "}" * 5000, "error")
    add("json_deep_500.json", "[" + '{"a":' * 500 + "1" + "}" * 500 + "]", "error")
    add("json_deep_64.json", "[" + '{"a":' * 62 + "[1]" + "}" * 62 + "]", "ok")
    add("json_deep_65.json", "[" + '{"a":' * 63 + "[1]" + "}" * 63 + "]", "error")
    add("json_brackets_in_text.json", json.dumps([{"a": "[{" * 500 + chr(34) + chr(92)}] * 5), "ok")
    add("json_open_lines.jsonl", ('{"a":' + chr(10)) * 100 + jl, "any")
    add("json_unclosed_deep.json", '{"a":[' * 50_000)
    add("json_mixed.json", '[{"a": 1}, {"a": "x"}, {"a": [1]}, {"a": {"b": 2}}, {"a": null}, 5, "x", [1]]')
    add("json_same_keys.json", '[{"a": 1, "a": 2, "A": 3}, {"a": 4}]')
    add("json_huge_number.json", '[{"a": 1e999, "b": ' + "9" * 500 + ', "c": -1e-999}]')
    add("json_empty_key.json", '[{"": 1, " ": 2, "a.b": 3, "a": {"b": 4}}]')
    add("json_sql_keys.json", json.dumps([{"a\"; DROP TABLE t; --": 1, "x' OR '1'='1": {"select": 2}}]))
    add("json_many_keys.json", json.dumps([{f"k{i}": i for i in range(3000)}]), "partial")
    add("json_each_row_new_key.json", json.dumps([{f"k{i}": i} for i in range(3000)]))
    add("json_bad_escape.json", '[{"a": "\\ud800"}, {"a": "\\u12"}]')
    add("json_huge_text.json", json.dumps([{"a": "x" * 10_000_000}, {"a": "y"}]))
    # ---- Excel
    rows = table_rows()
    xlsx(made("xlsx_good.xlsx", "ok"), rows)
    add("xlsx_empty.xlsx", b"", "error")
    add("xlsx_not_zip.xlsx", "this is not a zip file", "error")
    xlsx(made("xlsx_no_workbook.xlsx", "error"), rows, skip=("xl/workbook.xml",))
    xlsx(made("xlsx_no_rels.xlsx", "error"), rows, skip=("xl/_rels/workbook.xml.rels",))
    xlsx(made("xlsx_no_sheet.xlsx", "error"), rows, skip=("xl/worksheets/sheet1.xml",))
    xlsx(made("xlsx_no_rows.xlsx"), "")
    xlsx(made("xlsx_huge_row.xlsx", "error"), rows + '<row r="999999999999"><c r="A999999999999"><v>1</v></c></row>')
    xlsx(made("xlsx_row_beyond_excel.xlsx", "error"), rows + '<row r="2000000000"><c r="A2000000000"><v>1</v></c></row>')
    xlsx(made("xlsx_negative_row.xlsx"), rows + '<row r="-5"><c r="A-5"><v>1</v></c></row>')
    xlsx(made("xlsx_huge_column.xlsx", "error"), rows + '<row r="50"><c r="ZZZZZZZ50"><v>1</v></c></row>')
    xlsx(made("xlsx_overflow_column.xlsx", "error"), rows + f'<row r="50"><c r="{"Z" * 40}50"><v>1</v></c></row>')
    xlsx(made("xlsx_number_as_column.xlsx"), rows + '<row r="50"><c r="50"><v>1</v></c></row>')
    far = "".join(f'<row r="{i}"><c r="A{i}"><v>{i}</v></c></row>' for i in range(1, 300_001))
    xlsx(made("xlsx_far_right_cell.xlsx", "error"), far + '<row r="300001"><c r="XFD300001"><v>1</v></c></row>')
    styles = f'<styleSheet {SHEET_NS}><cellXfs><xf numFmtId="0"/><xf numFmtId="22"/><xf numFmtId="46"/></cellXfs></styleSheet>'
    bad_dates = "".join(f'<row r="{i}"><c r="A{i}" s="{s}"><v>{v}</v></c></row>' for i, (v, s) in enumerate(
        [(v, s) for v in ("1e300", "-1e300", "1e18", "NaN", "inf", "-inf", "nan(1)", "2958466", "-700000", "1e999", "x") for s in (1, 2)], 1))
    xlsx(made("xlsx_bad_dates.xlsx"), bad_dates, styles=styles)
    xlsx(made("xlsx_bad_style.xlsx"), '<row r="1"><c r="A1" s="-5"><v>1</v></c><c r="B1" s="99999999999"><v>2</v></c></row>', styles=styles)
    strings = f'<sst {SHEET_NS}><si><t>one</t></si></sst>'
    xlsx(made("xlsx_bad_string_index.xlsx"), '<row r="1"><c r="A1" t="s"><v>-1</v></c><c r="B1" t="s"><v>99999999999999999999</v></c><c r="C1" t="s"><v>0</v></c></row>', strings)
    cell = '<row r="1"><c r="A1" t="inlineStr"><is><t>{}</t></is></c></row>'
    xlsx(made("xlsx_ampersands.xlsx"), cell.format("&" * 3_000_000))
    xlsx(made("xlsx_bad_entities.xlsx"), cell.format("&#x7FFFFFFF;&#xD800;&#0;&#-5;&#x;&#99999999999999;&unknown;&;&#xZZ;"))
    xlsx(made("xlsx_unclosed_tags.xlsx"), '<row r="1"><c r="A1"><v>1' + "<c" * 10_000)
    xlsx(made("xlsx_odd_tags.xlsx"), rows + "<></>< /><row/><c/></c></row></row><v></v><!-- x --><!----><![CDATA[ <row> ]]><?x?><!")
    xlsx(made("xlsx_open_comment.xlsx"), rows + "<!-- never closed")
    xlsx(made("xlsx_many_attributes.xlsx"), "<row " + " ".join(f'a{i}="x"' for i in range(50_000)) + ">" + cell.format("x") + "</row>")
    xlsx(made("xlsx_path_in_target.xlsx", "error"), rows, extra={
        "xl/_rels/workbook.xml.rels": f'<Relationships {RELS_NS}><Relationship Id="rId1" Target="../../../../Windows/win.ini"/></Relationships>'})
    bomb = made("xlsx_zip_bomb.xlsx", "error")
    with zipfile.ZipFile(bomb, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, text in (("xl/workbook.xml", f'<workbook {SHEET_NS} xmlns:r="r"><sheets><sheet name="Data" r:id="rId1"/></sheets></workbook>'),
                           ("xl/_rels/workbook.xml.rels", f'<Relationships {RELS_NS}><Relationship Id="rId1" Target="worksheets/sheet1.xml"/></Relationships>')):
            z.writestr(name, text)
        with z.open("xl/worksheets/sheet1.xml", "w", force_zip64=True) as f:
            for _ in range(2200):
                f.write(b" " * (1 << 20))
    # the directory says the part is small, or enormous, while the data is not
    data = bytearray((corpus / "xlsx_good.xlsx").read_bytes())
    for name, size in (("xlsx_size_too_small.xlsx", 10), ("xlsx_size_too_big.xlsx", 0xFFFFFFF0)):
        d = bytearray(data)
        at = d.rfind(b"PK\x01\x02")
        struct.pack_into("<I", d, at + 24, size)
        add(name, bytes(d))
    # ---- Word and text
    docx(made("docx_good.docx", "ok"), "".join(f"<w:p><w:r><w:t>Paragraph {i}</w:t></w:r></w:p>" for i in range(50)))
    docx(made("docx_empty.docx"), "")
    docx(made("docx_deep.docx"), "<w:p>" * 100_000)
    docx(made("docx_ampersands.docx"), "<w:p><w:r><w:t>" + "&" * 3_000_000 + "</w:t></w:r></w:p>")
    docx(made("docx_bad_entities.docx"), "<w:p><w:r><w:t>&#x7FFFFFFF;&#xD800;&#0;</w:t></w:r></w:p>")
    add("docx_not_zip.docx", "plain text", "error")
    add("md_binary.md", random.Random(3).randbytes(50_000))
    add("md_empty.md", "")
    add("pdf_without_reader.pdf", "%PDF-1.4 broken", "error")
    # ---- databases
    db = made("sqlite_good.db", "ok")
    c = sqlite3.connect(db)
    c.execute("CREATE TABLE a (id INTEGER, name TEXT, v REAL)")
    c.executemany("INSERT INTO a VALUES (?, ?, ?)", [(i, f"n{i}", i / 3) for i in range(3000)])
    c.commit()
    c.close()
    db = made("sqlite_odd.db")
    c = sqlite3.connect(db)
    c.execute('CREATE TABLE "a""; DROP TABLE x; --" ("se""lect", "", " ", v BLOB, w)')
    c.execute('INSERT INTO "a""; DROP TABLE x; --" VALUES (?, ?, ?, ?, ?)', (1, "x\x00y", 1e308 * 10, b"\x00\xff" * 50, 2**62))
    c.execute('INSERT INTO "a""; DROP TABLE x; --" VALUES (?, ?, ?, ?, ?)', ("t", None, -1, "text in blob", 1.5))
    c.commit()
    c.close()
    db = made("sqlite_endless_view.db", "error")
    c = sqlite3.connect(db)
    c.execute("CREATE VIEW a AS WITH RECURSIVE r(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM r) SELECT n FROM r")
    c.commit()
    c.close()
    add("sqlite_empty.db", b"", "error")
    add("sqlite_header_only.db", b"SQLite format 3\x00")
    add("sqlite_header_zeros.db", b"SQLite format 3\x00" + b"\x00" * 4096)
    add("sqlite_not_a_database.db", "hello", "error")
    subprocess.run([str(exe), "--make-duckdb", str(made("duckdb_good.duckdb", "ok"))], check=True, timeout=60)
    add("duckdb_header_only.duckdb", (corpus / "duckdb_good.duckdb").read_bytes()[:16])
    # ---- Parquet
    pq.write_table(pa.table({"id": list(range(5000)), "name": [f"n{i % 50}" for i in range(5000)], "v": [i / 7 for i in range(5000)]}),
                   made("parquet_good.parquet", "ok"), row_group_size=1000)
    pq.write_table(pa.table({"id": pa.array([], pa.int64())}), made("parquet_no_rows.parquet"))
    pq.write_table(pa.table({'a"; DROP': [1], "": [2], "x\x00y": [3]}), made("parquet_odd_names.parquet"))
    pq.write_table(pa.table({"v": pa.array([float("nan"), float("inf"), None])}), made("parquet_nan.parquet"))
    add("parquet_empty.parquet", b"", "error")
    add("parquet_magic_only.parquet", b"PAR1PAR1", "error")
    add("parquet_wrong_magic.parquet", "not parquet at all", "error")
    add("parquet_huge_footer.parquet", b"PAR1" + b"\x00" * 100 + struct.pack("<I", 0xFFFFFFF0) + b"PAR1", "error")
    # ---- every good file cut off and with random changes
    for seed_file in ("csv_good.csv", "json_good.jsonl", "xlsx_good.xlsx", "docx_good.docx", "sqlite_good.db", "duckdb_good.duckdb", "parquet_good.parquet"):
        data = (corpus / seed_file).read_bytes()
        stem, ext = seed_file.rsplit(".", 1)
        rnd = random.Random(seed_file)
        for k in range(6):
            add(f"{stem}_cut{k}.{ext}", data[: max(1, len(data) * (2 * k + 1) // 13)])
        for k in range(14):
            d = bytearray(data)
            for _ in range(1 << (k % 7)):
                d[rnd.randrange(len(d))] = rnd.randrange(256)
            add(f"{stem}_flip{k}.{ext}", bytes(d))
        for k in range(4):  # the end of the file holds the directory or footer
            d = bytearray(data)
            for _ in range(6):
                d[len(d) - 1 - rnd.randrange(min(400, len(d)))] = rnd.randrange(256)
            add(f"{stem}_tail{k}.{ext}", bytes(d))
    return expect


def check(exe: Path, file: Path, want: str, scratch: Path, timeout: float) -> tuple[str, float, str]:
    if file.suffix != ".csv":
        return check_route(exe, file, want, scratch, timeout, [])
    # the result that is known for a file is that of the import wizard
    results = [check_route(exe, file, want if r == "wizard" else "any", scratch, timeout, [r]) for r in ("wizard", "plain")]
    return "; ".join(r[0] for r in results if r[0]), max(r[1] for r in results), "; ".join(r[2] for r in results if r[2])


def check_route(exe: Path, file: Path, want: str, scratch: Path, timeout: float, route: list[str]) -> tuple[str, float, str]:
    work = scratch / f"{file.name}{''.join(route)}"
    work.mkdir(parents=True, exist_ok=True)
    start = time.monotonic()
    try:
        p = subprocess.run([str(exe), str(file), str(work), *route], capture_output=True, timeout=timeout, env={**os.environ, "TEMP": str(work), "TMP": str(work)})
    except subprocess.TimeoutExpired:
        return " ".join([*route, f"still running after {timeout:.0f} s"]), timeout, ""
    finally:
        shutil.rmtree(work, ignore_errors=True)
    took = time.monotonic() - start
    err = p.stderr.decode("utf-8", "replace")
    if p.returncode != 0:
        lines = [l for l in err.splitlines() if "ERROR: AddressSanitizer" in l or l.lstrip().startswith("#")][:6]
        return f"exit code {p.returncode & 0xFFFFFFFF:#x}: " + (" | ".join(lines) or err[-300:]), took, ""
    routes = [json.loads(line) for line in p.stdout.decode("ascii").splitlines() if line.startswith("{")]
    if not routes:
        return "no outcome", took, ""
    shown = "; ".join(f"{r['route']}: {r['outcome']}" for r in routes)
    for r in routes:
        if r["outcome"] == "error" and not r["message"].strip():
            return f"{r['route']}: an error without a message", took, shown
        if "EXCEPTION" in r["message"]:
            return f"{r['route']}: {r['message']}", took, shown
        if r["outcome"] == "partial" and not r["warnings"]:
            return f"{r['route']}: partial without a warning", took, shown
    if want != "any" and routes[0]["outcome"] != want:
        return f"expected {want}, got {routes[0]['outcome']} ({routes[0]['rows']} rows; {routes[0]['message']})", took, shown
    return "", took, shown


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", type=Path, required=True)
    ap.add_argument("--corpus", type=Path, required=True)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--timeout", type=float, default=30)
    ap.add_argument("--only", default="")
    ap.add_argument("--verbose", action="store_true")
    a = ap.parse_args()
    exe, corpus = a.exe.resolve(), a.corpus.resolve()
    expect = make(corpus, exe)
    names = [n for n in expect if a.only in n]
    scratch = corpus.with_name(corpus.name + "-scratch")
    failures, totals, slowest = [], {}, (0.0, "")
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        runs = {n: pool.submit(check, exe, corpus / n, expect[n], scratch, a.timeout) for n in names}
        for n, f in runs.items():
            problem, took, shown = f.result()
            slowest = max(slowest, (took, n))
            if problem:
                failures.append(f"{n}: {problem}")
            for part in shown.split("; ") if shown else []:
                totals[part] = totals.get(part, 0) + 1
            if a.verbose:
                print(f"{took:6.2f} s  {n}: {problem or shown}")
    shutil.rmtree(scratch, ignore_errors=True)
    print("[corpus] " + ", ".join(f"{k} {v}" for k, v in sorted(totals.items())))
    print(f"[corpus] slowest: {slowest[1]} ({slowest[0]:.1f} s)")
    for f in failures:
        print("[corpus] FAILED " + f)
    print(f"[corpus] {len(names) - len(failures)} of {len(names)} files passed")
    return 1 if failures or not names else 0


if __name__ == "__main__":
    sys.exit(main())
