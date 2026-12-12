# EDA Workbench features

Every feature, grouped by what you do with it. **Needs** says whether it works out of the box or needs one of the two optional downloads:

* **AI pack**: a zip you unpack into the program folder (about 250 MB). It adds local text models and the model-comparison engine.
* **Assistant**: a local language model that **Help > Install Assistant…** downloads once (about 2.5 GB; 16 GB of memory recommended).

Everything runs on your PC. Nothing is sent anywhere, and your source files are never changed: every change makes a new version of the dataset.

## Import

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| CSV, TSV and text tables, with a preview of the delimiter, header row and column types | File > Import data > Copy into project… | — | |
| Excel workbooks (choose the sheet) | File > Import data > Copy into project… | — | .xlsx and .xlsm (not the old .xls format) |
| Parquet, JSON and JSON Lines, SQLite and DuckDB files | File > Import data > Copy into project… | — | |
| Leave a very large file where it is | File > Import data > Read original file (no copy)… | — | Slower, because the file is read every time |
| Several files, or a whole folder, as one dataset | File > Import data > Several files as one dataset… / Folder as one dataset… | — | CSV or Parquet files with the same columns; a column records the source file |
| Text documents (.txt, .md, .docx) as one row per document or paragraph | File > Import data > Text documents as one dataset… | — | |
| PDF documents, one row per page | File > Import data > Text documents as one dataset… | AI pack | Scanned PDFs without a text layer give empty rows |
| Drag and drop files onto the window | the main window | — | |
| Three built-in samples: customers (table), machine sensors (time series), support tickets (texts) | File > Try a sample dataset | — | Generated data with known problems to find |
| Synthetic dataset of any size | File > Generate synthetic dataset… | — | |

## Quality

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Quick checks: missing values, duplicates, placeholder codes, stuck values, outliers and more | Suggestions > Check data of the current dataset; the Quality stage | — | |
| One-click fixes, each making a new dataset version | Apply on a suggestion card | — | |
| Full audit: structure, completeness, validity, consistency, distributions, relationships, target, time order, text, personal data and drift | Overview > Run full audit | — | |
| Data health score (100 minus a penalty per open finding) | Overview | — | Hover over the score for the exact rule |
| Show rows, Apply and Dismiss on every finding | Overview | — | |
| Personal data found (e-mail, phone, ID and card numbers) and masked | Overview > the finding's Apply | — | Pattern-based; review before you share |
| Clean one column: codes as missing, unit conversion, outlier flags, category spellings | Data > Clean a column… | — | Outliers are flagged, never removed |
| Validation rules per column | Data > Validation rules… | — | |

## Explore and charts

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Suggested charts from the column roles | Explore | — | |
| Time series, histogram, scatter / density, correlation heatmap | Charts > Add … | — | Large data is summarised; a badge says when a chart shows a sample or aggregated points |
| Chart gallery: line, area, column, pie, donut, rose, radar, bubble, waterfall, combo and KPI card | Charts > Chart gallery… | — | |
| Format a chart: title, axes, gridlines, legend, data labels, bands, thresholds, highlighted ranges, reference lines, linear or LOESS trend, series, background and border | Format on a gallery chart | — | |
| Five chart themes, including a black-and-white print theme | Chart panel > Chart theme | — | The default palette is safe for colour-blind readers |
| Click a bar, slice or point to filter every other chart and the grid | any gallery chart | — | Ctrl+click adds; Esc clears |
| Drill down from year to quarter, month and day, or into a category | double-click a period or value | — | |
| Zoom and pan line, area and scatter charts | mouse wheel and drag | — | |
| Select a range on a chart and show its rows | drag on a chart > Show rows in Data | — | |
| Export a chart as PNG or SVG, and the data behind it as CSV | the chart's menu | — | |

