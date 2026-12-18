# Import data

## Import a file
File > Import data > Copy into project… reads CSV, TSV, text, Excel, Parquet, JSON, SQLite and DuckDB files. A preview shows the columns, their types and the first rows before anything is imported; you can change the delimiter, the header row and column types there.

## Copy or read the original
Copy into project… stores a copy in the project, so later steps are fast. Read original file (no copy)… leaves the data in your file and reads it from there each time; use it for very large files you do not want to copy.

## Several files as one dataset
File > Import data > Several files as one dataset… stacks files with the same columns under each other (for example one file per month). Folder as one dataset… does the same for every file of a folder. A column records which file each row came from.

## Text documents and PDF files
File > Import data > Text documents as one dataset… makes one row per document (or per PDF page) with its text, for grouping similar texts and labelling. Reading PDF files needs the AI pack. One row per chunk, with page and section gives each paragraph its own row (long ones are cut after a sentence, at most 1,500 characters) with the document, the PDF page, the heading above it and its length, so grouping, search and field extraction work on short pieces. Pictures and scanned pages are not read (no OCR). Discover > Text > Try with sample documents imports three short shop documents this way.

## Tables in a Word file
File > Import data > Tables from a Word file… lists the tables of a .docx file (columns and rows); each one you tick becomes a dataset. The first row is the header, and numbers and dates get their types as in a CSV file.

## Log files
File > Import data > Log file… (or a .log file in Copy into project…) makes one row per entry with line, time, level and message. The time is found at the start of a line (2024-05-06 08:00:01 or the [06/May/2024:08:00:01] of web servers), the level is a word such as INFO, WARN or ERROR; lines without a time, such as a stack trace, stay with the entry above them. Discover > Logs counts the levels and, with the AI pack, groups the messages into templates (Find templates): template_id, template and the changing values as param_1 to param_4. Rare templates are often the unusual events; click one to select its rows. Try with a sample in the Logs tab reads a generated shop log.

## JSON lists as rows
In the JSON import, One row per item of the list takes the name of a top-level list field (such as items): each item becomes a row, with the other fields repeated. Records with an empty list are left out, and the import says how many.

## Your files stay as they are
The imported file is never changed. Every cleaning, join or filter you apply makes a new version of the dataset; the earlier version stays in the dataset list.
