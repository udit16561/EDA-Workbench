# EDA Workbench features

Every feature, grouped by what you do with it. This is the pre-release 1.5.0-rc2. The AI features come first; everything else works with the AI off.

**Needs** says what a feature uses beyond the app itself:

* **AI pack**: local text models and the model-comparison engine. The setup already contains it.
* **Assistant**: a local language model that **Help > Install Assistant…** downloads once (about 2.5 GB; 16 GB of memory recommended), or, from v1.3, a cloud model with your own API key (Settings > AI). The **Runs** column of the first table says where each Assistant feature can run: Local, Cloud or both; the Assistant features in the other sections run on both.

Everything runs on your PC, and your source files are never changed. The Assistant is off by default; in Cloud mode only what the project's data-sharing level allows is sent, to the provider you chose, under your own account. Otherwise nothing is sent anywhere: every change makes a new version of the dataset.

## AI features (the Assistant)

| Feature | Where | Needs | Runs | Known limits |
|---|---|---|---|---|
| Answer a question about the data with the right analyses on all rows: rankings, comparisons, relationships, drivers, trends, survival, what changed; charts, warnings and a cited answer | Explore > Answer | — ; Assistant or a cloud key for the plan and the wording | both | With the AI off, built-in rules plan and the results write the answer. On held-out test questions the local model was right in 26 of 32, the rules alone in 25 of 32 (before their last improvements) and a free cloud model in 31 of 32. An association is not a cause; the page says so |
| Auto insights: the main facts of a dataset without a question | Explore > Answer > Auto insights | — | — | Uses the column roles you confirm once |
| Explains audit findings, test results and pipeline steps in plain language | Assistant panel | Assistant or a cloud key | both | Every number it gives is checked against the facts the app computed |
| Ask a question about the dataset; the answer comes with the SQL query it ran | Ask Assistant (Ctrl+K) | Assistant or a cloud key | both | Sees column names, types and the 3 most frequent values (in Cloud mode from level 2), never the rows. Check the SQL: 22 of 25 test questions were right |
| Chart from a sentence ("average price per category as a pie") | Assistant panel > Make chart | Assistant or a cloud key | both | 20 of 22 test requests were right; only the gallery's kinds and the dataset's columns are allowed |
| Explain this chart; What should I check next? | a chart's header or right-click menu | Assistant or a cloud key | both | Reads only the values the chart draws |
| Help answers found by meaning | Help > Help… | AI pack | Local search; answers both | Without it, Help searches by keywords; answers in sentences need the Assistant |
| Ask that may look things up with read-only tools (SQL through the same gate, column profiles; at most 6 calls, each shown) | Ask Assistant, with Settings > AI > Cloud extras | Cloud key | Cloud | Proposes charts and steps; you click to apply |
| Data story for the report, every number checked, edited by you | File > Write a data story for the report… | Cloud key | Cloud | Needs the data audit; saved with the project |
| Review of a model pipeline (leakage, split, imbalance, few rows) | Pipeline dialog > Review | Cloud key | Cloud | Each risk cites the pipeline card |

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
| Documents as chunks: one row per paragraph with the document, page, section and length | File > Import data > Text documents as one dataset… > One row per chunk | — (PDF: AI pack) | No OCR; long paragraphs are cut at about 1,500 characters |
| Tables from a Word file, each one a dataset | File > Import data > Tables from a Word file… | — | .docx only; the first row is the header |
| Log files: one row per entry with time, level and message | File > Import data > Log file… | — | ISO and web-server times; a stack trace stays with its entry |
| JSON lists as rows | Copy into project… > a JSON file > One row per item of the list | — | One top-level list field |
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
| More chart kinds: step line, range area, histogram, Pareto, treemap, funnel, slope and dual-axis line | Charts > Chart gallery… | — | |
| Customize any chart: change its type from a list, colours, labels, axes and legend; save the look as My style | Customize in a chart's header | — | |
| Trend tools: moving average, trend slope, % change, expected range, change points and the seasonal pattern | Customize > Trends on a line chart | — | Computed on the drawn aggregate |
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