## Dashboard

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Pages of gallery charts, KPI cards and slicers on a 12-column grid | Explore > Dashboard | — | |
| Move and resize tiles with the mouse or the keyboard; Undo a removed tile | Explore > Dashboard | — | |
| Slicers by category (with search) or by a date or number range | Dashboard > More charts > Slicer | — | Each page keeps its own filters |
| Auto dashboard: 4 to 6 tiles chosen from the column roles, each with its reason | Dashboard > Auto dashboard | — | |
| One checked sentence about the dashboard | Dashboard > Auto dashboard | Assistant | |
| Export a page as PNG or PDF; the report includes the current page | Dashboard > Export page… | — | |
| Saved with the project and reopened exactly | automatic | — | |

## Statistics

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Describe: count, mean, spread and quartiles, optionally per group | Stats > Describe | — | |
| Hypothesis tests with a test advisor (the recommended test first) | Stats | — | |
| Result card: statistic, p-value, effect size in plain words, assumption checks | Stats | — | Rows measured one after another make p-values too small; the card says so |
| Principal components (PCA), showing first how much they keep | Data > Principal components… | — | Number columns only |

## ML preparation

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Time windows per entity | Data > Make time windows… | — | |
| Join two datasets by key columns or by nearest time (as-of), optionally per group | Data > Join datasets… | — | Shows the row counts and problems first |
| Train / validation / test split: random, by class, by time or by group, with a leak check | Data > Train/validation/test split… | — | |
| Go back to any earlier version | the dataset list | — | |

## Model advisor

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Five questions (target, kind of task, time, groups, testing), then a leakage audit | Data > Model advisor… | — | Changes no data |
| Fair comparison of a baseline and three models | Data > Model advisor… | AI pack | |
| Pipeline card with every step and its reason; the simplest model within one standard error of the best | Model > Build pipeline… | AI pack to run it | |
| Export the pipeline as a Python script and a notebook | Model > Build pipeline… > Export as code… | AI pack to run it | |

## Compare and drift

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| How every column changed between two datasets or versions | Data > Compare datasets… | — | |
| Drift checks in the full audit | Overview > Run full audit | — | |

## Text and labels

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Group similar texts by meaning, with a map | Data > Group similar texts… | AI pack | Needs a text column |
| Label rows with rules (values, text patterns, conditions); shows overlaps and disagreements | Data > Label rows with rules… | — | |
| Review the most uncertain labels one by one | Data > Review labels… | — | After Label rows with rules… |
| Find labels that are probably wrong (adds label_issue, label_quality, label_suggested) | Data > Check labels… | AI pack | Changes no label |

## Assistant

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Explains audit findings, test results and pipeline steps in plain language | Assistant panel | Assistant | Every number it gives is checked against the facts the app computed |
| Ask a question about the dataset; the answer comes with the SQL query it ran | Ask Assistant (Ctrl+K) | Assistant | Sees column names, types and the 3 most frequent values, never the rows. Check the SQL: 22 of 25 test questions were right |
| Chart from a sentence ("average price per category as a pie") | Assistant panel > Make chart | Assistant | 20 of 22 test requests were right; only the gallery's kinds and the dataset's columns are allowed |
| Explain this chart; What should I check next? | a chart's header or right-click menu | Assistant | Reads only the values the chart draws |
| Help answers found by meaning | Help > Help… | AI pack | Without it, Help searches by keywords; answers in sentences need the Assistant |

## Reports and export

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| One offline HTML report and a PDF: summary, audit, checks, tests, charts and the dashboard page | File > Export report… | — | |
| Export the recipe (every step) as a Python script and a notebook | File > Export recipe as code… | — | |
| System check report about this PC and the available features | Help > System check… | — | |

## Automation

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Replay a project's recipe without the window, print a checksum per dataset and check the saved validation rules | `EDAWorkbench.exe --run <project folder> --out <new folder>` | — | Steps that used the AI pack need it again |
| Make any PC behave like the smallest supported PC | `EDAWorkbench.exe --resource-profile low-spec` | — | |

## Settings

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Light and dark workspace, font size, spacing and chart look | Settings > Appearance… | — | |
| Command palette | Ctrl+Shift+P | — | |
| Background jobs with progress and Cancel | Jobs > Show jobs | — | |
| A short tour of the main features | Help > Take the tour | — | |
