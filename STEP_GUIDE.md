# EDA Workbench step by step

From installing the app to a finished report, in about half an hour. The app has the full text of every step under **Help > Help…** (F1). Everything runs on your PC, and your files are never changed: every change makes a new version of the dataset.

## 1. Install

You need Windows 10 (version 1903 or newer) or Windows 11, 4 processor cores and 8 GB of memory. No graphics card and no administrator rights are needed.

Choose one of the two downloads:

* **Zip:** unpack `EDAWorkbench-<version>-win64.zip` into any folder, for example `Documents\EDA Workbench`, and double-click `EDAWorkbench.exe`.
* **Setup:** run `EDAWorkbench-<version>-setup.exe`. It installs for your user only and adds a Start menu entry. Remove it later in **Settings > Apps > Installed apps**.

The app is not signed yet, so Windows may show "Windows protected your PC" the first time. Click **More info**, then **Run anyway**.

To check the installation, open **Help > System check…**. It lists which features are available on this PC and saves a report.

## 2. Your first project, with a sample

1. On the Start page, or with **File > Try a sample dataset**, open **Customers (table)**. It has 2,000 generated customers with a few known problems to find.
   Below the three cards, **See what it can do** has ten tiles (Import, Check quality, Explore & dashboard, Trends, Find groups, Find unusual rows, Text health, Statistics, Model advisor, Ask Assistant). Each tile loads a sample and opens its feature. **Help > Take the tour** shows the main places in eight steps.
2. The bar on the left leads through the stages: Start, Import, Overview, Explore, Stats, Quality, Label and Model. A stage with a lock is not available yet; its tooltip says why.
3. To keep your work, use **File > New project…** and choose a folder. A project saves your datasets, steps, charts, dashboard and results automatically. **File > Open recent** lists the last projects.

## 3. Import your own data

* **File > Import data > Copy into project…** reads CSV, TSV and text tables, Excel (.xlsx), Parquet, JSON, SQLite and DuckDB files. Check the preview (delimiter, header row, column types) before you click Import.
* **Read original file (no copy)…** leaves a very large file where it is.
* **Several files as one dataset…** and **Folder as one dataset…** stack files that have the same columns, for example one file per month.
* **Text documents as one dataset…** makes one row per document or paragraph (.txt, .md, .docx; PDF needs the AI pack).
* You can also drag files onto the window.

## 4. Quality

1. Open **Quality**, or **Suggestions > Check data of the current dataset**. Each card names a problem (missing values, duplicates, placeholder codes such as -999, outliers…) with its evidence.
2. Click **Apply** on a card to fix it. The fix makes a new version of the dataset; select an earlier version in the dataset list to go back.
3. On **Overview**, click **Run full audit** for every check at once and the **data health score**. Hover over the score to see how it is computed. Each finding has **Show rows**, **Apply** and **Dismiss**.
4. **Data > Clean a column…** treats codes as missing, converts units, flags outliers or fixes different spellings of one category. It shows the counts first.

## 5. Explore

1. Open **Explore**. The app suggests charts from the column roles.
2. **Charts > Chart gallery…** adds a line, area, column, pie, donut, rose, radar, bubble, waterfall, combo chart or a KPI card. **Format** on a chart sets its title, axes, labels, reference lines and trend. Step line, range area, histogram, Pareto, treemap, funnel, slope and dual-axis line are in the gallery too.
   **Customize** in a chart's header changes its type from a list, its colours, labels and axes; **Save as My style** keeps the look for other charts.
   On a line chart, **Customize > Trends** adds a moving average, the trend slope, % change, an expected range, change points or the seasonal pattern.
3. The **Chart theme** in the Chart panel changes all charts at once; **Print** is black and white.
4. Click a bar or slice to filter the other charts by it (Esc clears). Double-click a date or a category to drill down; the breadcrumbs go back.
5. Large data is summarised before it is drawn. A badge on the chart says when you see a sample or aggregated points.

## 6. Discover

1. Open **Discover**. Each tab starts with one button and a sample to try.
2. **Clusters**: **Discover > Clusters…** proposes the number of groups; the profile says what sets each group apart. With the AI pack, **DBSCAN** finds groups of any shape and marks the rest as noise: it proposes the radius at the knee of the k-distance curve, which you can change.
3. **Anomalies**: **Discover > Anomalies…** flags the most unusual rows (1 % by default) and names the columns that make each one unusual.
4. **Map**: **Discover > Map…** draws the rows in 2-D (PCA; UMAP and t-SNE with the AI pack); drag a box to select rows in every chart.
5. **Text health** checks a text column: a score, and a card per problem (empty or repeated texts, broken characters, stray spaces, personal data, boilerplate, mixed languages). **Fix** makes a new version, as a step.
6. **Text**: features and patterns (dates, amounts, codes), near-duplicates and search by meaning (AI pack), and fields filled in by the Assistant. **Logs**: the levels, and the message templates with the AI pack.
7. With a split column, tick **Fit on the train split only**, so a later model does not learn from the test rows.
8. You can also ask: "cluster these customers into 4 groups by age and income" in **Ask Assistant** opens the dialog with those choices.

## 7. Dashboard

