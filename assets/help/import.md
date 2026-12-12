# Import data

## Import a file
File > Import data > Copy into project… reads CSV, TSV, text, Excel, Parquet, JSON, SQLite and DuckDB files. A preview shows the columns, their types and the first rows before anything is imported; you can change the delimiter, the header row and column types there.

## Copy or read the original
Copy into project… stores a copy in the project, so later steps are fast. Read original file (no copy)… leaves the data in your file and reads it from there each time; use it for very large files you do not want to copy.

## Several files as one dataset
File > Import data > Several files as one dataset… stacks files with the same columns under each other (for example one file per month). Folder as one dataset… does the same for every file of a folder. A column records which file each row came from.

## Text documents and PDF files
File > Import data > Text documents as one dataset… makes one row per document (or per PDF page) with its text, for grouping similar texts and labelling. Reading PDF files needs the AI pack.

## Your files stay as they are
The imported file is never changed. Every cleaning, join or filter you apply makes a new version of the dataset; the earlier version stays in the dataset list.