## Discover

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Clusters (k-means, Gaussian mixture) with the proposed number of groups, a profile and a radar | Discover > Clusters… | — | Fitted on a sample of 50,000 rows; every row is assigned |
| Clusters of any shape (HDBSCAN) and agglomerative clusters | Discover > Clusters… | AI pack | |
| DBSCAN clusters, with the radius proposed at the knee of the k-distance curve | Discover > Clusters… | AI pack | Fitted on at most 50,000 rows; the rest are assigned to the nearest core point or marked as noise |
| Text health: a score and a card per problem in a text column (empty, repeated, broken characters, stray spaces, personal data, boilerplate, mixed languages), each with a fix as a step | Discover > Text health | — | Improve with Assistant (a plan, or a pattern rule with a preview) needs the Assistant |
| Unusual rows (robust z, Mahalanobis) with the columns that make each one unusual | Discover > Anomalies… | — | |
| Unusual rows with Isolation Forest or Local Outlier Factor | Discover > Anomalies… | AI pack | |
| 2-D map of the rows (PCA), coloured by cluster, flag or target, with linked selection | Discover > Map… | — | |
| UMAP and t-SNE maps | Discover > Map… | AI pack | Fitted on at most 50,000 rows |
| Text features and patterns (dates, numbers, amounts, codes, your own regular expression) | Discover > Text > Structure | — | |
| Near-duplicate texts and rows like a text (search by meaning) | Discover > Text > Similar texts | AI pack | |
| Fields filled in from each text (order number, amount, …) | Discover > Text > Fields (Assistant) | Assistant | Reads each row's text (Local: on this PC; Cloud: needs level 3 and your consent); 5,000 rows by default |
| Log levels and message templates (Drain3), with the rare ones | Discover > Logs | AI pack for templates | |
| Fit on the train split only, so later models do not learn from the test rows | the Discover dialogs | a split column | The model advisor refuses Discover columns fitted on all rows |
| Open any of these from a sentence ("cluster these machines into 4 groups") | Ask Assistant | Assistant | Recognised by fixed rules; you confirm in the tool |

## Text and labels

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| Group similar texts by meaning, with a map (HDBSCAN or DBSCAN) | Data > Group similar texts… | AI pack | Needs a text column |
| Suggest names for the groups | the result of Group similar texts > Suggest names | AI pack and Assistant | Reads 3 example texts per group; in Cloud mode this needs level 3 and your consent |
| Label rows with rules (values, text patterns, conditions); shows overlaps and disagreements | Data > Label rows with rules… | — | |
| Review the most uncertain labels one by one | Data > Review labels… | — | After Label rows with rules… |
| Find labels that are probably wrong (adds label_issue, label_quality, label_suggested) | Data > Check labels… | AI pack | Changes no label |

## Reports and export

| Feature | Where | Needs | Known limits |
|---|---|---|---|
| One offline HTML report and a PDF: summary, audit, checks, tests, Discover results (clusters, unusual rows, text groups, extracted columns), charts and the dashboard page | File > Export report… | — | |
| Export the recipe (every step) as a Python script and a notebook; clusters and unusual rows can be checked again with scikit-learn (`--scikit-learn`) | File > Export recipe as code… | — | The check needs numpy and scikit-learn |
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
| Glass Light and Glass Dark styles, and a theme editor with a live contrast check; themes shared as .edatheme files | Settings > Appearance > Style, Customize theme… | — | Glass needs Windows 11 22H2 or newer and turns itself off on a slow PC (a gradient instead) |
| Start tiles: ten features, each opened with a built-in sample | Start page, or Help > Try a feature with a sample | — | |
| Cloud model tiers: Economy, Balanced and Best, with dated prices and the estimated cost of a question | Settings > AI | Cloud key | Prices change; the date read is shown, and a session stops at USD 1.00 until you agree to go on |
| Command palette, which also finds commands by another word ("trend", "cluster", "DBSCAN", "theme") | Ctrl+Shift+P | — | |
| Background jobs with progress and Cancel | Jobs > Show jobs | — | |
| A tour in eight steps: Start tiles, rail, chart gallery, Customize, Discover, Text health, Suggestions, Ask Assistant | Help > Take the tour | — | Skip tour or Esc ends it |

## Limits by computer

Measured with the machine sensors sample (8 columns) on 2026-12-19/20; the README's Scale table has the times. "Exact" means every row is read; "≈" answers say so on screen, with the sample size and the error, and offer **Run exact**.

| | Smallest supported PC (4 cores, 8 GB) | Workstation (32 cores, 64 GB) |
|---|---|---|
| Rows measured | 100 million: every operation in the Scale table finished, exactly | 100 million: every operation finished; 1 billion: import, histogram, bar, time series and dashboard; checks and audit not run |
| Slowest steps at the largest size | Quality checks 13 min, full audit 18 min (data spills to disk) | Full audit 28 min at 100M |
| Peak memory of the app | 4.3 GB at 100M (feature bench); 3.3 GB private bytes for the whole session in the app window (v1.5 L1) | 30 GB at 100M |
| Time series | Files of 5 million rows or more open from summaries built in one scan | the same |
| Clustering, unusual rows, maps (AI pack methods) | Fitted on at most 50,000 rows; the other rows are assigned or placed after the fit (t-SNE leaves them out) | the same |
| k-means | Fitted on a sample, then its centres refined over all rows and every row assigned | the same |
| Near-duplicate texts | At most 50,000 texts per step | the same |
| Assistant | What is sent to the model does not grow with the rows; example values come from a random sample of 100,000 rows; tables with many columns send the columns that best match the question and say how many were left out | the same |
| Charts | Aggregated before they are drawn; a sampling badge says when a chart shows a sample | At 1 billion rows a time series opened in 18.8 s and a four-tile dashboard in 51.7 s |