1. In **Explore**, open **Dashboard** and click **Auto dashboard**. It picks 4 to 6 tiles from the column roles and says why for each.
2. Add a filter with **More charts > Slicer**. Drag a tile's title to move it and its corner to resize it. If you remove a tile by mistake, click **Undo** or press Ctrl+Z.
3. Add pages for different views. **Export page…** saves a page as PNG or PDF. The dashboard is saved with the project.

## 8. Statistics

1. Open **Stats** and click **Describe** for count, mean, spread and quartiles, optionally per group.
2. Choose a column and what to compare it with. The recommended test comes first.
3. The result card shows the statistic, the p-value, the effect size in plain words and the assumption checks. For rows measured one after another, the card warns that p-values come out too small and suggests what to do instead.

## 9. Compare

**Data > Compare datasets…** shows how every column changed between two datasets, or between two versions of one dataset: counts, missing values, averages and distributions side by side, with a verdict per column.

## 10. Model advisor

1. **Data > Model advisor…** asks five questions: the target, the kind of task, whether time matters, whether rows belong to groups and how the model will be tested.
2. It checks the inputs for leaks (columns that give the answer away) and, with the AI pack, compares a baseline with three models fairly.
3. **Model > Build pipeline…** turns the plan into a pipeline card with every step and its reason, and **Export as code…** writes it as a Python script and a notebook.

## 11. Report

**File > Export report…** writes one offline HTML file and a PDF: the summary, the audit, the checks, the test results, the Discover results (clusters, unusual rows, text groups, extracted columns), the charts and the current dashboard page. **File > Export recipe as code…** writes every step as a Python script and a notebook.

## 12. Install the AI pack and the Assistant (optional)

* **AI pack** (about 250 MB): close the app, unpack `EDAWorkbench-<version>-aipack-win64.zip` into the program folder (the folder with `EDAWorkbench.exe`) and start the app again. It adds grouping similar texts, reading PDF files, checking labels, model comparison and pipelines, and Help answers found by meaning.
* **Assistant** (about 2.5 GB; 16 GB of memory recommended): **Help > Install Assistant…** downloads a local model once, with progress and Cancel. After that it works offline.

Without them, those features show a lock with the reason, and everything else works.

## 13. Ask the Assistant

1. Click **Ask Assistant** in the header, or press Ctrl+K.
2. Type a question about the current dataset, for example "average monthly spend per plan". The Assistant writes one SQL query; the app checks that it only reads this dataset, runs it and shows the result together with the query.
3. **Chart this** draws the answer in Explore. **Make chart** draws a chart from a sentence such as "count per region as a pie".
4. On any chart, **Explain** describes what it shows. Every number the Assistant writes is checked against the values the app computed.

The Assistant sees column names, types and the three most frequent values of each column, never your rows (only Suggest names for text groups reads 3 texts per group, and Extract fields reads the text of each row it fills in, both on this PC). Check the SQL before you rely on an answer.

## 14. Settings > AI: Off, Local or Cloud with your own key (optional)

At the first start the app asks how you want to use the Assistant; **Off** is the default and you can change it any time in **Settings > AI**.

![The first-start choice: Off, Local or Cloud](assets/readme/ai-first-run.png)

1. Open **Settings > AI**. On the **Model** tab choose **Cloud, with your own key**.
2. Pick a provider. Free tiers (Gemini, Groq, Cerebras, OpenRouter, Mistral) show their limits and training note, dated; **Get a free key** opens the provider's key page in your browser.
3. Paste your key and click **Save key**. It goes to Windows Credential Manager, never into a project, a log or an export. **Test connection** lists the models the key can use; pick one.
4. Click **OK**. The header button now reads, for example, **Assistant · Cloud · Groq**, and the status bar shows **Cloud AI on**.
5. In the Assistant panel, the data-sharing chip shows the project's level (1 by default: column names, types and aggregates). The first request shows exactly what will be sent: **Send** or **Don't send**.
6. **Costs and log** lists every call with its estimated cost, never its content. **Cloud extras** turns on the data story, Ask with read-only tools and the pipeline review, one switch each.

![Settings > AI with a free-tier provider (the key shown is a dummy)](assets/readme/ai-settings.png)

Each user brings their own key: never share one or put it in a file you send.

## 15. Troubleshooting

* **"Windows protected your PC":** the app is not signed yet. Click **More info**, then **Run anyway**.
* **A missing DLL message when the app starts:** unpack the whole zip again into a new folder; do not copy `EDAWorkbench.exe` on its own. If the message stays, note the DLL's name and run `EDAWorkbench.exe --selfcheck` from that folder.
* **"… is already open in another EDA Workbench window":** a project can be open in one window only. Switch to that window, or close it and open the project again.
* **Glass looks like a plain gradient:** Glass needs Windows 11 version 22H2 or newer, shows from the next start, and turns itself into a gradient on a PC that draws it too slowly. **Settings > Appearance > Style** switches back to Standard.
* **Logs:** press Win+R, paste `%LOCALAPPDATA%\EDA Workbench\EDA Workbench\workspace\logs` and press Enter. Send the newest log together with the report from **Help > System check…** when you ask for help.
